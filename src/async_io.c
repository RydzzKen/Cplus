#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "async_io.h"
#include "worker_pool.h"
#include "http.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <dirent.h>
#include <time.h>
#include <unistd.h>

#define IO_MAX_FILE       (64U * 1024U * 1024U)
#define IO_MAX_SHELL       (16U * 1024U * 1024U)
#define IO_PACKET_MAGIC    0x4350494fU
#define IO_PACKET_MAX      (70U * 1024U * 1024U)
#define IO_POLL_SLICE_MS   20
#define IO_CHUNK           8192

extern char **environ;

typedef struct {
    uint32_t magic;
    uint32_t operation;
    int64_t x;
    int64_t y;
    size_t a_len;
    size_t b_len;
} IOPacket;

typedef struct {
    unsigned char *data;
    size_t len;
    size_t cap;
} ByteBuffer;

static int buffer_append(ByteBuffer *buffer, const void *data, size_t len,
                         size_t limit) {
    if (len > limit || buffer->len > limit - len) return 0;
    if (buffer->len + len + 1 > buffer->cap) {
        size_t cap = buffer->cap ? buffer->cap : 4096;
        while (cap < buffer->len + len + 1) {
            if (cap > (limit + 1) / 2) {
                cap = limit + 1;
                break;
            }
            cap *= 2;
        }
        unsigned char *next = realloc(buffer->data, cap);
        if (!next) return 0;
        buffer->data = next;
        buffer->cap = cap;
    }
    memcpy(buffer->data + buffer->len, data, len);
    buffer->len += len;
    buffer->data[buffer->len] = 0;
    return 1;
}

static int packet_decode(const unsigned char *input, size_t input_len,
                         IOPacket *packet, const unsigned char **a,
                         const unsigned char **b) {
    if (input_len < sizeof(*packet)) return 0;
    memcpy(packet, input, sizeof(*packet));
    if (packet->magic != IO_PACKET_MAGIC ||
        packet->a_len > input_len - sizeof(*packet) ||
        packet->b_len != input_len - sizeof(*packet) - packet->a_len)
        return 0;
    *a = input + sizeof(*packet);
    *b = *a + packet->a_len;
    return 1;
}

static void worker_error(CPWorkerResult *result, const char *operation,
                         const char *detail) {
    result->status = CP_WORK_ERROR;
    snprintf(result->error, sizeof(result->error), "%s: %s", operation, detail);
}

static int fd_set_cloexec(int fd) {
    int flags = fcntl(fd, F_GETFD);
    return flags >= 0 && fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0;
}

static int make_cloexec_pipe(int fds[2]) {
#ifdef __linux__
    return pipe2(fds, O_CLOEXEC);
#else
    if (pipe(fds) != 0) return -1;
    if (fd_set_cloexec(fds[0]) && fd_set_cloexec(fds[1])) return 0;
    int saved = errno;
    close(fds[0]);
    close(fds[1]);
    errno = saved;
    return -1;
#endif
}

/* Umask proses dibaca dari /proc supaya file baru dari fs.write_atomic
 * mengikuti aturan yang sama dengan open(..., 0666). */
static mode_t current_umask(void) {
    mode_t mask = 022;
    FILE *f = fopen("/proc/self/status", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "Umask:", 6) == 0) {
                mask = (mode_t)strtol(line + 6, NULL, 8);
                break;
            }
        }
        fclose(f);
    }
    return mask;
}

static int write_all_fd(int fd, const unsigned char *data, size_t len) {
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, data + done, len - done);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return -1;
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static void fs_worker(CPWorkerJob *job, const unsigned char *input,
                      size_t input_len, CPWorkerResult *result) {
    IOPacket packet;
    const unsigned char *path_bytes, *payload;
    if (!packet_decode(input, input_len, &packet, &path_bytes, &payload) ||
        memchr(path_bytes, 0, packet.a_len)) {
        worker_error(result, "filesystem request", "invalid byte request");
        return;
    }
    char *path = malloc(packet.a_len + 1);
    if (!path) {
        worker_error(result, "filesystem request", "out of memory");
        return;
    }
    memcpy(path, path_bytes, packet.a_len);
    path[packet.a_len] = '\0';

    if (cp_worker_cancelled(job)) {
        result->status = CP_WORK_CANCELLED;
        free(path);
        return;
    }

    CPIOOperation operation = (CPIOOperation)packet.operation;
    if (operation == CP_IO_FS_READ || operation == CP_IO_FS_READ_RANGE) {
        struct stat st;
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            worker_error(result, "read", strerror(errno));
        } else if (!fd_set_cloexec(fd)) {
            int saved = errno;
            close(fd);
            worker_error(result, "read", strerror(saved));
        } else if (fstat(fd, &st) != 0) {
            int saved = errno;
            close(fd);
            worker_error(result, "read", strerror(saved));
        } else if (!S_ISREG(st.st_mode)) {
            close(fd);
            worker_error(result, "read", "not a regular file");
        } else {
            off_t offset = operation == CP_IO_FS_READ_RANGE ? packet.x : 0;
            size_t want;
            if (operation == CP_IO_FS_READ_RANGE) {
                if (offset < 0 || packet.y < 0 || offset > st.st_size) {
                    char message[160];
                    close(fd);
                    if (offset > st.st_size)
                        snprintf(message, sizeof(message),
                                 "offset %" PRId64 " is past end of file (%lld)",
                                 packet.x, (long long)st.st_size);
                    else
                        snprintf(message, sizeof(message),
                                 "invalid offset or length");
                    worker_error(result, "read_range", message);
                    free(path);
                    return;
                }
                off_t available = st.st_size - offset;
                want = (size_t)(packet.y > available ? available : packet.y);
            } else {
                if (st.st_size < 0) {
                    close(fd);
                    worker_error(result, "read", "invalid file size");
                    free(path);
                    return;
                }
                want = (size_t)st.st_size;
            }
            if (want > IO_MAX_FILE) {
                close(fd);
                worker_error(result, "read", "file/range exceeds 64 MiB");
            } else {
                unsigned char *data = malloc(want ? want : 1);
                if (!data) {
                    close(fd);
                    worker_error(result, "read", "out of memory");
                } else {
                    size_t done = 0;
                    while (done < want) {
                        if (cp_worker_cancelled(job)) {
                            result->status = CP_WORK_CANCELLED;
                            break;
                        }
                        ssize_t n = pread(fd, data + done, want - done,
                                          offset + (off_t)done);
                        if (n < 0 && errno == EINTR) continue;
                        if (n <= 0) {
                            worker_error(result, "read",
                                         n == 0 ? "file changed during read" : strerror(errno));
                            break;
                        }
                        done += (size_t)n;
                    }
                    close(fd);
                    if (result->status == CP_WORK_OK) {
                        result->data = data;
                        result->data_len = done;
                        data = NULL;
                    }
                    free(data);
                }
            }
        }
    } else if (operation == CP_IO_FS_WRITE || operation == CP_IO_FS_APPEND) {
        int flags = O_WRONLY | O_CREAT | O_NONBLOCK | O_CLOEXEC |
                    (operation == CP_IO_FS_APPEND ? O_APPEND : O_TRUNC);
        int fd = open(path, flags, 0666);
        if (fd < 0) {
            worker_error(result, "write", strerror(errno));
        } else if (!fd_set_cloexec(fd)) {
            int saved = errno;
            close(fd);
            worker_error(result, "write", strerror(saved));
        } else {
            size_t done = 0;
            while (done < packet.b_len) {
                if (cp_worker_cancelled(job)) {
                    result->status = CP_WORK_CANCELLED;
                    break;
                }
                ssize_t n = write(fd, payload + done, packet.b_len - done);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) {
                    worker_error(result, "write", strerror(errno ? errno : EIO));
                    break;
                }
                done += (size_t)n;
            }
            if (close(fd) != 0 && result->status == CP_WORK_OK)
                worker_error(result, "write", strerror(errno));
            if (result->status == CP_WORK_OK) result->code = 1;
        }
    } else if (operation == CP_IO_FS_EXISTS ||
               operation == CP_IO_FS_IS_FILE ||
               operation == CP_IO_FS_IS_DIR ||
               operation == CP_IO_FS_SIZE ||
               operation == CP_IO_FS_MTIME) {
        struct stat st;
        if (stat(path, &st) != 0) {
            if (operation == CP_IO_FS_EXISTS ||
                operation == CP_IO_FS_IS_FILE ||
                operation == CP_IO_FS_IS_DIR) {
                result->code = 0;
            } else {
                worker_error(result, "stat", strerror(errno));
            }
        } else if (operation == CP_IO_FS_EXISTS) {
            result->code = 1;
        } else if (operation == CP_IO_FS_IS_FILE) {
            result->code = S_ISREG(st.st_mode);
        } else if (operation == CP_IO_FS_IS_DIR) {
            result->code = S_ISDIR(st.st_mode);
        } else if (operation == CP_IO_FS_SIZE) {
            if (!S_ISREG(st.st_mode)) {
                worker_error(result, "size", "not a regular file");
            } else if (st.st_size < 0 || (int64_t)st.st_size > INT32_MAX) {
                worker_error(result, "size", "file is too large");
            } else {
                result->code = (int64_t)st.st_size;
            }
        } else if ((int64_t)st.st_mtime > INT32_MAX ||
                   (int64_t)st.st_mtime < INT32_MIN) {
            worker_error(result, "mtime", "timestamp is out of range");
        } else {
            result->code = (int64_t)st.st_mtime;
        }
    } else if (operation == CP_IO_FS_MKDIR) {
        if (mkdir(path, 0777) == 0) {
            result->code = 1;
        } else if (errno == EEXIST) {
            struct stat st;
            if (stat(path, &st) == 0 && S_ISDIR(st.st_mode))
                result->code = 1;
            else
                worker_error(result, "mkdir", strerror(errno));
        } else {
            worker_error(result, "mkdir", strerror(errno));
        }
    } else if (operation == CP_IO_FS_REMOVE) {
        if (remove(path) != 0)
            worker_error(result, "remove", strerror(errno));
        else
            result->code = 1;
    } else if (operation == CP_IO_FS_RENAME) {
        if (packet.b_len && memchr(payload, 0, packet.b_len)) {
            worker_error(result, "rename", "invalid destination path");
        } else {
            char *to = malloc(packet.b_len + 1);
            if (!to) {
                worker_error(result, "rename", "out of memory");
            } else {
                memcpy(to, payload, packet.b_len);
                to[packet.b_len] = '\0';
                if (rename(path, to) != 0)
                    worker_error(result, "rename", strerror(errno));
                else
                    result->code = 1;
                free(to);
            }
        }
    } else if (operation == CP_IO_FS_LIST) {
        DIR *dir = opendir(path);
        if (!dir) {
            worker_error(result, "list", strerror(errno));
        } else if (!fd_set_cloexec(dirfd(dir))) {
            int saved = errno;
            closedir(dir);
            worker_error(result, "list", strerror(saved));
        } else {
            ByteBuffer names = {0};
            int failed = 0;
            errno = 0;
            struct dirent *entry;
            while ((entry = readdir(dir)) != NULL) {
                if (strcmp(entry->d_name, ".") == 0 ||
                    strcmp(entry->d_name, "..") == 0)
                    continue;
                size_t len = strlen(entry->d_name);
                if (!buffer_append(&names, entry->d_name, len, IO_PACKET_MAX) ||
                    !buffer_append(&names, "\0", 1, IO_PACKET_MAX)) {
                    failed = 1;
                    break;
                }
            }
            int saved = errno;
            closedir(dir);
            if (failed) {
                free(names.data);
                worker_error(result, "list", "directory listing is too large");
            } else if (saved) {
                free(names.data);
                worker_error(result, "list", strerror(saved));
            } else {
                result->data = names.data;
                result->data_len = names.len;
            }
        }
    } else if (operation == CP_IO_FS_REALPATH) {
        char *resolved = realpath(path, NULL);
        if (!resolved) {
            worker_error(result, "realpath", strerror(errno));
        } else {
            result->data = (unsigned char *)resolved;
            result->data_len = strlen(resolved);
            result->code = 1;
        }
    } else if (operation == CP_IO_FS_IS_SYMLINK) {
        struct stat st;
        if (lstat(path, &st) != 0)
            result->code = 0;
        else
            result->code = S_ISLNK(st.st_mode);
    } else if (operation == CP_IO_FS_STAT) {
        struct stat st;
        struct stat lst;
        if (stat(path, &st) != 0) {
            worker_error(result, "stat", strerror(errno));
        } else {
            CPIOStat *info = malloc(sizeof(*info));
            if (!info) {
                worker_error(result, "stat", "out of memory");
            } else {
                info->mode = (int64_t)st.st_mode;
                info->size = (int64_t)st.st_size;
                info->mtime = (int64_t)st.st_mtime;
                info->is_file = S_ISREG(st.st_mode);
                info->is_dir = S_ISDIR(st.st_mode);
                info->is_symlink = lstat(path, &lst) == 0 && S_ISLNK(lst.st_mode);
                result->data = (unsigned char *)info;
                result->data_len = sizeof(*info);
                result->code = 1;
            }
        }
    } else if (operation == CP_IO_FS_TRUNCATE) {
        if (truncate(path, (off_t)packet.x) != 0)
            worker_error(result, "truncate", strerror(errno));
        else
            result->code = 1;
    } else if (operation == CP_IO_FS_CHMOD) {
        if (chmod(path, (mode_t)packet.x) != 0)
            worker_error(result, "chmod", strerror(errno));
        else
            result->code = 1;
    } else if (operation == CP_IO_FS_WRITE_ATOMIC) {
        /* Ikuti symlink seperti fs.write: tulis ke target, bukan mengganti
         * symlink-nya. */
        char *target = realpath(path, NULL);
        if (!target) target = strdup(path);
        if (!target) {
            worker_error(result, "write_atomic", "out of memory");
        } else {
            static const char SUFFIX[] = ".cplus-tmp-XXXXXX";
            size_t tlen = strlen(target);
            char *tmp = malloc(tlen + sizeof(SUFFIX));
            if (!tmp) {
                worker_error(result, "write_atomic", "out of memory");
            } else {
                snprintf(tmp, tlen + sizeof(SUFFIX), "%s%s", target, SUFFIX);
                int fd = mkstemp(tmp);
                if (fd < 0) {
                    worker_error(result, "write_atomic", strerror(errno));
                } else {
                    struct stat st;
                    int have = stat(target, &st) == 0;
                    int failed = 0;
                    mode_t mode = have ? (st.st_mode & 0777)
                                       : (mode_t)(0666 & ~current_umask());
                    /* Tulis dulu sebagai 0600 dari mkstemp, baru pasang mode
                     * akhir supaya isi sementara tidak terbaca pihak lain. */
                    if (write_all_fd(fd, payload, packet.b_len) != 0) {
                        worker_error(result, "write_atomic", strerror(errno));
                        failed = 1;
                    }
                    if (!failed && fchmod(fd, mode) != 0) {
                        worker_error(result, "write_atomic", strerror(errno));
                        failed = 1;
                    }
                    if (!failed && have)
                        (void)fchown(fd, st.st_uid, st.st_gid);
                    if (!failed && fsync(fd) != 0) {
                        worker_error(result, "write_atomic", strerror(errno));
                        failed = 1;
                    }
                    if (close(fd) != 0 && !failed) {
                        worker_error(result, "write_atomic", strerror(errno));
                        failed = 1;
                    }
                    if (!failed && rename(tmp, target) != 0) {
                        worker_error(result, "write_atomic", strerror(errno));
                        failed = 1;
                    }
                    if (failed)
                        unlink(tmp);
                    else
                        result->code = 1;
                }
                free(tmp);
            }
            free(target);
        }
    } else {
        worker_error(result, "filesystem request", "unsupported operation");
    }
    if (result->status == CP_WORK_OK && cp_worker_timed_out(job))
        worker_error(result, "filesystem", "operation timed out");
    free(path);
}

static int timeout_expired(const struct timespec *started, int timeout_ms) {
    if (timeout_ms <= 0) return 0;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int64_t elapsed = (int64_t)(now.tv_sec - started->tv_sec) * 1000 +
                      (now.tv_nsec - started->tv_nsec) / 1000000;
    return elapsed >= timeout_ms;
}

static int shell_terminate(pid_t pid) {
    int a = kill(-pid, SIGKILL);
    int b = kill(pid, SIGKILL);
    return a == 0 || b == 0;
}

static int shell_spawn(const char *command, pid_t *pid,
                       const int outfd[2], const int errfd[2]) {
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    int rc = posix_spawn_file_actions_init(&actions);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    rc = posix_spawnattr_init(&attributes);
    if (rc != 0) {
        posix_spawn_file_actions_destroy(&actions);
        errno = rc;
        return -1;
    }
    if (outfd && errfd) {
        rc = posix_spawn_file_actions_adddup2(&actions, outfd[1], STDOUT_FILENO);
        if (rc == 0)
            rc = posix_spawn_file_actions_adddup2(&actions, errfd[1], STDERR_FILENO);
        if (rc == 0) rc = posix_spawn_file_actions_addclose(&actions, outfd[0]);
        if (rc == 0) rc = posix_spawn_file_actions_addclose(&actions, errfd[0]);
        if (rc == 0) rc = posix_spawn_file_actions_addclose(&actions, outfd[1]);
        if (rc == 0) rc = posix_spawn_file_actions_addclose(&actions, errfd[1]);
    }
    if (rc == 0)
        rc = posix_spawnattr_setpgroup(&attributes, 0);
    if (rc == 0)
        rc = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    if (rc == 0) {
        char *const argv[] = { (char *)"sh", (char *)"-c", (char *)command, NULL };
        rc = posix_spawn(pid, "/bin/sh", &actions, &attributes, argv, environ);
    }
    posix_spawnattr_destroy(&attributes);
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    return 0;
}

static int drain_pipe(struct pollfd *fd, ByteBuffer *buffer) {
    if (fd->fd < 0 ||
        !(fd->revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)))
        return 0;
    unsigned char chunk[IO_CHUNK];
    ssize_t n = read(fd->fd, chunk, sizeof(chunk));
    if (n > 0) return buffer_append(buffer, chunk, (size_t)n, IO_MAX_SHELL) ? 0 : -1;
    if (n == 0 || (n < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK)) {
        close(fd->fd);
        fd->fd = -1;
    }
    return 0;
}

static void shell_which_worker(const unsigned char *name_bytes, size_t name_len,
                               const unsigned char *path_bytes, size_t path_len,
                               CPWorkerResult *result) {
    if ((name_len && memchr(name_bytes, 0, name_len)) ||
        (path_len && memchr(path_bytes, 0, path_len))) {
        worker_error(result, "shell.which", "invalid byte request");
        return;
    }
    if (!name_len) return;
    char *name = malloc(name_len + 1);
    char *path = malloc(path_len + 1);
    if (!name || !path) {
        free(name);
        free(path);
        worker_error(result, "shell.which", "out of memory");
        return;
    }
    memcpy(name, name_bytes, name_len);
    name[name_len] = '\0';
    memcpy(path, path_bytes, path_len);
    path[path_len] = '\0';

    if (strchr(name, '/')) {
        if (access(name, X_OK) == 0) {
            result->data = (unsigned char *)name;
            result->data_len = name_len;
            result->code = 1;
            name = NULL;
        }
    } else {
        const char *part = path;
        for (;;) {
            const char *separator = strchr(part, ':');
            size_t dir_len = separator ? (size_t)(separator - part) : strlen(part);
            size_t candidate_len = (dir_len ? dir_len + 1 : 0) + name_len;
            char *candidate = malloc(candidate_len + 1);
            if (!candidate) {
                worker_error(result, "shell.which", "out of memory");
                break;
            }
            if (dir_len) {
                memcpy(candidate, part, dir_len);
                candidate[dir_len] = '/';
                memcpy(candidate + dir_len + 1, name, name_len);
            } else {
                memcpy(candidate, name, name_len);
            }
            candidate[candidate_len] = '\0';
            if (access(candidate, X_OK) == 0) {
                result->data = (unsigned char *)candidate;
                result->data_len = candidate_len;
                result->code = 1;
                break;
            }
            free(candidate);
            if (!separator) break;
            part = separator + 1;
        }
    }
    free(name);
    free(path);
}

static void shell_worker(CPWorkerJob *job, const unsigned char *input,
                         size_t input_len, CPWorkerResult *result) {
    IOPacket packet;
    const unsigned char *command_bytes, *unused;
    if (!packet_decode(input, input_len, &packet, &command_bytes, &unused) ||
        memchr(command_bytes, 0, packet.a_len)) {
        worker_error(result, "shell", "invalid command bytes");
        return;
    }
    CPIOOperation operation = (CPIOOperation)packet.operation;
    if (operation == CP_IO_SHELL_WHICH) {
        shell_which_worker(command_bytes, packet.a_len, unused,
                           packet.b_len, result);
        return;
    }
    char *command = malloc(packet.a_len + 1);
    if (!command) {
        worker_error(result, "shell", "out of memory");
        return;
    }
    memcpy(command, command_bytes, packet.a_len);
    command[packet.a_len] = '\0';
    int timeout_ms = cp_worker_remaining_timeout_ms(job);
    if (timeout_ms < 0) {
        worker_error(result, "shell", "operation timed out");
        free(command);
        return;
    }
    struct timespec started;
    clock_gettime(CLOCK_MONOTONIC, &started);

    if (operation == CP_IO_SHELL_EXEC) {
        pid_t pid;
        if (shell_spawn(command, &pid, NULL, NULL) != 0) {
            worker_error(result, "shell.exec", strerror(errno));
            free(command);
            return;
        }
        int status = 0, cancelled = 0, timed_out = 0;
        for (;;) {
            pid_t waited = waitpid(pid, &status, WNOHANG);
            if (waited == pid) break;
            if (waited < 0 && errno != EINTR) {
                worker_error(result, "shell.exec", strerror(errno));
                break;
            }
            cancelled = cp_worker_cancelled(job);
            timed_out = timeout_expired(&started, timeout_ms);
            if (cancelled || timed_out) {
                shell_terminate(pid);
                while (waitpid(pid, &status, 0) < 0 && errno == EINTR) { }
                break;
            }
            struct timespec pause = { .tv_sec = 0, .tv_nsec = IO_POLL_SLICE_MS * 1000000L };
            nanosleep(&pause, NULL);
        }
        if (cancelled) result->status = CP_WORK_CANCELLED;
        else if (timed_out) worker_error(result, "shell.exec", "operation timed out");
        else if (result->status == CP_WORK_OK) {
            if (WIFEXITED(status)) result->code = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) result->code = 128 + WTERMSIG(status);
        }
    } else if (operation == CP_IO_SHELL_RUN) {
        int outfd[2], errfd[2];
        if (make_cloexec_pipe(outfd) != 0) {
            worker_error(result, "shell.run", strerror(errno));
            free(command);
            return;
        }
        if (make_cloexec_pipe(errfd) != 0) {
            int saved = errno;
            close(outfd[0]); close(outfd[1]);
            worker_error(result, "shell.run", strerror(saved));
            free(command);
            return;
        }
        pid_t pid;
        if (shell_spawn(command, &pid, outfd, errfd) != 0) {
            int saved = errno;
            close(outfd[0]); close(outfd[1]);
            close(errfd[0]); close(errfd[1]);
            worker_error(result, "shell.run", strerror(saved));
            free(command);
            return;
        }
        close(outfd[1]); close(errfd[1]);
        struct pollfd fds[2] = {
            { .fd = outfd[0], .events = POLLIN },
            { .fd = errfd[0], .events = POLLIN }
        };
        ByteBuffer out = {0}, err = {0};
        int open_count = 2, killed = 0, timed_out = 0, cancelled = 0;
        int too_big = 0, status = 0;
        while (open_count > 0) {
            cancelled = cp_worker_cancelled(job);
            timed_out = timeout_expired(&started, timeout_ms);
            if ((cancelled || timed_out || too_big) && !killed) {
                shell_terminate(pid);
                killed = 1;
            }
            int rc = poll(fds, 2, IO_POLL_SLICE_MS);
            if (rc < 0 && errno != EINTR) {
                shell_terminate(pid);
                killed = 1;
                worker_error(result, "shell.run", strerror(errno));
            }
            for (int i = 0; i < 2; i++) {
                if (fds[i].fd < 0) continue;
                int dr = drain_pipe(&fds[i], i == 0 ? &out : &err);
                if (dr < 0) {
                    too_big = 1;
                    if (!killed) {
                        shell_terminate(pid);
                        killed = 1;
                    }
                }
                if (fds[i].fd < 0) open_count--;
            }
        }
        for (int i = 0; i < 2; i++)
            if (fds[i].fd >= 0) close(fds[i].fd);

        pid_t waited;
        do {
            waited = waitpid(pid, &status, WNOHANG);
            if (waited == 0) {
                cancelled = cp_worker_cancelled(job);
                timed_out = timeout_expired(&started, timeout_ms);
                if ((cancelled || timed_out) && !killed) {
                    shell_terminate(pid);
                    killed = 1;
                }
                struct timespec pause = { .tv_sec = 0, .tv_nsec = IO_POLL_SLICE_MS * 1000000L };
                nanosleep(&pause, NULL);
            }
        } while (waited == 0 || (waited < 0 && errno == EINTR));
        cancelled = cancelled || cp_worker_cancelled(job);
        timed_out = timed_out || timeout_expired(&started, timeout_ms);
        if (cancelled) result->status = CP_WORK_CANCELLED;
        else if (timed_out) worker_error(result, "shell.run", "operation timed out");
        else if (too_big) worker_error(result, "shell.run", "output exceeded 16 MiB");
        else if (waited < 0) worker_error(result, "shell.run", strerror(errno));
        else {
            if (WIFEXITED(status)) result->code = WEXITSTATUS(status);
            else if (WIFSIGNALED(status)) result->code = 128 + WTERMSIG(status);
            result->data = out.data;
            result->data_len = out.len;
            result->aux = err.data;
            result->aux_len = err.len;
            out.data = err.data = NULL;
        }
        free(out.data);
        free(err.data);
    } else {
        worker_error(result, "shell", "unsupported operation");
    }
    free(command);
}

static void io_worker(CPWorkerJob *job, const unsigned char *input,
                      size_t input_len, CPWorkerResult *result) {
    IOPacket packet;
    const unsigned char *a, *b;
    if (!packet_decode(input, input_len, &packet, &a, &b)) {
        worker_error(result, "I/O request", "invalid byte packet");
        return;
    }
    CPIOOperation operation = (CPIOOperation)packet.operation;
    if (operation >= CP_IO_FS_READ && operation <= CP_IO_FS_WRITE_ATOMIC)
        fs_worker(job, input, input_len, result);
    else if (operation == CP_IO_SHELL_RUN || operation == CP_IO_SHELL_EXEC ||
             operation == CP_IO_SHELL_WHICH)
        shell_worker(job, input, input_len, result);
    else if (operation == CP_IO_HTTP_REQUEST)
        http_worker_request(job, a, packet.a_len, b, packet.b_len, result);
    else
        worker_error(result, "I/O request", "unsupported operation");
    (void)b;
}

CPIOJob *cp_io_submit(const CPIORequest *request) {
    if (!request || request->operation < CP_IO_FS_READ ||
        request->operation > CP_IO_HTTP_REQUEST ||
        request->operation_timeout_ms < 0 ||
        (request->a_len && !request->a) ||
        (request->b_len && !request->b))
        return NULL;
    if (request->a_len > IO_PACKET_MAX || request->b_len > IO_PACKET_MAX ||
        request->a_len > IO_PACKET_MAX - request->b_len ||
        sizeof(IOPacket) > IO_PACKET_MAX - request->a_len - request->b_len)
        return NULL;
    if (((request->operation >= CP_IO_FS_READ &&
          request->operation <= CP_IO_FS_WRITE_ATOMIC) ||
         request->operation == CP_IO_SHELL_RUN ||
         request->operation == CP_IO_SHELL_EXEC ||
         request->operation == CP_IO_SHELL_WHICH ||
         request->operation == CP_IO_HTTP_REQUEST) &&
        request->a_len && memchr(request->a, 0, request->a_len))
        return NULL;
    if (request->operation == CP_IO_HTTP_REQUEST && request->a_len == 0)
        return NULL;
    if (request->operation != CP_IO_FS_WRITE &&
        request->operation != CP_IO_FS_APPEND &&
        request->operation != CP_IO_FS_WRITE_ATOMIC &&
        request->operation != CP_IO_FS_RENAME &&
        request->operation != CP_IO_SHELL_WHICH &&
        request->operation != CP_IO_HTTP_REQUEST && request->b_len != 0)
        return NULL;
    if (request->operation == CP_IO_FS_READ_RANGE) {
        if (request->x < 0 || request->y < 0) return NULL;
    } else if (request->operation == CP_IO_FS_TRUNCATE) {
        if (request->x < 0 || request->y != 0) return NULL;
    } else if (request->operation == CP_IO_FS_CHMOD) {
        if (request->x < 0 || request->x > 07777 || request->y != 0) return NULL;
    } else if (request->operation != CP_IO_FS_WRITE &&
               request->operation != CP_IO_FS_APPEND &&
               (request->x || request->y)) {
        return NULL;
    }
    if (request->operation == CP_IO_FS_RENAME &&
        request->b_len && memchr(request->b, 0, request->b_len))
        return NULL;
    if (request->operation == CP_IO_SHELL_WHICH &&
        request->b_len && memchr(request->b, 0, request->b_len))
        return NULL;

    IOPacket packet = {
        .magic = IO_PACKET_MAGIC,
        .operation = (uint32_t)request->operation,
        .x = request->x,
        .y = request->y,
        .a_len = request->a_len,
        .b_len = request->b_len
    };
    size_t packet_len = sizeof(packet) + request->a_len + request->b_len;
    unsigned char *bytes = malloc(packet_len);
    if (!bytes) return NULL;
    memcpy(bytes, &packet, sizeof(packet));
    if (request->a_len)
        memcpy(bytes + sizeof(packet), request->a, request->a_len);
    if (request->b_len)
        memcpy(bytes + sizeof(packet) + request->a_len, request->b, request->b_len);
    CPIOJob *job = cp_worker_submit(io_worker, bytes, packet_len,
                                    request->operation_timeout_ms);
    free(bytes);
    return job;
}

int cp_io_wait(CPIOJob *job, int timeout_ms, CPIOResult *result) {
    return cp_worker_wait(job, timeout_ms, result);
}

void cp_io_cancel(CPIOJob *job) { cp_worker_cancel(job); }
void cp_io_release(CPIOJob *job) { cp_worker_release(job); }
void cp_io_result_clear(CPIOResult *result) { cp_worker_result_clear(result); }

int cp_io_execute(const CPIORequest *request, CPIOResult *result) {
    if (!result) return 0;
    memset(result, 0, sizeof(*result));
    CPIOJob *job = cp_io_submit(request);
    if (!job) return 0;
    int waited = cp_io_wait(job, -1, result);
    cp_io_release(job);
    if (waited != CP_WORK_WAIT_DONE) {
        cp_io_result_clear(result);
        return 0;
    }
    return 1;
}

void cp_io_shutdown(void) { cp_worker_shutdown(); }
