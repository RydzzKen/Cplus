#include "error.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

static jmp_buf g_jmp;
static int     g_armed = 0;

#define MAX_TRY 256
static jmp_buf *g_try[MAX_TRY];
static int      g_try_top = 0;

static char g_msg[1024];
static int  g_msg_len = 0;

jmp_buf *cp_error_jmp(void) { return &g_jmp; }
void cp_error_arm(int on)   { g_armed = on; }

void cp_report(const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (g_try_top == 0) {            /* tidak ada try: tampilkan seperti biasa */
        fputs(buf, stderr);
        return;
    }
    size_t n = strlen(buf);          /* dalam try: tampung untuk blok catch */
    if (g_msg_len + (int)n >= (int)sizeof g_msg) n = sizeof g_msg - 1 - g_msg_len;
    memcpy(g_msg + g_msg_len, buf, n);
    g_msg_len += (int)n;
    g_msg[g_msg_len] = '\0';
}

void cp_try_push(jmp_buf *jb) {
    if (g_try_top >= MAX_TRY) {      /* try bersarang terlalu dalam */
        g_try_top = 0;
        fprintf(stderr, "Error: try nested too deep (max %d)\n", MAX_TRY);
        cp_abort();
    }
    if (g_try_top == 0) { g_msg_len = 0; g_msg[0] = '\0'; }
    g_try[g_try_top++] = jb;
}

void cp_try_pop(void)   { if (g_try_top > 0) g_try_top--; }
void cp_try_reset(void) { g_try_top = 0; g_msg_len = 0; g_msg[0] = '\0'; }

const char *cp_last_error(void) {
    static char out[1024];
    snprintf(out, sizeof out, "%s", g_msg);
    size_t n = strlen(out);
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
    g_msg_len = 0; g_msg[0] = '\0';
    return out;
}

void cp_abort(void) {
    if (g_try_top > 0) {             /* ada try di atas: lompat ke catch-nya */
        jmp_buf *jb = g_try[--g_try_top];
        longjmp(*jb, 1);
    }
    fflush(stdout);
    if (g_armed) longjmp(g_jmp, 1);
    exit(1);
}
