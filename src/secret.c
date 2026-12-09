#define _POSIX_C_SOURCE 200809L
#include "secret.h"
#include "error.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define SECRET_MAX_INPUT (1024 * 1024)
#define SECRET_SIGNAL_COUNT 5

static const int SECRET_SIGNALS[SECRET_SIGNAL_COUNT] = {
    SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGTSTP
};
static volatile sig_atomic_t g_secret_interrupted;

typedef struct {
    int fd;
    struct termios original;
    int termios_changed;
    int prompt_started;
    struct sigaction original_actions[SECRET_SIGNAL_COUNT];
    int handlers_installed;
} SecretTerminal;

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} SecretInput;

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void secret_die(int line, const char *message) {
    cp_report("Error line %d: secret.read() %s\n", line, message);
    cp_abort();
}

static void secret_signal_handler(int sig) {
    g_secret_interrupted = sig;
}

static void secret_terminal_cleanup(void *arg) {
    SecretTerminal *terminal = arg;
    if (!terminal) return;

    if (terminal->termios_changed) {
        (void)tcsetattr(terminal->fd, TCSANOW, &terminal->original);
        terminal->termios_changed = 0;
    }
    if (terminal->prompt_started) {
        (void)write(terminal->fd, "\n", 1);
        terminal->prompt_started = 0;
    }
    for (int i = terminal->handlers_installed - 1; i >= 0; i--)
        (void)sigaction(SECRET_SIGNALS[i], &terminal->original_actions[i], NULL);
    terminal->handlers_installed = 0;
    g_secret_interrupted = 0;
    if (terminal->fd >= 0) {
        close(terminal->fd);
        terminal->fd = -1;
    }
}

static void secret_input_cleanup(void *arg) {
    SecretInput *input = arg;
    if (!input || !input->data) return;
    volatile unsigned char *p = (volatile unsigned char *)input->data;
    for (size_t i = 0; i < input->cap; i++) p[i] = 0;
    free(input->data);
    input->data = NULL;
    input->len = input->cap = 0;
}

static void secret_check_interrupted(int line, int cleanup_depth) {
    int sig = (int)g_secret_interrupted;
    if (!sig) return;

    cp_cleanup_unwind(cleanup_depth);
    (void)raise(sig);  /* Restore the caller's original signal behavior. */
    secret_die(line, "was interrupted");
}

static void secret_install_handlers(int line, SecretTerminal *terminal) {
    struct sigaction action;
    memset(&action, 0, sizeof action);
    action.sa_handler = secret_signal_handler;
    sigemptyset(&action.sa_mask);

    for (int i = 0; i < SECRET_SIGNAL_COUNT; i++) {
        if (sigaction(SECRET_SIGNALS[i], &action,
                      &terminal->original_actions[i]) != 0) {
            int saved = errno;
            char message[160];
            snprintf(message, sizeof message, "could not install signal handler: %s",
                     strerror(saved));
            secret_die(line, message);
        }
        terminal->handlers_installed++;
    }
}

static void secret_write_prompt(int line, SecretTerminal *terminal,
                                const char *prompt, int prompt_len,
                                int cleanup_depth) {
    terminal->prompt_started = 1;
    int written = 0;
    while (written < prompt_len) {
        ssize_t n = write(terminal->fd, prompt + written,
                          (size_t)(prompt_len - written));
        if (n < 0 && errno == EINTR) {
            secret_check_interrupted(line, cleanup_depth);
            continue;
        }
        if (n <= 0) {
            int saved = n < 0 ? errno : EIO;
            char message[160];
            snprintf(message, sizeof message, "could not write prompt: %s",
                     strerror(saved));
            secret_die(line, message);
        }
        written += (int)n;
    }
}

static void secret_append(int line, SecretInput *input, unsigned char c) {
    if (input->len >= SECRET_MAX_INPUT)
        secret_die(line, "input is too long (maximum 1048576 bytes)");
    if (input->len == input->cap) {
        size_t next = input->cap * 2;
        if (next > SECRET_MAX_INPUT) next = SECRET_MAX_INPUT;
        char *data = malloc(next);
        if (!data) secret_die(line, "out of memory");
        memcpy(data, input->data, input->len);
        volatile unsigned char *old = (volatile unsigned char *)input->data;
        for (size_t i = 0; i < input->cap; i++) old[i] = 0;
        free(input->data);
        input->data = data;
        input->cap = next;
    }
    input->data[input->len++] = (char)c;
}

Value secret_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (!fn_is(fn, fnlen, "read")) {
        cp_report("Error line %d: module 'secret' has no function '%.*s'\n",
                  line, fnlen, fn);
        cp_abort();
    }
    if (argc < 0 || argc > 1) {
        cp_report("Error line %d: secret.read() requires 0 to 1 argument(s)\n", line);
        cp_abort();
    }
    const char *prompt = "Password: ";
    int prompt_len = (int)strlen(prompt);
    if (argc == 1) {
        if (args[0].type != VAL_STRING) {
            cp_report("Error line %d: secret.read() requires prompt to be a string\n", line);
            cp_abort();
        }
        prompt = args[0].sval ? args[0].sval : "";
        prompt_len = args[0].slen;
    }

    int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        int saved = errno;
        char message[192];
        snprintf(message, sizeof message,
                 "requires an interactive controlling terminal (/dev/tty): %s",
                 strerror(saved));
        secret_die(line, message);
    }

    SecretTerminal terminal = { .fd = fd };
    int cleanup_depth = cp_cleanup_depth();
    cp_cleanup_push(secret_terminal_cleanup, &terminal);
    g_secret_interrupted = 0;
    secret_install_handlers(line, &terminal);

    if (tcgetattr(fd, &terminal.original) != 0) {
        int saved = errno;
        char message[160];
        snprintf(message, sizeof message, "could not read terminal settings: %s",
                 strerror(saved));
        secret_die(line, message);
    }
    SecretInput input = { .data = malloc(128), .cap = 128 };
    if (!input.data) secret_die(line, "out of memory");
    cp_cleanup_push(secret_input_cleanup, &input);

    struct termios hidden = terminal.original;
    hidden.c_lflag &= (tcflag_t)~(ECHO | ECHONL);
    terminal.termios_changed = 1;
    if (tcsetattr(fd, TCSAFLUSH, &hidden) != 0) {
        int saved = errno;
        char message[160];
        snprintf(message, sizeof message, "could not disable terminal echo: %s",
                 strerror(saved));
        secret_die(line, message);
    }

    secret_write_prompt(line, &terminal, prompt, prompt_len, cleanup_depth);
    secret_check_interrupted(line, cleanup_depth);

    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int got_line = 0;
    while (!got_line) {
        secret_check_interrupted(line, cleanup_depth);
        int ready = poll(&pfd, 1, 100);
        if (ready < 0) {
            if (errno == EINTR) continue;
            int saved = errno;
            char message[160];
            snprintf(message, sizeof message, "terminal input failed: %s",
                     strerror(saved));
            secret_die(line, message);
        }
        if (ready == 0) continue;
        if (pfd.revents & (POLLIN | POLLHUP | POLLERR)) {
            unsigned char c;
            ssize_t n = read(fd, &c, 1);
            if (n < 0) {
                if (errno == EINTR) continue;
                int saved = errno;
                char message[160];
                snprintf(message, sizeof message, "terminal input failed: %s",
                         strerror(saved));
                secret_die(line, message);
            }
            if (n == 0) break;
            if (c == '\n') got_line = 1;
            else secret_append(line, &input, c);
        }
    }
    if (input.len > 0 && input.data[input.len - 1] == '\r') input.len--;

    secret_check_interrupted(line, cleanup_depth);
    Value result = value_string(input.data, (int)input.len);
    if (g_secret_interrupted) {
        value_free(result);
        secret_check_interrupted(line, cleanup_depth);
    }
    cp_cleanup_unwind(cleanup_depth);
    return result;
}
