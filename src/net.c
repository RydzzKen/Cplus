#define _POSIX_C_SOURCE 200809L
#include "net.h"
#include "context.h"
#include "coroutine.h"
#include "error.h"
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netdb.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <time.h>

#define NET_DEFAULT_READ 4096
#define NET_MAX_READ     (1024 * 1024)
#define NET_BACKLOG      16

/* Status operasi net terakhir (thread-local, seperti state evaluasi lain).
 * Nilai-nilai ini stabil untuk script; jangan diubah tanpa memperbarui
 * net.last_error(). */
enum {
    NET_OK = 0,
    NET_WOULD_BLOCK,
    NET_TIMEOUT,
    NET_CLOSED,
    NET_ERROR,
    NET_RESOLVE,
    NET_REFUSED
};

static CP_TLS int g_last_error = NET_OK;

static void net_error_set(int code) {
    g_last_error = code;
}

static const char *net_error_name(int code) {
    switch (code) {
        case NET_WOULD_BLOCK: return "would_block";
        case NET_TIMEOUT:     return "timeout";
        case NET_CLOSED:      return "closed";
        case NET_ERROR:       return "error";
        case NET_RESOLVE:     return "resolve_error";
        case NET_REFUSED:     return "connection_refused";
        default:              return "none";
    }
}

static int errno_is_would_block(int e) {
    return e == EAGAIN || e == EWOULDBLOCK;
}

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, fnlen) == 0;
}

static void need(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: net.%s() requires %d argument(s)\n", line, name, want);
        cp_abort();
    }
}

static void need_string(int line, const char *name, Value v, const char *what) {
    if (v.type != VAL_STRING) {
        cp_report("Error line %d: net.%s() requires %s to be a string\n", line, name, what);
        cp_abort();
    }
}

static void need_host(int line, const char *name, Value v, const char *what) {
    need_string(line, name, v, what);
    if (memchr(v.sval, '\0', (size_t)v.slen)) {
        cp_report("Error line %d: net.%s() %s must not contain NUL bytes\n",
                  line, name, what);
        cp_abort();
    }
}

static int need_int(int line, const char *name, Value v, const char *what) {
    if (v.type != VAL_NUMBER) {
        cp_report("Error line %d: net.%s() requires %s to be a number\n", line, name, what);
        cp_abort();
    }
    /* Parameter C di sini bertipe int; nilai 64-bit di luar rentang
     * ditolak, bukan dipotong diam-diam. */
    if (v.ival < INT_MIN || v.ival > INT_MAX) {
        cp_report("Error line %d: net.%s() requires %s between %d and %d, got %" PRId64 "\n",
                  line, name, what, INT_MIN, INT_MAX, v.ival);
        cp_abort();
    }
    return (int)v.ival;
}

static int need_fd(int line, const char *name, Value v) {
    int fd = need_int(line, name, v, "fd");
    if (fd < 0) {
        cp_report("Error line %d: net.%s() requires a valid fd, got %d\n", line, name, fd);
        cp_abort();
    }
    return fd;
}

static int need_port(int line, const char *name, Value v) {
    int port = need_int(line, name, v, "port");
    if (port < 0 || port > 65535) {
        cp_report("Error line %d: net.%s() requires a port between 0 and 65535, got %d\n",
                  line, name, port);
        cp_abort();
    }
    return port;
}

/* isi sockaddr untuk host/port; host NULL = semua interface.
 * socktype 0 membiarkan getaddrinfo memilih (dipakai bind/sendto yang
 * tipe socketnya sudah ditentukan fd). */
static int resolve_typed(const char *host, int port, int passive, int socktype,
                         struct addrinfo **out) {
    struct addrinfo hints;
    char portstr[16];
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = socktype;
    if (passive) hints.ai_flags = AI_PASSIVE;
    snprintf(portstr, sizeof portstr, "%d", port);
    return getaddrinfo(host, portstr, &hints, out);
}

static int resolve(const char *host, int port, int passive, struct addrinfo **out) {
    return resolve_typed(host, port, passive, SOCK_STREAM, out);
}

/* Tipe socket (SOCK_STREAM/SOCK_DGRAM) milik fd; dipakai supaya bind,
 * connect_fd, dan sendto menyelesaikan nama dengan tipe yang cocok. */
static int sock_type_of(int fd) {
    int type = SOCK_STREAM;
    socklen_t len = sizeof type;
    if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len) != 0) return SOCK_STREAM;
    return type;
}

/* "[host, port]" dari sockaddr; host string kosong bila family tak dikenal. */
static Value format_addr(const struct sockaddr *sa, socklen_t len) {
    char buf[INET6_ADDRSTRLEN];
    const char *host = "";
    int port = 0;
    buf[0] = '\0';
    if (sa && sa->sa_family == AF_INET && len >= sizeof(struct sockaddr_in)) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)sa;
        if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof buf)) host = buf;
        port = ntohs(sin->sin_port);
    } else if (sa && sa->sa_family == AF_INET6 && len >= sizeof(struct sockaddr_in6)) {
        const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)sa;
        if (inet_ntop(AF_INET6, &sin6->sin6_addr, buf, sizeof buf)) host = buf;
        port = ntohs(sin6->sin6_port);
    }
    Value arr = value_collection(VAL_ARRAY);
    value_array_push(&arr, value_string(host, (int)strlen(host)));
    value_array_push(&arr, value_number(port));
    return arr;
}

static Value do_listen(int line, Value *args, int argc) {
    if (argc != 1 && argc != 2) {
        cp_report("Error line %d: net.listen() requires 1 or 2 argument(s)\n", line);
        cp_abort();
    }
    int port = need_port(line, "listen", args[0]);
    const char *host = "127.0.0.1";
    if (argc == 2) {
        need_host(line, "listen", args[1], "host");
        host = args[1].sval;
    }
    const char *node = host;
    if (strcmp(host, "*") == 0 || strcmp(host, "0.0.0.0") == 0) node = NULL;

    struct addrinfo *res = NULL;
    int rc = resolve(node, port, 1, &res);
    if (rc != 0) {
        cp_report("Error line %d: net.listen() cannot resolve '%s': %s\n",
                  line, host, gai_strerror(rc));
        cp_abort();
    }

    int fd = -1;
    int saved = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) { saved = errno; continue; }
        int yes = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        if (bind(fd, ai->ai_addr, (socklen_t)ai->ai_addrlen) == 0 &&
            listen(fd, NET_BACKLOG) == 0)
            break;
        saved = errno;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);

    if (fd < 0) {
        cp_report("Error line %d: net.listen() failed on %s:%d: %s\n",
                  line, host, port, strerror(saved ? saved : EINVAL));
        cp_abort();
    }
    return value_number(fd);
}

static Value do_connect(int line, Value *args, int argc) {
    need(line, "connect", argc, 2);
    need_host(line, "connect", args[0], "host");
    int port = need_port(line, "connect", args[1]);

    struct addrinfo *res = NULL;
    int rc = resolve(args[0].sval, port, 0, &res);
    if (rc != 0) {
        cp_report("Error line %d: net.connect() cannot resolve '%s': %s\n",
                  line, args[0].sval, gai_strerror(rc));
        cp_abort();
    }

    int fd = -1;
    int saved = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) { saved = errno; continue; }
        do {
            rc = connect(fd, ai->ai_addr, (socklen_t)ai->ai_addrlen);
        } while (rc < 0 && errno == EINTR);
        if (rc == 0) break;
        saved = errno;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(res);

    if (fd < 0) {
        cp_report("Error line %d: net.connect() failed to %s:%d: %s\n",
                  line, args[0].sval, port, strerror(saved ? saved : EINVAL));
        cp_abort();
    }
    return value_number(fd);
}

static Value do_accept(int line, Value *args, int argc) {
    need(line, "accept", argc, 1);
    int server = need_fd(line, "accept", args[0]);
    net_error_set(NET_OK);

    for (;;) {
        int fd = accept(server, NULL, NULL);
        if (fd >= 0) return value_number(fd);
        if (errno == EINTR) continue;
        if (errno_is_would_block(errno)) {
            net_error_set(NET_WOULD_BLOCK);   /* fd non-blocking, belum ada koneksi */
            return value_nil();
        }
        cp_report("Error line %d: net.accept() failed: %s\n", line, strerror(errno));
        cp_abort();
    }
}

static Value do_set_nonblock(int line, Value *args, int argc) {
    if (argc != 1 && argc != 2) {
        cp_report("Error line %d: net.set_nonblock() requires 1 or 2 argument(s)\n", line);
        cp_abort();
    }
    int fd = need_fd(line, "set_nonblock", args[0]);
    int on = 1;
    if (argc == 2) on = need_int(line, "set_nonblock", args[1], "on");

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        cp_report("Error line %d: net.set_nonblock() failed: %s\n", line, strerror(errno));
        cp_abort();
    }
    int next = on ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
    if (fcntl(fd, F_SETFL, next) != 0) {
        cp_report("Error line %d: net.set_nonblock() failed: %s\n", line, strerror(errno));
        cp_abort();
    }
    return value_bool(next & O_NONBLOCK);
}

static Value do_is_nonblock(int line, Value *args, int argc) {
    need(line, "is_nonblock", argc, 1);
    int fd = need_fd(line, "is_nonblock", args[0]);
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        cp_report("Error line %d: net.is_nonblock() failed: %s\n", line, strerror(errno));
        cp_abort();
    }
    return value_bool(flags & O_NONBLOCK);
}

static Value do_last_error(int line, Value *args, int argc) {
    (void)args;
    need(line, "last_error", argc, 0);
    const char *name = net_error_name(g_last_error);
    return value_string(name, (int)strlen(name));
}

static Value do_port(int line, Value *args, int argc) {
    need(line, "port", argc, 1);
    int fd = need_fd(line, "port", args[0]);

    struct sockaddr_in addr;
    socklen_t len = sizeof addr;
    if (getsockname(fd, (struct sockaddr *)&addr, &len) != 0) {
        cp_report("Error line %d: net.port() failed: %s\n", line, strerror(errno));
        cp_abort();
    }
    return value_number(ntohs(addr.sin_port));
}

static Value do_read(int line, Value *args, int argc) {
    if (argc != 1 && argc != 2) {
        cp_report("Error line %d: net.read() requires 1 or 2 argument(s)\n", line);
        cp_abort();
    }
    int fd = need_fd(line, "read", args[0]);
    int max = NET_DEFAULT_READ;
    if (argc == 2) max = need_int(line, "read", args[1], "max");
    if (max < 1 || max > NET_MAX_READ) {
        cp_report("Error line %d: net.read() max must be between 1 and %d\n", line, NET_MAX_READ);
        cp_abort();
    }
    net_error_set(NET_OK);

    char *buf = malloc((size_t)max);
    if (!buf) {
        cp_report("Error line %d: net.read() out of memory\n", line);
        cp_abort();
    }
    ssize_t n;
    do {
        n = recv(fd, buf, (size_t)max, 0);
    } while (n < 0 && errno == EINTR);

    if (n == 0) {                 /* EOF: peer menutup koneksi */
        net_error_set(NET_CLOSED);
        free(buf);
        return value_nil();
    }
    if (n < 0) {
        if (errno_is_would_block(errno))
            net_error_set(NET_WOULD_BLOCK);   /* fd non-blocking, belum ada data */
        else
            net_error_set(NET_ERROR);
        free(buf);
        return value_nil();       /* perilaku lama: pemanggil menganggap koneksi selesai */
    }
    Value v = value_string(buf, (int)n);
    free(buf);
    return v;
}

static Value do_write(int line, Value *args, int argc) {
    need(line, "write", argc, 2);
    int fd = need_fd(line, "write", args[0]);
    need_string(line, "write", args[1], "data");
    net_error_set(NET_OK);

    const char *data = args[1].sval;
    int len = args[1].slen;
    int sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, (size_t)(len - sent), MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno_is_would_block(errno)) {
                net_error_set(NET_WOULD_BLOCK);
                /* Non-blocking: laporkan byte yang sudah terkirim agar
                 * pemanggil bisa memanggil write() lagi dengan sisanya. */
                return sent > 0 ? value_number(sent) : value_nil();
            }
            net_error_set(NET_ERROR);
            return value_nil();
        }
        if (n == 0) {
            net_error_set(NET_CLOSED);
            return value_nil();
        }
        sent += (int)n;
    }
    return value_number(sent);
}

static Value do_timeout(int line, Value *args, int argc) {
    need(line, "timeout", argc, 2);
    int fd = need_fd(line, "timeout", args[0]);
    int ms = need_int(line, "timeout", args[1], "ms");
    if (ms < 0) {
        cp_report("Error line %d: net.timeout() requires ms >= 0\n", line);
        cp_abort();
    }

    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) != 0 ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv) != 0) {
        cp_report("Error line %d: net.timeout() failed: %s\n", line, strerror(errno));
        cp_abort();
    }
    return value_bool(1);
}

static Value do_close(int line, Value *args, int argc) {
    need(line, "close", argc, 1);
    int fd = need_fd(line, "close", args[0]);
    close(fd);   /* double close bukan urusan modul ini */
    return value_bool(1);
}

/* ------------------------------------------------------------------ */
/* Primitif tingkat fd untuk facade `socket` (modul external).        */
/* Berbeda dari listen/connect lama: fd dibuat dan diatur pemanggil,  */
/* kegagalan operasi mengembalikan nil + last_error, bukan abort,     */
/* supaya script bisa menangani timeout/refused tanpa mati.           */
/* ------------------------------------------------------------------ */

/* net.socket(family, type) -> fd, atau nil bila socket() gagal */
static Value do_create_socket(int line, Value *args, int argc) {
    need(line, "socket", argc, 2);
    int family = need_int(line, "socket", args[0], "family");
    int type = need_int(line, "socket", args[1], "type");
    net_error_set(NET_OK);
    if (family != AF_INET) {
        cp_report("Error line %d: net.socket() only supports AF_INET (2), got %d\n",
                  line, family);
        cp_abort();
    }
    if (type != SOCK_STREAM && type != SOCK_DGRAM) {
        cp_report("Error line %d: net.socket() type must be SOCK_STREAM (1) or SOCK_DGRAM (2), got %d\n",
                  line, type);
        cp_abort();
    }
    int fd = socket(family, type, 0);
    if (fd < 0) {
        net_error_set(NET_ERROR);
        return value_nil();
    }
    return value_number(fd);
}

/* net.bind(fd, host, port) -> true, atau nil (resolve_error/error) */
static Value do_bind(int line, Value *args, int argc) {
    need(line, "bind", argc, 3);
    int fd = need_fd(line, "bind", args[0]);
    need_host(line, "bind", args[1], "host");
    int port = need_port(line, "bind", args[2]);
    net_error_set(NET_OK);

    const char *host = args[1].sval;
    const char *node = host;
    if (strcmp(host, "*") == 0 || strcmp(host, "0.0.0.0") == 0) node = NULL;

    struct addrinfo *res = NULL;
    int rc = resolve_typed(node, port, 1, sock_type_of(fd), &res);
    if (rc != 0) {
        net_error_set(NET_RESOLVE);
        return value_nil();
    }
    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
    int ok = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        if (bind(fd, ai->ai_addr, (socklen_t)ai->ai_addrlen) == 0) { ok = 1; break; }
    }
    freeaddrinfo(res);
    if (!ok) {
        net_error_set(NET_ERROR);
        return value_nil();
    }
    return value_bool(1);
}

/* net.listen_fd(fd [, backlog]) -> true, atau nil */
static Value do_listen_fd(int line, Value *args, int argc) {
    if (argc != 1 && argc != 2) {
        cp_report("Error line %d: net.listen_fd() requires 1 or 2 argument(s)\n", line);
        cp_abort();
    }
    int fd = need_fd(line, "listen_fd", args[0]);
    int backlog = 128;
    if (argc == 2) backlog = need_int(line, "listen_fd", args[1], "backlog");
    if (backlog < 0) {
        cp_report("Error line %d: net.listen_fd() backlog must be >= 0\n", line);
        cp_abort();
    }
    net_error_set(NET_OK);
    if (listen(fd, backlog) != 0) {
        net_error_set(NET_ERROR);
        return value_nil();
    }
    return value_bool(1);
}

/* Satu percobaan connect. timeout_ms -1 = blocking. Mengembalikan
 * 1 sukses, 0 gagal (*err_out terisi), -1 timeout. Bila timeout>=0 fd
 * dibuat non-blocking; pemanggil wajib mengembalikan flag fd semula. */
static int connect_one(int fd, const struct addrinfo *ai, int timeout_ms, int *err_out) {
    int rc;
    if (timeout_ms < 0) {
        do {
            rc = connect(fd, ai->ai_addr, (socklen_t)ai->ai_addrlen);
        } while (rc < 0 && errno == EINTR);
        if (rc == 0) return 1;
        *err_out = errno;
        return 0;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) { *err_out = errno; return 0; }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) { *err_out = errno; return 0; }
    do {
        rc = connect(fd, ai->ai_addr, (socklen_t)ai->ai_addrlen);
    } while (rc < 0 && errno == EINTR);
    if (rc == 0) return 1;
    if (errno != EINPROGRESS) { *err_out = errno; return 0; }
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = POLLOUT;
    pfd.revents = 0;
    int pr;
    do {
        pr = poll(&pfd, 1, timeout_ms);
    } while (pr < 0 && errno == EINTR);
    if (pr == 0) return -1;
    if (pr < 0) { *err_out = errno; return 0; }
    int soerr = 0;
    socklen_t soplen = sizeof soerr;
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &soplen) != 0) {
        *err_out = errno;
        return 0;
    }
    if (soerr != 0) { *err_out = soerr; return 0; }
    return 1;
}

static int remaining_ms(const struct timespec *start, int total_ms) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return total_ms;
    long elapsed = (long)(now.tv_sec - start->tv_sec) * 1000L +
                   (now.tv_nsec - start->tv_nsec) / 1000000L;
    long left = (long)total_ms - elapsed;
    return left <= 0 ? 0 : (int)left;
}

/* net.connect_fd(fd, host, port [, timeout_ms]) -> true, atau nil.
 * timeout_ms -1 (default) = blocking. Flag non-blocking fd dikembalikan
 * seperti semula sesudah percobaan dengan timeout. */
static Value do_connect_fd(int line, Value *args, int argc) {
    if (argc != 3 && argc != 4) {
        cp_report("Error line %d: net.connect_fd() requires 3 or 4 argument(s)\n", line);
        cp_abort();
    }
    int fd = need_fd(line, "connect_fd", args[0]);
    need_host(line, "connect_fd", args[1], "host");
    int port = need_port(line, "connect_fd", args[2]);
    int timeout = -1;
    if (argc == 4) timeout = need_int(line, "connect_fd", args[3], "timeout_ms");
    if (timeout < -1) {
        cp_report("Error line %d: net.connect_fd() timeout_ms must be >= -1\n", line);
        cp_abort();
    }
    net_error_set(NET_OK);

    struct addrinfo *res = NULL;
    int rc = resolve_typed(args[1].sval, port, 0, sock_type_of(fd), &res);
    if (rc != 0) {
        net_error_set(NET_RESOLVE);
        return value_nil();
    }

    int saved_flags = fcntl(fd, F_GETFL, 0);
    struct timespec start;
    memset(&start, 0, sizeof start);
    if (timeout >= 0) clock_gettime(CLOCK_MONOTONIC, &start);

    int ok = 0, timed_out = 0, saved_errno = 0;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        int attempt = timeout;
        if (attempt >= 0) {
            attempt = remaining_ms(&start, timeout);
            if (attempt <= 0) { timed_out = 1; break; }
        }
        int err = 0;
        int r = connect_one(fd, ai, attempt, &err);
        if (r > 0) { ok = 1; break; }
        if (r < 0) { timed_out = 1; break; }
        saved_errno = err;
    }
    freeaddrinfo(res);
    if (saved_flags >= 0) fcntl(fd, F_SETFL, saved_flags);

    if (ok) return value_bool(1);
    if (timed_out) net_error_set(NET_TIMEOUT);
    else if (saved_errno == ECONNREFUSED) net_error_set(NET_REFUSED);
    else net_error_set(NET_ERROR);
    return value_nil();
}

/* net.accept_addr(fd) -> [client_fd, [host, port]], atau nil bila
 * would_block (seperti net.accept, error keras tetap abort). */
static Value do_accept_addr(int line, Value *args, int argc) {
    need(line, "accept_addr", argc, 1);
    int server = need_fd(line, "accept_addr", args[0]);
    net_error_set(NET_OK);

    for (;;) {
        struct sockaddr_storage peer;
        socklen_t plen = sizeof peer;
        int cfd = accept(server, (struct sockaddr *)&peer, &plen);
        if (cfd >= 0) {
            Value out = value_collection(VAL_ARRAY);
            value_array_push(&out, value_number(cfd));
            value_array_push(&out, format_addr((struct sockaddr *)&peer, plen));
            return out;
        }
        if (errno == EINTR) continue;
        if (errno_is_would_block(errno)) {
            net_error_set(NET_WOULD_BLOCK);
            return value_nil();
        }
        cp_report("Error line %d: net.accept_addr() failed: %s\n", line, strerror(errno));
        cp_abort();
    }
}

/* net.sendto(fd, data, host, port) -> byte terkirim, atau nil */
static Value do_sendto(int line, Value *args, int argc) {
    need(line, "sendto", argc, 4);
    int fd = need_fd(line, "sendto", args[0]);
    need_string(line, "sendto", args[1], "data");
    need_host(line, "sendto", args[2], "host");
    int port = need_port(line, "sendto", args[3]);
    net_error_set(NET_OK);

    struct addrinfo *res = NULL;
    int rc = resolve_typed(args[2].sval, port, 0, sock_type_of(fd), &res);
    if (rc != 0) {
        net_error_set(NET_RESOLVE);
        return value_nil();
    }
    ssize_t n;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        do {
            n = sendto(fd, args[1].sval, (size_t)args[1].slen, MSG_NOSIGNAL,
                       ai->ai_addr, (socklen_t)ai->ai_addrlen);
        } while (n < 0 && errno == EINTR);
        if (n >= 0) break;
        if (!errno_is_would_block(errno)) break;
    }
    freeaddrinfo(res);
    if (n < 0) {
        net_error_set(errno_is_would_block(errno) ? NET_WOULD_BLOCK : NET_ERROR);
        return value_nil();
    }
    return value_number((int)n);
}

/* net.recvfrom(fd [, max]) -> [data, [host, port]], atau nil */
static Value do_recvfrom(int line, Value *args, int argc) {
    if (argc != 1 && argc != 2) {
        cp_report("Error line %d: net.recvfrom() requires 1 or 2 argument(s)\n", line);
        cp_abort();
    }
    int fd = need_fd(line, "recvfrom", args[0]);
    int max = NET_DEFAULT_READ;
    if (argc == 2) max = need_int(line, "recvfrom", args[1], "max");
    if (max < 1 || max > NET_MAX_READ) {
        cp_report("Error line %d: net.recvfrom() max must be between 1 and %d\n",
                  line, NET_MAX_READ);
        cp_abort();
    }
    net_error_set(NET_OK);

    char *buf = malloc((size_t)max);
    if (!buf) {
        cp_report("Error line %d: net.recvfrom() out of memory\n", line);
        cp_abort();
    }
    struct sockaddr_storage peer;
    socklen_t plen = sizeof peer;
    ssize_t n;
    do {
        plen = sizeof peer;
        n = recvfrom(fd, buf, (size_t)max, 0,
                     (struct sockaddr *)&peer, &plen);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        net_error_set(errno_is_would_block(errno) ? NET_WOULD_BLOCK : NET_ERROR);
        free(buf);
        return value_nil();
    }
    Value out = value_collection(VAL_ARRAY);
    value_array_push(&out, value_string(buf, (int)n));
    value_array_push(&out, format_addr((struct sockaddr *)&peer, plen));
    free(buf);
    return out;
}

/* net.getsockname(fd) / net.getpeername(fd) -> [host, port], atau nil */
static Value do_sock_name(int line, Value *args, int argc, int peer, const char *name) {
    need(line, name, argc, 1);
    int fd = need_fd(line, name, args[0]);
    net_error_set(NET_OK);

    struct sockaddr_storage addr;
    socklen_t len = sizeof addr;
    int rc = peer ? getpeername(fd, (struct sockaddr *)&addr, &len)
                  : getsockname(fd, (struct sockaddr *)&addr, &len);
    if (rc != 0) {
        net_error_set(NET_ERROR);
        return value_nil();
    }
    return format_addr((struct sockaddr *)&addr, len);
}

/* net.shutdown(fd, how) -> true, atau nil. how: 0=RD, 1=WR, 2=RDWR. */
static Value do_shutdown_fd(int line, Value *args, int argc) {
    need(line, "shutdown", argc, 2);
    int fd = need_fd(line, "shutdown", args[0]);
    int how = need_int(line, "shutdown", args[1], "how");
    if (how < SHUT_RD || how > SHUT_RDWR) {
        cp_report("Error line %d: net.shutdown() how must be 0, 1, or 2\n", line);
        cp_abort();
    }
    net_error_set(NET_OK);
    if (shutdown(fd, how) != 0) {
        net_error_set(NET_ERROR);
        return value_nil();
    }
    return value_bool(1);
}

static int collect_fds(int line, const char *name, Value v, int *out,
                       const char *what) {
    if (v.type != VAL_ARRAY) {
        cp_report("Error line %d: net.%s() requires %s to be an array of fds\n",
                  line, name, what);
        cp_abort();
    }
    int n = value_collection_length(v);
    if (n > FD_SETSIZE) {
        cp_report("Error line %d: net.%s() accepts at most %d fds\n",
                  line, name, FD_SETSIZE);
        cp_abort();
    }
    for (int i = 0; i < n; i++) {
        Value *item = value_collection_at(v, i);
        if (!item || item->type != VAL_NUMBER) {
            cp_report("Error line %d: net.%s() %s must contain numbers\n",
                      line, name, what);
            cp_abort();
        }
        if (item->ival < 0 || item->ival >= FD_SETSIZE) {
            cp_report("Error line %d: net.%s() fd %" PRId64 " is out of range\n",
                      line, name, item->ival);
            cp_abort();
        }
        out[i] = (int)item->ival;
    }
    return n;
}

static void push_ready(Value *arr, const int *fds, int n, fd_set *set) {
    for (int i = 0; i < n; i++)
        if (FD_ISSET(fds[i], set))
            value_array_push(arr, value_number(fds[i]));
}

static Value do_select(int line, Value *args, int argc) {
    need(line, "select", argc, 3);
    net_error_set(NET_OK);
    int rfds[FD_SETSIZE], wfds[FD_SETSIZE];
    int rn = collect_fds(line, "select", args[0], rfds, "read_fds");
    int wn = collect_fds(line, "select", args[1], wfds, "write_fds");
    int timeout = need_int(line, "select", args[2], "timeout_ms");
    if (timeout < 0) {
        cp_report("Error line %d: net.select() requires timeout_ms >= 0\n", line);
        cp_abort();
    }

    fd_set rset, wset, eset;
    FD_ZERO(&rset);
    FD_ZERO(&wset);
    FD_ZERO(&eset);
    int maxfd = -1;
    for (int i = 0; i < rn; i++) {
        FD_SET(rfds[i], &rset);
        FD_SET(rfds[i], &eset);
        if (rfds[i] > maxfd) maxfd = rfds[i];
    }
    for (int i = 0; i < wn; i++) {
        FD_SET(wfds[i], &wset);
        FD_SET(wfds[i], &eset);
        if (wfds[i] > maxfd) maxfd = wfds[i];
    }

    struct timeval tv;
    tv.tv_sec = timeout / 1000;
    tv.tv_usec = (timeout % 1000) * 1000;
    int rc;
    /* Tunggu tanpa menahan run token: coroutine lain tetap bisa jalan selama
     * select menunggu, misalnya server yang melayani koneksi lain. Timeout 0
     * tidak benar-benar menunggu, jadi jangan memaksa context switch. */
    int blocking = timeout > 0;
    if (blocking) cp_co_block_begin();
    do {
        rc = select(maxfd + 1, &rset, &wset, &eset, &tv);
    } while (rc < 0 && errno == EINTR);
    if (blocking) cp_co_block_end();
    if (rc < 0) {
        cp_report("Error line %d: net.select() failed: %s\n", line, strerror(errno));
        cp_abort();
    }
    net_error_set(rc == 0 ? NET_TIMEOUT : NET_OK);

    Value out = value_collection(VAL_DICT);
    Value rarr = value_collection(VAL_ARRAY);
    Value warr = value_collection(VAL_ARRAY);
    Value earr = value_collection(VAL_ARRAY);
    if (rc > 0) {
        push_ready(&rarr, rfds, rn, &rset);
        push_ready(&warr, wfds, wn, &wset);
        for (int i = 0; i < rn; i++)
            if (FD_ISSET(rfds[i], &eset))
                value_array_push(&earr, value_number(rfds[i]));
        for (int i = 0; i < wn; i++)
            if (FD_ISSET(wfds[i], &eset))
                value_array_push(&earr, value_number(wfds[i]));
    }
    value_dict_set(&out, "read", 4, rarr);
    value_dict_set(&out, "write", 5, warr);
    value_dict_set(&out, "error", 5, earr);
    return out;
}

/* Seperti collect_fds(), tetapi tanpa batas FD_SETSIZE: poll(2) memakai array
 * dinamis sehingga fd bernomor besar tetap bisa dipakai. */
static int collect_fds_any(int line, const char *name, Value v, int **out,
                           const char *what) {
    *out = NULL;
    if (v.type != VAL_ARRAY) {
        cp_report("Error line %d: net.%s() requires %s to be an array of fds\n",
                  line, name, what);
        cp_abort();
    }
    int n = value_collection_length(v);
    if (n > 0) {
        *out = malloc(sizeof(int) * (size_t)n);
        if (!*out) {
            cp_report("Error line %d: net.%s() out of memory\n", line, name);
            cp_abort();
        }
    }
    for (int i = 0; i < n; i++) {
        Value *item = value_collection_at(v, i);
        if (!item || item->type != VAL_NUMBER) {
            cp_report("Error line %d: net.%s() %s must contain numbers\n",
                      line, name, what);
            cp_abort();
        }
        if (item->ival < 0 || item->ival > INT_MAX) {
            cp_report("Error line %d: net.%s() fd %" PRId64 " is out of range\n",
                      line, name, item->ival);
            cp_abort();
        }
        (*out)[i] = (int)item->ival;
    }
    return n;
}

/* net.poll(read_fds, write_fds, timeout_ms)
 * Seperti net.select(), tetapi memakai poll(2): tidak terbatas FD_SETSIZE dan
 * bisa membedakan timeout lewat net.last_error(). timeout_ms -1 = tunggu terus.
 * Hasil: {"read": [...], "write": [...], "error": [...]}. */
static Value do_poll(int line, Value *args, int argc) {
    need(line, "poll", argc, 3);
    net_error_set(NET_OK);

    int *rfds = NULL, *wfds = NULL;
    int rn = collect_fds_any(line, "poll", args[0], &rfds, "read_fds");
    int wn = collect_fds_any(line, "poll", args[1], &wfds, "write_fds");
    int timeout = need_int(line, "poll", args[2], "timeout_ms");
    if (timeout < -1) {
        cp_report("Error line %d: net.poll() requires timeout_ms >= -1\n", line);
        cp_abort();
    }

    int total = rn + wn;
    struct pollfd *pfds = NULL;
    if (total > 0) {
        pfds = calloc((size_t)total, sizeof(struct pollfd));
        if (!pfds) {
            cp_report("Error line %d: net.poll() out of memory\n", line);
            cp_abort();
        }
    }
    for (int i = 0; i < rn; i++) {
        pfds[i].fd = rfds[i];
        pfds[i].events = POLLIN;
    }
    for (int i = 0; i < wn; i++) {
        pfds[rn + i].fd = wfds[i];
        pfds[rn + i].events = POLLOUT;
    }

    int rc;
    /* Sama seperti select: jangan menahan run token selama menunggu. */
    int blocking = timeout != 0;
    if (blocking) cp_co_block_begin();
    do {
        rc = poll(pfds, (nfds_t)total, timeout);
    } while (rc < 0 && errno == EINTR);
    if (blocking) cp_co_block_end();
    if (rc < 0) {
        free(rfds);
        free(wfds);
        free(pfds);
        cp_report("Error line %d: net.poll() failed: %s\n", line, strerror(errno));
        cp_abort();
    }
    net_error_set(rc == 0 ? NET_TIMEOUT : NET_OK);

    Value out = value_collection(VAL_DICT);
    Value rarr = value_collection(VAL_ARRAY);
    Value warr = value_collection(VAL_ARRAY);
    Value earr = value_collection(VAL_ARRAY);
    if (rc > 0) {
        for (int i = 0; i < rn; i++)
            if (pfds[i].revents & POLLIN)
                value_array_push(&rarr, value_number(rfds[i]));
        for (int i = 0; i < wn; i++)
            if (pfds[rn + i].revents & POLLOUT)
                value_array_push(&warr, value_number(wfds[i]));
        for (int i = 0; i < rn; i++)
            if (pfds[i].revents & (POLLERR | POLLHUP | POLLNVAL))
                value_array_push(&earr, value_number(rfds[i]));
        for (int i = 0; i < wn; i++)
            if (pfds[rn + i].revents & (POLLERR | POLLHUP | POLLNVAL))
                value_array_push(&earr, value_number(wfds[i]));
    }
    free(rfds);
    free(wfds);
    free(pfds);

    value_dict_set(&out, "read", 4, rarr);
    value_dict_set(&out, "write", 5, warr);
    value_dict_set(&out, "error", 5, earr);
    return out;
}

Value net_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "listen"))  return do_listen(line, args, argc);
    if (fn_is(fn, fnlen, "connect")) return do_connect(line, args, argc);
    if (fn_is(fn, fnlen, "accept"))  return do_accept(line, args, argc);
    if (fn_is(fn, fnlen, "port"))    return do_port(line, args, argc);
    if (fn_is(fn, fnlen, "read"))    return do_read(line, args, argc);
    if (fn_is(fn, fnlen, "write"))   return do_write(line, args, argc);
    if (fn_is(fn, fnlen, "timeout")) return do_timeout(line, args, argc);
    if (fn_is(fn, fnlen, "close"))   return do_close(line, args, argc);
    if (fn_is(fn, fnlen, "select"))  return do_select(line, args, argc);
    if (fn_is(fn, fnlen, "poll"))    return do_poll(line, args, argc);
    if (fn_is(fn, fnlen, "set_nonblock")) return do_set_nonblock(line, args, argc);
    if (fn_is(fn, fnlen, "is_nonblock"))  return do_is_nonblock(line, args, argc);
    if (fn_is(fn, fnlen, "last_error"))   return do_last_error(line, args, argc);
    /* Primitif tingkat fd untuk facade `socket` external. */
    if (fn_is(fn, fnlen, "socket"))      return do_create_socket(line, args, argc);
    if (fn_is(fn, fnlen, "bind"))        return do_bind(line, args, argc);
    if (fn_is(fn, fnlen, "listen_fd"))   return do_listen_fd(line, args, argc);
    if (fn_is(fn, fnlen, "connect_fd"))  return do_connect_fd(line, args, argc);
    if (fn_is(fn, fnlen, "accept_addr")) return do_accept_addr(line, args, argc);
    if (fn_is(fn, fnlen, "sendto"))      return do_sendto(line, args, argc);
    if (fn_is(fn, fnlen, "recvfrom"))    return do_recvfrom(line, args, argc);
    if (fn_is(fn, fnlen, "getsockname")) return do_sock_name(line, args, argc, 0, "getsockname");
    if (fn_is(fn, fnlen, "getpeername")) return do_sock_name(line, args, argc, 1, "getpeername");
    if (fn_is(fn, fnlen, "shutdown"))    return do_shutdown_fd(line, args, argc);

    cp_report("Error line %d: module 'net' has no function '%.*s'\n", line, fnlen, fn);
    cp_abort();
}
