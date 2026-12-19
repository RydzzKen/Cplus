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
#include <stdarg.h>

#ifdef HAVE_SSL
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>
#include <openssl/pem.h>
#include <openssl/bio.h>
#include <openssl/buffer.h>
#endif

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
    NET_REFUSED,
    NET_TLS,
    NET_TLS_VERIFY
};

static CP_TLS int g_last_error = NET_OK;
#ifdef HAVE_SSL
/* Detail terakhir dari OpenSSL (nama error, alasan verifikasi). String ini
 * hanya untuk diagnosa; nilai yang stabil ada di net.last_error(). */
static CP_TLS char g_tls_detail[512];
#endif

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
        case NET_TLS:         return "tls_error";
        case NET_TLS_VERIFY:  return "tls_verify";
        default:              return "none";
    }
}

#ifdef HAVE_SSL
/* Implementasi TLS ada di bagian bawah file; deklarasi ini dipakai operasi
 * read/write/close yang sudah ada lebih dulu. */
static int tls_active(int fd);
static Value tls_read_value(int line, int fd, int max);
static Value tls_write_value(int fd, const char *data, int len);
static void tls_release_fd(int fd, int shutdown_first);
#endif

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
    if (v.type != VAL_STRING && v.type != VAL_BYTES) {
        cp_report("Error line %d: net.%s() requires %s to be a string or bytes\n", line, name, what);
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
#ifdef HAVE_SSL
    if (tls_active(fd)) return tls_read_value(line, fd, max);
#endif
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
    Value v = value_bytes(buf, (int)n);
    free(buf);
    return v;
}

static Value do_write(int line, Value *args, int argc) {
    need(line, "write", argc, 2);
    int fd = need_fd(line, "write", args[0]);
    need_string(line, "write", args[1], "data");
#ifdef HAVE_SSL
    if (tls_active(fd))
        return tls_write_value(fd, args[1].sval, args[1].slen);
#endif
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
#ifdef HAVE_SSL
    tls_release_fd(fd, 1);
#endif
    close(fd);   /* double close bukan urusan modul ini */
    return value_bool(1);
}

/* ------------------------------------------------------------------ */
/* Primitif tingkat fd untuk facade `socket` (modul external).        */
/* Berbeda dari listen/connect lama: fd dibuat dan diatur pemanggil,  */
/* kegagalan operasi mengembalikan nil + last_error, bukan abort,     */
/* supaya script bisa menangani timeout/refused tanpa mati.           */
/* ------------------------------------------------------------------ */

/* net.socket(family, type [, protocol]) -> fd, atau nil bila socket() gagal.
 * type: SOCK_STREAM (1), SOCK_DGRAM (2), SOCK_RAW (3). */
static Value do_create_socket(int line, Value *args, int argc) {
    if (argc != 2 && argc != 3) {
        cp_report("Error line %d: net.socket() requires 2 or 3 argument(s)\n", line);
        cp_abort();
    }
    int family = need_int(line, "socket", args[0], "family");
    int type = need_int(line, "socket", args[1], "type");
    int protocol = 0;
    if (argc == 3) protocol = need_int(line, "socket", args[2], "protocol");
    net_error_set(NET_OK);
    if (family != AF_INET) {
        cp_report("Error line %d: net.socket() only supports AF_INET (2), got %d\n",
                  line, family);
        cp_abort();
    }
    if (type != SOCK_STREAM && type != SOCK_DGRAM && type != SOCK_RAW) {
        cp_report("Error line %d: net.socket() type must be SOCK_STREAM (1), "
                  "SOCK_DGRAM (2), or SOCK_RAW (3), got %d\n", line, type);
        cp_abort();
    }
    if (protocol < 0 || protocol > 255) {
        cp_report("Error line %d: net.socket() protocol must be between 0 and 255, got %d\n",
                  line, protocol);
        cp_abort();
    }
    int fd = socket(family, type, protocol);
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
    value_array_push(&out, value_bytes(buf, (int)n));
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

/* ------------------------------------------------------------------ */
#ifdef HAVE_SSL
/* TLS memakai OpenSSL libssl. Socket tetap diwakili fd yang sama: setelah
 * net.tls_wrap(fd) berhasil, net.read/net.write/net.close pada fd tersebut
 * otomatis memakai SSL. Pendaftaran handle bersifat thread-local, sama
 * seperti state evaluasi lain, dan dibebaskan oleh net.close. */

typedef struct TlsAlpnList {
    const unsigned char *data;
    unsigned int len;
} TlsAlpnList;

typedef struct NetTls {
    int fd;
    SSL *ssl;
    SSL_CTX *ctx;
    int handshake_done;
    int verified;
    int server;
    char *server_name;
    unsigned char *alpn_wire;
    TlsAlpnList *alpn_list;
    struct NetTls *next;
} NetTls;

static CP_TLS NetTls *g_tls = NULL;

static NetTls *tls_find(int fd) {
    for (NetTls *t = g_tls; t; t = t->next)
        if (t->fd == fd) return t;
    return NULL;
}

static int tls_active(int fd) {
    return tls_find(fd) != NULL;
}

static void tls_detail_clear(void) {
    g_tls_detail[0] = '\0';
}

static void tls_detail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_tls_detail, sizeof g_tls_detail, fmt, ap);
    va_end(ap);
}

/* Ambil error OpenSSL pertama; selalu bersihkan queue supaya error lama
 * tidak terbaca pada operasi berikutnya. */
static void tls_detail_openssl(const char *what) {
    unsigned long code = ERR_get_error();
    if (code) {
        char buf[256];
        ERR_error_string_n(code, buf, sizeof buf);
        tls_detail("%s: %s", what, buf);
    } else {
        tls_detail("%s", what);
    }
    ERR_clear_error();
}

static void tls_free_handle(NetTls *t) {
    if (!t) return;
    SSL_free(t->ssl);
    SSL_CTX_free(t->ctx);
    free(t->server_name);
    free(t->alpn_wire);
    free(t->alpn_list);
    free(t);
}

static NetTls *tls_detach(int fd) {
    NetTls **link = &g_tls;
    while (*link) {
        NetTls *t = *link;
        if (t->fd == fd) {
            *link = t->next;
            t->next = NULL;
            return t;
        }
        link = &t->next;
    }
    return NULL;
}

static void tls_release_fd(int fd, int shutdown_first) {
    NetTls *t = tls_detach(fd);
    if (!t) return;
    if (shutdown_first && t->handshake_done && t->ssl) {
        /* Kirim close_notify tanpa menunggu balasan peer dan tanpa bisa
         * menggantung pada socket blocking. */
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        ERR_clear_error();
        SSL_set_quiet_shutdown(t->ssl, 1);
        SSL_shutdown(t->ssl);
        if (flags >= 0) fcntl(fd, F_SETFL, flags);
        ERR_clear_error();
    }
    tls_free_handle(t);
}

static NetTls *tls_register(int line, int fd, SSL *ssl, SSL_CTX *ctx,
                            int server, const char *server_name) {
    NetTls *t = calloc(1, sizeof *t);
    if (!t) {
        cp_report("Error line %d: net: out of memory for TLS state\n", line);
        cp_abort();
    }
    t->fd = fd;
    t->ssl = ssl;
    t->ctx = ctx;
    t->server = server;
    if (server_name && *server_name) {
        size_t n = strlen(server_name);
        t->server_name = malloc(n + 1);
        if (!t->server_name) {
            free(t);
            cp_report("Error line %d: net: out of memory for TLS state\n", line);
            cp_abort();
        }
        memcpy(t->server_name, server_name, n + 1);
    }
    t->next = g_tls;
    g_tls = t;
    return t;
}

static int tls_is_ip(const char *name) {
    unsigned char buf[16];
    return inet_pton(AF_INET, name, buf) == 1 ||
           inet_pton(AF_INET6, name, buf) == 1;
}

typedef struct {
    int server;
    int verify;
    int timeout_ms;
    int min_version;
    int max_version;
    const char *server_name;
    const char *ca_file;
    const char *ca_path;
    const char *cert_file;
    const char *key_file;
    const char *ciphers;
    const char *ciphersuites;
    Value alpn;
    int has_alpn;
} TlsOptions;

static const char *const TLS_OPTION_NAMES[] = {
    "server", "verify", "server_name", "ca_file", "ca_path",
    "cert_file", "key_file", "min_version", "max_version",
    "ciphers", "ciphersuites", "alpn", "timeout"
};

static int tls_option_known(const char *key, int len) {
    for (size_t i = 0; i < sizeof TLS_OPTION_NAMES / sizeof TLS_OPTION_NAMES[0]; i++) {
        const char *name = TLS_OPTION_NAMES[i];
        if ((int)strlen(name) == len && strncmp(key, name, (size_t)len) == 0)
            return 1;
    }
    return 0;
}

static Value *tls_opt(Value *opts, const char *name) {
    return opts && opts->type == VAL_DICT
        ? value_dict_get(*opts, name, (int)strlen(name)) : NULL;
}

static const char *tls_opt_string(int line, const char *fn, Value *opts,
                                  const char *name) {
    Value *v = tls_opt(opts, name);
    if (!v) return NULL;
    if (v->type != VAL_STRING && v->type != VAL_BYTES) {
        cp_report("Error line %d: net.%s() option '%s' must be a string or bytes\n",
                  line, fn, name);
        cp_abort();
    }
    if (memchr(v->sval, '\0', (size_t)v->slen)) {
        cp_report("Error line %d: net.%s() option '%s' must not contain NUL bytes\n",
                  line, fn, name);
        cp_abort();
    }
    return v->sval;
}

static int tls_opt_bool(int line, const char *fn, Value *opts,
                        const char *name, int dflt) {
    Value *v = tls_opt(opts, name);
    if (!v) return dflt;
    if (v->type != VAL_BOOL) {
        cp_report("Error line %d: net.%s() option '%s' must be a boolean\n",
                  line, fn, name);
        cp_abort();
    }
    return v->ival != 0;
}

static int tls_opt_int(int line, const char *fn, Value *opts,
                       const char *name, int dflt) {
    Value *v = tls_opt(opts, name);
    if (!v) return dflt;
    if (v->type != VAL_NUMBER) {
        cp_report("Error line %d: net.%s() option '%s' must be a number\n",
                  line, fn, name);
        cp_abort();
    }
    if (v->ival < INT_MIN || v->ival > INT_MAX) {
        cp_report("Error line %d: net.%s() option '%s' is out of range\n",
                  line, fn, name);
        cp_abort();
    }
    return (int)v->ival;
}

static int tls_version_parse(int line, const char *fn, Value *opts,
                             const char *name) {
    const char *text = tls_opt_string(line, fn, opts, name);
    if (!text) return 0;
    if (strcmp(text, "tls1.0") == 0) return TLS1_VERSION;
    if (strcmp(text, "tls1.1") == 0) return TLS1_1_VERSION;
    if (strcmp(text, "tls1.2") == 0) return TLS1_2_VERSION;
#ifdef TLS1_3_VERSION
    if (strcmp(text, "tls1.3") == 0) return TLS1_3_VERSION;
#endif
    cp_report("Error line %d: net.%s() option '%s' must be "
              "\"tls1.0\", \"tls1.1\", \"tls1.2\", or \"tls1.3\"\n",
              line, fn, name);
    cp_abort();
    return 0;
}

static void tls_read_options(int line, const char *fn, Value *optsv,
                             int default_server, TlsOptions *o) {
    memset(o, 0, sizeof *o);
    o->server = default_server;
    o->verify = default_server ? 0 : 1;
    o->timeout_ms = -1;
    o->min_version = TLS1_2_VERSION;
    if (!optsv || optsv->type == VAL_NIL) return;
    if (optsv->type != VAL_DICT) {
        cp_report("Error line %d: net.%s() options must be a dictionary\n",
                  line, fn);
        cp_abort();
    }
    int n = value_collection_length(*optsv);
    for (int i = 0; i < n; i++) {
        const char *key = value_collection_key(*optsv, i);
        int klen = value_collection_key_length(*optsv, i);
        if (!tls_option_known(key, klen)) {
            cp_report("Error line %d: net.%s() has unknown option '%.*s'\n",
                      line, fn, klen, key);
            cp_abort();
        }
    }
    o->server = tls_opt_bool(line, fn, optsv, "server", o->server);
    o->verify = tls_opt_bool(line, fn, optsv, "verify", o->server ? 0 : 1);
    o->timeout_ms = tls_opt_int(line, fn, optsv, "timeout", o->timeout_ms);
    if (o->timeout_ms < -1) {
        cp_report("Error line %d: net.%s() option 'timeout' must be >= -1\n",
                  line, fn);
        cp_abort();
    }
    o->server_name = tls_opt_string(line, fn, optsv, "server_name");
    o->ca_file = tls_opt_string(line, fn, optsv, "ca_file");
    o->ca_path = tls_opt_string(line, fn, optsv, "ca_path");
    o->cert_file = tls_opt_string(line, fn, optsv, "cert_file");
    o->key_file = tls_opt_string(line, fn, optsv, "key_file");
    o->ciphers = tls_opt_string(line, fn, optsv, "ciphers");
    o->ciphersuites = tls_opt_string(line, fn, optsv, "ciphersuites");
    o->min_version = tls_version_parse(line, fn, optsv, "min_version");
    if (o->min_version == 0) o->min_version = TLS1_2_VERSION;
    o->max_version = tls_version_parse(line, fn, optsv, "max_version");
    Value *alpn = tls_opt(optsv, "alpn");
    if (alpn) {
        if (alpn->type != VAL_ARRAY) {
            cp_report("Error line %d: net.%s() option 'alpn' must be an array "
                      "of protocol names\n", line, fn);
            cp_abort();
        }
        int count = value_collection_length(*alpn);
        for (int i = 0; i < count; i++) {
            Value *item = value_collection_at(*alpn, i);
            if (!item || item->type != VAL_STRING || item->slen < 1 ||
                item->slen > 255 || memchr(item->sval, '\0', (size_t)item->slen)) {
                cp_report("Error line %d: net.%s() option 'alpn' must contain "
                          "non-empty strings of at most 255 bytes\n", line, fn);
                cp_abort();
            }
        }
        o->alpn = *alpn;
        o->has_alpn = 1;
    }
}

/* Protokol ALPN dalam format wire: satu byte panjang + nama. */
static unsigned char *tls_alpn_wire(Value alpn, unsigned int *out_len) {
    int count = value_collection_length(alpn);
    size_t total = 0;
    for (int i = 0; i < count; i++) {
        Value *item = value_collection_at(alpn, i);
        total += 1 + (size_t)item->slen;
    }
    unsigned char *buf = malloc(total ? total : 1);
    if (!buf) return NULL;
    size_t off = 0;
    for (int i = 0; i < count; i++) {
        Value *item = value_collection_at(alpn, i);
        buf[off++] = (unsigned char)item->slen;
        memcpy(buf + off, item->sval, (size_t)item->slen);
        off += (size_t)item->slen;
    }
    *out_len = (unsigned int)total;
    return buf;
}

static int tls_alpn_select_cb(SSL *ssl, const unsigned char **out,
                              unsigned char *outlen,
                              const unsigned char *in, unsigned int inlen,
                              void *arg) {
    (void)ssl;
    TlsAlpnList *list = arg;
    if (!list || !list->data || list->len == 0) return SSL_TLSEXT_ERR_NOACK;
    if (SSL_select_next_proto((unsigned char **)out, outlen,
                              list->data, list->len, in, inlen) ==
        OPENSSL_NPN_NEGOTIATED)
        return SSL_TLSEXT_ERR_OK;
    return SSL_TLSEXT_ERR_NOACK;
}

/* Bangun SSL_CTX sesuai opsi. Kegagalan runtime (file cert tidak ada,
 * cipher tidak dikenal) mengembalikan NULL dengan last_error/dL tls_detail;
 * kesalahan pemakaian sudah abort di tls_read_options. */
static SSL_CTX *tls_make_ctx(int line, const char *fn, const TlsOptions *o) {
    const SSL_METHOD *method = o->server ? TLS_server_method() : TLS_client_method();
    SSL_CTX *ctx = SSL_CTX_new(method);
    if (!ctx) {
        net_error_set(NET_TLS);
        tls_detail_openssl("cannot create TLS context");
        return NULL;
    }
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    SSL_CTX_set_options(ctx, SSL_OP_NO_COMPRESSION);
    if (o->min_version &&
        SSL_CTX_set_min_proto_version(ctx, o->min_version) != 1) {
        net_error_set(NET_TLS);
        tls_detail_openssl("cannot set minimum TLS version");
        SSL_CTX_free(ctx);
        return NULL;
    }
    if (o->max_version &&
        SSL_CTX_set_max_proto_version(ctx, o->max_version) != 1) {
        net_error_set(NET_TLS);
        tls_detail_openssl("cannot set maximum TLS version");
        SSL_CTX_free(ctx);
        return NULL;
    }
#else
    if (o->min_version >= TLS1_2_VERSION)
        SSL_CTX_set_options(ctx, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 |
                                 SSL_OP_NO_TLSv1 | SSL_OP_NO_TLSv1_1);
#endif
    if (o->ciphers &&
        SSL_CTX_set_cipher_list(ctx, o->ciphers) != 1) {
        net_error_set(NET_TLS);
        tls_detail_openssl("invalid cipher list");
        SSL_CTX_free(ctx);
        return NULL;
    }
#ifdef TLS1_3_VERSION
    if (o->ciphersuites &&
        SSL_CTX_set_ciphersuites(ctx, o->ciphersuites) != 1) {
        net_error_set(NET_TLS);
        tls_detail_openssl("invalid TLS 1.3 ciphersuites");
        SSL_CTX_free(ctx);
        return NULL;
    }
#endif

    if (o->ca_file || o->ca_path) {
        if (SSL_CTX_load_verify_locations(ctx, o->ca_file, o->ca_path) != 1) {
            net_error_set(NET_TLS);
            tls_detail_openssl("cannot load CA certificates");
            SSL_CTX_free(ctx);
            return NULL;
        }
    } else if (o->verify) {
        if (SSL_CTX_set_default_verify_paths(ctx) != 1) {
            net_error_set(NET_TLS);
            tls_detail_openssl("cannot load system CA certificates");
            SSL_CTX_free(ctx);
            return NULL;
        }
    }

    int mode = SSL_VERIFY_NONE;
    if (o->verify) {
        mode = SSL_VERIFY_PEER;
        if (o->server) mode |= SSL_VERIFY_FAIL_IF_NO_PEER_CERT;
    }
    SSL_CTX_set_verify(ctx, mode, NULL);

    if (o->cert_file) {
        if (SSL_CTX_use_certificate_chain_file(ctx, o->cert_file) != 1) {
            net_error_set(NET_TLS);
            tls_detail_openssl("cannot load certificate file");
            SSL_CTX_free(ctx);
            return NULL;
        }
    } else if (o->server) {
        cp_report("Error line %d: net.%s() server mode requires option "
                  "'cert_file'\n", line, fn);
        cp_abort();
    }
    if (o->key_file) {
        if (SSL_CTX_use_PrivateKey_file(ctx, o->key_file, SSL_FILETYPE_PEM) != 1) {
            net_error_set(NET_TLS);
            tls_detail_openssl("cannot load private key file");
            SSL_CTX_free(ctx);
            return NULL;
        }
    } else if (o->cert_file) {
        cp_report("Error line %d: net.%s() option 'cert_file' requires "
                  "'key_file'\n", line, fn);
        cp_abort();
    }
    if (o->cert_file && SSL_CTX_check_private_key(ctx) != 1) {
        net_error_set(NET_TLS);
        tls_detail_openssl("certificate and private key do not match");
        SSL_CTX_free(ctx);
        return NULL;
    }
    return ctx;
}

static void tls_set_verify_name(SSL *ssl, const char *name) {
    X509_VERIFY_PARAM *param = SSL_get0_param(ssl);
    if (!param) return;
    if (tls_is_ip(name))
        X509_VERIFY_PARAM_set1_ip_asc(param, name);
    else
        X509_VERIFY_PARAM_set1_host(param, name, 0);
}

/* Tunggu fd siap selama handshake non-blocking. timeout_ms -1 = tanpa batas;
 * run token dilepas selama poll menunggu. */
static int tls_wait(int fd, int want_write, int timeout_ms,
                    const struct timespec *start) {
    struct pollfd pfd;
    pfd.fd = fd;
    pfd.events = want_write ? POLLOUT : POLLIN;
    pfd.revents = 0;
    int wait_ms = timeout_ms < 0 ? -1 : remaining_ms(start, timeout_ms);
    if (timeout_ms >= 0 && wait_ms <= 0) {
        net_error_set(NET_TIMEOUT);
        tls_detail("TLS handshake timed out");
        return 0;
    }
    if (wait_ms != 0) cp_co_block_begin();
    int rc;
    do {
        rc = poll(&pfd, 1, wait_ms);
    } while (rc < 0 && errno == EINTR);
    if (wait_ms != 0) cp_co_block_end();
    if (rc < 0) {
        net_error_set(NET_TLS);
        tls_detail("TLS handshake poll failed: %s", strerror(errno));
        return 0;
    }
    if (rc == 0) {
        net_error_set(NET_TIMEOUT);
        tls_detail("TLS handshake timed out");
        return 0;
    }
    return 1;
}

/* Handshake selalu dijalankan dengan fd non-blocking sementara supaya
 * timeout dan pelepasan run token berlaku seragam; mode asli dipulihkan. */
static int tls_handshake(NetTls *t, int timeout_ms, int verify) {
    struct timespec start;
    clock_gettime(CLOCK_MONOTONIC, &start);

    int flags = fcntl(t->fd, F_GETFL, 0);
    if (flags >= 0) fcntl(t->fd, F_SETFL, flags | O_NONBLOCK);

    int ok = 0;
    for (;;) {
        ERR_clear_error();
        int rc = SSL_do_handshake(t->ssl);
        if (rc == 1) {
            long vr = SSL_get_verify_result(t->ssl);
            if (verify && vr != X509_V_OK) {
                net_error_set(NET_TLS_VERIFY);
                tls_detail("certificate verify failed: %s",
                           X509_verify_cert_error_string(vr));
                break;
            }
            ok = 1;
            break;
        }
        int err = SSL_get_error(t->ssl, rc);
        if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
            if (!tls_wait(t->fd, err == SSL_ERROR_WANT_WRITE, timeout_ms, &start))
                break;
            continue;
        }
        long vr = SSL_get_verify_result(t->ssl);
        if (vr != X509_V_OK) {
            net_error_set(NET_TLS_VERIFY);
            tls_detail("certificate verify failed: %s",
                       X509_verify_cert_error_string(vr));
        } else if (err == SSL_ERROR_SYSCALL && ERR_peek_error() == 0) {
            int saved = errno;
            net_error_set(saved ? NET_TLS : NET_CLOSED);
            tls_detail("TLS handshake failed: %s",
                       saved ? strerror(saved) : "connection closed by peer");
        } else {
            net_error_set(NET_TLS);
            tls_detail_openssl("TLS handshake failed");
        }
        break;
    }

    if (flags >= 0) fcntl(t->fd, F_SETFL, flags);
    if (!ok) return 0;
    t->handshake_done = 1;
    t->verified = verify && SSL_get_verify_result(t->ssl) == X509_V_OK;
    return 1;
}

static Value tls_wrap_fd(int line, const char *fn, int fd, const TlsOptions *o) {
    if (tls_find(fd)) {
        cp_report("Error line %d: net.%s() fd %d is already wrapped with TLS\n",
                  line, fn, fd);
        cp_abort();
    }
    net_error_set(NET_OK);
    tls_detail_clear();

    SSL_CTX *ctx = tls_make_ctx(line, fn, o);
    if (!ctx) return value_nil();

    unsigned char *alpn_wire = NULL;
    unsigned int alpn_len = 0;
    TlsAlpnList *alpn_list = NULL;
    if (o->has_alpn) {
        alpn_wire = tls_alpn_wire(o->alpn, &alpn_len);
        if (!alpn_wire) {
            SSL_CTX_free(ctx);
            cp_report("Error line %d: net.%s() out of memory for ALPN\n", line, fn);
            cp_abort();
        }
        if (o->server) {
            alpn_list = malloc(sizeof *alpn_list);
            if (!alpn_list) {
                free(alpn_wire);
                SSL_CTX_free(ctx);
                cp_report("Error line %d: net.%s() out of memory for ALPN\n",
                          line, fn);
                cp_abort();
            }
            alpn_list->data = alpn_wire;
            alpn_list->len = alpn_len;
        }
    }

    if (o->has_alpn) {
        if (o->server) {
            SSL_CTX_set_alpn_select_cb(ctx, tls_alpn_select_cb, alpn_list);
        } else if (SSL_CTX_set_alpn_protos(ctx, alpn_wire, alpn_len) != 0) {
            free(alpn_wire);
            free(alpn_list);
            SSL_CTX_free(ctx);
            net_error_set(NET_TLS);
            tls_detail("cannot set ALPN protocols");
            return value_nil();
        }
    }

    SSL *ssl = SSL_new(ctx);
    if (!ssl) {
        free(alpn_wire);
        free(alpn_list);
        SSL_CTX_free(ctx);
        net_error_set(NET_TLS);
        tls_detail_openssl("cannot create TLS session");
        return value_nil();
    }
    SSL_set_mode(ssl, SSL_MODE_ENABLE_PARTIAL_WRITE |
                      SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    if (SSL_set_fd(ssl, fd) != 1) {
        free(alpn_wire);
        free(alpn_list);
        SSL_free(ssl);
        SSL_CTX_free(ctx);
        net_error_set(NET_TLS);
        tls_detail_openssl("cannot attach TLS to socket");
        return value_nil();
    }

    NetTls *t = tls_register(line, fd, ssl, ctx, o->server, o->server_name);
    t->alpn_wire = alpn_wire;
    t->alpn_list = alpn_list;

    if (o->server) {
        SSL_set_accept_state(ssl);
    } else {
        SSL_set_connect_state(ssl);
        if (o->server_name && *o->server_name) {
            if (!tls_is_ip(o->server_name))
                SSL_set_tlsext_host_name(ssl, o->server_name);
            if (o->verify) tls_set_verify_name(ssl, o->server_name);
        }
    }

    if (!tls_handshake(t, o->timeout_ms, o->verify)) {
        tls_detach(fd);
        tls_free_handle(t);
        return value_nil();
    }
    return value_number(fd);
}

/* Koneksi TCP mentah untuk connect_tls; -1 + last_error, tanpa abort. */
static int tls_connect_raw(const char *host, int port) {
    struct addrinfo *res = NULL;
    int rc = resolve(host, port, 0, &res);
    if (rc != 0) {
        net_error_set(NET_RESOLVE);
        tls_detail("cannot resolve '%s': %s", host, gai_strerror(rc));
        return -1;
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
        net_error_set(saved == ECONNREFUSED ? NET_REFUSED : NET_ERROR);
        tls_detail("cannot connect to %s:%d: %s", host, port,
                   strerror(saved ? saved : EINVAL));
        return -1;
    }
    return fd;
}

static Value do_connect_tls(int line, Value *args, int argc) {
    if (argc != 2 && argc != 3) {
        cp_report("Error line %d: net.connect_tls() requires 2 or 3 argument(s)\n",
                  line);
        cp_abort();
    }
    need_host(line, "connect_tls", args[0], "host");
    int port = need_port(line, "connect_tls", args[1]);
    Value *optsv = argc == 3 ? &args[2] : NULL;
    TlsOptions o;
    tls_read_options(line, "connect_tls", optsv, 0, &o);
    if (o.server) {
        cp_report("Error line %d: net.connect_tls() is client-only; "
                  "use net.tls_wrap(..., {\"server\": true})\n", line);
        cp_abort();
    }
    const char *host = args[0].sval;
    int fd = tls_connect_raw(host, port);
    if (fd < 0) return value_nil();
    if (!o.server_name) o.server_name = host;
    Value wrapped = tls_wrap_fd(line, "connect_tls", fd, &o);
    if (wrapped.type == VAL_NIL) {
        close(fd);
        return value_nil();
    }
    return wrapped;
}

static Value do_tls_wrap(int line, Value *args, int argc) {
    if (argc != 1 && argc != 2) {
        cp_report("Error line %d: net.tls_wrap() requires 1 or 2 argument(s)\n",
                  line);
        cp_abort();
    }
    int fd = need_fd(line, "tls_wrap", args[0]);
    TlsOptions o;
    tls_read_options(line, "tls_wrap", argc == 2 ? &args[1] : NULL, 0, &o);
    return tls_wrap_fd(line, "tls_wrap", fd, &o);
}

static Value do_tls_accept(int line, Value *args, int argc) {
    if (argc != 1 && argc != 2) {
        cp_report("Error line %d: net.tls_accept() requires 1 or 2 argument(s)\n",
                  line);
        cp_abort();
    }
    int server = need_fd(line, "tls_accept", args[0]);
    TlsOptions o;
    tls_read_options(line, "tls_accept", argc == 2 ? &args[1] : NULL, 1, &o);
    if (!o.server) {
        cp_report("Error line %d: net.tls_accept() is server-only; "
                  "use net.tls_wrap() for clients\n", line);
        cp_abort();
    }
    net_error_set(NET_OK);
    tls_detail_clear();

    struct sockaddr_storage peer;
    socklen_t plen = sizeof peer;
    int cfd;
    for (;;) {
        plen = sizeof peer;
        cfd = accept(server, (struct sockaddr *)&peer, &plen);
        if (cfd >= 0) break;
        if (errno == EINTR) continue;
        if (errno_is_would_block(errno)) {
            net_error_set(NET_WOULD_BLOCK);
            return value_nil();
        }
        cp_report("Error line %d: net.tls_accept() failed: %s\n",
                  line, strerror(errno));
        cp_abort();
    }
    Value wrapped = tls_wrap_fd(line, "tls_accept", cfd, &o);
    if (wrapped.type == VAL_NIL) {
        close(cfd);
        return value_nil();
    }
    Value out = value_collection(VAL_ARRAY);
    value_array_push(&out, wrapped);
    value_array_push(&out, format_addr((struct sockaddr *)&peer, plen));
    return out;
}

static NetTls *tls_require(int line, const char *fn, int fd) {
    NetTls *t = tls_find(fd);
    if (!t) {
        cp_report("Error line %d: net.%s() fd %d is not a TLS socket\n",
                  line, fn, fd);
        cp_abort();
    }
    return t;
}

static Value tls_read_value(int line, int fd, int max) {
    NetTls *t = tls_find(fd);
    if (!t) {   /* dijaga pemanggil, tetapi aman untuk dipanggil langsung */
        net_error_set(NET_ERROR);
        return value_nil();
    }
    net_error_set(NET_OK);
    tls_detail_clear();

    char *buf = malloc((size_t)max);
    if (!buf) {
        cp_report("Error line %d: net.read() out of memory\n", line);
        cp_abort();
    }
    int flags = fcntl(fd, F_GETFL, 0);
    int blocking = flags < 0 || !(flags & O_NONBLOCK);
    ERR_clear_error();
    if (blocking) cp_co_block_begin();
    int n = SSL_read(t->ssl, buf, max);
    if (blocking) cp_co_block_end();
    if (n > 0) {
        Value v = value_bytes(buf, n);
        free(buf);
        return v;
    }
    int err = SSL_get_error(t->ssl, n);
    free(buf);
    if (err == SSL_ERROR_ZERO_RETURN) {
        net_error_set(NET_CLOSED);
        return value_nil();
    }
    if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
        if (blocking && (errno == EAGAIN || errno == EWOULDBLOCK))
            net_error_set(NET_TIMEOUT);
        else
            net_error_set(NET_WOULD_BLOCK);
        return value_nil();
    }
    if (err == SSL_ERROR_SYSCALL) {
        int saved = errno;
        if (n == 0) net_error_set(NET_CLOSED);
        else if (saved == EAGAIN || saved == EWOULDBLOCK)
            net_error_set(blocking ? NET_TIMEOUT : NET_WOULD_BLOCK);
        else
            net_error_set(NET_ERROR);
        tls_detail("TLS read failed: %s", saved ? strerror(saved) : "unexpected EOF");
        return value_nil();
    }
    net_error_set(NET_ERROR);
    tls_detail_openssl("TLS read failed");
    return value_nil();
}

static Value tls_write_value(int fd, const char *data, int len) {
    NetTls *t = tls_find(fd);
    if (!t) {
        net_error_set(NET_ERROR);
        return value_nil();
    }
    net_error_set(NET_OK);
    tls_detail_clear();

    int flags = fcntl(fd, F_GETFL, 0);
    int blocking = flags < 0 || !(flags & O_NONBLOCK);
    int sent = 0;
    while (sent < len) {
        ERR_clear_error();
        if (blocking) cp_co_block_begin();
        int n = SSL_write(t->ssl, data + sent, len - sent);
        if (blocking) cp_co_block_end();
        if (n > 0) {
            sent += n;
            continue;
        }
        int err = SSL_get_error(t->ssl, n);
        if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
            if (blocking && (errno == EAGAIN || errno == EWOULDBLOCK))
                net_error_set(NET_TIMEOUT);
            else
                net_error_set(NET_WOULD_BLOCK);
            return sent > 0 ? value_number(sent) : value_nil();
        }
        if (err == SSL_ERROR_ZERO_RETURN) {
            net_error_set(NET_CLOSED);
            return sent > 0 ? value_number(sent) : value_nil();
        }
        if (err == SSL_ERROR_SYSCALL) {
            int saved = errno;
            if (saved == EAGAIN || saved == EWOULDBLOCK)
                net_error_set(blocking ? NET_TIMEOUT : NET_WOULD_BLOCK);
            else
                net_error_set(NET_ERROR);
            tls_detail("TLS write failed: %s", saved ? strerror(saved) : "unexpected EOF");
        } else {
            net_error_set(NET_ERROR);
            tls_detail_openssl("TLS write failed");
        }
        return sent > 0 ? value_number(sent) : value_nil();
    }
    return value_number(sent);
}

static Value bio_string(BIO *bio) {
    BUF_MEM *mem = NULL;
    BIO_get_mem_ptr(bio, &mem);
    if (!mem || mem->length > (size_t)INT_MAX) return value_nil();
    return value_string(mem->data, (int)mem->length);
}

static int64_t tls_days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static int tls_time_unix(const ASN1_TIME *time, int64_t *out) {
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    struct tm tm;
    if (!time || ASN1_TIME_to_tm(time, &tm) != 1) return 0;
    int64_t days = tls_days_from_civil(tm.tm_year + 1900,
                                       (unsigned)(tm.tm_mon + 1),
                                       (unsigned)tm.tm_mday);
    *out = days * 86400 + tm.tm_hour * 3600 + tm.tm_min * 60 + tm.tm_sec;
    return 1;
#else
    (void)time;
    (void)out;
    return 0;
#endif
}

static Value tls_peer_cert_value(int line, int fd) {
    NetTls *t = tls_require(line, "tls_peer_cert", fd);
    net_error_set(NET_OK);
    tls_detail_clear();

    X509 *cert = SSL_get1_peer_certificate(t->ssl);
    if (!cert) {
        net_error_set(NET_ERROR);
        tls_detail("no peer certificate");
        return value_nil();
    }

    Value out = value_collection(VAL_DICT);

    char *subject = X509_NAME_oneline(X509_get_subject_name(cert), NULL, 0);
    if (subject) {
        value_dict_set(&out, "subject", 7, value_string(subject, (int)strlen(subject)));
        OPENSSL_free(subject);
    }
    char *issuer = X509_NAME_oneline(X509_get_issuer_name(cert), NULL, 0);
    if (issuer) {
        value_dict_set(&out, "issuer", 6, value_string(issuer, (int)strlen(issuer)));
        OPENSSL_free(issuer);
    }

    BIO *bio = BIO_new(BIO_s_mem());
    if (bio) {
        i2a_ASN1_INTEGER(bio, X509_get_serialNumber(cert));
        value_dict_set(&out, "serial", 6, bio_string(bio));
        BIO_free(bio);
    }

    value_dict_set(&out, "version", 7, value_number(X509_get_version(cert) + 1));

    if ((bio = BIO_new(BIO_s_mem())) != NULL) {
        ASN1_TIME_print(bio, X509_get0_notBefore(cert));
        value_dict_set(&out, "not_before", 10, bio_string(bio));
        BIO_free(bio);
    }
    if ((bio = BIO_new(BIO_s_mem())) != NULL) {
        ASN1_TIME_print(bio, X509_get0_notAfter(cert));
        value_dict_set(&out, "not_after", 9, bio_string(bio));
        BIO_free(bio);
    }
    int64_t unix_time = 0;
    if (tls_time_unix(X509_get0_notBefore(cert), &unix_time))
        value_dict_set(&out, "not_before_unix", 15, value_number(unix_time));
    if (tls_time_unix(X509_get0_notAfter(cert), &unix_time))
        value_dict_set(&out, "not_after_unix", 14, value_number(unix_time));

    unsigned char md[EVP_MAX_MD_SIZE];
    unsigned int mdlen = 0;
    if (X509_digest(cert, EVP_sha256(), md, &mdlen) == 1) {
        static const char HEX[] = "0123456789ABCDEF";
        char fp[EVP_MAX_MD_SIZE * 3];
        size_t off = 0;
        for (unsigned int i = 0; i < mdlen && off + 3 < sizeof fp; i++) {
            if (i) fp[off++] = ':';
            fp[off++] = HEX[md[i] >> 4];
            fp[off++] = HEX[md[i] & 15];
        }
        fp[off] = '\0';
        value_dict_set(&out, "fingerprint_sha256", 18,
                       value_string(fp, (int)off));
    }

    Value dns = value_collection(VAL_ARRAY);
    Value ips = value_collection(VAL_ARRAY);
    GENERAL_NAMES *names = X509_get_ext_d2i(cert, NID_subject_alt_name, NULL, NULL);
    if (names) {
        int count = sk_GENERAL_NAME_num(names);
        for (int i = 0; i < count; i++) {
            GENERAL_NAME *gn = sk_GENERAL_NAME_value(names, i);
            if (gn->type == GEN_DNS) {
                const unsigned char *p = ASN1_STRING_get0_data(gn->d.dNSName);
                int len = ASN1_STRING_length(gn->d.dNSName);
                if (p && len > 0 && !memchr(p, '\0', (size_t)len))
                    value_array_push(&dns, value_string((const char *)p, len));
            } else if (gn->type == GEN_IPADD) {
                const unsigned char *p = ASN1_STRING_get0_data(gn->d.iPAddress);
                int len = ASN1_STRING_length(gn->d.iPAddress);
                char buf[INET6_ADDRSTRLEN];
                const char *text = NULL;
                if (p && len == 4)
                    text = inet_ntop(AF_INET, p, buf, sizeof buf);
                else if (p && len == 16)
                    text = inet_ntop(AF_INET6, p, buf, sizeof buf);
                if (text)
                    value_array_push(&ips, value_string(text, (int)strlen(text)));
            }
        }
        GENERAL_NAMES_free(names);
    }
    value_dict_set(&out, "dns_names", 9, dns);
    value_dict_set(&out, "ip_addresses", 12, ips);

    if ((bio = BIO_new(BIO_s_mem())) != NULL) {
        if (PEM_write_bio_X509(bio, cert) == 1)
            value_dict_set(&out, "pem", 3, bio_string(bio));
        BIO_free(bio);
    }

    value_dict_set(&out, "verified", 8, value_bool(t->verified));
    X509_free(cert);
    return out;
}

static Value tls_info_value(int line, int fd) {
    NetTls *t = tls_require(line, "tls_info", fd);
    net_error_set(NET_OK);
    tls_detail_clear();

    Value out = value_collection(VAL_DICT);
    const char *protocol = SSL_get_version(t->ssl);
    const char *cipher = SSL_get_cipher_name(t->ssl);
    int bits = SSL_get_cipher_bits(t->ssl, NULL);
    if (protocol)
        value_dict_set(&out, "protocol", 8,
                       value_string(protocol, (int)strlen(protocol)));
    if (cipher)
        value_dict_set(&out, "cipher", 6,
                       value_string(cipher, (int)strlen(cipher)));
    value_dict_set(&out, "cipher_bits", 11, value_number(bits));
    value_dict_set(&out, "verified", 8, value_bool(t->verified));
    value_dict_set(&out, "server", 6, value_bool(t->server));
    value_dict_set(&out, "handshake_done", 14, value_bool(t->handshake_done));
    value_dict_set(&out, "session_reused", 14,
                   value_bool(SSL_session_reused(t->ssl)));

    const char *name = NULL;
    if (t->server)
        name = SSL_get_servername(t->ssl, TLSEXT_NAMETYPE_host_name);
    else
        name = t->server_name;
    if (name)
        value_dict_set(&out, "server_name", 11,
                       value_string(name, (int)strlen(name)));

    const unsigned char *alpn = NULL;
    unsigned int alpn_len = 0;
    SSL_get0_alpn_selected(t->ssl, &alpn, &alpn_len);
    if (alpn && alpn_len > 0)
        value_dict_set(&out, "alpn", 4,
                       value_string((const char *)alpn, (int)alpn_len));
    return out;
}

static Value do_tls_peer_cert(int line, Value *args, int argc) {
    need(line, "tls_peer_cert", argc, 1);
    return tls_peer_cert_value(line, need_fd(line, "tls_peer_cert", args[0]));
}

static Value do_tls_info(int line, Value *args, int argc) {
    need(line, "tls_info", argc, 1);
    return tls_info_value(line, need_fd(line, "tls_info", args[0]));
}

static Value do_tls_available(int line, Value *args, int argc) {
    (void)args;
    need(line, "tls_available", argc, 0);
    return value_bool(1);
}

static Value do_tls_last_error(int line, Value *args, int argc) {
    (void)args;
    need(line, "tls_last_error", argc, 0);
    return value_string(g_tls_detail, (int)strlen(g_tls_detail));
}
#else /* !HAVE_SSL */
static void tls_unavailable(int line, const char *fn) {
    cp_report("Error line %d: net.%s() is unavailable: this C+ was built "
              "without OpenSSL libssl support\n", line, fn);
    cp_abort();
}

static Value do_connect_tls(int line, Value *args, int argc) {
    (void)args; (void)argc;
    tls_unavailable(line, "connect_tls");
    return value_nil();
}
static Value do_tls_wrap(int line, Value *args, int argc) {
    (void)args; (void)argc;
    tls_unavailable(line, "tls_wrap");
    return value_nil();
}
static Value do_tls_accept(int line, Value *args, int argc) {
    (void)args; (void)argc;
    tls_unavailable(line, "tls_accept");
    return value_nil();
}
static Value do_tls_peer_cert(int line, Value *args, int argc) {
    (void)args; (void)argc;
    tls_unavailable(line, "tls_peer_cert");
    return value_nil();
}
static Value do_tls_info(int line, Value *args, int argc) {
    (void)args; (void)argc;
    tls_unavailable(line, "tls_info");
    return value_nil();
}
static Value do_tls_available(int line, Value *args, int argc) {
    (void)args;
    need(line, "tls_available", argc, 0);
    return value_bool(0);
}
static Value do_tls_last_error(int line, Value *args, int argc) {
    (void)args;
    need(line, "tls_last_error", argc, 0);
    return value_string("", 0);
}
#endif /* HAVE_SSL */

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
    /* TLS (butuh OpenSSL libssl saat build). */
    if (fn_is(fn, fnlen, "connect_tls"))  return do_connect_tls(line, args, argc);
    if (fn_is(fn, fnlen, "tls_wrap"))     return do_tls_wrap(line, args, argc);
    if (fn_is(fn, fnlen, "tls_accept"))   return do_tls_accept(line, args, argc);
    if (fn_is(fn, fnlen, "tls_peer_cert")) return do_tls_peer_cert(line, args, argc);
    if (fn_is(fn, fnlen, "tls_info"))     return do_tls_info(line, args, argc);
    if (fn_is(fn, fnlen, "tls_available")) return do_tls_available(line, args, argc);
    if (fn_is(fn, fnlen, "tls_last_error")) return do_tls_last_error(line, args, argc);

    cp_report("Error line %d: module 'net' has no function '%.*s'\n", line, fnlen, fn);
    cp_abort();
}
