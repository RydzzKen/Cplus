#define _GNU_SOURCE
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
#include "vm.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

static pthread_once_t g_atfork_once = PTHREAD_ONCE_INIT;
static int g_start_method = 0;      /* 0=fork, 1=spawn, 2=forkserver */
static int g_start_method_set = 0;
static void mp_queue_after_fork_child(void);
static void mp_queue_shutdown_impl(void);
static void mp_process_after_fork_child(void);
static void mp_pipe_after_fork_child(void);
static void mp_pipe_shutdown_impl(void);
static void mp_sync_after_fork_child(void);
static void mp_sync_shutdown_impl(void);
static void mp_shm_shutdown_impl(void);
static void mp_manager_shutdown_impl(void);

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
    mp_process_after_fork_child();
    mp_queue_after_fork_child();
    mp_pipe_after_fork_child();
    mp_sync_after_fork_child();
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
        case VAL_VM_FUNC:  return "function";
        case VAL_TASK:     return "task";
        case VAL_MODULE:   return "module";
        case VAL_ARRAY:    return "array";
        case VAL_DICT:     return "dictionary";
        case VAL_BYTES:    return "bytes";
        case VAL_TUPLE:    return "tuple";
        case VAL_SET:      return "set";
        case VAL_RANGE:    return "range";
        case VAL_BUILTIN:  return "builtin function";
        case VAL_CLASS:    return "class";
        case VAL_INSTANCE: return "instance";
        case VAL_BOUND_METHOD: return "bound method";
        case VAL_PROPERTY: return "property";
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

static int mp_method_from_value(int line, const char *name, Value v) {
    if (v.type != VAL_STRING || !v.sval)
        mp_report(line, name, "requires start method name to be a string, got %s",
                  mp_type_name(v));
    if (strcmp(v.sval, "fork") == 0) return 0;
    if (strcmp(v.sval, "spawn") == 0) return 1;
    if (strcmp(v.sval, "forkserver") == 0) return 2;
    mp_report(line, name, "unknown start method '%s'", v.sval);
    return 0;
}

static const char *mp_method_name(int method) {
    if (method == 1) return "spawn";
    if (method == 2) return "forkserver";
    return "fork";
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
    pid_t owner;                /* proses yang membuat handle ini */
    int result_fd;
    int state;
    int started;
    int reaped;
    int status;
    int has_exitcode;
    int64_t exitcode;
    int daemon;
    int method;
    int has_error;
    char error[1024];
    char name[128];
    Value target;
    Value args;
    unsigned char *read_buf;
    size_t read_len;
    size_t read_cap;
    int pipe_eof;
    int read_overflow;
    int result_parsed;
} MpProc;

static void mp_process_start_spawn(int line, const char *name, MpProc *p);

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
        mp_sync_shutdown_impl();   /* _exit() melewati atexit: unlink sem milik child */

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
    mp_sync_shutdown_impl();       /* _exit() melewati atexit: unlink sem milik child */
    _exit(1);
}

static void mp_pipe_cleanup(void *arg) {
    int *fds = (int *)arg;
    if (fds[0] >= 0) { close(fds[0]); fds[0] = -1; }
    if (fds[1] >= 0) { close(fds[1]); fds[1] = -1; }
}

static int mp_proc_active_owned(MpProc *p) {
    return p && p->owner == getpid() && p->state != MP_CLOSED &&
           p->started && !p->reaped;
}

static void mp_process_shutdown_impl(void) {
    if (!g_procs) return;
    if (g_proc_owner != getpid()) return;   /* jangan sentuh milik parent */

    /* 1. Join semua child non-daemon yang masih berjalan. */
    for (int i = 0; i < g_proc_count; i++) {
        MpProc *p = g_procs[i];
        if (!mp_proc_active_owned(p) || p->daemon) continue;
        mp_proc_wait(p, -1);
    }

    /* 2. Sinyal SIGTERM ke semua daemon yang masih hidup. */
    int dcount = 0;
    for (int i = 0; i < g_proc_count; i++) {
        MpProc *p = g_procs[i];
        if (!mp_proc_active_owned(p)) continue;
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
                if (!mp_proc_active_owned(p) || !p->daemon) continue;
                (void)mp_proc_poll_reap(p);
                if (!p->reaped) alive = 1;
            }
            if (!alive || mp_now_ms() >= deadline) break;
            mp_sleep_ms(10);
        }
        for (int i = 0; i < g_proc_count; i++) {
            MpProc *p = g_procs[i];
            if (!mp_proc_active_owned(p) || !p->daemon) continue;
            if (p->pid > 0) (void)kill(p->pid, SIGKILL);
        }
    }

    /* 3. Reap per pid (jangan pernah waitpid(-1)). */
    for (int i = 0; i < g_proc_count; i++) {
        MpProc *p = g_procs[i];
        if (!mp_proc_active_owned(p)) continue;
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
    mp_queue_shutdown_impl();
    mp_pipe_shutdown_impl();
    mp_sync_shutdown_impl();
    mp_shm_shutdown_impl();
    mp_manager_shutdown_impl();
}

static void mp_process_init_once(void) {
    g_proc_owner = getpid();
    atexit(mp_process_shutdown);
}

static void mp_process_init(void) {
    (void)pthread_once(&g_proc_once, mp_process_init_once);
}

/* Di child, tabel warisan berisi child milik parent. Tandai
 * kepemilikan lewat pid global; entri lama tetap punya owner pid parent
 * sehingga tidak pernah di-join/reap oleh child. */
static void mp_process_after_fork_child(void) {
    g_proc_owner = getpid();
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

static int mp_target_name(Value v, const char **name, int *len) {
    if (v.type == VAL_FUNC && v.fn && v.fn->name && v.fn->name_len > 0) {
        if (name) *name = v.fn->name;
        if (len) *len = v.fn->name_len;
        return 1;
    }
    return vm_value_func_name(v, name, len);
}

static int mp_is_user_fn(Value v) {
    return (v.type == VAL_FUNC && v.fn != NULL) ||
           (v.type == VAL_VM_FUNC && v.vmfn != NULL);
}

static Value mp_process_new(int line, Value *args, int argc) {
    const char *name = "process_new";
    mp_need_count(line, name, argc, 1, 3);
    mp_process_init();
    if (!mp_is_user_fn(args[0])) {
        mp_report(line, name,
                  "requires target to be a user-defined function, got %s",
                  mp_type_name(args[0]));
    }
    if (argc >= 2 && args[1].type != VAL_ARRAY) {
        mp_report(line, name, "requires args to be an array, got %s",
                  mp_type_name(args[1]));
    }
    int method = g_start_method;
    if (argc == 3 && args[2].type != VAL_NIL)
        method = mp_method_from_value(line, name, args[2]);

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
    p->owner = getpid();
    p->result_fd = -1;
    p->state = MP_NEW;
    p->method = method;
    p->target = value_copy(args[0]);
    p->args = argc >= 2 ? value_clone_deep(args[1])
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

    if (p->method != 0) {
        mp_process_start_spawn(line, name, p);
        return value_bool(1);
    }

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

static Value mp_process_set_name(int line, Value *args, int argc) {
    const char *name = "process_set_name";
    mp_need_count(line, name, argc, 2, 2);
    MpProc *p = mp_proc_at(line, name, args[0]);
    if (args[1].type != VAL_STRING)
        mp_report(line, name, "requires name to be a string, got %s",
                  mp_type_name(args[1]));
    int n = args[1].slen;
    if (n >= (int)sizeof p->name) n = (int)sizeof p->name - 1;
    if (n > 0 && args[1].sval) memcpy(p->name, args[1].sval, (size_t)n);
    p->name[n < 0 ? 0 : n] = '\0';
    return value_bool(1);
}

static Value mp_process_name(int line, Value *args, int argc) {
    const char *name = "process_name";
    mp_need_count(line, name, argc, 1, 1);
    MpProc *p = mp_proc_at(line, name, args[0]);
    if (p->name[0] == '\0') return value_nil();
    return value_string(p->name, (int)strlen(p->name));
}

static Value mp_current_process_id(int line, Value *args, int argc) {
    (void)args;
    if (argc != 0)
        mp_report(line, "current_process_id", "requires 0 argument(s)");
    return value_number((int64_t)getpid());
}

/* Array handle Process yang masih hidup dan dimiliki proses ini. Entri child
 * warisan parent (owner berbeda) tidak pernah dilaporkan. */
static Value mp_active_children(int line, Value *args, int argc) {
    (void)args;
    if (argc != 0)
        mp_report(line, "active_children", "requires 0 argument(s)");
    Value out = value_collection(VAL_ARRAY);
    for (int i = 0; i < g_proc_count; i++) {
        MpProc *p = g_procs[i];
        if (!mp_proc_active_owned(p)) continue;
        (void)mp_proc_poll_reap(p);
        if (p->state != MP_CLOSED && p->started && !p->reaped)
            value_array_push(&out, value_number(p->id));
    }
    return out;
}

/* ------------------------------------------------------------------ Queue */

/* Frame: [u32 LE panjang][payload JSON UTF-8]. Panjang 0 sah (bukan EOF);
 * EOF hanya saat read() mengembalikan 0. Header Queue diletakkan di mmap
 * MAP_SHARED agar qsize/maxsize dan penghitung head/tail benar lintas proses.
 * Dua semaphore proses-bersama (sem_init pshared=1) menserialkan penulis dan
 * pembaca frame sehingga frame > PIPE_BUF tidak saling menyela. */
#define MP_QUEUE_MAGIC   0x514d5043U   /* "CMPQ" */
#define MP_QUEUE_VERSION 1U

typedef struct {
    _Atomic uint64_t head;      /* total frame berhasil ditulis */
    _Atomic uint64_t tail;      /* total frame berhasil dibaca */
    _Atomic uint64_t count;     /* frame yang belum dibaca */
    _Atomic uint64_t maxsize;   /* 0 = tanpa batas */
    uint32_t magic;
    uint32_t version;
    sem_t wlock;                /* serialisasi penulis frame */
    sem_t rlock;                /* serialisasi pembaca frame */
} MpQueueHeader;

typedef struct {
    int id;
    int read_fd;
    int write_fd;
    int write_closed;
    int eof;
    int line;
    MpQueueHeader *hdr;
    size_t map_size;
    CpCoWaitQueue *wait;
} MpQueue;

static MpQueue **g_queues = NULL;
static int g_queue_count = 0;
static int g_queue_cap = 0;
static pthread_once_t g_queue_once = PTHREAD_ONCE_INIT;
static pid_t g_queue_owner = 0;

enum {
    MP_IO_OK = 1,
    MP_IO_TIMEOUT = 0,
    MP_IO_ERROR = -1,
    MP_IO_EOF = -2,
    MP_IO_CANCEL = -3,
    MP_IO_PROTO = -4,
    MP_IO_SIGINT = -5
};

typedef struct {
    int has_deadline;
    int64_t deadline_ms;
} MpDeadline;

static void mp_deadline_init(MpDeadline *dl, int64_t timeout_ms) {
    if (timeout_ms < 0) {
        dl->has_deadline = 0;
        dl->deadline_ms = 0;
        return;
    }
    int64_t now = mp_now_ms();
    dl->has_deadline = 1;
    dl->deadline_ms = timeout_ms > INT64_MAX - now ? INT64_MAX : now + timeout_ms;
}

static int mp_deadline_remaining(const MpDeadline *dl) {
    if (!dl->has_deadline) return -1;
    int64_t now = mp_now_ms();
    if (now >= dl->deadline_ms) return 0;
    int64_t rem = dl->deadline_ms - now;
    return rem > INT_MAX ? INT_MAX : (int)rem;
}

/* Tunggu fd siap. Melepas run token lewat cp_co_poll_fd supaya coroutine lain
 * jalan. Hasil: 1 siap, 0 timeout, MP_IO_CANCEL, atau MP_IO_ERROR (errno). */
static int mp_fd_wait(int fd, short events, const MpDeadline *dl) {
    int rem = mp_deadline_remaining(dl);
    if (rem == 0) {
        struct pollfd pfd = { fd, events, 0 };
        int pr = poll(&pfd, 1, 0);
        if (pr > 0) return 1;
        if (pr < 0 && errno != EINTR) return MP_IO_ERROR;
        return MP_IO_TIMEOUT;
    }
    /* Teruskan sisa tenggat utuh (atau -1 tanpa batas) supaya state park
     * coroutine mencerminkan tenggat logisnya; cp_co_poll_fd sendiri tetap
     * memeriksa shutdown/SIGINT dalam irisan 25ms. */
    int r = cp_co_poll_fd(fd, events, rem);
    if (r == CP_CO_PARK_WOKEN) return 1;
    if (r == CP_CO_PARK_TIMEOUT) {
        if (cp_sigint_pending()) return MP_IO_SIGINT;
        return MP_IO_TIMEOUT;
    }
    if (r == CP_CO_PARK_CANCELLED) return MP_IO_CANCEL;
    errno = EINVAL;
    return MP_IO_ERROR;
}

/* Peroleh semaphore bersama tanpa memblokir OS thread; park singkat saat
 * sedang diperebutkan proses lain. Hasil: 1 didapat, 0 timeout, MP_IO_CANCEL,
 * MP_IO_ERROR (errno di *out_err). */
static int mp_sem_lock(const MpDeadline *dl, sem_t *sem, CpCoWaitQueue *wait,
                       int *out_err) {
    for (;;) {
        if (sem_trywait(sem) == 0) return 1;
        if (errno != EAGAIN && errno != EINTR && errno != EWOULDBLOCK) {
            *out_err = errno;
            return MP_IO_ERROR;
        }
        int rem = mp_deadline_remaining(dl);
        if (rem == 0) return MP_IO_TIMEOUT;
        int slice = 2;
        if (rem > 0 && rem < slice) slice = rem;
        if (slice <= 0) return MP_IO_TIMEOUT;
        int r = cp_co_park(wait, slice);
        if (r == CP_CO_PARK_CANCELLED) return MP_IO_CANCEL;
        if (cp_sigint_pending()) return MP_IO_SIGINT;
        if (r == CP_CO_PARK_INVALID) mp_sleep_ms(slice);
    }
}

static int mp_sigpipe_block(sigset_t *old) {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGPIPE);
    return pthread_sigmask(SIG_BLOCK, &set, old) == 0;
}

static void mp_sigpipe_unblock(const sigset_t *old, int blocked) {
    if (!blocked) return;
    int was_blocked = sigismember(old, SIGPIPE);
    if (!was_blocked) {
        sigset_t pending;
        if (sigpending(&pending) == 0 && sigismember(&pending, SIGPIPE)) {
            sigset_t set;
            sigemptyset(&set);
            sigaddset(&set, SIGPIPE);
            struct timespec zero = { 0, 0 };
            while (sigtimedwait(&set, NULL, &zero) < 0 && errno == EINTR) { }
        }
    }
    (void)pthread_sigmask(SIG_SETMASK, old, NULL);
}

static int mp_q_write_raw(int fd, const unsigned char *buf, size_t len,
                          const MpDeadline *dl, int *started, int *out_errno) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n > 0) {
            off += (size_t)n;
            *started = 1;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            int r;
            if (*started) {
                /* Frame sudah sebagian di pipe: wajib dituntaskan tanpa
                 * tenggat agar stream tidak korup. */
                MpDeadline inf = { 0, 0 };
                r = mp_fd_wait(fd, POLLOUT, &inf);
            } else {
                r = mp_fd_wait(fd, POLLOUT, dl);
                if (r == MP_IO_TIMEOUT) return MP_IO_TIMEOUT;
            }
            if (r == MP_IO_CANCEL || r == MP_IO_SIGINT) return r;
            if (r < 0) {
                *out_errno = errno;
                return MP_IO_ERROR;
            }
            continue;
        }
        if (n < 0 && errno == EPIPE) {
            *out_errno = EPIPE;
            return MP_IO_EOF;
        }
        *out_errno = n < 0 ? errno : EIO;
        return MP_IO_ERROR;
    }
    return MP_IO_OK;
}

static int mp_q_read_raw(int fd, void *buf, size_t len, const MpDeadline *dl,
                         int *started, int *out_errno) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = read(fd, (unsigned char *)buf + off, len - off);
        if (n > 0) {
            off += (size_t)n;
            *started = 1;
            continue;
        }
        if (n == 0) return MP_IO_EOF;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            int r;
            if (*started) {
                MpDeadline inf = { 0, 0 };
                r = mp_fd_wait(fd, POLLIN, &inf);
            } else {
                r = mp_fd_wait(fd, POLLIN, dl);
                if (r == MP_IO_TIMEOUT) return MP_IO_TIMEOUT;
            }
            if (r == MP_IO_CANCEL || r == MP_IO_SIGINT) return r;
            if (r < 0) {
                *out_errno = errno;
                return MP_IO_ERROR;
            }
            continue;
        }
        *out_errno = errno;
        return MP_IO_ERROR;
    }
    return MP_IO_OK;
}

static int mp_q_read_frame(int fd, const MpDeadline *dl,
                           unsigned char **payload, uint32_t *plen,
                           int *out_errno) {
    *payload = NULL;
    *plen = 0;
    unsigned char hdr[4];
    int started = 0;
    int r = mp_q_read_raw(fd, hdr, 4, dl, &started, out_errno);
    if (r != MP_IO_OK) return r;
    uint32_t len = (uint32_t)hdr[0] |
                   ((uint32_t)hdr[1] << 8) |
                   ((uint32_t)hdr[2] << 16) |
                   ((uint32_t)hdr[3] << 24);
    if ((uint64_t)len > (uint64_t)MP_MAX_FRAME) {
        *out_errno = EPROTO;
        return MP_IO_PROTO;
    }
    if (len == 0) return MP_IO_OK;
    unsigned char *buf = malloc(len);
    if (!buf) {
        *out_errno = ENOMEM;
        return MP_IO_ERROR;
    }
    MpDeadline inf = { 0, 0 };
    int s2 = 0;
    r = mp_q_read_raw(fd, buf, len, &inf, &s2, out_errno);
    if (r != MP_IO_OK) {
        free(buf);
        return r;
    }
    *payload = buf;
    *plen = len;
    return MP_IO_OK;
}

static void mp_value_cleanup(void *arg) {
    Value *v = (Value *)arg;
    value_free(*v);
    *v = value_nil();
}

static Value mp_queue_parse(int line, unsigned char *payload, uint32_t len) {
    if (len == 0) {
        free(payload);
        return value_nil();
    }
    Value text = value_string((const char *)payload, (int)len);
    free(payload);
    cp_cleanup_push(mp_value_cleanup, &text);
    Value jargs[1] = { text };
    Value out = json_call(line, "parse", 5, jargs, 1);
    cp_cleanup_pop(1);
    return out;
}

static int mp_marshal_check(Value v, int depth, const char **bad) {
    if (depth > 64) {
        *bad = "nesting is too deep";
        return 0;
    }
    switch (v.type) {
        case VAL_NIL:
        case VAL_BOOL:
        case VAL_NUMBER:
        case VAL_STRING:
            return 1;
        case VAL_FLOAT:
            if (!isfinite(v.fval)) {
                *bad = "non-finite float";
                return 0;
            }
            return 1;
        case VAL_ARRAY:
        case VAL_DICT: {
            int n = value_collection_length(v);
            for (int i = 0; i < n; i++) {
                Value *child = value_collection_at(v, i);
                if (!child) continue;
                if (!mp_marshal_check(*child, depth + 1, bad)) return 0;
            }
            return 1;
        }
        default:
            *bad = mp_type_name(v);
            return 0;
    }
}

static Value mp_marshal(int line, const char *name, Value v) {
    const char *bad = NULL;
    if (!mp_marshal_check(v, 0, &bad)) {
        if (bad && (strcmp(bad, "nesting is too deep") == 0 ||
                    strcmp(bad, "non-finite float") == 0))
            mp_report(line, name, "cannot marshal value: %s", bad);
        mp_report(line, name, "cannot marshal value of type %s; only nil, "
                  "boolean, number, float, string, array, and dict are supported",
                  bad ? bad : mp_type_name(v));
    }
    Value jargs[1] = { v };
    Value text = json_call(line, "stringify", 9, jargs, 1);
    if (text.type != VAL_STRING || !text.sval) {
        value_free(text);
        mp_report(line, name, "cannot marshal value");
    }
    if (text.slen < 0 || (size_t)text.slen > (size_t)MP_MAX_FRAME) {
        value_free(text);
        mp_report(line, name, "marshaled value exceeds %u bytes", MP_MAX_FRAME);
    }
    return text;
}

static void mp_queue_init_once(void) {
    g_queue_owner = getpid();
    atexit(mp_process_shutdown);
}

static void mp_queue_init(void) {
    (void)pthread_once(&g_queue_once, mp_queue_init_once);
}

static void mp_queue_after_fork_child(void) {
    g_queue_owner = getpid();
    for (int i = 0; i < g_queue_count; i++) {
        if (g_queues[i] && g_queues[i]->wait)
            cp_co_wait_queue_reset(g_queues[i]->wait);
    }
}

static void mp_queue_shutdown_impl(void) {
    if (!g_queues) return;
    if (g_queue_owner != getpid()) return;
    for (int i = 0; i < g_queue_count; i++) {
        MpQueue *q = g_queues[i];
        if (!q) continue;
        if (q->read_fd >= 0) { close(q->read_fd); q->read_fd = -1; }
        if (q->write_fd >= 0) { close(q->write_fd); q->write_fd = -1; }
        if (q->hdr) { munmap(q->hdr, q->map_size); q->hdr = NULL; }
        if (q->wait) cp_co_wait_queue_free(q->wait);
        free(q);
    }
    free(g_queues);
    g_queues = NULL;
    g_queue_count = 0;
    g_queue_cap = 0;
}

static MpQueue *mp_queue_at(int line, const char *name, Value v) {
    if (v.type != VAL_NUMBER || v.ival < 0 || v.ival >= g_queue_count) {
        mp_report(line, name, "requires a valid queue handle");
    }
    MpQueue *q = g_queues[(int)v.ival];
    if (!q || q->id != (int)v.ival)
        mp_report(line, name, "requires a valid queue handle");
    return q;
}

static int64_t mp_timeout_arg(int line, const char *name, Value *args, int argc,
                              int min_args) {
    if (argc <= min_args) return -1;
    Value v = args[min_args];
    if (v.type == VAL_NIL) return -1;
    if (v.type != VAL_NUMBER)
        mp_report(line, name, "requires timeout_ms to be a number, got %s",
                  mp_type_name(v));
    return v.ival;
}

static Value mp_queue_new(int line, Value *args, int argc) {
    const char *name = "queue_new";
    mp_need_count(line, name, argc, 0, 1);
    mp_queue_init();
    uint64_t maxsize = 0;
    if (argc == 1 && args[0].type != VAL_NIL) {
        if (args[0].type != VAL_NUMBER)
            mp_report(line, name, "requires maxsize to be a number, got %s",
                      mp_type_name(args[0]));
        if (args[0].ival < 0)
            mp_report(line, name, "requires maxsize >= 0");
        maxsize = (uint64_t)args[0].ival;
    }

    int fds[2];
    if (pipe(fds) != 0)
        mp_report(line, name, "pipe failed: %s", strerror(errno));
    for (int i = 0; i < 2; i++) {
        int fl = fcntl(fds[i], F_GETFL, 0);
        if (fl >= 0) (void)fcntl(fds[i], F_SETFL, fl | O_NONBLOCK);
        (void)fcntl(fds[i], F_SETFD, FD_CLOEXEC);
    }
    size_t map_size = sizeof(MpQueueHeader);
    void *map = mmap(NULL, map_size, PROT_READ | PROT_WRITE,
                     MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED) {
        int saved = errno;
        close(fds[0]);
        close(fds[1]);
        mp_report(line, name, "mmap failed: %s", strerror(saved));
    }
    MpQueueHeader *hdr = (MpQueueHeader *)map;
    memset(hdr, 0, sizeof *hdr);
    if (sem_init(&hdr->wlock, 1, 1) != 0) {
        int saved = errno;
        munmap(map, map_size);
        close(fds[0]);
        close(fds[1]);
        mp_report(line, name, "sem_init failed: %s", strerror(saved));
    }
    if (sem_init(&hdr->rlock, 1, 1) != 0) {
        int saved = errno;
        sem_destroy(&hdr->wlock);
        munmap(map, map_size);
        close(fds[0]);
        close(fds[1]);
        mp_report(line, name, "sem_init failed: %s", strerror(saved));
    }
    atomic_init(&hdr->head, 0);
    atomic_init(&hdr->tail, 0);
    atomic_init(&hdr->count, 0);
    atomic_init(&hdr->maxsize, maxsize);
    hdr->magic = MP_QUEUE_MAGIC;
    hdr->version = MP_QUEUE_VERSION;

    if (g_queue_count >= g_queue_cap) {
        int cap = g_queue_cap ? g_queue_cap * 2 : 16;
        MpQueue **grown = realloc(g_queues, sizeof(*grown) * (size_t)cap);
        if (!grown) {
            sem_destroy(&hdr->rlock);
            sem_destroy(&hdr->wlock);
            munmap(map, map_size);
            close(fds[0]);
            close(fds[1]);
            mp_report(line, name, "out of memory");
        }
        g_queues = grown;
        g_queue_cap = cap;
    }
    MpQueue *q = calloc(1, sizeof *q);
    CpCoWaitQueue *wait = cp_co_wait_queue_new();
    if (!q || !wait) {
        free(q);
        free(wait);
        sem_destroy(&hdr->rlock);
        sem_destroy(&hdr->wlock);
        munmap(map, map_size);
        close(fds[0]);
        close(fds[1]);
        mp_report(line, name, "out of memory");
    }
    q->id = g_queue_count;
    q->read_fd = fds[0];
    q->write_fd = fds[1];
    q->line = line;
    q->hdr = hdr;
    q->map_size = map_size;
    q->wait = wait;
    g_queues[g_queue_count++] = q;
    return value_number(q->id);
}

static Value mp_queue_put(int line, Value *args, int argc) {
    const char *name = "queue_put";
    mp_need_count(line, name, argc, 2, 3);
    mp_queue_init();
    MpQueue *q = mp_queue_at(line, name, args[0]);
    int64_t timeout = mp_timeout_arg(line, name, args, argc, 2);
    Value text = mp_marshal(line, name, args[1]);
    uint32_t plen = (uint32_t)text.slen;
    unsigned char hdr[4];
    hdr[0] = (unsigned char)(plen & 0xff);
    hdr[1] = (unsigned char)((plen >> 8) & 0xff);
    hdr[2] = (unsigned char)((plen >> 16) & 0xff);
    hdr[3] = (unsigned char)((plen >> 24) & 0xff);

    MpDeadline dl;
    mp_deadline_init(&dl, timeout);
    int result = MP_IO_OK;
    int err = 0;
    for (;;) {
        if (q->write_closed || q->eof) { result = MP_IO_EOF; break; }
        int lr = mp_sem_lock(&dl, &q->hdr->wlock, q->wait, &err);
        if (lr != 1) { result = lr; break; }
        if (q->write_closed || q->eof) {
            sem_post(&q->hdr->wlock);
            result = MP_IO_EOF;
            break;
        }
        uint64_t maxsize = atomic_load_explicit(&q->hdr->maxsize,
                                                memory_order_acquire);
        uint64_t count = atomic_load_explicit(&q->hdr->count,
                                              memory_order_acquire);
        if (maxsize > 0 && count >= maxsize) {
            sem_post(&q->hdr->wlock);
            int rem = mp_deadline_remaining(&dl);
            if (rem == 0) { result = MP_IO_TIMEOUT; break; }
            int slice = 1;
            if (rem > 0 && rem < slice) slice = rem;
            if (slice <= 0) { result = MP_IO_TIMEOUT; break; }
            int pr = cp_co_park(q->wait, slice);
            if (pr == CP_CO_PARK_CANCELLED) { result = MP_IO_CANCEL; break; }
            if (cp_sigint_pending()) { result = MP_IO_SIGINT; break; }
            if (pr == CP_CO_PARK_INVALID) mp_sleep_ms(slice);
            continue;
        }

        sigset_t oldmask;
        int blocked = mp_sigpipe_block(&oldmask);
        int started = 0;
        int wr = mp_q_write_raw(q->write_fd, hdr, 4, &dl, &started, &err);
        if (wr == MP_IO_OK && plen > 0) {
            MpDeadline inf = { 0, 0 };
            wr = mp_q_write_raw(q->write_fd, (const unsigned char *)text.sval,
                                plen, &inf, &started, &err);
        }
        mp_sigpipe_unblock(&oldmask, blocked);
        if (wr == MP_IO_OK) {
            atomic_fetch_add_explicit(&q->hdr->count, 1, memory_order_release);
            atomic_fetch_add_explicit(&q->hdr->head, 1, memory_order_relaxed);
            sem_post(&q->hdr->wlock);
            result = MP_IO_OK;
            cp_co_wake_all(q->wait);
            break;
        }
        sem_post(&q->hdr->wlock);
        result = wr;
        break;
    }
    value_free(text);
    if (result == MP_IO_SIGINT) cp_co_sigint_check();
    if (result == MP_IO_CANCEL) mp_report(line, name, "cancelled");
    if (result == MP_IO_TIMEOUT)
        mp_report(line, name, "timed out waiting for space (Full)");
    if (result == MP_IO_EOF)
        mp_report(line, name, "pipe closed (EOF)");
    if (result == MP_IO_ERROR)
        mp_report(line, name, "write failed: %s", strerror(err ? err : EIO));
    return value_bool(1);
}

static Value mp_queue_get(int line, Value *args, int argc) {
    const char *name = "queue_get";
    mp_need_count(line, name, argc, 1, 2);
    mp_queue_init();
    MpQueue *q = mp_queue_at(line, name, args[0]);
    int64_t timeout = mp_timeout_arg(line, name, args, argc, 1);
    MpDeadline dl;
    mp_deadline_init(&dl, timeout);
    unsigned char *payload = NULL;
    uint32_t plen = 0;
    int result = MP_IO_OK;
    int err = 0;
    for (;;) {
        if (q->eof || q->read_fd < 0) { result = MP_IO_EOF; break; }
        int r = mp_fd_wait(q->read_fd, POLLIN, &dl);
        if (r == MP_IO_TIMEOUT) { result = MP_IO_TIMEOUT; break; }
        if (r == MP_IO_CANCEL) { result = MP_IO_CANCEL; break; }
        if (r == MP_IO_SIGINT) { result = MP_IO_SIGINT; break; }
        if (r < 0) { err = errno; result = MP_IO_ERROR; break; }
        int lr = mp_sem_lock(&dl, &q->hdr->rlock, q->wait, &err);
        if (lr != 1) { result = lr; break; }
        MpDeadline immediate;
        immediate.has_deadline = 1;
        immediate.deadline_ms = mp_now_ms();
        int got = mp_q_read_frame(q->read_fd, &immediate, &payload, &plen, &err);
        if (got == MP_IO_OK) {
            uint64_t count = atomic_load_explicit(&q->hdr->count,
                                                  memory_order_acquire);
            if (count > 0)
                atomic_fetch_sub_explicit(&q->hdr->count, 1, memory_order_release);
            atomic_fetch_add_explicit(&q->hdr->tail, 1, memory_order_relaxed);
            sem_post(&q->hdr->rlock);
            result = MP_IO_OK;
            cp_co_wake_all(q->wait);
            break;
        }
        sem_post(&q->hdr->rlock);
        if (got == MP_IO_TIMEOUT) {
            if (mp_deadline_remaining(&dl) == 0) {
                result = MP_IO_TIMEOUT;
                break;
            }
            continue;
        }
        if (got == MP_IO_EOF) {
            q->eof = 1;
            if (q->read_fd >= 0) {
                close(q->read_fd);
                q->read_fd = -1;
            }
            result = MP_IO_EOF;
            break;
        }
        if (got == MP_IO_PROTO) {
            mp_report(line, name, "invalid frame: length exceeds %u bytes",
                      MP_MAX_FRAME);
        }
        result = got;
        break;
    }
    if (result == MP_IO_SIGINT) cp_co_sigint_check();
    if (result == MP_IO_CANCEL) mp_report(line, name, "cancelled");
    if (result == MP_IO_TIMEOUT)
        mp_report(line, name, "timed out waiting for data (Empty)");
    if (result == MP_IO_EOF)
        mp_report(line, name, "pipe closed (EOF)");
    if (result == MP_IO_ERROR)
        mp_report(line, name, "read failed: %s", strerror(err ? err : EIO));
    return mp_queue_parse(line, payload, plen);
}

static Value mp_queue_empty(int line, Value *args, int argc) {
    const char *name = "queue_empty";
    mp_need_count(line, name, argc, 1, 1);
    mp_queue_init();
    MpQueue *q = mp_queue_at(line, name, args[0]);
    uint64_t count = atomic_load_explicit(&q->hdr->count, memory_order_acquire);
    return value_bool(count == 0);
}

static Value mp_queue_qsize(int line, Value *args, int argc) {
    const char *name = "queue_qsize";
    mp_need_count(line, name, argc, 1, 1);
    mp_queue_init();
    MpQueue *q = mp_queue_at(line, name, args[0]);
    uint64_t count = atomic_load_explicit(&q->hdr->count, memory_order_acquire);
    return value_number(count > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)count);
}

static Value mp_queue_close(int line, Value *args, int argc) {
    const char *name = "queue_close";
    mp_need_count(line, name, argc, 1, 1);
    mp_queue_init();
    MpQueue *q = mp_queue_at(line, name, args[0]);
    if (!q->write_closed) {
        q->write_closed = 1;
        if (q->write_fd >= 0) {
            close(q->write_fd);
            q->write_fd = -1;
        }
        cp_co_wake_all(q->wait);
    }
    return value_bool(1);
}

/* ------------------------------------------------------------------- Pipe */

/* Dua pipe satu arah: endpoint 0 menulis ke endpoint 1, endpoint 1 menulis
 * ke endpoint 0. Header mmap bersama menyediakan wlock/rlock per arah supaya
 * frame > PIPE_BUF tidak saling menyela lintas proses. */
#define MP_PIPE_MAGIC   0x50495043U   /* "CPIP" */
#define MP_PIPE_VERSION 1U

typedef struct {
    uint32_t magic;
    uint32_t version;
    sem_t wlock[2];             /* penulis arah 0/1 */
    sem_t rlock[2];             /* pembaca arah 0/1 */
} MpPipeHeader;

typedef struct {
    int id;
    int read_fd;
    int write_fd;
    int dir;                    /* 0 atau 1; arah tulis endpoint ini */
    int read_closed;
    int write_closed;
    int eof;
    int line;
    MpPipeHeader *hdr;
    size_t map_size;
    CpCoWaitQueue *wait;
} MpConn;

static MpConn **g_conns = NULL;
static int g_conn_count = 0;
static int g_conn_cap = 0;
static pthread_once_t g_conn_once = PTHREAD_ONCE_INIT;
static pid_t g_conn_owner = 0;

static void mp_pipe_init_once(void) {
    g_conn_owner = getpid();
    atexit(mp_process_shutdown);
}

static void mp_pipe_init(void) {
    (void)pthread_once(&g_conn_once, mp_pipe_init_once);
}

static void mp_pipe_after_fork_child(void) {
    g_conn_owner = getpid();
    for (int i = 0; i < g_conn_count; i++) {
        if (g_conns[i] && g_conns[i]->wait)
            cp_co_wait_queue_reset(g_conns[i]->wait);
    }
}

static void mp_pipe_shutdown_impl(void) {
    if (!g_conns) return;
    if (g_conn_owner != getpid()) return;
    for (int i = 0; i < g_conn_count; i++) {
        MpConn *c = g_conns[i];
        if (!c) continue;
        if (c->read_fd >= 0) { close(c->read_fd); c->read_fd = -1; }
        if (c->write_fd >= 0) { close(c->write_fd); c->write_fd = -1; }
        /* Dua handle berbagi satu header; hanya endpoint dir 0 yang
         * melakukan munmap supaya tidak double-unmap. */
        if (c->hdr && c->dir == 0) {
            munmap(c->hdr, c->map_size);
            c->hdr = NULL;
        }
        if (c->wait) cp_co_wait_queue_free(c->wait);
        free(c);
    }
    free(g_conns);
    g_conns = NULL;
    g_conn_count = 0;
    g_conn_cap = 0;
}

static MpConn *mp_conn_at(int line, const char *name, Value v) {
    if (v.type != VAL_NUMBER || v.ival < 0 || v.ival >= g_conn_count) {
        mp_report(line, name, "requires a valid connection handle");
    }
    MpConn *c = g_conns[(int)v.ival];
    if (!c || c->id != (int)v.ival)
        mp_report(line, name, "requires a valid connection handle");
    return c;
}

static Value mp_pipe_new(int line, Value *args, int argc) {
    const char *name = "pipe_new";
    (void)args;
    mp_need_count(line, name, argc, 0, 0);
    mp_pipe_init();

    int ab[2], ba[2];
    if (pipe(ab) != 0)
        mp_report(line, name, "pipe failed: %s", strerror(errno));
    if (pipe(ba) != 0) {
        int saved = errno;
        close(ab[0]);
        close(ab[1]);
        mp_report(line, name, "pipe failed: %s", strerror(saved));
    }
    int fds[4] = { ab[0], ab[1], ba[0], ba[1] };
    for (int i = 0; i < 4; i++) {
        int fl = fcntl(fds[i], F_GETFL, 0);
        if (fl >= 0) (void)fcntl(fds[i], F_SETFL, fl | O_NONBLOCK);
        (void)fcntl(fds[i], F_SETFD, FD_CLOEXEC);
    }

    size_t map_size = sizeof(MpPipeHeader);
    void *map = mmap(NULL, map_size, PROT_READ | PROT_WRITE,
                     MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED) {
        int saved = errno;
        for (int i = 0; i < 4; i++) close(fds[i]);
        mp_report(line, name, "mmap failed: %s", strerror(saved));
    }
    MpPipeHeader *hdr = (MpPipeHeader *)map;
    memset(hdr, 0, sizeof *hdr);
    hdr->magic = MP_PIPE_MAGIC;
    hdr->version = MP_PIPE_VERSION;

    int inits = 0;
    for (int i = 0; i < 2; i++) {
        if (sem_init(&hdr->wlock[i], 1, 1) != 0) goto sem_fail;
        inits++;
    }
    for (int i = 0; i < 2; i++) {
        if (sem_init(&hdr->rlock[i], 1, 1) != 0) goto sem_fail;
        inits++;
    }

    if (g_conn_count + 2 > g_conn_cap) {
        int cap = g_conn_cap ? g_conn_cap * 2 : 16;
        while (cap < g_conn_count + 2) cap *= 2;
        MpConn **grown = realloc(g_conns, sizeof(*grown) * (size_t)cap);
        if (!grown) goto oom;
        g_conns = grown;
        g_conn_cap = cap;
    }

    MpConn *a = calloc(1, sizeof *a);
    MpConn *b = calloc(1, sizeof *b);
    CpCoWaitQueue *wait_a = cp_co_wait_queue_new();
    CpCoWaitQueue *wait_b = cp_co_wait_queue_new();
    if (!a || !b || !wait_a || !wait_b) {
        free(a);
        free(b);
        free(wait_a);
        free(wait_b);
        goto oom;
    }

    a->id = g_conn_count;
    a->read_fd = ba[0];
    a->write_fd = ab[1];
    a->dir = 0;
    a->line = line;
    a->hdr = hdr;
    a->map_size = map_size;
    a->wait = wait_a;

    b->id = g_conn_count + 1;
    b->read_fd = ab[0];
    b->write_fd = ba[1];
    b->dir = 1;
    b->line = line;
    b->hdr = hdr;
    b->map_size = map_size;
    b->wait = wait_b;

    g_conns[g_conn_count++] = a;
    g_conns[g_conn_count++] = b;

    Value out = value_collection(VAL_ARRAY);
    value_array_push(&out, value_number(a->id));
    value_array_push(&out, value_number(b->id));
    return out;

oom:
    for (int i = 0; i < 4; i++) close(fds[i]);
    for (int i = 0; i < inits; i++) {
        if (i < 2) sem_destroy(&hdr->wlock[i]);
        else sem_destroy(&hdr->rlock[i - 2]);
    }
    munmap(map, map_size);
    mp_report(line, name, "out of memory");
    return value_nil();                 /* unreachable */

sem_fail: {
    int saved = errno;
    for (int i = 0; i < 4; i++) close(fds[i]);
    for (int i = 0; i < inits; i++) {
        if (i < 2) sem_destroy(&hdr->wlock[i]);
        else sem_destroy(&hdr->rlock[i - 2]);
    }
    munmap(map, map_size);
    mp_report(line, name, "sem_init failed: %s", strerror(saved));
}
    return value_nil();                 /* unreachable */
}

static Value mp_conn_send(int line, Value *args, int argc) {
    const char *name = "conn_send";
    mp_need_count(line, name, argc, 2, 3);
    mp_pipe_init();
    MpConn *c = mp_conn_at(line, name, args[0]);
    int64_t timeout = mp_timeout_arg(line, name, args, argc, 2);
    Value text = mp_marshal(line, name, args[1]);
    uint32_t plen = (uint32_t)text.slen;
    unsigned char hdr[4];
    hdr[0] = (unsigned char)(plen & 0xff);
    hdr[1] = (unsigned char)((plen >> 8) & 0xff);
    hdr[2] = (unsigned char)((plen >> 16) & 0xff);
    hdr[3] = (unsigned char)((plen >> 24) & 0xff);

    MpDeadline dl;
    mp_deadline_init(&dl, timeout);
    int result = MP_IO_OK;
    int err = 0;
    for (;;) {
        if (c->write_closed || c->write_fd < 0) { result = MP_IO_EOF; break; }
        int lr = mp_sem_lock(&dl, &c->hdr->wlock[c->dir], c->wait, &err);
        if (lr != 1) { result = lr; break; }
        if (c->write_closed || c->write_fd < 0) {
            sem_post(&c->hdr->wlock[c->dir]);
            result = MP_IO_EOF;
            break;
        }
        sigset_t oldmask;
        int blocked = mp_sigpipe_block(&oldmask);
        int started = 0;
        int wr = mp_q_write_raw(c->write_fd, hdr, 4, &dl, &started, &err);
        if (wr == MP_IO_OK && plen > 0) {
            MpDeadline inf = { 0, 0 };
            wr = mp_q_write_raw(c->write_fd, (const unsigned char *)text.sval,
                                plen, &inf, &started, &err);
        }
        mp_sigpipe_unblock(&oldmask, blocked);
        sem_post(&c->hdr->wlock[c->dir]);
        if (wr == MP_IO_OK) {
            result = MP_IO_OK;
            cp_co_wake_all(c->wait);
            break;
        }
        result = wr;
        break;
    }
    value_free(text);
    if (result == MP_IO_SIGINT) cp_co_sigint_check();
    if (result == MP_IO_CANCEL) mp_report(line, name, "cancelled");
    if (result == MP_IO_TIMEOUT)
        mp_report(line, name, "timed out waiting for space (Full)");
    if (result == MP_IO_EOF)
        mp_report(line, name, "pipe closed (EOF)");
    if (result == MP_IO_ERROR)
        mp_report(line, name, "write failed: %s", strerror(err ? err : EIO));
    return value_bool(1);
}

static Value mp_conn_recv(int line, Value *args, int argc) {
    const char *name = "conn_recv";
    mp_need_count(line, name, argc, 1, 2);
    mp_pipe_init();
    MpConn *c = mp_conn_at(line, name, args[0]);
    int64_t timeout = mp_timeout_arg(line, name, args, argc, 1);
    MpDeadline dl;
    mp_deadline_init(&dl, timeout);
    unsigned char *payload = NULL;
    uint32_t plen = 0;
    int result = MP_IO_OK;
    int err = 0;
    for (;;) {
        if (c->eof || c->read_closed || c->read_fd < 0) {
            result = MP_IO_EOF;
            break;
        }
        int r = mp_fd_wait(c->read_fd, POLLIN, &dl);
        if (r == MP_IO_TIMEOUT) { result = MP_IO_TIMEOUT; break; }
        if (r == MP_IO_CANCEL) { result = MP_IO_CANCEL; break; }
        if (r == MP_IO_SIGINT) { result = MP_IO_SIGINT; break; }
        if (r < 0) { err = errno; result = MP_IO_ERROR; break; }
        int lr = mp_sem_lock(&dl, &c->hdr->rlock[1 - c->dir], c->wait, &err);
        if (lr != 1) { result = lr; break; }
        MpDeadline immediate;
        immediate.has_deadline = 1;
        immediate.deadline_ms = mp_now_ms();
        int got = mp_q_read_frame(c->read_fd, &immediate, &payload, &plen, &err);
        sem_post(&c->hdr->rlock[1 - c->dir]);
        if (got == MP_IO_OK) {
            result = MP_IO_OK;
            cp_co_wake_all(c->wait);
            break;
        }
        if (got == MP_IO_TIMEOUT) {
            if (mp_deadline_remaining(&dl) == 0) {
                result = MP_IO_TIMEOUT;
                break;
            }
            continue;
        }
        if (got == MP_IO_EOF) {
            c->eof = 1;
            c->read_closed = 1;
            if (c->read_fd >= 0) {
                close(c->read_fd);
                c->read_fd = -1;
            }
            result = MP_IO_EOF;
            break;
        }
        if (got == MP_IO_PROTO) {
            mp_report(line, name, "invalid frame: length exceeds %u bytes",
                      MP_MAX_FRAME);
        }
        result = got;
        break;
    }
    if (result == MP_IO_SIGINT) cp_co_sigint_check();
    if (result == MP_IO_CANCEL) mp_report(line, name, "cancelled");
    if (result == MP_IO_TIMEOUT)
        mp_report(line, name, "timed out waiting for data (Empty)");
    if (result == MP_IO_EOF)
        mp_report(line, name, "pipe closed (EOF)");
    if (result == MP_IO_ERROR)
        mp_report(line, name, "read failed: %s", strerror(err ? err : EIO));
    return mp_queue_parse(line, payload, plen);
}

static Value mp_conn_poll(int line, Value *args, int argc) {
    const char *name = "conn_poll";
    mp_need_count(line, name, argc, 1, 2);
    mp_pipe_init();
    MpConn *c = mp_conn_at(line, name, args[0]);
    int64_t timeout = mp_timeout_arg(line, name, args, argc, 1);
    if (c->eof) return value_bool(1);
    if (c->read_closed || c->read_fd < 0) return value_bool(0);
    MpDeadline dl;
    mp_deadline_init(&dl, timeout);
    int r = mp_fd_wait(c->read_fd, POLLIN, &dl);
    if (r == 1) return value_bool(1);
    if (r == MP_IO_TIMEOUT) return value_bool(0);
    if (r == MP_IO_CANCEL) mp_report(line, name, "cancelled");
    if (r == MP_IO_SIGINT) cp_co_sigint_check();
    mp_report(line, name, "poll failed: %s", strerror(errno ? errno : EIO));
    return value_bool(0);               /* unreachable */
}

static Value mp_conn_close(int line, Value *args, int argc) {
    const char *name = "conn_close";
    mp_need_count(line, name, argc, 1, 1);
    mp_pipe_init();
    MpConn *c = mp_conn_at(line, name, args[0]);
    if (!c->read_closed) {
        c->read_closed = 1;
        if (c->read_fd >= 0) {
            close(c->read_fd);
            c->read_fd = -1;
        }
    }
    if (!c->write_closed) {
        c->write_closed = 1;
        if (c->write_fd >= 0) {
            close(c->write_fd);
            c->write_fd = -1;
        }
    }
    c->eof = 1;
    cp_co_wake_all(c->wait);
    return value_bool(1);
}

/* ------------------------------------------------- Sync lintas proses (3b) */

/* Setiap objek sync memiliki state kecil di mmap MAP_SHARED (terwarisi lewat
 * fork) dan satu semaphore bernama unik dari sem_open. Lock/semaphore memakai
 * nilai semaphore sebagai token; event memakai flag atomik + semaphore sebagai
 * notifikasi; barrier memakai state atomik + semaphore sebagai mutex singkat.
 * Nama semaphore di-unlink saat close/shutdown oleh proses pembuatnya. */
#define MP_SYNC_MAGIC   0x53594e43U   /* "SYNC" */
#define MP_SYNC_VERSION 1U

enum {
    MP_SYNC_LOCK = 1,
    MP_SYNC_EVENT,
    MP_SYNC_SEM,
    MP_SYNC_BARRIER
};

typedef struct {
    uint32_t magic;
    uint32_t version;
    _Atomic int value;       /* lock: locked; event: is_set */
    _Atomic int parties;     /* barrier */
    _Atomic int waiting;     /* barrier */
    _Atomic int generation;  /* barrier */
    _Atomic int broken;      /* barrier */
    _Atomic int broken_generation;
} MpSyncShm;

typedef struct {
    int id;
    int kind;
    int line;
    int closed;
    pid_t creator;
    sem_t *sem;
    char sem_name[128];
    MpSyncShm *shm;
    size_t map_size;
    CpCoWaitQueue *wait;
} MpSync;

static MpSync **g_syncs = NULL;
static int g_sync_count = 0;
static int g_sync_cap = 0;
static pthread_once_t g_sync_once = PTHREAD_ONCE_INIT;
static _Atomic unsigned long g_sync_seq = 0;

static const char *mp_sync_kind_name(int kind) {
    switch (kind) {
        case MP_SYNC_LOCK:    return "lock";
        case MP_SYNC_EVENT:   return "event";
        case MP_SYNC_SEM:     return "semaphore";
        case MP_SYNC_BARRIER: return "barrier";
        default:              return "sync";
    }
}

static void mp_sync_init_once(void) {
    atexit(mp_process_shutdown);
}

static void mp_sync_init(void) {
    (void)pthread_once(&g_sync_once, mp_sync_init_once);
}

static void mp_sync_after_fork_child(void) {
    for (int i = 0; i < g_sync_count; i++) {
        if (g_syncs[i] && g_syncs[i]->wait)
            cp_co_wait_queue_reset(g_syncs[i]->wait);
    }
}

static void mp_sync_release_resources(MpSync *s, int do_unlink) {
    if (!s) return;
    if (s->sem) {
        (void)sem_close(s->sem);
        if (do_unlink && s->creator == getpid() && s->sem_name[0] != '\0')
            (void)sem_unlink(s->sem_name);
        s->sem = NULL;
    }
    if (s->shm) {
        munmap(s->shm, s->map_size);
        s->shm = NULL;
    }
}

static void mp_sync_shutdown_impl(void) {
    if (!g_syncs) return;
    for (int i = 0; i < g_sync_count; i++) {
        MpSync *s = g_syncs[i];
        if (!s) continue;
        if (!s->closed) {
            s->closed = 1;
            mp_sync_release_resources(s, 1);
        }
        if (s->wait) {
            cp_co_wait_queue_free(s->wait);
            s->wait = NULL;
        }
        free(s);
    }
    free(g_syncs);
    g_syncs = NULL;
    g_sync_count = 0;
    g_sync_cap = 0;
}

static MpSync *mp_sync_create(int line, const char *name, int kind,
                              unsigned int sem_initial, int parties) {
    mp_sync_init();
    size_t map_size = sizeof(MpSyncShm);
    void *map = mmap(NULL, map_size, PROT_READ | PROT_WRITE,
                     MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED)
        mp_report(line, name, "mmap failed: %s", strerror(errno));
    MpSyncShm *shm = (MpSyncShm *)map;
    memset(shm, 0, sizeof *shm);
    shm->magic = MP_SYNC_MAGIC;
    shm->version = MP_SYNC_VERSION;
    atomic_init(&shm->value, 0);
    atomic_init(&shm->parties, parties);
    atomic_init(&shm->waiting, 0);
    atomic_init(&shm->generation, 0);
    atomic_init(&shm->broken, 0);
    atomic_init(&shm->broken_generation, -1);

    sem_t *sem = SEM_FAILED;
    char sem_name[128];
    sem_name[0] = '\0';
    for (int tries = 0; tries < 32; tries++) {
        unsigned long seq = atomic_fetch_add_explicit(&g_sync_seq, 1,
                                                       memory_order_relaxed) + 1;
        int n = snprintf(sem_name, sizeof sem_name, "/cplus_mp_%ld_%lu",
                         (long)getpid(), seq);
        if (n < 0 || (size_t)n >= sizeof sem_name) break;
        sem = sem_open(sem_name, O_CREAT | O_EXCL, 0600, sem_initial);
        if (sem != SEM_FAILED) break;
        if (errno != EEXIST) break;
    }
    if (sem == SEM_FAILED) {
        int saved = errno;
        munmap(map, map_size);
        mp_report(line, name, "sem_open failed: %s", strerror(saved));
    }

    if (g_sync_count >= g_sync_cap) {
        int cap = g_sync_cap ? g_sync_cap * 2 : 16;
        MpSync **grown = realloc(g_syncs, sizeof(*grown) * (size_t)cap);
        if (!grown) {
            (void)sem_close(sem);
            (void)sem_unlink(sem_name);
            munmap(map, map_size);
            mp_report(line, name, "out of memory");
        }
        g_syncs = grown;
        g_sync_cap = cap;
    }
    MpSync *s = calloc(1, sizeof *s);
    CpCoWaitQueue *wait = cp_co_wait_queue_new();
    if (!s || !wait) {
        free(s);
        free(wait);
        (void)sem_close(sem);
        (void)sem_unlink(sem_name);
        munmap(map, map_size);
        mp_report(line, name, "out of memory");
    }
    s->id = g_sync_count;
    s->kind = kind;
    s->line = line;
    s->creator = getpid();
    s->sem = sem;
    memcpy(s->sem_name, sem_name, sizeof s->sem_name);
    s->shm = shm;
    s->map_size = map_size;
    s->wait = wait;
    g_syncs[g_sync_count++] = s;
    return s;
}

static MpSync *mp_sync_at(int line, const char *name, Value v, int kind,
                          int allow_closed) {
    if (v.type != VAL_NUMBER || v.ival < 0 || v.ival >= g_sync_count) {
        mp_report(line, name, "requires a valid %s handle",
                  mp_sync_kind_name(kind));
    }
    MpSync *s = g_syncs[(int)v.ival];
    if (!s || s->id != (int)v.ival || s->kind != kind ||
        (!allow_closed && s->closed)) {
        mp_report(line, name, "requires a valid %s handle",
                  mp_sync_kind_name(kind));
    }
    return s;
}

/* Park sebentar sambil melepas token; tunggu lintas proses memakai polling
 * irisan 1ms supaya event/barrier yang dibangunkan proses lain segera terlihat. */
static int mp_sync_pause(MpSync *s, const MpDeadline *dl) {
    int rem = mp_deadline_remaining(dl);
    if (rem == 0) return MP_IO_TIMEOUT;
    int slice = 1;
    if (rem > 0 && rem < slice) slice = rem;
    if (slice <= 0) return MP_IO_TIMEOUT;
    int r = cp_co_park(s->wait, slice);
    if (r == CP_CO_PARK_CANCELLED) return MP_IO_CANCEL;
    if (cp_sigint_pending()) return MP_IO_SIGINT;
    if (r == CP_CO_PARK_INVALID) mp_sleep_ms(slice);
    return MP_IO_OK;
}

static void mp_sync_close_common(int line, const char *name, Value *args,
                                 int argc, int kind) {
    mp_need_count(line, name, argc, 1, 1);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], kind, 1);
    if (s->closed) return;
    if (s->wait) cp_co_wake_all(s->wait);
    mp_sync_release_resources(s, 1);
    s->closed = 1;
}

/* -------- Lock lintas proses -------- */

static Value mp_mlock_new(int line, Value *args, int argc) {
    const char *name = "mlock_new";
    (void)args;
    mp_need_count(line, name, argc, 0, 0);
    MpSync *s = mp_sync_create(line, name, MP_SYNC_LOCK, 1, 0);
    return value_number(s->id);
}

static Value mp_mlock_acquire(int line, Value *args, int argc) {
    const char *name = "mlock_acquire";
    mp_need_count(line, name, argc, 1, 2);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], MP_SYNC_LOCK, 0);
    int64_t timeout = mp_timeout_arg(line, name, args, argc, 1);
    MpDeadline dl;
    mp_deadline_init(&dl, timeout);
    for (;;) {
        if (s->closed) mp_report(line, name, "handle is closed");
        if (sem_trywait(s->sem) == 0) {
            atomic_store_explicit(&s->shm->value, 1, memory_order_release);
            return value_bool(1);
        }
        int e = errno;
        if (e == EINTR) continue;
        if (e != EAGAIN && e != EWOULDBLOCK)
            mp_report(line, name, "acquire failed: %s", strerror(e));
        int r = mp_sync_pause(s, &dl);
        if (r == MP_IO_TIMEOUT) return value_bool(0);
        if (r == MP_IO_CANCEL) mp_report(line, name, "cancelled");
        if (r == MP_IO_SIGINT) cp_co_sigint_check();
    }
}

static Value mp_mlock_release(int line, Value *args, int argc) {
    const char *name = "mlock_release";
    mp_need_count(line, name, argc, 1, 1);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], MP_SYNC_LOCK, 0);
    if (atomic_exchange_explicit(&s->shm->value, 0,
                                 memory_order_acq_rel) != 1)
        mp_report(line, name, "release of an unlocked lock");
    if (sem_post(s->sem) != 0)
        mp_report(line, name, "release failed: %s", strerror(errno));
    cp_co_wake_all(s->wait);
    return value_nil();
}

static Value mp_mlock_locked(int line, Value *args, int argc) {
    const char *name = "mlock_locked";
    mp_need_count(line, name, argc, 1, 1);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], MP_SYNC_LOCK, 0);
    return value_bool(atomic_load_explicit(&s->shm->value,
                                           memory_order_acquire) != 0);
}

static Value mp_mlock_close(int line, Value *args, int argc) {
    mp_sync_close_common(line, "mlock_close", args, argc, MP_SYNC_LOCK);
    return value_bool(1);
}

/* -------- Semaphore lintas proses -------- */

static Value mp_msem_new(int line, Value *args, int argc) {
    const char *name = "msem_new";
    mp_need_count(line, name, argc, 1, 1);
    if (args[0].type != VAL_NUMBER)
        mp_report(line, name, "requires initial value to be a number, got %s",
                  mp_type_name(args[0]));
    if (args[0].ival < 0)
        mp_report(line, name,
                  "requires initial value to be a non-negative number");
    if (args[0].ival > (int64_t)INT_MAX)
        mp_report(line, name, "initial value is too large");
    MpSync *s = mp_sync_create(line, name, MP_SYNC_SEM,
                               (unsigned int)args[0].ival, 0);
    return value_number(s->id);
}

static Value mp_msem_acquire(int line, Value *args, int argc) {
    const char *name = "msem_acquire";
    mp_need_count(line, name, argc, 1, 2);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], MP_SYNC_SEM, 0);
    int64_t timeout = mp_timeout_arg(line, name, args, argc, 1);
    MpDeadline dl;
    mp_deadline_init(&dl, timeout);
    for (;;) {
        if (s->closed) mp_report(line, name, "handle is closed");
        if (sem_trywait(s->sem) == 0) return value_bool(1);
        int e = errno;
        if (e == EINTR) continue;
        if (e != EAGAIN && e != EWOULDBLOCK)
            mp_report(line, name, "acquire failed: %s", strerror(e));
        int r = mp_sync_pause(s, &dl);
        if (r == MP_IO_TIMEOUT) return value_bool(0);
        if (r == MP_IO_CANCEL) mp_report(line, name, "cancelled");
        if (r == MP_IO_SIGINT) cp_co_sigint_check();
    }
}

static Value mp_msem_release(int line, Value *args, int argc) {
    const char *name = "msem_release";
    mp_need_count(line, name, argc, 1, 1);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], MP_SYNC_SEM, 0);
    if (sem_post(s->sem) != 0) {
        int e = errno;
        if (e == EOVERFLOW)
            mp_report(line, name,
                      "released beyond its maximum value");
        mp_report(line, name, "release failed: %s", strerror(e));
    }
    cp_co_wake_all(s->wait);
    return value_nil();
}

static Value mp_msem_close(int line, Value *args, int argc) {
    mp_sync_close_common(line, "msem_close", args, argc, MP_SYNC_SEM);
    return value_bool(1);
}

/* -------- Event lintas proses -------- */

static Value mp_mevent_new(int line, Value *args, int argc) {
    const char *name = "mevent_new";
    (void)args;
    mp_need_count(line, name, argc, 0, 0);
    MpSync *s = mp_sync_create(line, name, MP_SYNC_EVENT, 0, 0);
    return value_number(s->id);
}

static Value mp_mevent_set(int line, Value *args, int argc) {
    const char *name = "mevent_set";
    mp_need_count(line, name, argc, 1, 1);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], MP_SYNC_EVENT, 0);
    atomic_store_explicit(&s->shm->value, 1, memory_order_release);
    (void)sem_post(s->sem);
    cp_co_wake_all(s->wait);
    return value_nil();
}

static Value mp_mevent_clear(int line, Value *args, int argc) {
    const char *name = "mevent_clear";
    mp_need_count(line, name, argc, 1, 1);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], MP_SYNC_EVENT, 0);
    atomic_store_explicit(&s->shm->value, 0, memory_order_release);
    cp_co_wake_all(s->wait);
    return value_nil();
}

static Value mp_mevent_is_set(int line, Value *args, int argc) {
    const char *name = "mevent_is_set";
    mp_need_count(line, name, argc, 1, 1);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], MP_SYNC_EVENT, 0);
    return value_bool(atomic_load_explicit(&s->shm->value,
                                           memory_order_acquire) != 0);
}

static Value mp_mevent_wait(int line, Value *args, int argc) {
    const char *name = "mevent_wait";
    mp_need_count(line, name, argc, 1, 2);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], MP_SYNC_EVENT, 0);
    int64_t timeout = mp_timeout_arg(line, name, args, argc, 1);
    MpDeadline dl;
    mp_deadline_init(&dl, timeout);
    for (;;) {
        if (s->closed) mp_report(line, name, "handle is closed");
        if (atomic_load_explicit(&s->shm->value,
                                 memory_order_acquire) != 0)
            return value_bool(1);
        if (sem_trywait(s->sem) == 0) continue;
        int e = errno;
        if (e == EINTR) continue;
        if (e != EAGAIN && e != EWOULDBLOCK)
            mp_report(line, name, "wait failed: %s", strerror(e));
        int r = mp_sync_pause(s, &dl);
        if (r == MP_IO_TIMEOUT) return value_bool(0);
        if (r == MP_IO_CANCEL) mp_report(line, name, "cancelled");
        if (r == MP_IO_SIGINT) cp_co_sigint_check();
    }
}

static Value mp_mevent_close(int line, Value *args, int argc) {
    mp_sync_close_common(line, "mevent_close", args, argc, MP_SYNC_EVENT);
    return value_bool(1);
}

/* -------- Barrier lintas proses -------- */

/* Mutex state barrier hanya dipegang untuk beberapa operasi atomik dan tidak
 * pernah park; putaran pendek dengan sched_yield aman karena runtime tetap
 * memegang run token (tidak ada coroutine lokal yang bisa menutup handle). */
static int mp_sync_barrier_lock(MpSync *s) {
    int spins = 0;
    for (;;) {
        if (sem_trywait(s->sem) == 0) return 1;
        int e = errno;
        if (e == EINTR) continue;
        if (e != EAGAIN && e != EWOULDBLOCK) return 0;
        if (++spins > 100) {
            sched_yield();
            spins = 0;
        }
    }
}

static void mp_sync_barrier_lock_or_die(int line, const char *name, MpSync *s) {
    if (!mp_sync_barrier_lock(s))
        mp_report(line, name, "barrier state lock failed: %s", strerror(errno));
}

static void mp_sync_barrier_unlock(MpSync *s) {
    (void)sem_post(s->sem);
}

static Value mp_mbarrier_new(int line, Value *args, int argc) {
    const char *name = "mbarrier_new";
    mp_need_count(line, name, argc, 1, 1);
    if (args[0].type != VAL_NUMBER)
        mp_report(line, name, "requires parties to be a number, got %s",
                  mp_type_name(args[0]));
    if (args[0].ival < 1)
        mp_report(line, name,
                  "requires parties to be a positive number");
    if (args[0].ival > (int64_t)INT_MAX)
        mp_report(line, name, "parties is too large");
    MpSync *s = mp_sync_create(line, name, MP_SYNC_BARRIER, 1,
                               (int)args[0].ival);
    return value_number(s->id);
}

static Value mp_mbarrier_wait(int line, Value *args, int argc) {
    const char *name = "mbarrier_wait";
    mp_need_count(line, name, argc, 1, 2);
    mp_sync_init();
    MpSync *s = mp_sync_at(line, name, args[0], MP_SYNC_BARRIER, 0);
    int64_t timeout = mp_timeout_arg(line, name, args, argc, 1);
    MpDeadline dl;
    mp_deadline_init(&dl, timeout);

    mp_sync_barrier_lock_or_die(line, name, s);
    if (atomic_load_explicit(&s->shm->broken, memory_order_acquire)) {
        mp_sync_barrier_unlock(s);
        mp_report(line, name, "barrier is broken (broken barrier)");
    }
    int parties = atomic_load_explicit(&s->shm->parties,
                                       memory_order_acquire);
    if (parties <= 1) {
        mp_sync_barrier_unlock(s);
        return value_number(0);
    }
    int my_gen = atomic_load_explicit(&s->shm->generation,
                                      memory_order_acquire);
    int my_idx = atomic_fetch_add_explicit(&s->shm->waiting, 1,
                                           memory_order_acq_rel);
    if (my_idx + 1 == parties) {
        atomic_store_explicit(&s->shm->waiting, 0, memory_order_release);
        atomic_store_explicit(&s->shm->generation, my_gen + 1,
                              memory_order_release);
        mp_sync_barrier_unlock(s);
        cp_co_wake_all(s->wait);
        return value_number(my_idx);
    }
    mp_sync_barrier_unlock(s);

    for (;;) {
        if (s->closed) mp_report(line, name, "handle is closed");
        mp_sync_barrier_lock_or_die(line, name, s);
        int broken = atomic_load_explicit(&s->shm->broken,
                                          memory_order_acquire);
        int broken_gen = atomic_load_explicit(&s->shm->broken_generation,
                                              memory_order_acquire);
        int gen = atomic_load_explicit(&s->shm->generation,
                                       memory_order_acquire);
        mp_sync_barrier_unlock(s);
        if (gen != my_gen) {
            if (broken && broken_gen == my_gen)
                mp_report(line, name,
                          "timed out waiting for barrier (broken barrier)");
            return value_number(my_idx);
        }
        int rem = mp_deadline_remaining(&dl);
        if (rem == 0) {
            mp_sync_barrier_lock_or_die(line, name, s);
            int did_break = 0;
            if (atomic_load_explicit(&s->shm->generation,
                                     memory_order_acquire) == my_gen &&
                !atomic_load_explicit(&s->shm->broken,
                                      memory_order_acquire)) {
                atomic_store_explicit(&s->shm->broken, 1,
                                      memory_order_release);
                atomic_store_explicit(&s->shm->broken_generation, my_gen,
                                      memory_order_release);
                atomic_store_explicit(&s->shm->waiting, 0,
                                      memory_order_release);
                atomic_store_explicit(&s->shm->generation, my_gen + 1,
                                      memory_order_release);
                did_break = 1;
            }
            mp_sync_barrier_unlock(s);
            if (did_break) cp_co_wake_all(s->wait);
            mp_report(line, name,
                      "timed out waiting for barrier (broken barrier)");
        }
        int r = mp_sync_pause(s, &dl);
        if (r == MP_IO_CANCEL) mp_report(line, name, "cancelled");
        if (r == MP_IO_SIGINT) cp_co_sigint_check();
    }
}

static Value mp_mbarrier_close(int line, Value *args, int argc) {
    mp_sync_close_common(line, "mbarrier_close", args, argc, MP_SYNC_BARRIER);
    return value_bool(1);
}


/* ------------------------------------------------------------ shared memory */
/* shared_memory + Value/Array: blok mmap MAP_SHARED (warisan fork) dengan
 * type code numerik ala binary: b B h H i I q Q f d. Hanya numerik; objek
 * Value/Array adalah modul native khusus yang di-hook oleh evaluator. */

enum {
    MP_SHM_BYTES = 0,
    MP_SHM_ARRAY = 1,
    MP_SHM_VALUE = 2
};

typedef struct {
    int id;
    pid_t owner;
    int kind;
    void *map;
    size_t map_size;       /* ukuran mmap (minimal 1 byte) */
    size_t nbytes;         /* ukuran logis yang diminta */
    char code;
    int64_t count;
    size_t elem_size;
    int closed;
    int lock_h;            /* handle MpSync lock untuk Value/Array */
} MpShm;

static MpShm **g_shms = NULL;
static int g_shm_count = 0;
static int g_shm_cap = 0;
static pthread_once_t g_shm_once = PTHREAD_ONCE_INIT;
static pid_t g_shm_owner = 0;

static void mp_shm_init_once(void) {
    g_shm_owner = getpid();
    atexit(mp_process_shutdown);
}

static void mp_shm_init(void) {
    (void)pthread_once(&g_shm_once, mp_shm_init_once);
}

static void mp_shm_shutdown_impl(void) {
    if (!g_shms) return;
    if (g_shm_owner != getpid()) return;
    for (int i = 0; i < g_shm_count; i++) {
        MpShm *s = g_shms[i];
        if (!s) continue;
        if (!s->closed && s->map)
            munmap(s->map, s->map_size);
        s->map = NULL;
        s->closed = 1;
        free(s);
    }
    free(g_shms);
    g_shms = NULL;
    g_shm_count = 0;
    g_shm_cap = 0;
}

static size_t mp_elem_size(char c, int *is_float) {
    if (is_float) *is_float = 0;
    switch (c) {
        case 'b': case 'B': return 1;
        case 'h': case 'H': return 2;
        case 'i': case 'I': case 'f': return 4;
        case 'q': case 'Q': if (is_float) *is_float = 0; return 8;
        case 'd': if (is_float) *is_float = 1; return 8;
        default: return 0;
    }
}

static int mp_code_is_valid(const char *code, int len) {
    if (len != 1) return 0;
    switch (code[0]) {
        case 'b': case 'B': case 'h': case 'H': case 'i': case 'I':
        case 'q': case 'Q': case 'f': case 'd': return 1;
        default: return 0;
    }
}

static MpShm *mp_shm_create(int line, const char *name, size_t nbytes,
                            int kind, char code, int64_t count) {
    mp_shm_init();
    int is_float = 0;
    size_t elem = 0;
    if (kind != MP_SHM_BYTES) {
        elem = mp_elem_size(code, &is_float);
        if (elem == 0)
            mp_report(line, name, "unsupported type code '%c'", code);
    }
    size_t map_size = nbytes ? nbytes : 1;
    void *map = mmap(NULL, map_size, PROT_READ | PROT_WRITE,
                     MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED)
        mp_report(line, name, "mmap failed: %s", strerror(errno));

    if (g_shm_count >= g_shm_cap) {
        int cap = g_shm_cap ? g_shm_cap * 2 : 8;
        MpShm **grown = realloc(g_shms, sizeof(*grown) * (size_t)cap);
        if (!grown) {
            munmap(map, map_size);
            mp_report(line, name, "out of memory");
        }
        g_shms = grown;
        g_shm_cap = cap;
    }
    MpShm *s = calloc(1, sizeof *s);
    if (!s) {
        munmap(map, map_size);
        mp_report(line, name, "out of memory");
    }
    s->id = g_shm_count;
    s->owner = getpid();
    s->kind = kind;
    s->map = map;
    s->map_size = map_size;
    s->nbytes = nbytes;
    s->code = code;
    s->count = count;
    s->elem_size = elem;
    s->lock_h = -1;
    g_shms[g_shm_count++] = s;
    return s;
}

static int mp_shm_valid(MpShm *s, int64_t idx) {
    if (!s || s->closed || !s->map) return 0;
    return idx >= 0 && idx < s->count;
}

static Value mp_shm_value_read(MpShm *s, int64_t idx, int *ok) {
    *ok = 0;
    if (!mp_shm_valid(s, idx)) return value_nil();
    unsigned char *p = (unsigned char *)s->map + (size_t)idx * s->elem_size;
    switch (s->code) {
        case 'b': { signed char v; memcpy(&v, p, sizeof v); *ok = 1; return value_number((int64_t)v); }
        case 'B': { unsigned char v; memcpy(&v, p, sizeof v); *ok = 1; return value_number((int64_t)v); }
        case 'h': { short v; memcpy(&v, p, sizeof v); *ok = 1; return value_number((int64_t)v); }
        case 'H': { unsigned short v; memcpy(&v, p, sizeof v); *ok = 1; return value_number((int64_t)v); }
        case 'i': { int v; memcpy(&v, p, sizeof v); *ok = 1; return value_number((int64_t)v); }
        case 'I': { unsigned int v; memcpy(&v, p, sizeof v); *ok = 1; return value_number((int64_t)v); }
        case 'q': { int64_t v; memcpy(&v, p, sizeof v); *ok = 1; return value_number(v); }
        case 'Q': { uint64_t v; memcpy(&v, p, sizeof v); *ok = 1; return value_number((int64_t)v); }
        case 'f': { float v; memcpy(&v, p, sizeof v); *ok = 1; return value_float((double)v); }
        case 'd': { double v; memcpy(&v, p, sizeof v); *ok = 1; return value_float(v); }
        default: return value_nil();
    }
}

static int mp_shm_value_write(MpShm *s, int64_t idx, Value v) {
    if (!mp_shm_valid(s, idx)) return 0;
    unsigned char *p = (unsigned char *)s->map + (size_t)idx * s->elem_size;
    if (s->code == 'f' || s->code == 'd') {
        double d;
        if (v.type == VAL_FLOAT) d = v.fval;
        else if (v.type == VAL_NUMBER) d = (double)v.ival;
        else return 0;
        if (s->code == 'f') { float f = (float)d; memcpy(p, &f, sizeof f); }
        else memcpy(p, &d, sizeof d);
        return 1;
    }
    if (v.type != VAL_NUMBER) return 0;
    int64_t n = v.ival;
    switch (s->code) {
        case 'b': { signed char x = (signed char)n; memcpy(p, &x, sizeof x); break; }
        case 'B': { unsigned char x = (unsigned char)n; memcpy(p, &x, sizeof x); break; }
        case 'h': { short x = (short)n; memcpy(p, &x, sizeof x); break; }
        case 'H': { unsigned short x = (unsigned short)n; memcpy(p, &x, sizeof x); break; }
        case 'i': { int x = (int)n; memcpy(p, &x, sizeof x); break; }
        case 'I': { unsigned int x = (unsigned int)n; memcpy(p, &x, sizeof x); break; }
        case 'q': { int64_t x = n; memcpy(p, &x, sizeof x); break; }
        case 'Q': { uint64_t x = (uint64_t)n; memcpy(p, &x, sizeof x); break; }
        default: return 0;
    }
    return 1;
}

static Value mp_shm_new(int line, Value *args, int argc) {
    const char *name = "shm_new";
    mp_need_count(line, name, argc, 0, 1);
    int64_t size = 4096;
    if (argc == 1 && args[0].type != VAL_NIL) {
        if (args[0].type != VAL_NUMBER)
            mp_report(line, name, "requires size to be a number, got %s",
                      mp_type_name(args[0]));
        if (args[0].ival < 0)
            mp_report(line, name, "requires size to be non-negative");
        if (args[0].ival > (int64_t)INT_MAX)
            mp_report(line, name, "size is too large");
        size = args[0].ival;
    }
    MpShm *s = mp_shm_create(line, name, (size_t)size, MP_SHM_BYTES, 0, 0);
    return value_number(s->id);
}

static MpShm *mp_shm_at(int line, const char *name, Value v, int kind) {
    if (v.type != VAL_NUMBER || v.ival < 0 || v.ival >= g_shm_count)
        mp_report(line, name, "requires a valid shared memory handle");
    MpShm *s = g_shms[(int)v.ival];
    if (!s || s->id != (int)v.ival || s->closed ||
        (kind >= 0 && s->kind != kind))
        mp_report(line, name, "requires a valid shared memory handle");
    return s;
}

static Value mp_shm_size(int line, Value *args, int argc) {
    const char *name = "shm_size";
    mp_need_count(line, name, argc, 1, 1);
    mp_shm_init();
    MpShm *s = mp_shm_at(line, name, args[0], MP_SHM_BYTES);
    return value_number((int64_t)s->nbytes);
}

static Value mp_shm_read(int line, Value *args, int argc) {
    const char *name = "shm_read";
    mp_need_count(line, name, argc, 3, 3);
    mp_shm_init();
    MpShm *s = mp_shm_at(line, name, args[0], MP_SHM_BYTES);
    if (args[1].type != VAL_NUMBER || args[2].type != VAL_NUMBER)
        mp_report(line, name, "requires offset and length to be numbers");
    int64_t off = args[1].ival, len = args[2].ival;
    if (off < 0 || len < 0 || (uint64_t)off > s->nbytes ||
        (uint64_t)len > s->nbytes - (uint64_t)off)
        mp_report(line, name, "read out of range");
    return value_string((const char *)s->map + off, (int)len);
}

static Value mp_shm_write(int line, Value *args, int argc) {
    const char *name = "shm_write";
    mp_need_count(line, name, argc, 3, 3);
    mp_shm_init();
    MpShm *s = mp_shm_at(line, name, args[0], MP_SHM_BYTES);
    if (args[1].type != VAL_NUMBER)
        mp_report(line, name, "requires offset to be a number");
    if (args[2].type != VAL_STRING)
        mp_report(line, name, "requires data to be a string");
    int64_t off = args[1].ival, len = args[2].slen;
    if (off < 0 || len < 0 || (uint64_t)off > s->nbytes ||
        (uint64_t)len > s->nbytes - (uint64_t)off)
        mp_report(line, name, "write out of range");
    if (len > 0) memcpy((unsigned char *)s->map + off, args[2].sval, (size_t)len);
    return value_number(len);
}

static Value mp_shm_close(int line, Value *args, int argc) {
    const char *name = "shm_close";
    mp_need_count(line, name, argc, 1, 1);
    mp_shm_init();
    MpShm *s = mp_shm_at(line, name, args[0], MP_SHM_BYTES);
    if (!s->closed && s->map) munmap(s->map, s->map_size);
    s->map = NULL;
    s->closed = 1;
    return value_bool(1);
}

/* ---- objek native indexable Array/Value ---- */

static const char *mp_obj_marker(Value obj) {
    if (obj.type != VAL_MODULE || !obj.env || !obj.env->native) return NULL;
    const char *n = obj.env->native;
    if (strcmp(n, "mp_array") == 0 || strcmp(n, "mp_value") == 0)
        return n;
    return NULL;
}

static MpShm *mp_obj_shm(Value obj, const char *marker) {
    if (!obj.env) return NULL;
    Value *hv = env_get_local(obj.env, "__h", 3);
    if (!hv || hv->type != VAL_NUMBER) return NULL;
    int64_t id = hv->ival;
    if (id < 0 || id >= g_shm_count) return NULL;
    MpShm *s = g_shms[(int)id];
    if (!s || s->id != (int)id || s->closed || !s->map) return NULL;
    (void)marker;
    return s;
}

int mp_native_is_indexable(Value obj) {
    const char *marker = mp_obj_marker(obj);
    return marker != NULL && mp_obj_shm(obj, marker) != NULL;
}

int mp_native_index_get(Value obj, Value key, Value *out) {
    const char *marker = mp_obj_marker(obj);
    if (!marker) return 0;
    MpShm *s = mp_obj_shm(obj, marker);
    if (!s || key.type != VAL_NUMBER) return 0;
    int ok = 0;
    Value v = mp_shm_value_read(s, key.ival, &ok);
    if (!ok) return 0;
    *out = v;
    return 1;
}

int mp_native_index_set(Value obj, Value key, Value rhs) {
    const char *marker = mp_obj_marker(obj);
    if (!marker) return 0;
    MpShm *s = mp_obj_shm(obj, marker);
    if (!s || key.type != VAL_NUMBER) return 0;
    return mp_shm_value_write(s, key.ival, rhs);
}

int mp_native_len(Value obj, int64_t *out) {
    const char *marker = mp_obj_marker(obj);
    if (!marker) return 0;
    MpShm *s = mp_obj_shm(obj, marker);
    if (!s) return 0;
    *out = s->count;
    return 1;
}

int mp_native_member_get(Value obj, const char *name, int len, Value *out, int *found) {
    *found = 0;
    const char *marker = mp_obj_marker(obj);
    if (!marker) return 0;
    MpShm *s = mp_obj_shm(obj, marker);
    if (!s) return 0;
    if (strcmp(marker, "mp_value") == 0 && len == 5 &&
        strncmp(name, "value", 5) == 0) {
        int ok = 0;
        Value v = mp_shm_value_read(s, 0, &ok);
        if (!ok) return 0;
        *out = v;
        *found = 1;
        return 1;
    }
    if (len == 6 && strncmp(name, "length", 6) == 0) {
        *out = value_number(s->count);
        *found = 1;
        return 1;
    }
    if (len == 4 && strncmp(name, "size", 4) == 0) {
        *out = value_number(s->count);
        *found = 1;
        return 1;
    }
    return 0;
}

int mp_native_member_set(Value obj, const char *name, int len, Value rhs, int *found) {
    *found = 0;
    const char *marker = mp_obj_marker(obj);
    if (!marker) return 0;
    MpShm *s = mp_obj_shm(obj, marker);
    if (!s) return 0;
    if (strcmp(marker, "mp_value") == 0 && len == 5 &&
        strncmp(name, "value", 5) == 0) {
        *found = 1;
        return mp_shm_value_write(s, 0, rhs);
    }
    return 0;
}

static Value mp_lock_object_new(int64_t h) {
    Env *e = env_new(NULL);
    e->native = "mp_lock";
    env_define(e, "__h", 3, value_number(h));
    Value out = value_module(e);
    env_release(e);
    return out;
}

static Value mp_array_new(int line, Value *args, int argc) {
    const char *name = "array_new";
    mp_need_count(line, name, argc, 2, 3);
    mp_shm_init();
    if (args[0].type != VAL_STRING || !mp_code_is_valid(args[0].sval, args[0].slen))
        mp_report(line, name,
                  "requires type code from b B h H i I q Q f d");
    if (args[1].type != VAL_NUMBER || args[1].ival < 0)
        mp_report(line, name, "requires count to be a non-negative number");
    if (args[1].ival > (int64_t)(INT_MAX / 8))
        mp_report(line, name, "count is too large");
    char code = args[0].sval[0];
    int is_float = 0;
    size_t elem = mp_elem_size(code, &is_float);
    int64_t count = args[1].ival;
    if ((uint64_t)count > (uint64_t)(INT_MAX / elem))
        mp_report(line, name, "array is too large");
    size_t nbytes = (size_t)count * elem;
    MpShm *s = mp_shm_create(line, name, nbytes, MP_SHM_ARRAY, code, count);
    s->elem_size = elem;
    s->lock_h = mp_sync_create(line, name, MP_SYNC_LOCK, 1, 0)->id;
    Env *e = env_new(NULL);
    e->native = "mp_array";
    env_define(e, "__h", 3, value_number(s->id));
    env_define(e, "__code", 6, value_string(&code, 1));
    env_define(e, "__count", 7, value_number(count));
    Value out = value_module(e);
    env_release(e);
    return out;
}

static Value mp_value_new(int line, Value *args, int argc) {
    const char *name = "value_new";
    mp_need_count(line, name, argc, 1, 2);
    mp_shm_init();
    if (args[0].type != VAL_STRING || !mp_code_is_valid(args[0].sval, args[0].slen))
        mp_report(line, name,
                  "requires type code from b B h H i I q Q f d");
    char code = args[0].sval[0];
    int is_float = 0;
    size_t elem = mp_elem_size(code, &is_float);
    MpShm *s = mp_shm_create(line, name, elem, MP_SHM_VALUE, code, 1);
    s->elem_size = elem;
    if (argc == 2 && !mp_shm_value_write(s, 0, args[1])) {
        munmap(s->map, s->map_size);
        s->map = NULL;
        s->closed = 1;
        mp_report(line, name, "initial value must be numeric for type code '%c'", code);
    }
    s->lock_h = mp_sync_create(line, name, MP_SYNC_LOCK, 1, 0)->id;
    Env *e = env_new(NULL);
    e->native = "mp_value";
    env_define(e, "__h", 3, value_number(s->id));
    env_define(e, "__code", 6, value_string(&code, 1));
    env_define(e, "__count", 7, value_number(1));
    Value out = value_module(e);
    env_release(e);
    return out;
}

static Value mp_native_array_op(int line, Value obj, const char *fn, int fnlen,
                                Value *args, int argc) {
    const char *marker = mp_obj_marker(obj);
    MpShm *s = marker ? mp_obj_shm(obj, marker) : NULL;
    if (!s) mp_report(line, "array", "handle is closed or invalid");
    if (fn_is(fn, fnlen, "close")) {
        mp_need_count(line, "close", argc, 0, 0);
        if (!s->closed && s->map) munmap(s->map, s->map_size);
        s->map = NULL;
        s->closed = 1;
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "get_lock")) {
        mp_need_count(line, "get_lock", argc, 0, 0);
        if (s->lock_h < 0)
            s->lock_h = mp_sync_create(line, "get_lock", MP_SYNC_LOCK, 1, 0)->id;
        return mp_lock_object_new(s->lock_h);
    }
    if (fn_is(fn, fnlen, "size") || fn_is(fn, fnlen, "length")) {
        mp_need_count(line, "size", argc, 0, 0);
        return value_number(s->count);
    }
    if (fn_is(fn, fnlen, "to_array")) {
        mp_need_count(line, "to_array", argc, 0, 0);
        Value out = value_collection(VAL_ARRAY);
        for (int64_t i = 0; i < s->count; i++) {
            int ok = 0;
            Value v = mp_shm_value_read(s, i, &ok);
            value_array_push(&out, ok ? v : value_nil());
        }
        return out;
    }
    if (strcmp(marker, "mp_value") == 0) {
        if (fn_is(fn, fnlen, "get")) {
            mp_need_count(line, "get", argc, 0, 0);
            int ok = 0;
            Value v = mp_shm_value_read(s, 0, &ok);
            if (!ok) mp_report(line, "get", "value is unavailable");
            return v;
        }
        if (fn_is(fn, fnlen, "set")) {
            mp_need_count(line, "set", argc, 1, 1);
            if (!mp_shm_value_write(s, 0, args[0]))
                mp_report(line, "set", "value must be numeric");
            return value_nil();
        }
    }
    mp_report(line, "array", "no method '%.*s'", fnlen, fn);
    return value_nil();
}

static Value mp_native_lock_op(int line, Value obj, const char *fn, int fnlen,
                               Value *args, int argc) {
    if (!obj.env) mp_report(line, "lock", "invalid lock object");
    Value *hv = env_get_local(obj.env, "__h", 3);
    if (!hv || hv->type != VAL_NUMBER)
        mp_report(line, "lock", "invalid lock object");
    Value h = value_number(hv->ival);
    Value stack_args[8];
    if (argc + 1 > 8)
        mp_report(line, "lock", "too many arguments");
    stack_args[0] = h;
    for (int i = 0; i < argc; i++) stack_args[i + 1] = args[i];
    if (fn_is(fn, fnlen, "acquire"))
        return mp_mlock_acquire(line, stack_args, argc + 1);
    if (fn_is(fn, fnlen, "release"))
        return mp_mlock_release(line, stack_args, argc + 1);
    if (fn_is(fn, fnlen, "locked"))
        return mp_mlock_locked(line, stack_args, argc + 1);
    if (fn_is(fn, fnlen, "close"))
        return mp_mlock_close(line, stack_args, argc + 1);
    mp_report(line, "lock", "no method '%.*s'", fnlen, fn);
    return value_nil();
}

Value mp_native_object_call(int line, Value obj, const char *fn, int fnlen,
                            Value *args, int argc) {
    if (obj.type != VAL_MODULE || !obj.env || !obj.env->native)
        mp_report(line, "native", "invalid native object");
    if (strcmp(obj.env->native, "mp_lock") == 0)
        return mp_native_lock_op(line, obj, fn, fnlen, args, argc);
    if (strcmp(obj.env->native, "mp_array") == 0 ||
        strcmp(obj.env->native, "mp_value") == 0)
        return mp_native_array_op(line, obj, fn, fnlen, args, argc);
    mp_report(line, "native", "unsupported native object method '%.*s'", fnlen, fn);
    return value_nil();
}


/* -------------------------------------------------------------- Manager RPC */
/* Satu proses server per Manager (fork). Proxy di parent/anak mengirim
 * request JSON lewat pipe dengan lock semaphore proses-bersama di mmap.
 * Server memegang dict/list/namespace; nilainya JSON-marshallable. */

static int mp_read_exact_fd(int fd, void *buf, size_t len) {
    unsigned char *p = (unsigned char *)buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = read(fd, p + off, len - off);
        if (n > 0) { off += (size_t)n; continue; }
        if (n == 0) return 0;
        if (errno == EINTR) continue;
        return -1;
    }
    return 1;
}

/* 1 = sukses, 0 = EOF, -1 = error/protokol */
static int mp_read_frame_block(int fd, char **out, uint32_t *out_len) {
    unsigned char hdr[4];
    int r = mp_read_exact_fd(fd, hdr, 4);
    if (r <= 0) return r;
    uint32_t len = (uint32_t)hdr[0] |
                   ((uint32_t)hdr[1] << 8) |
                   ((uint32_t)hdr[2] << 16) |
                   ((uint32_t)hdr[3] << 24);
    if (len > MP_MAX_FRAME) return -1;
    char *buf = malloc((size_t)len + 1);
    if (!buf) return -1;
    if (len > 0) {
        r = mp_read_exact_fd(fd, buf, len);
        if (r <= 0) { free(buf); return r; }
    }
    buf[len] = '\0';
    *out = buf;
    *out_len = len;
    return 1;
}

typedef struct {
    sem_t lock;
} MpMgrShared;

typedef struct {
    int id;
    pid_t owner;
    pid_t server_pid;
    int req_fd;
    int resp_fd;
    MpMgrShared *shared;
    size_t shared_size;
    int closed;
} MpManager;

static MpManager **g_managers = NULL;
static int g_manager_count = 0;
static int g_manager_cap = 0;

typedef struct {
    int id;
    int kind;              /* 0 = dict/namespace, 1 = list */
    Value value;
} MpMgrObj;

static void mp_mgr_server_error(Value *resp, const char *msg) {
    value_dict_set(resp, "ok", 2, value_bool(0));
    value_dict_set(resp, "error", 5, value_string(msg, (int)strlen(msg)));
}

static void mp_mgr_server_ok(Value *resp, Value result) {
    value_dict_set(resp, "ok", 2, value_bool(1));
    value_dict_set(resp, "result", 6, result);
}

static void mp_mgr_server_run(int req_fd, int resp_fd) {
    signal(SIGPIPE, SIG_IGN);
    MpMgrObj *objs = NULL;
    int nobj = 0;
    for (;;) {
        char *payload = NULL;
        uint32_t plen = 0;
        int rr = mp_read_frame_block(req_fd, &payload, &plen);
        if (rr <= 0) { free(payload); break; }
        Value jtext = value_string(payload, (int)plen);
        free(payload);
        Value jargs[1] = { jtext };
        Value req = json_call(1, "parse", 5, jargs, 1);
        value_free(jtext);

        Value resp = value_collection(VAL_DICT);
        Value *opv = value_dict_get(req, "op", 2);
        const char *op = (opv && opv->type == VAL_STRING && opv->sval)
            ? opv->sval : "";
        int shutdown = 0;

        if (strcmp(op, "shutdown") == 0) {
            mp_mgr_server_ok(&resp, value_nil());
            shutdown = 1;
        } else if (strcmp(op, "create") == 0) {
            Value *kv = value_dict_get(req, "kind", 4);
            if (!kv || kv->type != VAL_STRING || !kv->sval) {
                mp_mgr_server_error(&resp, "create requires kind");
            } else if (strcmp(kv->sval, "dict") == 0 ||
                       strcmp(kv->sval, "namespace") == 0 ||
                       strcmp(kv->sval, "list") == 0 ||
                       strcmp(kv->sval, "queue") == 0) {
                int kind = strcmp(kv->sval, "list") == 0 ? 1 :
                           (strcmp(kv->sval, "queue") == 0 ? 2 : 0);
                objs = realloc(objs, sizeof(*objs) * (size_t)(nobj + 1));
                MpMgrObj *o = &objs[nobj];
                o->id = nobj;
                o->kind = kind;
                o->value = value_collection(kind ? VAL_ARRAY : VAL_DICT);
                mp_mgr_server_ok(&resp, value_number(nobj));
                nobj++;
            } else {
                mp_mgr_server_error(&resp, "unknown manager object kind");
            }
        } else {
            Value *idv = value_dict_get(req, "id", 2);
            int id = (idv && idv->type == VAL_NUMBER) ? (int)idv->ival : -1;
            if (id < 0 || id >= nobj) {
                mp_mgr_server_error(&resp, "invalid manager object id");
            } else {
                MpMgrObj *o = &objs[id];
                Value *keyv = value_dict_get(req, "key", 3);
                if (strcmp(op, "get") == 0) {
                    Value result = value_nil();
                    if (o->kind == 0) {
                        if (keyv && keyv->type == VAL_STRING) {
                            Value *slot = value_dict_get(o->value, keyv->sval, keyv->slen);
                            if (slot) result = value_copy(*slot);
                        } else {
                            mp_mgr_server_error(&resp, "dict key must be a string");
                        }
                    } else {
                        if (keyv && keyv->type == VAL_NUMBER &&
                            keyv->ival >= 0 && keyv->ival <= INT_MAX) {
                            Value *slot = value_collection_at(o->value, (int)keyv->ival);
                            if (slot) result = value_copy(*slot);
                        } else {
                            mp_mgr_server_error(&resp, "list key must be a number");
                        }
                    }
                    if (!value_dict_get(resp, "ok", 2))
                        mp_mgr_server_ok(&resp, result);
                    else
                        value_free(result);
                } else if (strcmp(op, "set") == 0) {
                    Value *valv = value_dict_get(req, "value", 5);
                    if (!valv) {
                        mp_mgr_server_error(&resp, "set requires value");
                    } else if (o->kind == 0) {
                        if (keyv && keyv->type == VAL_STRING) {
                            value_dict_set(&o->value, keyv->sval, keyv->slen,
                                           value_copy(*valv));
                            mp_mgr_server_ok(&resp, value_bool(1));
                        } else {
                            mp_mgr_server_error(&resp, "dict key must be a string");
                        }
                    } else {
                        if (keyv && keyv->type == VAL_NUMBER &&
                            keyv->ival >= 0 && keyv->ival <= INT_MAX &&
                            value_array_set(o->value, (int)keyv->ival,
                                            value_copy(*valv))) {
                            mp_mgr_server_ok(&resp, value_bool(1));
                        } else {
                            mp_mgr_server_error(&resp, "list index out of range");
                        }
                    }
                } else if (strcmp(op, "has") == 0) {
                    int found = 0;
                    if (o->kind == 0 && keyv && keyv->type == VAL_STRING) {
                        found = value_dict_get(o->value, keyv->sval, keyv->slen) != NULL;
                    } else if (o->kind == 1 && keyv && keyv->type == VAL_NUMBER) {
                        found = keyv->ival >= 0 && keyv->ival <= INT_MAX &&
                                value_collection_at(o->value, (int)keyv->ival) != NULL;
                    }
                    mp_mgr_server_ok(&resp, value_bool(found));
                } else if (strcmp(op, "len") == 0) {
                    mp_mgr_server_ok(&resp,
                                     value_number(value_collection_length(o->value)));
                } else if (strcmp(op, "keys") == 0 && o->kind == 0) {
                    Value out = value_collection(VAL_ARRAY);
                    int n = value_collection_length(o->value);
                    for (int i = 0; i < n; i++) {
                        const char *k = value_collection_key(o->value, i);
                        int kl = value_collection_key_length(o->value, i);
                        value_array_push(&out, value_string(k, kl));
                    }
                    mp_mgr_server_ok(&resp, out);
                } else if (strcmp(op, "push") == 0 &&
                           (o->kind == 1 || o->kind == 2)) {
                    Value *valv = value_dict_get(req, "value", 5);
                    if (!valv) {
                        mp_mgr_server_error(&resp, "push requires value");
                    } else {
                        value_array_push(&o->value, value_copy(*valv));
                        mp_mgr_server_ok(&resp, value_bool(1));
                    }
                } else if (strcmp(op, "del") == 0 && o->kind == 0) {
                    if (!keyv || keyv->type != VAL_STRING) {
                        mp_mgr_server_error(&resp, "dict key must be a string");
                    } else {
                        Value nd = value_collection(VAL_DICT);
                        int n = value_collection_length(o->value);
                        for (int i = 0; i < n; i++) {
                            const char *k = value_collection_key(o->value, i);
                            int kl = value_collection_key_length(o->value, i);
                            if (kl == keyv->slen &&
                                memcmp(k, keyv->sval, (size_t)kl) == 0)
                                continue;
                            Value *slot = value_dict_get(o->value, k, kl);
                            if (slot)
                                value_dict_set(&nd, k, kl, value_copy(*slot));
                        }
                        value_free(o->value);
                        o->value = nd;
                        mp_mgr_server_ok(&resp, value_bool(1));
                    }
                } else if (strcmp(op, "qpop") == 0 && o->kind == 2) {
                    int n = value_collection_length(o->value);
                    Value out = value_collection(VAL_ARRAY);
                    if (n > 0) {
                        Value *first = value_collection_at(o->value, 0);
                        if (first) value_array_push(&out, value_copy(*first));
                        Value rest = value_collection(VAL_ARRAY);
                        for (int i = 1; i < n; i++) {
                            Value *slot = value_collection_at(o->value, i);
                            if (slot) value_array_push(&rest, value_copy(*slot));
                        }
                        value_free(o->value);
                        o->value = rest;
                    }
                    mp_mgr_server_ok(&resp, out);
                } else {
                    mp_mgr_server_error(&resp, "unsupported manager operation");
                }
            }
        }

        Value sargs[1] = { resp };
        Value text = json_call(1, "stringify", 9, sargs, 1);
        mp_write_frame(resp_fd, text);
        value_free(text);
        value_free(resp);
        value_free(req);
        if (shutdown) break;
    }
    /* Server keluar dengan _exit: objek cukup dilepas oleh OS. */
}

static void mp_manager_shutdown_impl(void);

static Value mp_manager_new(int line, Value *args, int argc) {
    const char *name = "manager_new";
    (void)args;
    mp_need_count(line, name, argc, 0, 0);

    int req[2], resp[2];
    if (pipe(req) != 0)
        mp_report(line, name, "pipe failed: %s", strerror(errno));
    if (pipe(resp) != 0) {
        int saved = errno;
        close(req[0]); close(req[1]);
        mp_report(line, name, "pipe failed: %s", strerror(saved));
    }
    int fds[4] = { req[0], req[1], resp[0], resp[1] };
    for (int i = 0; i < 4; i++) (void)fcntl(fds[i], F_SETFD, FD_CLOEXEC);
    size_t shared_size = sizeof(MpMgrShared);
    void *map = mmap(NULL, shared_size, PROT_READ | PROT_WRITE,
                     MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (map == MAP_FAILED) {
        int saved = errno;
        for (int i = 0; i < 4; i++) close(fds[i]);
        mp_report(line, name, "mmap failed: %s", strerror(saved));
    }
    MpMgrShared *shared = (MpMgrShared *)map;
    memset(shared, 0, sizeof *shared);
    if (sem_init(&shared->lock, 1, 1) != 0) {
        int saved = errno;
        munmap(map, shared_size);
        for (int i = 0; i < 4; i++) close(fds[i]);
        mp_report(line, name, "sem_init failed: %s", strerror(saved));
    }

    pid_t pid = mp_fork_quiet();
    if (pid < 0) {
        int saved = errno;
        sem_destroy(&shared->lock);
        munmap(map, shared_size);
        for (int i = 0; i < 4; i++) close(fds[i]);
        mp_report(line, name, "fork failed: %s", strerror(saved));
    }
    if (pid == 0) {
        close(req[1]);
        close(resp[0]);
        mp_mgr_server_run(req[0], resp[1]);
        fflush(NULL);
        _exit(0);
    }
    close(req[0]);
    close(resp[1]);

    if (g_manager_count >= g_manager_cap) {
        int cap = g_manager_cap ? g_manager_cap * 2 : 8;
        MpManager **grown = realloc(g_managers, sizeof(*grown) * (size_t)cap);
        if (!grown) {
            kill(pid, SIGTERM);
            waitpid(pid, NULL, 0);
            sem_destroy(&shared->lock);
            munmap(map, shared_size);
            close(req[1]); close(resp[0]);
            mp_report(line, name, "out of memory");
        }
        g_managers = grown;
        g_manager_cap = cap;
    }
    MpManager *m = calloc(1, sizeof *m);
    if (!m) {
        kill(pid, SIGTERM);
        waitpid(pid, NULL, 0);
        sem_destroy(&shared->lock);
        munmap(map, shared_size);
        close(req[1]); close(resp[0]);
        mp_report(line, name, "out of memory");
    }
    m->id = g_manager_count;
    m->owner = getpid();
    m->server_pid = pid;
    m->req_fd = req[1];
    m->resp_fd = resp[0];
    m->shared = shared;
    m->shared_size = shared_size;
    g_managers[g_manager_count++] = m;
    return value_number(m->id);
}

static MpManager *mp_mgr_at(int line, const char *name, Value v) {
    if (v.type != VAL_NUMBER || v.ival < 0 || v.ival >= g_manager_count)
        mp_report(line, name, "requires a valid manager handle");
    MpManager *m = g_managers[(int)v.ival];
    if (!m || m->id != (int)v.ival || m->closed || m->req_fd < 0)
        mp_report(line, name, "requires a valid manager handle");
    return m;
}

static Value mp_mgr_rpc(int line, const char *name, MpManager *m, Value *req) {
    Value jargs[1] = { *req };
    Value text = json_call(line, "stringify", 9, jargs, 1);
    if (text.type != VAL_STRING || !text.sval) {
        value_free(text);
        mp_report(line, name, "cannot serialize request");
    }
    while (sem_wait(&m->shared->lock) != 0) {
        if (errno == EINTR) continue;
        int saved = errno;
        value_free(text);
        mp_report(line, name, "manager lock failed: %s", strerror(saved));
    }
    sigset_t oldmask;
    int blocked = mp_sigpipe_block(&oldmask);
    mp_write_frame(m->req_fd, text);
    mp_sigpipe_unblock(&oldmask, blocked);
    value_free(text);

    char *payload = NULL;
    uint32_t plen = 0;
    int rr = mp_read_frame_block(m->resp_fd, &payload, &plen);
    sem_post(&m->shared->lock);
    if (rr <= 0) {
        free(payload);
        mp_report(line, name, "manager server connection closed (EOF)");
    }
    Value rtext = value_string(payload, (int)plen);
    free(payload);
    Value rargs[1] = { rtext };
    Value resp = json_call(line, "parse", 5, rargs, 1);
    value_free(rtext);
    Value *ok = value_dict_get(resp, "ok", 2);
    if (!ok || ok->type != VAL_BOOL || !ok->ival) {
        Value *ev = value_dict_get(resp, "error", 5);
        char msg[512];
        snprintf(msg, sizeof msg, "%s",
                 (ev && ev->type == VAL_STRING && ev->sval)
                     ? ev->sval : "manager operation failed");
        value_free(resp);
        mp_report(line, name, "%s", msg);
    }
    Value *rv = value_dict_get(resp, "result", 6);
    Value out = rv ? value_copy(*rv) : value_nil();
    value_free(resp);
    return out;
}

static Value mp_manager_create(int line, Value *args, int argc) {
    const char *name = "manager_create";
    mp_need_count(line, name, argc, 2, 2);
    MpManager *m = mp_mgr_at(line, name, args[0]);
    if (args[1].type != VAL_STRING || !args[1].sval)
        mp_report(line, name, "requires kind to be a string");
    Value req = value_collection(VAL_DICT);
    value_dict_set(&req, "op", 2, value_string("create", 6));
    value_dict_set(&req, "kind", 4,
                   value_string(args[1].sval, args[1].slen));
    Value result = mp_mgr_rpc(line, name, m, &req);
    value_free(req);
    return result;
}

static Value mp_manager_get(int line, Value *args, int argc) {
    const char *name = "manager_get";
    mp_need_count(line, name, argc, 3, 3);
    MpManager *m = mp_mgr_at(line, name, args[0]);
    if (args[1].type != VAL_NUMBER)
        mp_report(line, name, "requires object id to be a number");
    Value req = value_collection(VAL_DICT);
    value_dict_set(&req, "op", 2, value_string("get", 3));
    value_dict_set(&req, "id", 2, value_number(args[1].ival));
    value_dict_set(&req, "key", 3, value_copy(args[2]));
    Value result = mp_mgr_rpc(line, name, m, &req);
    value_free(req);
    return result;
}

static Value mp_manager_set(int line, Value *args, int argc) {
    const char *name = "manager_set";
    mp_need_count(line, name, argc, 4, 4);
    MpManager *m = mp_mgr_at(line, name, args[0]);
    if (args[1].type != VAL_NUMBER)
        mp_report(line, name, "requires object id to be a number");
    Value req = value_collection(VAL_DICT);
    value_dict_set(&req, "op", 2, value_string("set", 3));
    value_dict_set(&req, "id", 2, value_number(args[1].ival));
    value_dict_set(&req, "key", 3, value_copy(args[2]));
    value_dict_set(&req, "value", 5, value_copy(args[3]));
    Value result = mp_mgr_rpc(line, name, m, &req);
    value_free(result);
    value_free(req);
    return value_bool(1);
}

static Value mp_manager_has(int line, Value *args, int argc) {
    const char *name = "manager_has";
    mp_need_count(line, name, argc, 3, 3);
    MpManager *m = mp_mgr_at(line, name, args[0]);
    if (args[1].type != VAL_NUMBER)
        mp_report(line, name, "requires object id to be a number");
    Value req = value_collection(VAL_DICT);
    value_dict_set(&req, "op", 2, value_string("has", 3));
    value_dict_set(&req, "id", 2, value_number(args[1].ival));
    value_dict_set(&req, "key", 3, value_copy(args[2]));
    Value result = mp_mgr_rpc(line, name, m, &req);
    value_free(req);
    int t = result.type == VAL_BOOL ? (int)result.ival : 0;
    value_free(result);
    return value_bool(t);
}

static Value mp_manager_len(int line, Value *args, int argc) {
    const char *name = "manager_len";
    mp_need_count(line, name, argc, 2, 2);
    MpManager *m = mp_mgr_at(line, name, args[0]);
    if (args[1].type != VAL_NUMBER)
        mp_report(line, name, "requires object id to be a number");
    Value req = value_collection(VAL_DICT);
    value_dict_set(&req, "op", 2, value_string("len", 3));
    value_dict_set(&req, "id", 2, value_number(args[1].ival));
    Value result = mp_mgr_rpc(line, name, m, &req);
    value_free(req);
    if (result.type != VAL_NUMBER) {
        value_free(result);
        return value_number(0);
    }
    return result;
}

static Value mp_manager_keys(int line, Value *args, int argc) {
    const char *name = "manager_keys";
    mp_need_count(line, name, argc, 2, 2);
    MpManager *m = mp_mgr_at(line, name, args[0]);
    if (args[1].type != VAL_NUMBER)
        mp_report(line, name, "requires object id to be a number");
    Value req = value_collection(VAL_DICT);
    value_dict_set(&req, "op", 2, value_string("keys", 4));
    value_dict_set(&req, "id", 2, value_number(args[1].ival));
    Value result = mp_mgr_rpc(line, name, m, &req);
    value_free(req);
    return result;
}

static Value mp_manager_push(int line, Value *args, int argc) {
    const char *name = "manager_push";
    mp_need_count(line, name, argc, 3, 3);
    MpManager *m = mp_mgr_at(line, name, args[0]);
    if (args[1].type != VAL_NUMBER)
        mp_report(line, name, "requires object id to be a number");
    Value req = value_collection(VAL_DICT);
    value_dict_set(&req, "op", 2, value_string("push", 4));
    value_dict_set(&req, "id", 2, value_number(args[1].ival));
    value_dict_set(&req, "value", 5, value_copy(args[2]));
    Value result = mp_mgr_rpc(line, name, m, &req);
    value_free(result);
    value_free(req);
    return value_bool(1);
}

static Value mp_manager_del(int line, Value *args, int argc) {
    const char *name = "manager_del";
    mp_need_count(line, name, argc, 3, 3);
    MpManager *m = mp_mgr_at(line, name, args[0]);
    if (args[1].type != VAL_NUMBER)
        mp_report(line, name, "requires object id to be a number");
    Value req = value_collection(VAL_DICT);
    value_dict_set(&req, "op", 2, value_string("del", 3));
    value_dict_set(&req, "id", 2, value_number(args[1].ival));
    value_dict_set(&req, "key", 3, value_copy(args[2]));
    Value result = mp_mgr_rpc(line, name, m, &req);
    value_free(result);
    value_free(req);
    return value_bool(1);
}

static Value mp_manager_qget(int line, Value *args, int argc) {
    const char *name = "manager_qget";
    mp_need_count(line, name, argc, 2, 3);
    MpManager *m = mp_mgr_at(line, name, args[0]);
    if (args[1].type != VAL_NUMBER)
        mp_report(line, name, "requires object id to be a number");
    int64_t timeout = -1;
    if (argc == 3 && args[2].type != VAL_NIL) {
        if (args[2].type != VAL_NUMBER)
            mp_report(line, name, "requires timeout to be a number");
        timeout = args[2].ival;
    }
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (;;) {
        Value req = value_collection(VAL_DICT);
        value_dict_set(&req, "op", 2, value_string("qpop", 4));
        value_dict_set(&req, "id", 2, value_number(args[1].ival));
        Value result = mp_mgr_rpc(line, name, m, &req);
        value_free(req);
        if (result.type == VAL_ARRAY && value_collection_length(result) > 0) {
            Value *slot = value_collection_at(result, 0);
            Value out = slot ? value_copy(*slot) : value_nil();
            value_free(result);
            return out;
        }
        value_free(result);
        if (timeout == 0) {
            mp_report(line, name, "queue is empty");
        }
        if (timeout > 0) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            int64_t elapsed = (now.tv_sec - start.tv_sec) * 1000 +
                              (now.tv_nsec - start.tv_nsec) / 1000000;
            if (elapsed >= timeout)
                mp_report(line, name, "queue get timed out");
        }
        struct timespec ts = { 0, 1000000 };
        nanosleep(&ts, NULL);
    }
}

static void mp_mgr_send_shutdown_nolock(MpManager *m) {
    if (!m || m->closed || m->req_fd < 0) return;
    Value text = value_string("{\"op\":\"shutdown\"}", 18);
    mp_write_frame(m->req_fd, text);
    value_free(text);
}

static void mp_mgr_release_struct(MpManager *m, int do_wait) {
    if (!m) return;
    if (do_wait && m->owner == getpid() && m->server_pid > 0) {
        int status = 0;
        while (waitpid(m->server_pid, &status, 0) < 0 && errno == EINTR) { }
    }
    if (m->req_fd >= 0) { close(m->req_fd); m->req_fd = -1; }
    if (m->resp_fd >= 0) { close(m->resp_fd); m->resp_fd = -1; }
    if (m->shared) {
        munmap(m->shared, m->shared_size);
        m->shared = NULL;
    }
    m->closed = 1;
}

static Value mp_manager_close(int line, Value *args, int argc) {
    const char *name = "manager_close";
    mp_need_count(line, name, argc, 1, 1);
    MpManager *m = mp_mgr_at(line, name, args[0]);
    int owner = m->owner == getpid();
    if (owner) {
        while (sem_wait(&m->shared->lock) != 0) {
            if (errno == EINTR) continue;
            break;
        }
        mp_mgr_send_shutdown_nolock(m);
        sem_post(&m->shared->lock);
    }
    mp_mgr_release_struct(m, owner);
    return value_bool(1);
}

static void mp_manager_shutdown_impl(void) {
    if (!g_managers) return;
    for (int i = 0; i < g_manager_count; i++) {
        MpManager *m = g_managers[i];
        if (!m) continue;
        if (!m->closed && m->owner == getpid() && m->req_fd >= 0 &&
            m->shared) {
            while (sem_wait(&m->shared->lock) != 0) {
                if (errno == EINTR) continue;
                break;
            }
            mp_mgr_send_shutdown_nolock(m);
            sem_post(&m->shared->lock);
        }
        mp_mgr_release_struct(m, m->owner == getpid());
        free(m);
    }
    free(g_managers);
    g_managers = NULL;
    g_manager_count = 0;
    g_manager_cap = 0;
}

/* ------------------------------------------------- spawn/forkserver worker */

static void mp_close_extra_fds(int keep) {
    DIR *d = opendir("/proc/self/fd");
    if (!d) {
        long max = sysconf(_SC_OPEN_MAX);
        if (max < 1024) max = 1024;
        for (int i = 3; i < max; i++)
            if (i != keep) close(i);
        return;
    }
    int dfd = dirfd(d);
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        char *end = NULL;
        long v = strtol(de->d_name, &end, 10);
        if (!end || *end != '\0' || v < 3) continue;
        if ((int)v == keep || (int)v == dfd) continue;
        close((int)v);
    }
    closedir(d);
}

static void mp_process_start_spawn(int line, const char *name, MpProc *p) {
    const char *tname = NULL;
    int tlen = 0;
    if (!mp_target_name(p->target, &tname, &tlen))
        mp_report(line, name,
                  "start method '%s' requires a top-level named function target",
                  mp_method_name(p->method));
    const char *file = module_main_path();
    if (!file)
        mp_report(line, name,
                  "start method '%s' requires a script file (not -e/REPL)",
                  mp_method_name(p->method));

    Value checked = mp_marshal(line, name, p->args);
    value_free(checked);

    Value job = value_collection(VAL_DICT);
    value_dict_set(&job, "file", 4, value_string(file, (int)strlen(file)));
    value_dict_set(&job, "func", 4, value_string(tname, tlen));
    value_dict_set(&job, "args", 4, value_copy(p->args));
    Value jargs[1] = { job };
    Value text = json_call(line, "stringify", 9, jargs, 1);
    value_free(job);
    if (text.type != VAL_STRING || !text.sval) {
        value_free(text);
        mp_report(line, name, "cannot serialize spawn job");
    }

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
        int saved = errno;
        value_free(text);
        mp_report(line, name, "socketpair failed: %s", strerror(saved));
    }
    (void)fcntl(sv[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(sv[1], F_SETFD, FD_CLOEXEC);

    posix_spawn_file_actions_t actions;
    int rc = posix_spawn_file_actions_init(&actions);
    if (rc == 0) rc = posix_spawn_file_actions_adddup2(&actions, sv[1], 3);
    if (rc == 0 && sv[0] != 3)
        rc = posix_spawn_file_actions_addclose(&actions, sv[0]);
    if (rc == 0 && sv[1] != 3)
        rc = posix_spawn_file_actions_addclose(&actions, sv[1]);
    char exe[PATH_MAX];
    ssize_t k = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (k > 0) exe[k] = '\0';
    else snprintf(exe, sizeof exe, "/proc/self/exe");
    pid_t pid = -1;
    if (rc == 0) {
        char *const argv[] = { exe, (char *)"--mp-worker", (char *)"3", NULL };
        rc = posix_spawn(&pid, exe, &actions, NULL, argv, environ);
    }
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0) {
        close(sv[0]);
        close(sv[1]);
        value_free(text);
        mp_report(line, name, "spawn failed: %s", strerror(rc));
    }
    close(sv[1]);

    sigset_t oldmask;
    int blocked = mp_sigpipe_block(&oldmask);
    mp_write_frame(sv[0], text);
    mp_sigpipe_unblock(&oldmask, blocked);
    value_free(text);

    int flags = fcntl(sv[0], F_GETFL, 0);
    if (flags >= 0) (void)fcntl(sv[0], F_SETFL, flags | O_NONBLOCK);
    p->pid = pid;
    p->result_fd = sv[0];
    p->started = 1;
    p->state = MP_RUNNING;
    p->line = line;
    mp_proc_clear_payload(p);
}

int mp_worker_run(const char *argv0, int fd) {
    signal(SIGPIPE, SIG_IGN);
    mp_close_extra_fds(fd);

    char *payload = NULL;
    uint32_t plen = 0;
    if (mp_read_frame_block(fd, &payload, &plen) <= 0) {
        Value resp = value_collection(VAL_DICT);
        mp_mgr_server_error(&resp, "worker failed to read job");
        Value sargs[1] = { resp };
        Value text = json_call(1, "stringify", 9, sargs, 1);
        mp_write_frame(fd, text);
        fflush(NULL);
        return 1;
    }

    jmp_buf jb;
    cp_try_push(&jb);
    if (setjmp(jb) == 0) {
        cp_error_source_set("<mp-worker>", NULL);
        Value jtext = value_string(payload, (int)plen);
        free(payload);
        Value jargs[1] = { jtext };
        Value job = json_call(1, "parse", 5, jargs, 1);
        value_free(jtext);
        Value *filev = value_dict_get(job, "file", 4);
        Value *funcv = value_dict_get(job, "func", 4);
        Value *argsv = value_dict_get(job, "args", 4);
        if (!filev || filev->type != VAL_STRING || !filev->sval ||
            !funcv || funcv->type != VAL_STRING || !funcv->sval ||
            !argsv || argsv->type != VAL_ARRAY) {
            cp_report("Error: invalid spawn job\n");
            cp_abort();
        }
        module_init(argv0, filev->sval);
        if (getenv("CPLUS_VM")) module_set_runner(vm_run_parsed);
        Env *menv = module_env_for_file(filev->sval);
        if (!menv) {
            cp_report("Error: spawn worker cannot load '%s'\n", filev->sval);
            cp_abort();
        }
        Value *fnv = env_get_local(menv, funcv->sval, funcv->slen);
        if (!fnv || !mp_is_user_fn(*fnv)) {
            cp_report("Error: spawn target function '%s' not found in file\n",
                      funcv->sval);
            cp_abort();
        }
        int nargs = value_collection_length(*argsv);
        Value *argv = NULL;
        if (nargs > 0) {
            argv = calloc((size_t)nargs, sizeof *argv);
            if (!argv) {
                cp_report("Error: spawn worker out of memory\n");
                cp_abort();
            }
            for (int i = 0; i < nargs; i++) {
                Value *slot = value_collection_at(*argsv, i);
                if (slot) argv[i] = *slot;
            }
        }
        Value result = eval_call_value(*fnv, argv, nargs, 1);
        free(argv);
        value_free(job);

        Value resp = value_collection(VAL_DICT);
        value_dict_set(&resp, "ok", 2, value_bool(1));
        value_dict_set(&resp, "result", 6, result);
        Value sargs[1] = { resp };
        Value text = json_call(1, "stringify", 9, sargs, 1);
        mp_write_frame(fd, text);
        value_free(text);
        value_free(resp);
        cp_try_pop();
        fflush(NULL);
        close(fd);
        _exit(0);
    }

    if (cp_exit_pending()) cp_abort();
    char msg[1024];
    snprintf(msg, sizeof msg, "%s", cp_last_error());
    Value resp = value_collection(VAL_DICT);
    mp_mgr_server_error(&resp, msg);
    Value sargs[1] = { resp };
    Value text = json_call(1, "stringify", 9, sargs, 1);
    mp_write_frame(fd, text);
    value_free(text);
    value_free(resp);
    fflush(NULL);
    close(fd);
    _exit(1);
}

/* ------------------------------------------- start_method / get_context */

static const char *mp_validate_start_method(int line, const char *name, Value v) {
    int method = mp_method_from_value(line, name, v);
    return mp_method_name(method);
}

static Value mp_start_method(int line, Value *args, int argc) {
    const char *name = "start_method";
    mp_need_count(line, name, argc, 0, 1);
    const char *method = argc == 1
        ? mp_validate_start_method(line, name, args[0])
        : mp_method_name(g_start_method);
    return value_string(method, (int)strlen(method));
}

static Value mp_set_start_method(int line, Value *args, int argc) {
    const char *name = "set_start_method";
    mp_need_count(line, name, argc, 1, 2);
    int method = mp_method_from_value(line, name, args[0]);
    int force = 0;
    if (argc == 2) {
        if (args[1].type != VAL_BOOL)
            mp_report(line, name, "requires force to be a boolean, got %s",
                      mp_type_name(args[1]));
        force = args[1].ival != 0;
    }
    if (g_start_method_set && !force && method != g_start_method)
        mp_report(line, name,
                  "context has already been set to '%s' (use force=true to replace)",
                  mp_method_name(g_start_method));
    g_start_method = method;
    g_start_method_set = 1;
    return value_string(mp_method_name(method),
                        (int)strlen(mp_method_name(method)));
}

static Value mp_get_context(int line, Value *args, int argc) {
    const char *name = "get_context";
    mp_need_count(line, name, argc, 0, 1);
    const char *method = argc == 1
        ? mp_validate_start_method(line, name, args[0])
        : mp_method_name(g_start_method);
    return value_string(method, (int)strlen(method));
}

static Value mp_cpu_count(int line, Value *args, int argc) {
    (void)args;
    if (argc != 0)
        mp_report(line, "cpu_count", "requires 0 argument(s)");
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) n = 1;
    return value_number((int64_t)n);
}

/* Hook tes fork-safety: fork diam lalu jalankan closure target di child; parent
 * menunggu child dan mengembalikan true bila child keluar dengan kode 0. */
static Value mp_fork_test(int line, Value *args, int argc) {
    if (argc != 1) {
        cp_report("Error line %d: multiprocessing_native._fork_test() "
                  "requires 1 argument(s)\n", line);
        cp_abort();
    }
    if (!mp_is_user_fn(args[0])) {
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
        mp_sync_shutdown_impl();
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
    if (fn_is(fn, fnlen, "process_set_name"))
        return mp_process_set_name(line, args, argc);
    if (fn_is(fn, fnlen, "process_name"))
        return mp_process_name(line, args, argc);
    if (fn_is(fn, fnlen, "current_process_id"))
        return mp_current_process_id(line, args, argc);
    if (fn_is(fn, fnlen, "active_children"))
        return mp_active_children(line, args, argc);
    if (fn_is(fn, fnlen, "queue_new"))
        return mp_queue_new(line, args, argc);
    if (fn_is(fn, fnlen, "queue_put"))
        return mp_queue_put(line, args, argc);
    if (fn_is(fn, fnlen, "queue_get"))
        return mp_queue_get(line, args, argc);
    if (fn_is(fn, fnlen, "queue_empty"))
        return mp_queue_empty(line, args, argc);
    if (fn_is(fn, fnlen, "queue_qsize"))
        return mp_queue_qsize(line, args, argc);
    if (fn_is(fn, fnlen, "queue_close"))
        return mp_queue_close(line, args, argc);
    if (fn_is(fn, fnlen, "pipe_new"))
        return mp_pipe_new(line, args, argc);
    if (fn_is(fn, fnlen, "conn_send"))
        return mp_conn_send(line, args, argc);
    if (fn_is(fn, fnlen, "conn_recv"))
        return mp_conn_recv(line, args, argc);
    if (fn_is(fn, fnlen, "conn_poll"))
        return mp_conn_poll(line, args, argc);
    if (fn_is(fn, fnlen, "conn_close"))
        return mp_conn_close(line, args, argc);
    if (fn_is(fn, fnlen, "mlock_new"))
        return mp_mlock_new(line, args, argc);
    if (fn_is(fn, fnlen, "mlock_acquire"))
        return mp_mlock_acquire(line, args, argc);
    if (fn_is(fn, fnlen, "mlock_release"))
        return mp_mlock_release(line, args, argc);
    if (fn_is(fn, fnlen, "mlock_locked"))
        return mp_mlock_locked(line, args, argc);
    if (fn_is(fn, fnlen, "mlock_close"))
        return mp_mlock_close(line, args, argc);
    if (fn_is(fn, fnlen, "mevent_new"))
        return mp_mevent_new(line, args, argc);
    if (fn_is(fn, fnlen, "mevent_set"))
        return mp_mevent_set(line, args, argc);
    if (fn_is(fn, fnlen, "mevent_clear"))
        return mp_mevent_clear(line, args, argc);
    if (fn_is(fn, fnlen, "mevent_wait"))
        return mp_mevent_wait(line, args, argc);
    if (fn_is(fn, fnlen, "mevent_is_set"))
        return mp_mevent_is_set(line, args, argc);
    if (fn_is(fn, fnlen, "mevent_close"))
        return mp_mevent_close(line, args, argc);
    if (fn_is(fn, fnlen, "msem_new"))
        return mp_msem_new(line, args, argc);
    if (fn_is(fn, fnlen, "msem_acquire"))
        return mp_msem_acquire(line, args, argc);
    if (fn_is(fn, fnlen, "msem_release"))
        return mp_msem_release(line, args, argc);
    if (fn_is(fn, fnlen, "msem_close"))
        return mp_msem_close(line, args, argc);
    if (fn_is(fn, fnlen, "mbarrier_new"))
        return mp_mbarrier_new(line, args, argc);
    if (fn_is(fn, fnlen, "mbarrier_wait"))
        return mp_mbarrier_wait(line, args, argc);
    if (fn_is(fn, fnlen, "mbarrier_close"))
        return mp_mbarrier_close(line, args, argc);
    if (fn_is(fn, fnlen, "manager_new"))
        return mp_manager_new(line, args, argc);
    if (fn_is(fn, fnlen, "manager_create"))
        return mp_manager_create(line, args, argc);
    if (fn_is(fn, fnlen, "manager_get"))
        return mp_manager_get(line, args, argc);
    if (fn_is(fn, fnlen, "manager_set"))
        return mp_manager_set(line, args, argc);
    if (fn_is(fn, fnlen, "manager_has"))
        return mp_manager_has(line, args, argc);
    if (fn_is(fn, fnlen, "manager_len"))
        return mp_manager_len(line, args, argc);
    if (fn_is(fn, fnlen, "manager_keys"))
        return mp_manager_keys(line, args, argc);
    if (fn_is(fn, fnlen, "manager_push"))
        return mp_manager_push(line, args, argc);
    if (fn_is(fn, fnlen, "manager_del"))
        return mp_manager_del(line, args, argc);
    if (fn_is(fn, fnlen, "manager_qget"))
        return mp_manager_qget(line, args, argc);
    if (fn_is(fn, fnlen, "manager_close"))
        return mp_manager_close(line, args, argc);
    if (fn_is(fn, fnlen, "shm_new"))
        return mp_shm_new(line, args, argc);
    if (fn_is(fn, fnlen, "shm_size"))
        return mp_shm_size(line, args, argc);
    if (fn_is(fn, fnlen, "shm_read"))
        return mp_shm_read(line, args, argc);
    if (fn_is(fn, fnlen, "shm_write"))
        return mp_shm_write(line, args, argc);
    if (fn_is(fn, fnlen, "shm_close"))
        return mp_shm_close(line, args, argc);
    if (fn_is(fn, fnlen, "array_new"))
        return mp_array_new(line, args, argc);
    if (fn_is(fn, fnlen, "value_new"))
        return mp_value_new(line, args, argc);
    if (fn_is(fn, fnlen, "start_method"))
        return mp_start_method(line, args, argc);
    if (fn_is(fn, fnlen, "set_start_method"))
        return mp_set_start_method(line, args, argc);
    if (fn_is(fn, fnlen, "get_context"))
        return mp_get_context(line, args, argc);
    if (fn_is(fn, fnlen, "cpu_count"))
        return mp_cpu_count(line, args, argc);
    cp_report("Error line %d: module 'multiprocessing_native' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
    return value_nil();
}
