#define _POSIX_C_SOURCE 200809L
#include "inquirer_native.h"
#include "error.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define KEY_SIGNAL_COUNT 4
static const int KEY_SIGNALS[KEY_SIGNAL_COUNT] = {
    SIGTERM, SIGHUP, SIGQUIT, SIGTSTP
};
static volatile sig_atomic_t g_key_interrupted;

typedef struct {
    int fd;
    struct termios original;
    int raw;
    struct sigaction original_actions[KEY_SIGNAL_COUNT];
    int handlers_installed;
} KeyTerminal;

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void key_die(int line, const char *fn, const char *message) {
    cp_report("Error line %d: inquirer_native.%s() %s\n", line, fn, message);
    cp_abort();
}

static void key_signal_handler(int sig) {
    g_key_interrupted = sig;
}

static void key_terminal_cleanup(void *arg) {
    KeyTerminal *terminal = arg;
    if (!terminal) return;
    if (terminal->raw) {
        (void)tcsetattr(terminal->fd, TCSANOW, &terminal->original);
        terminal->raw = 0;
    }
    for (int i = terminal->handlers_installed - 1; i >= 0; i--)
        (void)sigaction(KEY_SIGNALS[i], &terminal->original_actions[i], NULL);
    terminal->handlers_installed = 0;
    g_key_interrupted = 0;
    if (terminal->fd >= 0) {
        close(terminal->fd);
        terminal->fd = -1;
    }
}

static void key_check_interrupted(int line, const char *fn, int cleanup_depth) {
    int sig = (int)g_key_interrupted;
    if (!sig) return;
    g_key_interrupted = 0;
    cp_cleanup_unwind(cleanup_depth);
    (void)raise(sig);
    key_die(line, fn, "was interrupted");
}

static void key_install_handlers(int line, const char *fn, KeyTerminal *terminal) {
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_handler = key_signal_handler;
    sigemptyset(&action.sa_mask);
    for (int i = 0; i < KEY_SIGNAL_COUNT; i++) {
        if (sigaction(KEY_SIGNALS[i], &action,
                      &terminal->original_actions[i]) != 0) {
            int saved = errno;
            char message[160];
            snprintf(message, sizeof message,
                     "could not install signal handler: %s", strerror(saved));
            key_die(line, fn, message);
        }
        terminal->handlers_installed++;
    }
}

/* 1 = byte, 0 = timeout, -1 = EOF, -2 = error (errno terisi). */
static int key_read_byte(KeyTerminal *terminal, int line, const char *fn,
                         int cleanup_depth, int timeout_ms, unsigned char *out) {
    struct pollfd pfd = { .fd = terminal->fd, .events = POLLIN };
    for (;;) {
        if (cp_sigint_pending()) cp_sigint_check();
        if (g_key_interrupted) key_check_interrupted(line, fn, cleanup_depth);
        int ready = poll(&pfd, 1, timeout_ms);
        if (ready < 0) {
            if (errno == EINTR) continue;
            return -2;
        }
        if (ready == 0) return 0;
        if (pfd.revents & POLLNVAL) {
            errno = EBADF;
            return -2;
        }
        if (pfd.revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = read(terminal->fd, out, 1);
            if (n == 1) return 1;
            if (n == 0) return -1;
            if (errno == EINTR) continue;
            return -2;
        }
    }
}

static Value key_name(const char *name) {
    return value_string(name, (int)strlen(name));
}

static Value decode_escape(KeyTerminal *terminal, int line, const char *fn,
                           int cleanup_depth) {
    unsigned char second = 0;
    int r = key_read_byte(terminal, line, fn, cleanup_depth, 60, &second);
    if (r != 1) return key_name("escape");
    if (second != '[' && second != 'O') return key_name("escape");

    unsigned char third = 0;
    r = key_read_byte(terminal, line, fn, cleanup_depth, 60, &third);
    if (r != 1) return key_name("escape");

    switch (third) {
        case 'A': return key_name("up");
        case 'B': return key_name("down");
        case 'C': return key_name("right");
        case 'D': return key_name("left");
        case 'H': return key_name("home");
        case 'F': return key_name("end");
        case 'Z': return key_name("shift_tab");
        default: break;
    }

    if (third >= '0' && third <= '9') {
        int value = 0;
        unsigned char c = third;
        int digits = 0;
        while (c >= '0' && c <= '9' && digits < 4) {
            value = value * 10 + (c - '0');
            digits++;
            r = key_read_byte(terminal, line, fn, cleanup_depth, 60, &c);
            if (r != 1) break;
        }
        /* Lewati parameter tambahan sampai terminator '~'. */
        while (r == 1 && c != '~' && (c == ';' || (c >= '0' && c <= '9')))
            r = key_read_byte(terminal, line, fn, cleanup_depth, 60, &c);
        if (r == 1 && c == '~') {
            switch (value) {
                case 1: case 7: return key_name("home");
                case 2: return key_name("insert");
                case 3: return key_name("delete");
                case 4: case 8: return key_name("end");
                case 5: return key_name("page_up");
                case 6: return key_name("page_down");
                default: break;
            }
        }
    }
    return key_name("escape");
}

static Value key_utf8(KeyTerminal *terminal, int line, const char *fn,
                      int cleanup_depth, unsigned char first) {
    char buf[4];
    int len = 1;
    buf[0] = (char)first;
    int need = 0;
    if ((first & 0xE0) == 0xC0) need = 1;
    else if ((first & 0xF0) == 0xE0) need = 2;
    else if ((first & 0xF8) == 0xF0) need = 3;
    for (int i = 0; i < need; i++) {
        unsigned char c = 0;
        if (key_read_byte(terminal, line, fn, cleanup_depth, 60, &c) != 1 ||
            (c & 0xC0) != 0x80)
            break;
        buf[len++] = (char)c;
    }
    return value_string(buf, len);
}

static Value read_key(int line) {
    const char *fn = "read_key";
    int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        int saved = errno;
        char message[192];
        snprintf(message, sizeof message,
                 "requires an interactive controlling terminal (/dev/tty): %s",
                 strerror(saved));
        key_die(line, fn, message);
    }

    KeyTerminal terminal = { .fd = fd };
    int cleanup_depth = cp_cleanup_depth();
    cp_cleanup_push(key_terminal_cleanup, &terminal);
    g_key_interrupted = 0;
    key_install_handlers(line, fn, &terminal);

    if (tcgetattr(fd, &terminal.original) != 0) {
        int saved = errno;
        char message[160];
        snprintf(message, sizeof message,
                 "could not read terminal settings: %s", strerror(saved));
        key_die(line, fn, message);
    }

    struct termios raw = terminal.original;
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO | IEXTEN);
    raw.c_iflag &= (tcflag_t)~(IXON | ICRNL);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &raw) != 0) {
        int saved = errno;
        char message[160];
        snprintf(message, sizeof message,
                 "could not enter raw terminal mode: %s", strerror(saved));
        key_die(line, fn, message);
    }
    terminal.raw = 1;

    unsigned char c = 0;
    for (;;) {
        int r = key_read_byte(&terminal, line, fn, cleanup_depth, 100, &c);
        if (r == 1) break;
        if (r == 0) continue;
        if (r == -1) {
            Value result = key_name("eof");
            cp_cleanup_pop(1);
            return result;
        }
        int saved = errno;
        char message[160];
        snprintf(message, sizeof message,
                 "terminal input failed: %s", strerror(saved));
        key_die(line, fn, message);
    }

    Value result;
    if (c == 0x1b) {
        result = decode_escape(&terminal, line, fn, cleanup_depth);
    } else if (c == '\r' || c == '\n') {
        result = key_name("enter");
    } else if (c == ' ') {
        result = key_name("space");
    } else if (c == '\t') {
        result = key_name("tab");
    } else if (c == 0x7f || c == 0x08) {
        result = key_name("backspace");
    } else if (c == 0x03) {
        result = key_name("ctrl_c");
    } else if (c == 0x04) {
        result = key_name("ctrl_d");
    } else if (c == 0x15) {
        result = key_name("ctrl_u");
    } else if (c >= 0x80) {
        result = key_utf8(&terminal, line, fn, cleanup_depth, c);
    } else {
        result = value_string((const char *)&c, 1);
    }
    cp_cleanup_pop(1);
    return result;
}

Value inquirer_native_call(int line, const char *fn, int fnlen,
                             Value *args, int argc) {
    int is_tty = fn_is(fn, fnlen, "is_tty");
    if (!is_tty && !fn_is(fn, fnlen, "read_key")) {
        cp_report("Error line %d: module 'inquirer_native' has no function '%.*s'\n",
                  line, fnlen, fn);
        cp_abort();
    }
    if (argc != 0) {
        cp_report("Error line %d: inquirer_native.%.*s() requires 0 argument(s)\n",
                  line, fnlen, fn);
        cp_abort();
    }
    (void)args;
    if (is_tty) return value_bool(isatty(STDOUT_FILENO) == 1);
    return read_key(line);
}
