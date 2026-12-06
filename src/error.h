#ifndef CPLUS_ERROR_H
#define CPLUS_ERROR_H

#include <setjmp.h>

typedef struct {
    char path[4096];
    const char *text;
} CPErrorSource;

void cp_error_source_set(const char *path, const char *text);
void cp_error_source_get(CPErrorSource *source);
void cp_error_source_restore(const CPErrorSource *source);

#if defined(__GNUC__)
#define CP_NORETURN __attribute__((noreturn))
#else
#define CP_NORETURN
#endif

/* Dipanggil setelah pesan error dicetak.
 * - mode file: program berhenti (exit 1)
 * - mode REPL: lompat balik ke prompt (sesi tidak mati) */
CP_NORETURN void cp_abort(void);

/* Cetak pesan error. Di luar `try` langsung ke stderr; di dalam `try` pesan
 * ditampung dan dibaca lewat cp_last_error() oleh blok catch. */
void cp_report(const char *fmt, ...);

/* try/catch: cp_try_push() sebelum setjmp; cp_try_pop() kalau blok try selesai
 * tanpa error. cp_abort() melompat ke try terdalam (dan mencabutnya dari tumpukan). */
void        cp_try_push(jmp_buf *jb);
void        cp_try_pop(void);
void        cp_try_reset(void);      /* REPL: kosongkan tumpukan setelah error */
const char *cp_last_error(void);     /* pesan terakhir, tanpa newline di ujung */

/* REPL: pasang titik kembali. Pemakaian:
 *   cp_error_arm(1);
 *   if (setjmp(*cp_error_jmp()) != 0) { ...pulihkan state... }  */
jmp_buf *cp_error_jmp(void);
void     cp_error_arm(int on);

#endif
