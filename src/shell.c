#define _POSIX_C_SOURCE 200809L
#include "shell.h"
#include "error.h"
#include "context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>

#define SHELL_MAX_OUTPUT (16 * 1024 * 1024)   /* batas per stream (stdout/stderr) */
#define SHELL_CHUNK      8192

static CP_TLS char g_error[256] = "";

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, fnlen) == 0;
}

static void need(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: shell.%s() requires %d argument(s)\n", line, name, want);
        cp_abort();
    }
}

static void need_string(int line, const char *name, Value v, const char *what) {
    if (v.type != VAL_STRING) {
        cp_report("Error line %d: shell.%s() requires %s to be a string\n", line, name, what);
        cp_abort();
    }
}

/* buffer hasil baca dari pipe */
typedef struct {
    char  *buf;
    size_t len, cap;
} Output;

static int output_append(Output *o, const char *src, size_t n) {
    if (o->len + n > SHELL_MAX_OUTPUT) return 0;
    if (o->len + n + 1 > o->cap) {
        size_t cap = o->cap ? o->cap : 4096;
        while (cap < o->len + n + 1) cap *= 2;
        char *nb = realloc(o->buf, cap);
        if (!nb) return 0;
        o->buf = nb;
        o->cap = cap;
    }
    memcpy(o->buf + o->len, src, n);
    o->len += n;
    o->buf[o->len] = '\0';
    return 1;
}

static void close_pipe(int fd[2]) {
    close(fd[0]);
    close(fd[1]);
}

/* jalankan cmd lewat /bin/sh -c; return dictionary hasil, atau nil kalau gagal
 * (pesan ada di g_error). */
static Value run_command(const char *cmd) {
    int outfd[2], errfd[2];
    g_error[0] = '\0';

    if (pipe(outfd) != 0) {
        snprintf(g_error, sizeof g_error, "cannot create pipe: %s", strerror(errno));
        return value_nil();
    }
    if (pipe(errfd) != 0) {
        snprintf(g_error, sizeof g_error, "cannot create pipe: %s", strerror(errno));
        close_pipe(outfd);
        return value_nil();
    }

    pid_t pid = fork();
    if (pid < 0) {
        snprintf(g_error, sizeof g_error, "cannot fork: %s", strerror(errno));
        close_pipe(outfd);
        close_pipe(errfd);
        return value_nil();
    }

    if (pid == 0) {   /* proses anak */
        setpgid(0, 0);   /* grup sendiri, supaya bisa dihentikan beserta cucunya */
        close(outfd[0]);
        close(errfd[0]);
        if (dup2(outfd[1], STDOUT_FILENO) < 0 || dup2(errfd[1], STDERR_FILENO) < 0)
            _exit(127);
        close(outfd[1]);
        close(errfd[1]);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }

    /* proses induk */
    setpgid(pid, pid);   /* balapan dengan anak; keduanya aman dipanggil */
    close(outfd[1]);
    close(errfd[1]);

    Output out = { NULL, 0, 0 };
    Output err = { NULL, 0, 0 };
    struct pollfd fds[2];
    fds[0].fd = outfd[0]; fds[0].events = POLLIN; fds[0].revents = 0;
    fds[1].fd = errfd[0]; fds[1].events = POLLIN; fds[1].revents = 0;
    int open_count = 2;
    int too_big = 0;
    int killed = 0;

    while (open_count > 0) {
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            break;
        }
        for (int i = 0; i < 2; i++) {
            if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)))
                continue;
            char buf[SHELL_CHUNK];
            ssize_t n = read(fds[i].fd, buf, sizeof buf);
            if (n > 0) {
                Output *o = i == 0 ? &out : &err;
                if (!output_append(o, buf, (size_t)n)) too_big = 1;
            } else if (n == 0) {
                close(fds[i].fd);
                fds[i].fd = -1;
                open_count--;
            } else if (errno != EINTR) {
                close(fds[i].fd);
                fds[i].fd = -1;
                open_count--;
            }
        }
        if (too_big && !killed) {
            /* bunuh seluruh grup proses: /bin/sh -c bisa punya anak/cucu */
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            killed = 1;
        }
    }
    for (int i = 0; i < 2; i++) {
        if (fds[i].fd >= 0) {
            close(fds[i].fd);
            fds[i].fd = -1;
        }
    }

    int status = 0;
    pid_t waited;
    while ((waited = waitpid(pid, &status, 0)) < 0 && errno == EINTR) { }

    if (too_big) {
        free(out.buf);
        free(err.buf);
        snprintf(g_error, sizeof g_error, "output exceeded %d bytes", SHELL_MAX_OUTPUT);
        return value_nil();
    }
    if (waited < 0) {
        free(out.buf);
        free(err.buf);
        snprintf(g_error, sizeof g_error, "cannot wait for process: %s", strerror(errno));
        return value_nil();
    }

    int code = 0;
    if (WIFEXITED(status))        code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) code = 128 + WTERMSIG(status);

    Value result = value_collection(VAL_DICT);
    value_dict_set(&result, "status", 6, value_number(code));
    value_dict_set(&result, "out", 3, value_string(out.buf ? out.buf : "", (int)out.len));
    value_dict_set(&result, "err", 3, value_string(err.buf ? err.buf : "", (int)err.len));
    value_dict_set(&result, "ok", 2, value_bool(code == 0));
    free(out.buf);
    free(err.buf);
    return result;
}

/* jalankan command tanpa pipe; stdout/stderr mewarisi terminal pemanggil */
static Value exec_command(const char *cmd) {
    g_error[0] = '\0';
    pid_t pid = fork();
    if (pid < 0) {
        snprintf(g_error, sizeof g_error, "cannot fork: %s", strerror(errno));
        return value_nil();
    }

    if (pid == 0) {
        setpgid(0, 0);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        int saved = errno;
        fprintf(stderr, "shell.exec: cannot execute /bin/sh: %s\n", strerror(saved));
        fflush(stderr);
        _exit(127);
    }

    setpgid(pid, pid);
    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited < 0) {
        snprintf(g_error, sizeof g_error, "cannot wait for command: %s", strerror(errno));
        return value_nil();
    }

    int code = 0;
    if (WIFEXITED(status))        code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) code = 128 + WTERMSIG(status);
    return value_number(code);
}

/* cari `name` di PATH; return path (string) atau nil */
static Value which_command(const char *name) {
    if (!*name) return value_nil();

    if (strchr(name, '/')) {
        if (access(name, X_OK) == 0)
            return value_string(name, (int)strlen(name));
        return value_nil();
    }

    const char *path = getenv("PATH");
    if (!path) path = "/usr/local/bin:/usr/bin:/bin";

    const char *p = path;
    for (;;) {
        const char *sep = strchr(p, ':');
        size_t dirlen = sep ? (size_t)(sep - p) : strlen(p);

        if (dirlen == 0) {   /* komponen kosong = direktori sekarang */
            if (access(name, X_OK) == 0)
                return value_string(name, (int)strlen(name));
        } else {
            size_t total = dirlen + 1 + strlen(name);
            char *cand = malloc(total + 1);
            if (!cand) return value_nil();
            memcpy(cand, p, dirlen);
            cand[dirlen] = '/';
            strcpy(cand + dirlen + 1, name);
            int found = access(cand, X_OK) == 0;
            if (found) {
                Value v = value_string(cand, (int)strlen(cand));
                free(cand);
                return v;
            }
            free(cand);
        }
        if (!sep) break;
        p = sep + 1;
    }
    return value_nil();
}

Value shell_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "exec")) {
        need(line, "exec", argc, 1);
        need_string(line, "exec", args[0], "cmd");
        Value r = exec_command(args[0].sval);
        if (r.type == VAL_NIL) {
            cp_report("Error line %d: shell.exec() failed: %s\n", line, g_error);
            cp_abort();
        }
        return r;
    }
    if (fn_is(fn, fnlen, "run")) {
        need(line, "run", argc, 1);
        need_string(line, "run", args[0], "cmd");
        Value r = run_command(args[0].sval);
        if (r.type == VAL_NIL) {
            cp_report("Error line %d: shell.run() failed: %s\n", line, g_error);
            cp_abort();
        }
        return r;
    }
    if (fn_is(fn, fnlen, "which")) {
        need(line, "which", argc, 1);
        need_string(line, "which", args[0], "name");
        return which_command(args[0].sval);
    }

    cp_report("Error line %d: module 'shell' has no function '%.*s'\n", line, fnlen, fn);
    cp_abort();
}
