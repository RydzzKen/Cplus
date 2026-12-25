#define _XOPEN_SOURCE 700
#include "process.h"
#include "error.h"
#include "context.h"
#include "coroutine.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>

extern char **environ;

#define PROC_MAX_READ (16 * 1024 * 1024)
#define PROC_DEFAULT_READ 4096

typedef struct {
    pid_t pid;
    pid_t owner;
    int in_fd;      /* tulis ke stdin child */
    int out_fd;     /* baca stdout child */
    int err_fd;     /* baca stderr child */
    int active;     /* handle belum ditutup */
    int reaped;     /* sudah di-waitpid */
    int status;     /* status waitpid mentah */
    int code;       /* kode keluar: exit code atau 128+signal */
} Proc;

static Proc **g_procs = NULL;
static int g_proc_count = 0;
static int g_proc_cap = 0;
static pid_t g_proc_owner = 0;
static pthread_once_t g_proc_once = PTHREAD_ONCE_INIT;

/* Status error thread-local; kosong berarti sukses ("none"). */
static CP_TLS char g_proc_error[256];

static void proc_error_clear(void) {
    g_proc_error[0] = '\0';
}

static void proc_error_set(const char *text) {
    snprintf(g_proc_error, sizeof g_proc_error, "%s",
             text && *text ? text : "error");
}

static void proc_error_errno(const char *what, int err) {
    const char *msg = strerror(err);
    if (what && *what)
        snprintf(g_proc_error, sizeof g_proc_error, "%s: %s", what, msg);
    else
        snprintf(g_proc_error, sizeof g_proc_error, "%s", msg);
}

static long long proc_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void proc_sleep_ms(int ms) {
    if (ms <= 0) return;
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) { }
}

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void want_count(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: process.%s() requires %d argument(s)\n",
                  line, name, want);
        cp_abort();
    }
}

static void want_range(int line, const char *name, int argc, int lo, int hi) {
    if (argc < lo || argc > hi) {
        if (lo == hi) {
            cp_report("Error line %d: process.%s() requires %d argument(s)\n",
                      line, name, lo);
        } else {
            cp_report("Error line %d: process.%s() requires %d to %d argument(s)\n",
                      line, name, lo, hi);
        }
        cp_abort();
    }
}

static int64_t need_int_arg(int line, const char *name, Value *args, int idx,
                            const char *what) {
    if (args[idx].type != VAL_NUMBER) {
        cp_report("Error line %d: process.%s() requires %s to be a number\n",
                  line, name, what);
        cp_abort();
    }
    return args[idx].ival;
}

/* ------------------------------------------------------------ lifecycle */

static void proc_close_fds(Proc *p) {
    if (!p) return;
    if (p->in_fd >= 0) { close(p->in_fd); p->in_fd = -1; }
    if (p->out_fd >= 0) { close(p->out_fd); p->out_fd = -1; }
    if (p->err_fd >= 0) { close(p->err_fd); p->err_fd = -1; }
}

static void proc_set_status(Proc *p, int status) {
    p->status = status;
    p->reaped = 1;
    if (WIFEXITED(status))
        p->code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status))
        p->code = 128 + WTERMSIG(status);
    else
        p->code = 0;
}

/* Reap satu child tanpa menyentuh child proses lain (tanpa waitpid(-1)). */
static int proc_try_reap(Proc *p, int blocking, int *out_err) {
    if (!p || p->reaped || p->pid <= 0) return 1;
    int status = 0;
    pid_t r;
    do {
        r = waitpid(p->pid, &status, blocking ? 0 : WNOHANG);
    } while (r < 0 && errno == EINTR);
    if (r == p->pid) {
        proc_set_status(p, status);
        return 1;
    }
    if (r == 0) return 0;
    if (errno == ECHILD) {
        p->reaped = 1;
        p->status = 0;
        p->code = 0;
        return 1;
    }
    if (out_err) *out_err = errno;
    return -1;
}

static void proc_term_group(pid_t pid, int sig) {
    if (pid <= 0) return;
    (void)kill(-pid, sig);
    (void)kill(pid, sig);
}

static void proc_terminate(Proc *p, int grace_ms) {
    if (!p) return;
    if (!p->reaped && p->pid > 0) {
        proc_term_group(p->pid, SIGTERM);
        long long deadline = proc_now_ms() + (grace_ms > 0 ? grace_ms : 0);
        for (;;) {
            int err = 0;
            int r = proc_try_reap(p, 0, &err);
            if (r != 0) break;
            long long left = deadline - proc_now_ms();
            if (left <= 0) {
                proc_term_group(p->pid, SIGKILL);
                (void)proc_try_reap(p, 1, &err);
                break;
            }
            int slice = left < 5 ? (int)left : 5;
            cp_co_block_begin();
            proc_sleep_ms(slice);
            cp_co_block_end();
        }
        /* Pastikan tetap reaped walau SIGKILL baru saja dikirim. */
        if (!p->reaped) {
            int err = 0;
            (void)proc_try_reap(p, 1, &err);
        }
    }
    proc_close_fds(p);
}

/* Child fork tidak boleh membunuh/mereap child milik parent. Tutup salinan fd
 * warisan dan kosongkan tabel; handle lama menjadi tidak valid di child. */
static void proc_after_fork_child(void) {
    for (int i = 0; i < g_proc_count; i++) {
        Proc *p = g_procs[i];
        if (!p) continue;
        proc_close_fds(p);
        free(p);
    }
    free(g_procs);
    g_procs = NULL;
    g_proc_count = 0;
    g_proc_cap = 0;
    g_proc_owner = getpid();
}

static void proc_shutdown_impl(void) {
    if (!g_procs) return;
    if (g_proc_owner != getpid()) {
        for (int i = 0; i < g_proc_count; i++) {
            Proc *p = g_procs[i];
            if (!p) continue;
            proc_close_fds(p);
            free(p);
        }
        free(g_procs);
        g_procs = NULL;
        g_proc_count = 0;
        g_proc_cap = 0;
        return;
    }

    /* 1. Minta child yang masih hidup berhenti. */
    for (int i = 0; i < g_proc_count; i++) {
        Proc *p = g_procs[i];
        if (!p || p->reaped || p->pid <= 0) continue;
        proc_term_group(p->pid, SIGTERM);
    }

    /* 2. Beri waktu singkat, lalu SIGKILL yang bertahan. */
    long long deadline = proc_now_ms() + 500;
    for (;;) {
        int alive = 0;
        for (int i = 0; i < g_proc_count; i++) {
            Proc *p = g_procs[i];
            if (!p || p->reaped || p->pid <= 0) continue;
            int err = 0;
            if (proc_try_reap(p, 0, &err) == 0) alive = 1;
        }
        if (!alive || proc_now_ms() >= deadline) break;
        proc_sleep_ms(10);
    }
    for (int i = 0; i < g_proc_count; i++) {
        Proc *p = g_procs[i];
        if (!p || p->reaped || p->pid <= 0) continue;
        proc_term_group(p->pid, SIGKILL);
    }
    /* 3. Reap per pid. */
    for (int i = 0; i < g_proc_count; i++) {
        Proc *p = g_procs[i];
        if (!p) continue;
        if (!p->reaped && p->pid > 0) {
            int err = 0;
            (void)proc_try_reap(p, 1, &err);
        }
        proc_close_fds(p);
        free(p);
    }
    free(g_procs);
    g_procs = NULL;
    g_proc_count = 0;
    g_proc_cap = 0;
}

void process_shutdown(void) {
    proc_shutdown_impl();
}

static void proc_init_once(void) {
    g_proc_owner = getpid();
    atexit(process_shutdown);
    (void)pthread_atfork(NULL, NULL, proc_after_fork_child);
}

static void proc_init(void) {
    (void)pthread_once(&g_proc_once, proc_init_once);
    if (g_proc_owner == 0) g_proc_owner = getpid();
}

/* --------------------------------------------------------------- helpers */

static Proc *proc_add(pid_t pid, int in_fd, int out_fd, int err_fd) {
    if (g_proc_count >= g_proc_cap) {
        int cap = g_proc_cap ? g_proc_cap * 2 : 8;
        Proc **grown = realloc(g_procs, sizeof(*grown) * (size_t)cap);
        if (!grown) return NULL;
        g_procs = grown;
        g_proc_cap = cap;
    }
    Proc *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->pid = pid;
    p->owner = getpid();
    p->in_fd = in_fd;
    p->out_fd = out_fd;
    p->err_fd = err_fd;
    p->active = 1;
    g_procs[g_proc_count++] = p;
    return p;
}

/* Validasi handle: angka, ada di tabel, dan milik proses ini. */
static Proc *proc_lookup(int line, const char *name, Value v) {
    if (v.type != VAL_NUMBER || v.ival < 1 || v.ival > g_proc_count) {
        cp_report("Error line %d: process.%s() requires a valid process handle\n",
                  line, name);
        cp_abort();
    }
    Proc *p = g_procs[(int)v.ival - 1];
    if (!p || p->owner != getpid()) {
        cp_report("Error line %d: process.%s() requires a valid process handle owned by this process\n",
                  line, name);
        cp_abort();
    }
    return p;
}

static int make_cloexec_pipe(int fds[2]) {
    if (pipe(fds) != 0) return -1;
    if (fcntl(fds[0], F_SETFD, FD_CLOEXEC) != 0 ||
        fcntl(fds[1], F_SETFD, FD_CLOEXEC) != 0) {
        int saved = errno;
        close(fds[0]);
        close(fds[1]);
        errno = saved;
        return -1;
    }
    return 0;
}

static int proc_sigpipe_block(sigset_t *old) {
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGPIPE);
    return pthread_sigmask(SIG_BLOCK, &set, old) == 0;
}

static void proc_sigpipe_unblock(const sigset_t *old, int blocked) {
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

/* --------------------------------------------------------------- output */

static void write_stream(int line, const char *name, FILE *stream,
                         Value *args, int argc) {
    want_count(line, name, argc, 1);
    if (args[0].type != VAL_STRING && args[0].type != VAL_BYTES) {
        cp_report("Error line %d: process.%s() requires text to be a string or bytes\n",
                  line, name);
        cp_abort();
    }
    if (args[0].slen > 0)
        fwrite(args[0].sval, 1, (size_t)args[0].slen, stream);
    fflush(stream);
}

/* ---------------------------------------------------------------- spawn */

typedef struct {
    char **argv;
    int count;
} SpawnArgv;

static void spawn_argv_free(void *arg) {
    SpawnArgv *a = arg;
    if (!a || !a->argv) return;
    for (int i = 0; i < a->count; i++) free(a->argv[i]);
    free(a->argv);
    a->argv = NULL;
    a->count = 0;
}

static Value do_spawn(int line, Value *args, int argc) {
    want_count(line, "spawn", argc, 1);
    if (args[0].type != VAL_ARRAY) {
        cp_report("Error line %d: process.spawn() requires argv to be an array of strings\n",
                  line);
        cp_abort();
    }
    int count = value_collection_length(args[0]);
    if (count < 1) {
        cp_report("Error line %d: process.spawn() requires a non-empty argv array\n",
                  line);
        cp_abort();
    }
    for (int i = 0; i < count; i++) {
        Value *item = value_collection_at(args[0], i);
        if (!item || (item->type != VAL_STRING && item->type != VAL_BYTES)) {
            cp_report("Error line %d: process.spawn() argv must contain only strings\n",
                      line);
            cp_abort();
        }
        if (item->slen <= 0 || memchr(item->sval, 0, (size_t)item->slen)) {
            cp_report("Error line %d: process.spawn() argv entries must be non-empty and contain no NUL bytes\n",
                      line);
            cp_abort();
        }
    }

    proc_init();
    proc_error_clear();

    SpawnArgv av = {0};
    cp_cleanup_push(spawn_argv_free, &av);
    av.argv = calloc((size_t)count + 1, sizeof(char *));
    if (!av.argv) {
        cp_report("Error line %d: process.spawn() out of memory\n", line);
        cp_abort();
    }
    for (int i = 0; i < count; i++) {
        Value *item = value_collection_at(args[0], i);
        av.argv[i] = malloc((size_t)item->slen + 1);
        if (!av.argv[i]) {
            cp_report("Error line %d: process.spawn() out of memory\n", line);
            cp_abort();
        }
        memcpy(av.argv[i], item->sval, (size_t)item->slen);
        av.argv[i][item->slen] = '\0';
        av.count = i + 1;
    }

    int infd[2], outfd[2], errfd[2];
    if (make_cloexec_pipe(infd) != 0) {
        proc_error_errno("pipe", errno);
        cp_cleanup_pop(1);
        return value_nil();
    }
    if (make_cloexec_pipe(outfd) != 0) {
        int saved = errno;
        close(infd[0]);
        close(infd[1]);
        proc_error_errno("pipe", saved);
        cp_cleanup_pop(1);
        return value_nil();
    }
    if (make_cloexec_pipe(errfd) != 0) {
        int saved = errno;
        close(infd[0]);
        close(infd[1]);
        close(outfd[0]);
        close(outfd[1]);
        proc_error_errno("pipe", saved);
        cp_cleanup_pop(1);
        return value_nil();
    }

    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attrs;
    int actions_ready = 0;
    int attrs_ready = 0;
    int rc = posix_spawn_file_actions_init(&actions);
    if (rc == 0) {
        actions_ready = 1;
        rc = posix_spawnattr_init(&attrs);
        if (rc == 0) attrs_ready = 1;
    }
    if (rc == 0) {
        rc = posix_spawn_file_actions_adddup2(&actions, infd[0], STDIN_FILENO);
        if (rc == 0)
            rc = posix_spawn_file_actions_adddup2(&actions, outfd[1], STDOUT_FILENO);
        if (rc == 0)
            rc = posix_spawn_file_actions_adddup2(&actions, errfd[1], STDERR_FILENO);
        int originals[6] = { infd[0], infd[1], outfd[0], outfd[1], errfd[0], errfd[1] };
        for (int i = 0; rc == 0 && i < 6; i++)
            if (originals[i] > STDERR_FILENO)
                rc = posix_spawn_file_actions_addclose(&actions, originals[i]);
    }
    if (rc == 0) {
        rc = posix_spawnattr_setpgroup(&attrs, 0);
        if (rc == 0)
            rc = posix_spawnattr_setflags(&attrs, POSIX_SPAWN_SETPGROUP);
    }
    pid_t pid = -1;
    if (rc == 0)
        rc = posix_spawnp(&pid, av.argv[0], &actions, &attrs, av.argv, environ);
    if (attrs_ready) posix_spawnattr_destroy(&attrs);
    if (actions_ready) posix_spawn_file_actions_destroy(&actions);

    if (rc != 0) {
        close(infd[0]); close(infd[1]);
        close(outfd[0]); close(outfd[1]);
        close(errfd[0]); close(errfd[1]);
        proc_error_errno("spawn", rc);
        cp_cleanup_pop(1);
        return value_nil();
    }

    close(infd[0]);
    close(outfd[1]);
    close(errfd[1]);

    Proc *p = proc_add(pid, infd[1], outfd[0], errfd[0]);
    if (!p) {
        proc_term_group(pid, SIGKILL);
        close(infd[1]);
        close(outfd[0]);
        close(errfd[0]);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) { }
        proc_error_set("out of memory");
        cp_cleanup_pop(1);
        return value_nil();
    }
    int handle = g_proc_count;
    cp_cleanup_pop(1);
    proc_error_clear();
    return value_number(handle);
}

/* ---------------------------------------------------------------- read */

static Value do_read_fd(int line, const char *name, Value *args, int argc,
                        int want_err) {
    want_range(line, name, argc, 1, 3);
    Proc *p = proc_lookup(line, name, args[0]);
    if (!p->active) {
        proc_error_set("closed");
        return value_nil();
    }
    int fd = want_err ? p->err_fd : p->out_fd;
    if (fd < 0) {
        proc_error_set("closed");
        return value_nil();
    }
    int max = PROC_DEFAULT_READ;
    if (argc >= 2 && args[1].type != VAL_NIL) {
        int64_t v = need_int_arg(line, name, args, 1, "max");
        if (v < 1 || v > PROC_MAX_READ) {
            cp_report("Error line %d: process.%s() max must be between 1 and %d\n",
                      line, name, PROC_MAX_READ);
            cp_abort();
        }
        max = (int)v;
    }
    int timeout = -1;
    if (argc >= 3 && args[2].type != VAL_NIL) {
        int64_t v = need_int_arg(line, name, args, 2, "timeout_ms");
        if (v < -1) {
            cp_report("Error line %d: process.%s() requires timeout_ms >= -1\n",
                      line, name);
            cp_abort();
        }
        timeout = (int)v;
    }

    char *buf = malloc((size_t)max);
    if (!buf) {
        cp_report("Error line %d: process.%s() out of memory\n", line, name);
        cp_abort();
    }
    long long deadline = timeout >= 0 ? proc_now_ms() + timeout : 0;

    for (;;) {
        int wait_ms = -1;
        if (timeout >= 0) {
            long long left = deadline - proc_now_ms();
            if (left < 0) left = 0;
            wait_ms = (int)left;
        }
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        int rc;
        int blocking = wait_ms != 0;
        if (blocking) cp_co_block_begin();
        do {
            rc = poll(&pfd, 1, wait_ms);
        } while (rc < 0 && errno == EINTR);
        if (blocking) cp_co_block_end();
        if (rc < 0) {
            int saved = errno;
            free(buf);
            proc_error_errno("poll", saved);
            return value_nil();
        }
        if (rc == 0) {
            free(buf);
            proc_error_set(timeout == 0 ? "would_block" : "timeout");
            return value_nil();
        }
        if (!(pfd.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)))
            continue;

        ssize_t n;
        do {
            n = read(fd, buf, (size_t)max);
        } while (n < 0 && errno == EINTR);
        if (n > 0) {
            Value out = value_bytes(buf, (int)n);
            free(buf);
            proc_error_clear();
            return out;
        }
        if (n == 0) {
            if (want_err) p->err_fd = -1; else p->out_fd = -1;
            close(fd);
            free(buf);
            proc_error_set("closed");
            return value_nil();
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (timeout >= 0 && proc_now_ms() >= deadline) {
                free(buf);
                proc_error_set("timeout");
                return value_nil();
            }
            continue;
        }
        int saved = errno;
        free(buf);
        proc_error_errno("read", saved);
        return value_nil();
    }
}

/* --------------------------------------------------------------- write */

static Value do_write_handle(int line, Value *args, int argc) {
    want_count(line, "write", argc, 2);
    if (args[0].type != VAL_NUMBER) {
        cp_report("Error line %d: process.write() requires handle to be a number or data to be a string/bytes\n",
                  line);
        cp_abort();
    }
    Proc *p = proc_lookup(line, "write", args[0]);
    if (args[1].type != VAL_STRING && args[1].type != VAL_BYTES) {
        cp_report("Error line %d: process.write() requires data to be a string or bytes\n",
                  line);
        cp_abort();
    }
    if (!p->active || p->in_fd < 0) {
        proc_error_set("closed");
        return value_nil();
    }
    const char *data = args[1].sval;
    int len = args[1].slen;
    int off = 0;
    sigset_t old;
    int blocked = proc_sigpipe_block(&old);
    while (off < len) {
        ssize_t n = write(p->in_fd, data + off, (size_t)(len - off));
        if (n > 0) {
            off += (int)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        int saved = errno;
        proc_sigpipe_unblock(&old, blocked);
        if (n < 0 && (saved == EPIPE || saved == ECONNRESET)) {
            proc_error_set("closed");
        } else {
            proc_error_errno("write", saved);
        }
        return value_nil();
    }
    proc_sigpipe_unblock(&old, blocked);
    proc_error_clear();
    return value_number(off);
}

/* ---------------------------------------------------------------- wait */

static Value do_wait(int line, Value *args, int argc) {
    want_range(line, "wait", argc, 1, 2);
    Proc *p = proc_lookup(line, "wait", args[0]);
    if (!p->active) {
        proc_error_set("closed");
        return value_nil();
    }
    int timeout = -1;
    if (argc == 2 && args[1].type != VAL_NIL) {
        int64_t v = need_int_arg(line, "wait", args, 1, "timeout_ms");
        if (v < -1) {
            cp_report("Error line %d: process.wait() requires timeout_ms >= -1\n",
                      line);
            cp_abort();
        }
        timeout = (int)v;
    }
    if (p->reaped) {
        proc_error_clear();
        return value_number(p->code);
    }
    long long deadline = timeout >= 0 ? proc_now_ms() + timeout : 0;
    for (;;) {
        int err = 0;
        int r = proc_try_reap(p, 0, &err);
        if (r > 0) {
            proc_error_clear();
            return value_number(p->code);
        }
        if (r < 0) {
            proc_error_errno("wait", err);
            return value_nil();
        }
        if (timeout >= 0) {
            long long left = deadline - proc_now_ms();
            if (left <= 0) {
                proc_error_set(timeout == 0 ? "would_block" : "timeout");
                return value_nil();
            }
            int slice = left < 5 ? (int)left : 5;
            cp_co_block_begin();
            proc_sleep_ms(slice);
            cp_co_block_end();
        } else {
            cp_co_block_begin();
            proc_sleep_ms(5);
            cp_co_block_end();
        }
    }
}

/* ---------------------------------------------------------------- kill */

static Value do_kill(int line, Value *args, int argc) {
    want_range(line, "kill", argc, 1, 2);
    Proc *p = proc_lookup(line, "kill", args[0]);
    int sig = SIGTERM;
    if (argc == 2 && args[1].type != VAL_NIL) {
        int64_t v = need_int_arg(line, "kill", args, 1, "signal");
        if (v < 0 || v > 64) {
            cp_report("Error line %d: process.kill() signal must be between 0 and 64\n",
                      line);
            cp_abort();
        }
        sig = (int)v;
    }
    if (!p->active) {
        proc_error_set("closed");
        return value_bool(0);
    }
    if (!p->reaped && p->pid > 0) {
        int err = 0;
        (void)proc_try_reap(p, 0, &err);
    }
    if (p->reaped || p->pid <= 0) {
        proc_error_set("not_running");
        return value_bool(0);
    }
    int a = kill(-p->pid, sig);
    int b = kill(p->pid, sig);
    if (a == 0 || b == 0) {
        proc_error_clear();
        return value_bool(1);
    }
    int saved = errno == ESRCH ? ESRCH : errno;
    if (saved == ESRCH) proc_error_set("not_running");
    else proc_error_errno("kill", saved);
    return value_bool(0);
}

/* --------------------------------------------------------------- close */

static Value do_close(int line, Value *args, int argc) {
    want_count(line, "close", argc, 1);
    Proc *p = proc_lookup(line, "close", args[0]);
    if (!p->active) {
        proc_error_set("closed");
        return value_bool(0);
    }
    proc_terminate(p, 200);
    p->active = 0;
    proc_error_clear();
    return value_bool(1);
}

/* ----------------------------------------------------------- last_error / pid */

static Value do_last_error(int line, Value *args, int argc) {
    (void)args;
    want_count(line, "last_error", argc, 0);
    const char *s = g_proc_error[0] ? g_proc_error : "none";
    return value_string(s, (int)strlen(s));
}

static Value do_pid(int line, Value *args, int argc) {
    want_count(line, "pid", argc, 1);
    Proc *p = proc_lookup(line, "pid", args[0]);
    if (!p->active || p->pid <= 0) {
        proc_error_set("closed");
        return value_nil();
    }
    proc_error_clear();
    return value_number((int64_t)p->pid);
}

Value process_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "write")) {
        if (argc == 2 && args[0].type == VAL_NUMBER)
            return do_write_handle(line, args, argc);
        if (argc == 2 && args[0].type != VAL_NUMBER) {
            cp_report("Error line %d: process.write() requires handle to be a number or data to be a string/bytes\n",
                      line);
            cp_abort();
        }
        write_stream(line, "write", stdout, args, argc);
        return value_nil();
    }
    if (fn_is(fn, fnlen, "write_err"))
        write_stream(line, "write_err", stderr, args, argc);
    else if (fn_is(fn, fnlen, "flush")) {
        want_count(line, "flush", argc, 0);
        fflush(stdout);
        fflush(stderr);
    } else if (fn_is(fn, fnlen, "spawn"))
        return do_spawn(line, args, argc);
    else if (fn_is(fn, fnlen, "read"))
        return do_read_fd(line, "read", args, argc, 0);
    else if (fn_is(fn, fnlen, "read_err"))
        return do_read_fd(line, "read_err", args, argc, 1);
    else if (fn_is(fn, fnlen, "wait"))
        return do_wait(line, args, argc);
    else if (fn_is(fn, fnlen, "kill"))
        return do_kill(line, args, argc);
    else if (fn_is(fn, fnlen, "close"))
        return do_close(line, args, argc);
    else if (fn_is(fn, fnlen, "pid"))
        return do_pid(line, args, argc);
    else if (fn_is(fn, fnlen, "last_error"))
        return do_last_error(line, args, argc);
    else {
        cp_report("Error line %d: unknown process function '%.*s'\n",
                  line, fnlen, fn);
        cp_abort();
    }
    return value_nil();
}
