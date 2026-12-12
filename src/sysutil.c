#define _XOPEN_SOURCE 700
#include "sysutil.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

int sys_run(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return 0;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int sys_run_quiet(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return 0;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int sys_run_log(char *const argv[], const char *log, int append) {
    int flags = O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC);
    int fd = open(log, flags, 0644);
    if (fd < 0) return 0;
    pid_t pid = fork();
    if (pid < 0) {
        close(fd);
        return 0;
    }
    if (pid == 0) {
        dup2(fd, STDOUT_FILENO);
        dup2(fd, STDERR_FILENO);
        close(fd);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fd);
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return 0;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int sys_run_capture(char *const argv[], char *out, size_t cap) {
    if (cap == 0) return 0;
    out[0] = '\0';
    int fds[2];
    if (pipe(fds) != 0) return 0;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return 0;
    }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        close(fds[1]);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fds[1]);
    size_t used = 0;
    char buf[4096];
    for (;;) {
        ssize_t got = read(fds[0], buf, sizeof buf);
        if (got == 0) break;
        if (got < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (used + (size_t)got < cap) {
            memcpy(out + used, buf, (size_t)got);
            used += (size_t)got;
        } else if (used < cap - 1) {
            size_t take = cap - 1 - used;
            memcpy(out + used, buf, take);
            used += take;
        }
    }
    close(fds[0]);
    out[used] = '\0';
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return 0;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int sys_mkdir_p(const char *path) {
    char buf[PATH_MAX];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof buf) return 0;
    memcpy(buf, path, n + 1);
    for (char *p = buf + 1; ; p++) {
        if (*p != '/' && *p != '\0') continue;
        char saved = *p;
        *p = '\0';
        if (mkdir(buf, 0755) != 0 && errno != EEXIST) return 0;
        struct stat st;
        if (stat(buf, &st) != 0 || !S_ISDIR(st.st_mode)) return 0;
        *p = saved;
        if (!saved) break;
    }
    return 1;
}

int sys_join_path(char *out, size_t cap, const char *base, const char *leaf) {
    size_t a = strlen(base), b = strlen(leaf);
    if (a + b + 2 > cap) return 0;
    memcpy(out, base, a);
    out[a] = '/';
    memcpy(out + a + 1, leaf, b + 1);
    return 1;
}

int sys_make_temp_dir(char *out, size_t cap, const char *home, const char *tag) {
    const char *tmpdir = getenv("TMPDIR");
    if (tmpdir && tmpdir[0] == '/') {
        if (snprintf(out, cap, "%s/%s", tmpdir, tag) < (int)cap && mkdtemp(out))
            return 1;
    }

    char fallback[PATH_MAX];
    if (snprintf(fallback, sizeof fallback, "%s/.cache/cplus/tmp", home) >=
            (int)sizeof fallback ||
        !sys_mkdir_p(fallback))
        return 0;
    return snprintf(out, cap, "%s/%s", fallback, tag) < (int)cap &&
           mkdtemp(out) != NULL;
}

void sys_remove_tree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(path);
        return;
    }
    DIR *dir = opendir(path);
    if (!dir) return;
    struct dirent *item;
    while ((item = readdir(dir)) != NULL) {
        if (strcmp(item->d_name, ".") == 0 || strcmp(item->d_name, "..") == 0)
            continue;
        char child[PATH_MAX];
        if (snprintf(child, sizeof child, "%s/%s", path, item->d_name) <
            (int)sizeof child)
            sys_remove_tree(child);
    }
    closedir(dir);
    rmdir(path);
}

int sys_is_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int sys_is_dir_nosymlink(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

int sys_is_regular(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int sys_is_regular_nosymlink(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int sys_copy_file_atomic(const char *source, const char *dest, unsigned mode) {
    char tmp[PATH_MAX];
    if (snprintf(tmp, sizeof tmp, "%s.tmpXXXXXX", dest) >= (int)sizeof tmp)
        return 0;
    int in = open(source, O_RDONLY);
    if (in < 0) return 0;
    int out = mkstemp(tmp);
    if (out < 0) {
        close(in);
        return 0;
    }
    int ok = 1;
    char buf[16384];
    for (;;) {
        ssize_t got = read(in, buf, sizeof buf);
        if (got == 0) break;
        if (got < 0) {
            if (errno == EINTR) continue;
            ok = 0;
            break;
        }
        ssize_t done = 0;
        while (done < got) {
            ssize_t put = write(out, buf + done, (size_t)(got - done));
            if (put < 0) {
                if (errno == EINTR) continue;
                ok = 0;
                break;
            }
            done += put;
        }
        if (!ok) break;
    }
    if (ok && fchmod(out, (mode_t)mode) != 0) ok = 0;
    if (ok && fsync(out) != 0) ok = 0;
    if (close(out) != 0) ok = 0;
    close(in);
    if (!ok) {
        unlink(tmp);
        return 0;
    }
    if (rename(tmp, dest) != 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}
