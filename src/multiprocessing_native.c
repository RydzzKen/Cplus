#define _POSIX_C_SOURCE 200809L
#include "multiprocessing_native.h"
#include "coroutine.h"
#include "error.h"
#include "eval.h"
#include "env.h"
#include "http.h"
#include "json.h"
#include "module.h"
#include "parser.h"
#include "sqlite.h"
#include "supervisor.h"
#include "threading.h"
#include "worker_pool.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static pthread_once_t g_atfork_once = PTHREAD_ONCE_INIT;

/* Urutan lock tetap: coroutine -> worker_pool -> supervisor. */
static void mp_atfork_prepare(void) {
    cp_co_fork_lock();
    cp_worker_fork_lock();
    supervisor_fork_lock();
}

static void mp_atfork_parent(void) {
    supervisor_fork_unlock();
    cp_worker_fork_unlock();
    cp_co_fork_unlock();
}

static void mp_atfork_child(void) {
    supervisor_fork_unlock();
    cp_worker_fork_unlock();
    cp_co_fork_unlock();
}

static void mp_atfork_register(void) {
    (void)pthread_atfork(mp_atfork_prepare, mp_atfork_parent, mp_atfork_child);
}

void mp_atfork_init(void) {
    (void)pthread_once(&g_atfork_once, mp_atfork_register);
}

/* Fork hanya sah bila runtime diam: tidak ada coroutine non-main hidup,
 * tidak ada job worker tertunda, dan tidak ada supervisor aktif. Semua reset
 * state warisan dilakukan di child sebelum kode C+ apa pun dievaluasi. */
pid_t mp_fork_quiet(void) {
    mp_atfork_init();
    if (!cp_co_is_main() || cp_co_live_nonmain() != 0 ||
        cp_worker_pending_jobs() != 0 || supervisor_count() != 0) {
        cp_report("multiprocessing: fork requires a quiet runtime "
                  "(no active threads)\n");
        cp_abort();
    }

    fflush(NULL);
    pid_t pid = fork();
    if (pid != 0) return pid;

    signal(SIGINT, SIG_IGN);
    cp_error_after_fork_child();
    eval_after_fork_child();
    env_after_fork_child();
    cp_co_after_fork_child();
    cp_worker_after_fork_child();
    threading_after_fork_child();
    supervisor_after_fork_child();
    sqlite_after_fork_child();
    http_after_fork_child();
    module_after_fork_child();
    parser_after_fork_child();
    return 0;
}

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

/* ---------------------------------------------------------------- helpers */

static const char *mp_type_name(Value v) {
    switch (v.type) {
        case VAL_NIL:      return "nil";
        case VAL_NUMBER:   return "number";
        case VAL_FLOAT:    return "float";
        case VAL_STRING:   return "string";
        case VAL_BOOL:     return "boolean";
        case VAL_FUNC:     return "function";
        case VAL_TASK:     return "task";
        case VAL_MODULE:   return "module";
        case VAL_ARRAY:    return "array";
        case VAL_DICT:     return "dictionary";
        case VAL_BUILTIN:  return "builtin function";
    }
    return "value";
}

static void mp_report(int line, const char *name, const char *fmt, ...) {
    char detail[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof detail, fmt, ap);
    va_end(ap);
    cp_report("Error line %d: multiprocessing_native.%s() %s\n",
              line, name, detail);
    cp_abort();
}

static void mp_need_count(int line, const char *name, int argc,
                          int min, int max) {
    if (argc >= min && argc <= max) return;
    if (min == max)
        mp_report(line, name, "requires %d argument(s)", min);
    mp_report(line, name, "requires %d to %d arguments", min, max);
}

static int64_t mp_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void mp_sleep_ms(int ms) {
    if (ms <= 0) return;
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) { }
}

/* ------------------------------------------------------- Process handles */

#define MP_MAX_FRAME (64U * 1024U * 1024U)

enum {
    MP_NEW = 0,
    MP_RUNNING,
    MP_EXITED,
    MP_CLOSED
};

typedef struct {
    int id;
    int line;
    pid_t pid;
    int result_fd;
    int state;
    int started;
    int reaped;
    int status;
    int has_exitcode;
    int64_t exitcode;
    int daemon;
    int has_error;
    char error[1024];
    Value target;
    Value args;
    unsigned char *read_buf;
    size_t read_len;
    size_t read_cap;
    int pipe_eof;
    int read_overflow;
    int result_parsed;
} MpProc;

static MpProc **g_procs = NULL;
static int g_proc_count = 0;
static int g_proc_cap = 0;
static pthread_once_t g_proc_once = PTHREAD_ONCE_INIT;
static pid_t g_proc_owner = 0;

static void mp_proc_clear_payload(MpProc *p) {
    value_free(p->target);
    value_free(p->args);
    p->target = value_nil();
    p->args = value_nil();
}

static void mp_proc_free_buf(MpProc *p) {
    if (p->result_fd >= 0) {
        close(p->result_fd);
        p->result_fd = -1;
    }
    free(p->read_buf);
    p->read_buf = NULL;
    p->read_len = 0;
    p->read_cap = 0;
}

static void mp_proc_drain(MpProc *p) {
    if (!p || p->result_fd < 0) return;
    unsigned char tmp[8192];
    for (;;) {
        ssize_t n = read(p->result_fd, tmp, sizeof tmp);
        if (n > 0) {
            if (p->read_overflow) continue;
            size_t need = p->read_len + (size_t)n;
            if (need > (size_t)MP_MAX_FRAME + 4U) {
                p->read_overflow = 1;
                continue;
            }
            if (need > p->read_cap) {
                size_t cap = p->read_cap ? p->read_cap : 8192;
                while (cap < need) cap *= 2;
                if (cap > (size_t)MP_MAX_FRAME + 4U)
                    cap = (size_t)MP_MAX_FRAME + 4U;
                unsigned char *grown = realloc(p->read_buf, cap);
                if (!grown) {
                    p->read_overflow = 1;
                    continue;
                }
                p->read_buf = grown;
                p->read_cap = cap;
            }
            memcpy(p->read_buf + p->read_len, tmp, (size_t)n);
            p->read_len += (size_t)n;
            continue;
        }
        if (n == 0) {
            p->pipe_eof = 1;
            break;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        p->pipe_eof = 1;
        break;
    }
    if (p->pipe_eof) {
        close(p->result_fd);
        p->result_fd = -1;
    }
}

static void mp_proc_parse_result(MpProc *p) {
    if (p->result_parsed) return;
    p->result_parsed = 1;
    if (p->read_overflow || !p->read_buf || p->read_len < 4) return;
    uint32_t len = (uint32_t)p->read_buf[0] |
                   ((uint32_t)p->read_buf[1] << 8) |
                   ((uint32_t)p->read_buf[2] << 16) |
                   ((uint32_t)p->read_buf[3] << 24);
    if ((size_t)len > (size_t)MP_MAX_FRAME ||
        p->read_len < (size_t)len + 4U)
        return;
    Value text = value_string((const char *)p->read_buf + 4, (int)len);
    Value jargs[1] = { text };
    Value parsed = json_call(p->line, "parse", 5, jargs, 1);
    Value *ok = value_dict_get(parsed, "ok", 2);
    if (ok && ok->type == VAL_BOOL && !ok->ival) {
        Value *ev = value_dict_get(parsed, "error", 5);
        if (ev && ev->type == VAL_STRING) {
            int n = ev->slen;
            if (n >= (int)sizeof p->error) n = (int)sizeof p->error - 1;
            if (n > 0 && ev->sval) memcpy(p->error, ev->sval, (size_t)n);
            p->error[n < 0 ? 0 : n] = '\0';
        } else {
            snprintf(p->error, sizeof p->error, "child process failed");
        }
        p->has_error = 1;
    }
    value_free(parsed);
    value_free(text);
}

static void mp_proc_finish_reap(MpProc *p) {
    if (p->result_fd >= 0) {
        /* Child sudah keluar: semua data yang ditulis berada di pipe. */
        for (int i = 0; i < 4 && p->result_fd >= 0; i++) {
            size_t before = p->read_len;
            mp_proc_drain(p);
            if (p->read_len == before) break;
        }
        if (p->result_fd >= 0) {
            close(p->result_fd);
            p->result_fd = -1;
            p->pipe_eof = 1;
        }
    }
    mp_proc_parse_result(p);
}

static void mp_proc_set_status(MpProc *p, int status) {
    p->status = status;
    p->reaped = 1;
    p->state = MP_EXITED;
    p->has_exitcode = 1;
    if (WIFEXITED(status))
        p->exitcode = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        p->exitcode = -(int64_t)WTERMSIG(status);
    else
        p->exitcode = -1;
    mp_proc_finish_reap(p);
}

static int mp_proc_poll_reap(MpProc *p) {
    if (!p || !p->started || p->reaped) return p && p->reaped;
    if (p->result_fd >= 0) mp_proc_drain(p);
    int status = 0;
    pid_t r;
    do {
        r = waitpid(p->pid, &status, WNOHANG);
    } while (r < 0 && errno == EINTR);
    if (r == p->pid) {
        mp_proc_set_status(p, status);
        return 1;
    }
    if (r < 0 && errno == ECHILD) {
        p->status = 0;
        p->reaped = 1;
        p->state = MP_EXITED;
        p->has_exitcode = 1;
        p->exitcode = -1;
        mp_proc_finish_reap(p);
        return 1;
    }
    return 0;
}

static int mp_proc_wait(MpProc *p, int64_t timeout_ms) {
    if (!p || !p->started) return 0;
    if (p->reaped) return 1;
    int64_t deadline = -1;
    if (timeout_ms >= 0) {
        int64_t now = mp_now_ms();
        deadline = timeout_ms > INT64_MAX - now ? INT64_MAX : now + timeout_ms;
    }

    for (;;) {
        if (p->result_fd >= 0) mp_proc_drain(p);
        if (mp_proc_poll_reap(p)) return 1;

        int wait_ms = -1;
        if (deadline >= 0) {
            int64_t now = mp_now_ms();
            if (now >= deadline) return 0;
            int64_t rem = deadline - now;
            wait_ms = rem > 50 ? 50 : (int)rem;
        }

        if (p->result_fd < 0) {
            if (timeout_ms < 0) {
                int status = 0;
                pid_t r;
                do {
                    r = waitpid(p->pid, &status, 0);
                } while (r < 0 && errno == EINTR);
                if (r == p->pid) {
                    mp_proc_set_status(p, status);
                    return 1;
                }
                if (r < 0) {
                    p->reaped = 1;
                    p->state = MP_EXITED;
                    p->has_exitcode = 1;
                    p->exitcode = -1;
                    mp_proc_finish_reap(p);
                    return 1;
                }
                continue;
            }
            mp_sleep_ms(wait_ms > 0 ? wait_ms : 1);
            continue;
        }

        struct pollfd pfd;
        pfd.fd = p->result_fd;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1, wait_ms);
        if (pr < 0 && errno == EINTR) continue;
    }
}

static void mp_write_all(int fd, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    while (len > 0) {
        ssize_t n = write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        p += (size_t)n;
        len -= (size_t)n;
    }
}

static void mp_write_frame(int fd, Value text) {
    if (text.type != VAL_STRING || !text.sval) return;
    if (text.slen < 0 || (size_t)text.slen > (size_t)MP_MAX_FRAME) return;
    uint32_t len = (uint32_t)text.slen;
    unsigned char hdr[4];
    hdr[0] = (unsigned char)(len & 0xff);
    hdr[1] = (unsigned char)((len >> 8) & 0xff);
    hdr[2] = (unsigned char)((len >> 16) & 0xff);
    hdr[3] = (unsigned char)((len >> 24) & 0xff);
    mp_write_all(fd, hdr, 4);
    if (len > 0) mp_write_all(fd, text.sval, (size_t)len);
}

static void mp_process_child_run(MpProc *p, int out_fd) {
    signal(SIGPIPE, SIG_IGN);

    jmp_buf jb;
    cp_try_push(&jb);
    if (setjmp(jb) == 0) {
        int nargs = value_collection_length(p->args);
        Value *argv = NULL;
        if (nargs > 0) {
            argv = calloc((size_t)nargs, sizeof *argv);
            if (!argv) {
                cp_report("multiprocessing_native.process_start() child "
                          "out of memory\n");
                cp_abort();
            }
            for (int i = 0; i < nargs; i++) {
                Value *slot = value_collection_at(p->args, i);
                if (slot) argv[i] = *slot;
            }
        }
        Value result = eval_call_value(p->target, argv, nargs, p->line);
        free(argv);

        Value payload = value_collection(VAL_DICT);
        value_dict_set(&payload, "ok", 2, value_bool(1));
        value_dict_set(&payload, "result", 6, result);
        Value jargs[1] = { payload };
        Value text = json_call(p->line, "stringify", 9, jargs, 1);
        mp_write_frame(out_fd, text);
        value_free(text);
        value_free(payload);
        cp_try_pop();
        fflush(NULL);
        _exit(0);
    }

    if (cp_exit_pending()) {
        cp_abort();                   /* child exit(n): keluar dengan kode n */
    }

    char msg[1024];
    snprintf(msg, sizeof msg, "%s", cp_last_error());
    Value payload = value_collection(VAL_DICT);
    value_dict_set(&payload, "ok", 2, value_bool(0));
    value_dict_set(&payload, "error", 5,
                   value_string(msg, (int)strlen(msg)));
    Value jargs[1] = { payload };
    Value text = json_call(p->line, "stringify", 9, jargs, 1);
    mp_write_frame(out_fd, text);
    value_free(text);
    value_free(payload);
    fflush(NULL);
    _exit(1);
}

static void mp_pipe_cleanup(void *arg) {
    int *fds = (int *)arg;
    if (fds[0] >= 0) { close(fds[0]); fds[0] = -1; }
    if (fds[1] >= 0) { close(fds[1]); fds[1] = -1; }
}

static void mp_process_shutdown_impl(void) {
    if (!g_procs) return;
    if (g_proc_owner != getpid()) return;   /* jangan sentuh milik parent */

    /* 1. Join semua child non-daemon yang masih berjalan. */
    for (int i = 0; i < g_proc_count; i++) {
        MpProc *p = g_procs[i];
        if (!p || p->state == MP_CLOSED || !p->started || p->reaped)
            continue;
        if (!p->daemon) mp_proc_wait(p, -1);
    }

    /* 2. Sinyal SIGTERM ke semua daemon yang masih hidup. */
    int dcount = 0;
    for (int i = 0; i < g_proc_count; i++) {
        MpProc *p = g_procs[i];
        if (!p || p->state == MP_CLOSED || !p->started || p->reaped)
            continue;
        if (p->daemon) {
            if (p->pid > 0) (void)kill(p->pid, SIGTERM);
            dcount++;
        }
    }

    /* Beri waktu 500 ms; SIGKILL yang masih bertahan. */
    if (dcount > 0) {
        int64_t deadline = mp_now_ms() + 500;
        for (;;) {
            int alive = 0;
            for (int i = 0; i < g_proc_count; i++) {
                MpProc *p = g_procs[i];
                if (!p || p->state == MP_CLOSED || !p->started || p->reaped)
                    continue;
                if (p->daemon) {
                    (void)mp_proc_poll_reap(p);
                    if (!p->reaped) alive = 1;
                }
            }
            if (!alive || mp_now_ms() >= deadline) break;
            mp_sleep_ms(10);
        }
        for (int i = 0; i < g_proc_count; i++) {
            MpProc *p = g_procs[i];
            if (!p || p->state == MP_CLOSED || !p->started || p->reaped)
                continue;
            if (p->daemon && p->pid > 0) (void)kill(p->pid, SIGKILL);
        }
    }

    /* 3. Reap per pid (jangan pernah waitpid(-1)). */
    for (int i = 0; i < g_proc_count; i++) {
        MpProc *p = g_procs[i];
        if (!p || p->state == MP_CLOSED || !p->started || p->reaped)
            continue;
        int status = 0;
        pid_t r;
        do {
            r = waitpid(p->pid, &status, 0);
        } while (r < 0 && errno == EINTR);
        if (r == p->pid) {
            p->status = status;
            p->reaped = 1;
            p->state = MP_EXITED;
        }
    }

    /* 4. Bebaskan seluruh handle dan tabel. */
    for (int i = 0; i < g_proc_count; i++) {
        MpProc *p = g_procs[i];
        if (!p) continue;
        mp_proc_free_buf(p);
        mp_proc_clear_payload(p);
        free(p);
    }
    free(g_procs);
    g_procs = NULL;
    g_proc_count = 0;
    g_proc_cap = 0;
}

void mp_process_shutdown(void) {
    mp_process_shutdown_impl();
}

static void mp_process_init_once(void) {
    g_proc_owner = getpid();
    atexit(mp_process_shutdown);
}

static void mp_process_init(void) {
    (void)pthread_once(&g_proc_once, mp_process_init_once);
}

static MpProc *mp_proc_at(int line, const char *name, Value v) {
    if (v.type != VAL_NUMBER || v.ival < 0 || v.ival >= g_proc_count) {
        mp_report(line, name, "requires a valid process handle");
    }
    MpProc *p = g_procs[(int)v.ival];
    if (!p || p->state == MP_CLOSED)
        mp_report(line, name, "requires a valid process handle");
    return p;
}

static void mp_proc_need_started(int line, const char *name, MpProc *p) {
    if (!p->started)
        mp_report(line, name, "process has not been started");
}

/* -------------------------------------------------------- native methods */

static Value mp_process_new(int line, Value *args, int argc) {
    const char *name = "process_new";
    mp_need_count(line, name, argc, 1, 2);
    mp_process_init();
    if (args[0].type != VAL_FUNC || !args[0].fn) {
        mp_report(line, name,
                  "requires target to be a user-defined function, got %s",
                  mp_type_name(args[0]));
    }
    if (argc == 2 && args[1].type != VAL_ARRAY) {
        mp_report(line, name, "requires args to be an array, got %s",
                  mp_type_name(args[1]));
    }

    if (g_proc_count >= g_proc_cap) {
        int cap = g_proc_cap ? g_proc_cap * 2 : 16;
        MpProc **grown = realloc(g_procs, sizeof(*grown) * (size_t)cap);
        if (!grown) mp_report(line, name, "out of memory");
        g_procs = grown;
        g_proc_cap = cap;
    }
    MpProc *p = calloc(1, sizeof *p);
    if (!p) mp_report(line, name, "out of memory");
    p->id = g_proc_count;
    p->line = line;
    p->result_fd = -1;
    p->state = MP_NEW;
    p->target = value_copy(args[0]);
    p->args = argc == 2 ? value_clone_deep(args[1])
                        : value_collection(VAL_ARRAY);
    g_procs[g_proc_count++] = p;
    return value_number(p->id);
}

static Value mp_process_start(int line, Value *args, int argc) {
    const char *name = "process_start";
    mp_need_count(line, name, argc, 1, 1);
    MpProc *p = mp_proc_at(line, name, args[0]);
    if (p->started || p->state != MP_NEW)
        mp_report(line, name, "process has already been started");

    int fds[2];
    if (pipe(fds) != 0)
        mp_report(line, name, "pipe failed: %s", strerror(errno));
    (void)fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    int cleanup_fds[2] = { fds[0], fds[1] };
    cp_cleanup_push(mp_pipe_cleanup, cleanup_fds);

    pid_t pid = mp_fork_quiet();
    if (pid < 0) {
        int saved = errno;
        mp_report(line, name, "fork failed: %s", strerror(saved));
    }
    if (pid == 0) {
        /* Child: stack cleanup di-reset oleh mp_fork_quiet; tutup read end. */
        close(fds[0]);
        mp_process_child_run(p, fds[1]);
    }

    close(fds[1]);
    cleanup_fds[0] = -1;
    cleanup_fds[1] = -1;
    int flags = fcntl(fds[0], F_GETFL, 0);
    if (flags >= 0) (void)fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);
    p->pid = pid;
    p->result_fd = fds[0];
    p->started = 1;
    p->state = MP_RUNNING;
    p->line = line;
    mp_proc_clear_payload(p);
    cp_cleanup_pop(0);
    return value_bool(1);
}

static Value mp_process_join(int line, Value *args, int argc) {
    const char *name = "process_join";
    mp_need_count(line, name, argc, 1, 2);
    MpProc *p = mp_proc_at(line, name, args[0]);
    mp_proc_need_started(line, name, p);
    int64_t timeout = -1;
    if (argc == 2) {
        if (args[1].type == VAL_NIL) timeout = -1;
        else if (args[1].type != VAL_NUMBER)
            mp_report(line, name, "requires timeout to be a number, got %s",
                      mp_type_name(args[1]));
        else
            timeout = args[1].ival;
    }
    int ok = mp_proc_wait(p, timeout);
    return value_bool(ok);
}

static Value mp_process_is_alive(int line, Value *args, int argc) {
    const char *name = "process_is_alive";
    mp_need_count(line, name, argc, 1, 1);
    MpProc *p = mp_proc_at(line, name, args[0]);
    if (!p->started || p->reaped) return value_bool(0);
    (void)mp_proc_poll_reap(p);
    return value_bool(!p->reaped);
}

static Value mp_process_pid(int line, Value *args, int argc) {
    const char *name = "process_pid";
    mp_need_count(line, name, argc, 1, 1);
    MpProc *p = mp_proc_at(line, name, args[0]);
    if (!p->started || p->pid <= 0) return value_nil();
    return value_number((int64_t)p->pid);
}

static Value mp_process_exitcode(int line, Value *args, int argc) {
    const char *name = "process_exitcode";
    mp_need_count(line, name, argc, 1, 1);
    MpProc *p = mp_proc_at(line, name, args[0]);
    if (p->started && !p->reaped) (void)mp_proc_poll_reap(p);
    if (!p->has_exitcode) return value_nil();
    return value_number(p->exitcode);
}

static Value mp_process_error(int line, Value *args, int argc) {
    const char *name = "process_error";
    mp_need_count(line, name, argc, 1, 1);
    MpProc *p = mp_proc_at(line, name, args[0]);
    if (p->started && !p->reaped) (void)mp_proc_poll_reap(p);
    if (!p->has_error) return value_nil();
    return value_string(p->error, (int)strlen(p->error));
}

static Value mp_process_terminate(int line, Value *args, int argc) {
    const char *name = "process_terminate";
    mp_need_count(line, name, argc, 1, 1);
    MpProc *p = mp_proc_at(line, name, args[0]);
    mp_proc_need_started(line, name, p);
    if (p->reaped) return value_bool(1);
    if (p->pid > 0) (void)kill(p->pid, SIGTERM);
    if (!mp_proc_wait(p, 500) && p->pid > 0) {
        (void)kill(p->pid, SIGKILL);
        (void)mp_proc_wait(p, -1);
    }
    return value_bool(1);
}

static Value mp_process_kill(int line, Value *args, int argc) {
    const char *name = "process_kill";
    mp_need_count(line, name, argc, 1, 1);
    MpProc *p = mp_proc_at(line, name, args[0]);
    mp_proc_need_started(line, name, p);
    if (p->reaped) return value_bool(1);
    if (p->pid > 0) (void)kill(p->pid, SIGKILL);
    (void)mp_proc_wait(p, -1);
    return value_bool(1);
}

static Value mp_process_set_daemon(int line, Value *args, int argc) {
    const char *name = "process_set_daemon";
    mp_need_count(line, name, argc, 2, 2);
    MpProc *p = mp_proc_at(line, name, args[0]);
    if (p->started)
        mp_report(line, name, "daemon flag must be set before start");
    if (args[1].type != VAL_BOOL)
        mp_report(line, name, "requires daemon flag to be a boolean, got %s",
                  mp_type_name(args[1]));
    p->daemon = args[1].ival ? 1 : 0;
    return value_bool(1);
}

static Value mp_process_close(int line, Value *args, int argc) {
    const char *name = "process_close";
    mp_need_count(line, name, argc, 1, 1);
    MpProc *p = mp_proc_at(line, name, args[0]);
    if (p->started && !p->reaped) {
        (void)mp_proc_poll_reap(p);
        if (!p->reaped)
            mp_report(line, name, "cannot close a running process");
    }
    mp_proc_free_buf(p);
    mp_proc_clear_payload(p);
    p->state = MP_CLOSED;
    return value_bool(1);
}

/* Hook tes Fase 0: fork diam lalu jalankan closure target di child; parent
 * menunggu child dan mengembalikan true bila child keluar dengan kode 0. */
static Value mp_fork_test(int line, Value *args, int argc) {
    if (argc != 1) {
        cp_report("Error line %d: multiprocessing_native._fork_test() "
                  "requires 1 argument(s)\n", line);
        cp_abort();
    }
    if (args[0].type != VAL_FUNC || !args[0].fn) {
        cp_report("Error line %d: multiprocessing_native._fork_test() "
                  "requires a function\n", line);
        cp_abort();
    }

    pid_t pid = mp_fork_quiet();
    if (pid < 0) {
        cp_report("Error line %d: multiprocessing_native._fork_test() fork failed: %s\n",
                  line, strerror(errno));
        cp_abort();
    }
    if (pid == 0) {
        Value result = eval_call_value(args[0], NULL, 0, line);
        value_free(result);
        fflush(NULL);
        _exit(0);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) continue;
        cp_report("Error line %d: multiprocessing_native._fork_test() waitpid failed: %s\n",
                  line, strerror(errno));
        cp_abort();
    }
    return value_bool(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

Value mp_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "_fork_test"))
        return mp_fork_test(line, args, argc);
    if (fn_is(fn, fnlen, "process_new"))
        return mp_process_new(line, args, argc);
    if (fn_is(fn, fnlen, "process_start"))
        return mp_process_start(line, args, argc);
    if (fn_is(fn, fnlen, "process_join"))
        return mp_process_join(line, args, argc);
    if (fn_is(fn, fnlen, "process_is_alive"))
        return mp_process_is_alive(line, args, argc);
    if (fn_is(fn, fnlen, "process_pid"))
        return mp_process_pid(line, args, argc);
    if (fn_is(fn, fnlen, "process_exitcode"))
        return mp_process_exitcode(line, args, argc);
    if (fn_is(fn, fnlen, "process_error"))
        return mp_process_error(line, args, argc);
    if (fn_is(fn, fnlen, "process_terminate"))
        return mp_process_terminate(line, args, argc);
    if (fn_is(fn, fnlen, "process_kill"))
        return mp_process_kill(line, args, argc);
    if (fn_is(fn, fnlen, "process_set_daemon"))
        return mp_process_set_daemon(line, args, argc);
    if (fn_is(fn, fnlen, "process_close"))
        return mp_process_close(line, args, argc);
    cp_report("Error line %d: module 'multiprocessing_native' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
    return value_nil();
}
