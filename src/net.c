#define _POSIX_C_SOURCE 200809L
#include "net.h"
#include "error.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netdb.h>
#include <sys/time.h>

#define NET_DEFAULT_READ 4096
#define NET_MAX_READ     (1024 * 1024)
#define NET_BACKLOG      16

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
    return v.ival;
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

/* isi sockaddr untuk host/port; host NULL = semua interface */
static int resolve(const char *host, int port, int passive, struct addrinfo **out) {
    struct addrinfo hints;
    char portstr[16];
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (passive) hints.ai_flags = AI_PASSIVE;
    snprintf(portstr, sizeof portstr, "%d", port);
    return getaddrinfo(host, portstr, &hints, out);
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

    for (;;) {
        int fd = accept(server, NULL, NULL);
        if (fd >= 0) return value_number(fd);
        if (errno == EINTR) continue;
        cp_report("Error line %d: net.accept() failed: %s\n", line, strerror(errno));
        cp_abort();
    }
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

    char *buf = malloc((size_t)max);
    if (!buf) {
        cp_report("Error line %d: net.read() out of memory\n", line);
        cp_abort();
    }
    ssize_t n;
    do {
        n = recv(fd, buf, (size_t)max, 0);
    } while (n < 0 && errno == EINTR);

    if (n <= 0) {   /* EOF, timeout, atau error: pemanggil menganggap koneksi selesai */
        free(buf);
        return value_nil();
    }
    Value v = value_string(buf, (int)n);
    free(buf);
    return v;
}

static Value do_write(int line, Value *args, int argc) {
    need(line, "write", argc, 2);
    int fd = need_fd(line, "write", args[0]);
    need_string(line, "write", args[1], "data");

    const char *data = args[1].sval;
    int len = args[1].slen;
    int sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, data + sent, (size_t)(len - sent), MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return value_nil();
        }
        if (n == 0) return value_nil();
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
        int fd = item->ival;
        if (fd < 0 || fd >= FD_SETSIZE) {
            cp_report("Error line %d: net.%s() fd %d is out of range\n",
                      line, name, fd);
            cp_abort();
        }
        out[i] = fd;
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
    do {
        rc = select(maxfd + 1, &rset, &wset, &eset, &tv);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) {
        cp_report("Error line %d: net.select() failed: %s\n", line, strerror(errno));
        cp_abort();
    }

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

    cp_report("Error line %d: module 'net' has no function '%.*s'\n", line, fnlen, fn);
    cp_abort();
}
