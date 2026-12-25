#include "error.h"
#include "context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <signal.h>

/* Semua state di bawah ini milik satu eksekusi: tumpukan try dan pesan error
 * tidak boleh tercampur antar coroutine (lihat src/context.h). */
static CP_TLS jmp_buf g_jmp;
static CP_TLS int     g_armed = 0;
static CP_TLS int     g_capture_unhandled = 0;

#define MAX_TRY 256
static CP_TLS jmp_buf *g_try[MAX_TRY];
static CP_TLS int      g_try_cleanup[MAX_TRY];
static CP_TLS int      g_try_top = 0;

typedef struct {
    CPCleanupFn fn;
    void *arg;
} CPCleanup;

static CP_TLS CPCleanup *g_cleanups = NULL;
static CP_TLS int g_cleanup_count = 0;
static CP_TLS int g_cleanup_cap = 0;

static CP_TLS char g_msg[1024];
static CP_TLS int  g_msg_len = 0;
static CP_TLS char g_source_path[4096];
static CP_TLS const char *g_source_text = NULL;
static CP_TLS int g_err_line = 0;   /* posisi node/token terakhir (caret) */
static CP_TLS int g_err_col = 0;

/* exit() sedang berjalan: unwinding lewat try/finally, lalu proses keluar. */
static CP_TLS int g_exit_pending = 0;
static CP_TLS int g_exit_code = 0;

/* SIGINT (Ctrl+C) dari OS: handler hanya boleh set flag ini. Flag diubah
 * menjadi error catchable "KeyboardInterrupt" di cp_sigint_check(). */
static volatile sig_atomic_t g_sigint_pending = 0;
/* 1 saat KeyboardInterrupt sedang dilempar: bila tidak ada try yang
 * menangkap dan bukan mode REPL, proses keluar dengan status 130. */
static CP_TLS int g_sigint_exit = 0;

static void cp_sigint_handler(int sig) {
    (void)sig;
    g_sigint_pending = 1;
}

static void message_append(const char *text) {
    size_t n = strlen(text);
    if (g_msg_len + (int)n >= (int)sizeof g_msg)
        n = sizeof g_msg - 1 - (size_t)g_msg_len;
    memcpy(g_msg + g_msg_len, text, n);
    g_msg_len += (int)n;
    g_msg[g_msg_len] = '\0';
}

void cp_error_source_set(const char *path, const char *text) {
    snprintf(g_source_path, sizeof g_source_path, "%s", path ? path : "");
    g_source_text = text;
    g_err_line = 0;                 /* sumber baru: posisi lama tidak berlaku */
    g_err_col = 0;
}

void cp_error_pos_set(int line, int col) {
    g_err_line = line;
    g_err_col = col;
}

void cp_error_pos_get(int *line, int *col) {
    if (line) *line = g_err_line;
    if (col) *col = g_err_col;
}

void cp_error_source_get(CPErrorSource *source) {
    snprintf(source->path, sizeof source->path, "%s", g_source_path);
    source->text = g_source_text;
}

void cp_error_source_restore(const CPErrorSource *source) {
    cp_error_source_set(source->path, source->text);
}

static int error_line(const char *message) {
    const char *p = strstr(message, "line ");
    if (!p || !isdigit((unsigned char)p[5])) return 0;
    long line = strtol(p + 5, NULL, 10);
    return line > 0 && line <= 2147483647L ? (int)line : 0;
}

static const char *source_line(const char *source, int line, int *length) {
    if (!source) return NULL;
    const char *p = source;
    for (int n = 1; n < line && *p; n++) {
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    if (!*p && line > 1) return NULL;
    const char *end = p;
    while (*end && *end != '\n' && *end != '\r') end++;
    *length = (int)(end - p);
    return p;
}

jmp_buf *cp_error_jmp(void) { return &g_jmp; }
void cp_error_arm(int on)   { g_armed = on; }
void cp_error_capture_unhandled(int on) {
    g_capture_unhandled = on;
    if (on) {
        g_msg_len = 0;
        g_msg[0] = '\0';
    }
}

void cp_report(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    fflush(stdout);                  /* pesan error muncul setelah output sebelumnya */
    g_exit_pending = 0;              /* error baru menggantikan exit yang sedang berjalan */
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_try_top == 0) {            /* tidak ada try: tampilkan seperti biasa */
        int line = error_line(buf), source_len = 0;
        const char *text = source_line(g_source_text, line, &source_len);
        if (line && text && g_source_path[0]) {
            char full[4096];
            int shown = source_len > 800 ? 800 : source_len;
            size_t used = strlen(buf);
            /* Caret hanya dicetak bila posisi terakhir yang tercatat
             * berada di baris yang sama dengan pesan error; padding-nya
             * col-1 spasi supaya '^' jatuh di bawah token penyebab. */
            int caret_pad = (g_err_line == line && g_err_col >= 1)
                ? g_err_col - 1 : -1;
            if (caret_pad > shown) caret_pad = -1;   /* di luar cuplikan yang ditampilkan */
            if (caret_pad >= 0)
                snprintf(full, sizeof full, "%s%s  --> %.1600s:%d\n  %4d | %.*s%s\n       | %*s^\n",
                         buf, used && buf[used - 1] == '\n' ? "" : "\n",
                         g_source_path, line, line, shown, text,
                         source_len > shown ? " ..." : "", caret_pad, "");
            else
                snprintf(full, sizeof full, "%s%s  --> %.1600s:%d\n  %4d | %.*s%s\n",
                         buf, used && buf[used - 1] == '\n' ? "" : "\n",
                         g_source_path, line, line, shown, text,
                         source_len > shown ? " ..." : "");
            if (g_capture_unhandled) message_append(full);
            else fputs(full, stderr);
        } else {
            if (g_capture_unhandled) message_append(buf);
            else fputs(buf, stderr);
        }
        return;
    }
    message_append(buf);             /* dalam try: tampung untuk blok catch */
}

void cp_sigint_install(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = cp_sigint_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;   /* tanpa SA_RESTART: baca/park yang menunggu bisa EINTR */
    (void)sigaction(SIGINT, &sa, NULL);
}

int cp_sigint_pending(void) { return g_sigint_pending; }

int cp_sigint_take(void) {
    int pending = g_sigint_pending;
    g_sigint_pending = 0;
    return pending;
}

void cp_sigint_mark_exit(void) { g_sigint_exit = 1; }

int cp_sigint_is_our_handler(void (*handler)(int)) {
    return handler == cp_sigint_handler;
}

void cp_sigint_check(void) {
    if (!g_sigint_pending) return;
    g_sigint_pending = 0;
    g_sigint_exit = 1;
    cp_report("KeyboardInterrupt\n");
    cp_abort();
}

void cp_try_push(jmp_buf *jb) {
    if (g_try_top >= MAX_TRY) {      /* try bersarang terlalu dalam */
        g_try_top = 0;
        fprintf(stderr, "Error: try nested too deep (max %d)\n", MAX_TRY);
        cp_abort();
    }
    if (g_try_top == 0) { g_msg_len = 0; g_msg[0] = '\0'; }
    g_try_cleanup[g_try_top] = g_cleanup_count;
    g_try[g_try_top++] = jb;
}

void cp_try_pop(void)   { if (g_try_top > 0) g_try_top--; }
void cp_try_reset(void) { g_try_top = 0; g_msg_len = 0; g_msg[0] = '\0'; }

void cp_cleanup_push(CPCleanupFn fn, void *arg) {
    if (g_cleanup_count >= g_cleanup_cap) {
        int next_cap = g_cleanup_cap ? g_cleanup_cap * 2 : 16;
        CPCleanup *next = realloc(g_cleanups, sizeof(CPCleanup) * (size_t)next_cap);
        if (!next) {
            fputs("Error: out of memory tracking evaluator scopes\n", stderr);
            exit(1);
        }
        g_cleanups = next;
        g_cleanup_cap = next_cap;
    }
    g_cleanups[g_cleanup_count++] = (CPCleanup){ .fn = fn, .arg = arg };
}

void cp_cleanup_pop(int run) {
    if (g_cleanup_count <= 0) return;
    CPCleanup cleanup = g_cleanups[--g_cleanup_count];
    if (run && cleanup.fn) cleanup.fn(cleanup.arg);
}

void cp_cleanup_unwind(int depth) {
    if (depth < 0) depth = 0;
    while (g_cleanup_count > depth) cp_cleanup_pop(1);
}

int cp_cleanup_depth(void) { return g_cleanup_count; }

void cp_cleanup_thread_cleanup(void) {
    g_err_line = 0;
    g_err_col = 0;
    cp_cleanup_unwind(0);
    free(g_cleanups);
    g_cleanups = NULL;
    g_cleanup_count = 0;
    g_cleanup_cap = 0;
}

const char *cp_last_error(void) {
    static CP_TLS char out[1024];
    snprintf(out, sizeof out, "%s", g_msg);
    size_t n = strlen(out);
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
    g_msg_len = 0; g_msg[0] = '\0';
    return out;
}

void cp_abort(void) {
    if (g_try_top > 0) {             /* ada try di atas: lompat ke catch-nya */
        int index = --g_try_top;
        jmp_buf *jb = g_try[index];
        g_sigint_exit = 0;           /* tertangkap: bukan lagi exit 130 */
        cp_cleanup_unwind(g_try_cleanup[index]);
        longjmp(*jb, 1);
    }
    fflush(stdout);
    cp_cleanup_unwind(0);
    if (g_exit_pending) {            /* exit([code]): akhiri proses */
        fflush(stderr);
        exit(g_exit_code);
    }
    if (g_armed) {                   /* REPL: kembali ke prompt */
        g_sigint_exit = 0;
        longjmp(g_jmp, 1);
    }
    if (g_sigint_exit) exit(130);    /* KeyboardInterrupt tak tertangkap */
    exit(1);
}

int cp_exit_pending(void) { return g_exit_pending; }

void cp_source_check_nul(const char *text, size_t len) {
    if (text && len > 0 && memchr(text, '\0', len)) {
        cp_report("Parse error: source string cannot contain null bytes\n");
        cp_abort();
    }
}

void cp_exit_request(int code) {
    g_exit_pending = 1;
    g_exit_code = code;
    cp_abort();
}

void cp_error_after_fork_child(void) {
    memset(&g_jmp, 0, sizeof g_jmp);
    memset(g_try, 0, sizeof g_try);
    memset(g_try_cleanup, 0, sizeof g_try_cleanup);
    g_armed = 0;
    g_capture_unhandled = 0;
    g_try_top = 0;
    g_cleanup_count = 0;
    free(g_cleanups);
    g_cleanups = NULL;
    g_cleanup_cap = 0;
    g_msg_len = 0;
    g_msg[0] = '\0';
    g_source_path[0] = '\0';
    g_source_text = NULL;
    g_err_line = 0;
    g_err_col = 0;
    g_exit_pending = 0;
    g_exit_code = 0;
    g_sigint_pending = 0;
    g_sigint_exit = 0;
}
