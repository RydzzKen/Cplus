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
#define SECRET_MASK_DEFAULT "*"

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

static void secret_die(int line, const char *fn, const char *message) {
    cp_report("Error line %d: secret.%s() %s\n", line, fn, message);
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

static void secret_check_interrupted(int line, const char *fn, int cleanup_depth) {
    int sig = (int)g_secret_interrupted;
    if (!sig) return;

    cp_cleanup_unwind(cleanup_depth);
    {
        /* Handler SIGINT runtime hanya menandai flag; bila handler yang
         * dipulihkan adalah handler itu, kembalikan ke SIG_DFL supaya
         * raise() di bawah benar-benar mematikan proses oleh sinyal. */
        struct sigaction cur;
        memset(&cur, 0, sizeof cur);
        if (sigaction(sig, NULL, &cur) == 0 &&
            cp_sigint_is_our_handler(cur.sa_handler)) {
            struct sigaction dfl;
            memset(&dfl, 0, sizeof dfl);
            dfl.sa_handler = SIG_DFL;
            sigemptyset(&dfl.sa_mask);
            (void)sigaction(sig, &dfl, NULL);
        }
    }
    (void)raise(sig);  /* Restore the caller's original signal behavior. */
    secret_die(line, fn, "was interrupted");
}

static void secret_install_handlers(int line, const char *fn,
                                    SecretTerminal *terminal) {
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
            secret_die(line, fn, message);
        }
        terminal->handlers_installed++;
    }
}

/* Tulis seluruh buffer ke terminal; retry saat sinyal memotong write(). */
static void secret_write_all(int line, const char *fn, SecretTerminal *terminal,
                             const char *data, int len, int cleanup_depth) {
    int written = 0;
    while (written < len) {
        ssize_t n = write(terminal->fd, data + written,
                          (size_t)(len - written));
        if (n < 0 && errno == EINTR) {
            secret_check_interrupted(line, fn, cleanup_depth);
            continue;
        }
        if (n <= 0) {
            int saved = n < 0 ? errno : EIO;
            char message[160];
            snprintf(message, sizeof message, "could not write to terminal: %s",
                     strerror(saved));
            secret_die(line, fn, message);
        }
        written += (int)n;
    }
}

static void secret_append(int line, const char *fn, SecretInput *input,
                          unsigned char c) {
    if (input->len >= SECRET_MAX_INPUT)
        secret_die(line, fn, "input is too long (maximum 1048576 bytes)");
    if (input->len == input->cap) {
        size_t next = input->cap * 2;
        if (next > SECRET_MAX_INPUT) next = SECRET_MAX_INPUT;
        char *data = malloc(next);
        if (!data) secret_die(line, fn, "out of memory");
        memcpy(data, input->data, input->len);
        volatile unsigned char *old = (volatile unsigned char *)input->data;
        for (size_t i = 0; i < input->cap; i++) old[i] = 0;
        free(input->data);
        input->data = data;
        input->cap = next;
    }
    input->data[input->len++] = (char)c;
}

static int secret_is_continuation(unsigned char c) {
    return (c & 0xC0) == 0x80;
}

/* Indeks awal codepoint terakhir; 0 kalau buffer kosong. */
static int secret_prev_codepoint(const SecretInput *input) {
    size_t i = input->len;
    if (i == 0) return 0;
    i--;
    while (i > 0 && secret_is_continuation((unsigned char)input->data[i])) i--;
    return (int)i;
}

static void secret_mask_erase(int line, const char *fn, SecretTerminal *terminal,
                              int count, int cleanup_depth) {
    for (int i = 0; i < count; i++)
        secret_write_all(line, fn, terminal, "\b \b", 3, cleanup_depth);
}

static Value secret_read_line(int line, const char *fn, const char *prompt,
                              int prompt_len, const char *mask, int mask_len) {
    int masked = mask != NULL;

    int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        int saved = errno;
        char message[192];
        snprintf(message, sizeof message,
                 "requires an interactive controlling terminal (/dev/tty): %s",
                 strerror(saved));
        secret_die(line, fn, message);
    }

    SecretTerminal terminal = { .fd = fd };
    int cleanup_depth = cp_cleanup_depth();
    cp_cleanup_push(secret_terminal_cleanup, &terminal);
    g_secret_interrupted = 0;
    secret_install_handlers(line, fn, &terminal);

    if (tcgetattr(fd, &terminal.original) != 0) {
        int saved = errno;
        char message[160];
        snprintf(message, sizeof message, "could not read terminal settings: %s",
                 strerror(saved));
        secret_die(line, fn, message);
    }
    SecretInput input = { .data = malloc(128), .cap = 128 };
    if (!input.data) secret_die(line, fn, "out of memory");
    cp_cleanup_push(secret_input_cleanup, &input);

    struct termios hidden = terminal.original;
    hidden.c_lflag &= (tcflag_t)~(ECHO | ECHONL);
    if (masked) {
        /* Mode non-kanonik supaya mask bisa ditampilkan per karakter. */
        hidden.c_lflag &= (tcflag_t)~ICANON;
        hidden.c_cc[VMIN] = 1;
        hidden.c_cc[VTIME] = 0;
    }
    terminal.termios_changed = 1;
    if (tcsetattr(fd, TCSAFLUSH, &hidden) != 0) {
        int saved = errno;
        char message[160];
        snprintf(message, sizeof message, "could not disable terminal echo: %s",
                 strerror(saved));
        secret_die(line, fn, message);
    }

    terminal.prompt_started = 1;
    secret_write_all(line, fn, &terminal, prompt, prompt_len, cleanup_depth);
    secret_check_interrupted(line, fn, cleanup_depth);

    unsigned char erase_char = (unsigned char)terminal.original.c_cc[VERASE];
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    int got_line = 0;
    int masked_chars = 0;
    int esc_state = 0;
    while (!got_line) {
        secret_check_interrupted(line, fn, cleanup_depth);
        int ready = poll(&pfd, 1, 100);
        if (ready < 0) {
            if (errno == EINTR) continue;
            int saved = errno;
            char message[160];
            snprintf(message, sizeof message, "terminal input failed: %s",
                     strerror(saved));
            secret_die(line, fn, message);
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
                secret_die(line, fn, message);
            }
            if (n == 0) break;

            if (!masked) {
                if (c == '\n') got_line = 1;
                else secret_append(line, fn, &input, c);
                continue;
            }

            /* Lewati escape sequence (tombol panah, Home, dsb.). */
            if (esc_state) {
                if (esc_state == 1 && (c == '[' || c == 'O')) {
                    esc_state = (c == '[') ? 2 : 3;
                } else if (esc_state == 1) {
                    esc_state = 0;
                } else if (c >= 0x40 && c <= 0x7e) {
                    esc_state = 0;
                }
                continue;
            }
            if (c == 0x1b) { esc_state = 1; continue; }
            if (c == '\n' || c == '\r' || c == 0x04) {
                got_line = 1;
                continue;
            }
            if (c == 0x7f || c == 0x08 ||
                (erase_char != 0 && c == erase_char)) {
                if (input.len > 0) {
                    input.len = (size_t)secret_prev_codepoint(&input);
                    if (masked_chars > 0) {
                        masked_chars--;
                        secret_mask_erase(line, fn, &terminal, 1, cleanup_depth);
                    }
                }
                continue;
            }
            if (c == 0x15) {  /* Ctrl+U: hapus seluruh baris. */
                if (masked_chars > 0)
                    secret_mask_erase(line, fn, &terminal, masked_chars,
                                      cleanup_depth);
                input.len = 0;
                masked_chars = 0;
                continue;
            }
            if (c < 0x20) continue;  /* kontrol lain diabaikan */

            secret_append(line, fn, &input, c);
            if (!secret_is_continuation(c)) {
                secret_write_all(line, fn, &terminal, mask, mask_len,
                                 cleanup_depth);
                masked_chars++;
            }
        }
    }
    if (!masked && input.len > 0 && input.data[input.len - 1] == '\r')
        input.len--;

    secret_check_interrupted(line, fn, cleanup_depth);
    Value result = value_string(input.data, (int)input.len);
    if (g_secret_interrupted) {
        value_free(result);
        secret_check_interrupted(line, fn, cleanup_depth);
    }
    cp_cleanup_unwind(cleanup_depth);
    return result;
}

Value secret_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    int masked;
    if (fn_is(fn, fnlen, "read")) masked = 0;
    else if (fn_is(fn, fnlen, "mask")) masked = 1;
    else {
        cp_report("Error line %d: module 'secret' has no function '%.*s'\n",
                  line, fnlen, fn);
        cp_abort();
    }

    int max_args = masked ? 2 : 1;
    if (argc < 0 || argc > max_args) {
        cp_report("Error line %d: secret.%s() requires 0 to %d argument(s)\n",
                  line, fn_is(fn, fnlen, "mask") ? "mask" : "read", max_args);
        cp_abort();
    }

    const char *prompt = "Password: ";
    int prompt_len = (int)strlen(prompt);
    if (argc >= 1) {
        if (args[0].type != VAL_STRING) {
            cp_report("Error line %d: secret.%s() requires prompt to be a string\n",
                      line, fn_is(fn, fnlen, "mask") ? "mask" : "read");
            cp_abort();
        }
        prompt = args[0].sval ? args[0].sval : "";
        prompt_len = args[0].slen;
    }

    const char *mask = NULL;
    int mask_len = 0;
    if (masked) {
        mask = SECRET_MASK_DEFAULT;
        mask_len = (int)strlen(SECRET_MASK_DEFAULT);
        if (argc == 2) {
            if (args[1].type != VAL_STRING) {
                cp_report("Error line %d: secret.mask() requires mask to be a string\n",
                          line);
                cp_abort();
            }
            mask = args[1].sval ? args[1].sval : "";
            mask_len = args[1].slen;
            if (mask_len != 1 ||
                (unsigned char)mask[0] < 0x21 ||
                (unsigned char)mask[0] > 0x7e) {
                cp_report("Error line %d: secret.mask() requires mask to be a "
                          "single printable ASCII character\n", line);
                cp_abort();
            }
        }
    }

    return secret_read_line(line, masked ? "mask" : "read",
                            prompt, prompt_len, mask, mask_len);
}
