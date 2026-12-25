#ifndef CPLUS_ERROR_H
#define CPLUS_ERROR_H

#include <setjmp.h>
#include <stddef.h>

typedef void (*CPCleanupFn)(void *arg);

typedef struct {
    char path[4096];
    const char *text;
} CPErrorSource;

void cp_error_source_set(const char *path, const char *text);
/* Posisi (baris+kolom) node/token yang sedang diproses; dipakai renderer
 * untuk menaruh caret di bawah titik error. Direset oleh cp_error_source_set. */
void cp_error_pos_set(int line, int col);
void cp_error_pos_get(int *line, int *col);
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

/* Tolak buffer source yang memuat NUL sebelum parser membacanya. Panjang
 * byte eksplisit dipakai supaya NUL di tengah tidak dianggap akhir string. */
void cp_source_check_nul(const char *text, size_t len);

/* exit([code]): minta program berhenti. Sinyal ini melewati blok `finally`
 * (yang tetap dijalankan) tetapi tidak dapat ditangkap `catch`. Saat tidak ada
 * `try` tersisa, proses keluar dengan `code`. */
CP_NORETURN void cp_exit_request(int code);
int cp_exit_pending(void);

/* SIGINT (Ctrl+C): handler hanya menandai flag atomik; nilai flag diubah
 * menjadi error "KeyboardInterrupt" yang dapat ditangkap try/catch saat
 * cp_sigint_check() dipanggil di titik kooperatif. Dipasang sekali dari
 * jalur run/REPL di main(). */
void cp_sigint_install(void);
void cp_sigint_check(void);   /* bila pending: lempar KeyboardInterrupt */
int  cp_sigint_pending(void); /* 1 bila SIGINT terpasang (tanpa mengonsumsi) */
int  cp_sigint_take(void);    /* ambil flag: 1 bila pending, lalu dikosongkan */
void cp_sigint_mark_exit(void); /* error KeyboardInterrupt berikutnya -> exit 130 */
int  cp_sigint_is_our_handler(void (*handler)(int)); /* 1 bila handler tsb milik runtime */

/* Cetak pesan error. Di luar `try` langsung ke stderr; di dalam `try` pesan
 * ditampung dan dibaca lewat cp_last_error() oleh blok catch. */
void cp_report(const char *fmt, ...);

/* try/catch: cp_try_push() sebelum setjmp; cp_try_pop() kalau blok try selesai
 * tanpa error. cp_abort() melompat ke try terdalam (dan mencabutnya dari tumpukan). */
void        cp_try_push(jmp_buf *jb);
void        cp_try_pop(void);
void        cp_try_reset(void);      /* REPL: kosongkan tumpukan setelah error */
const char *cp_last_error(void);     /* pesan terakhir, tanpa newline di ujung */

/* Scope cleanup untuk resource lokal yang harus dilepas saat cp_abort longjmp.
 * Push/pop harus berpasangan LIFO; cp_try_push memulihkan kedalaman saat ini. */
void cp_cleanup_push(CPCleanupFn fn, void *arg);
void cp_cleanup_pop(int run);
void cp_cleanup_unwind(int depth);
int  cp_cleanup_depth(void);
void cp_cleanup_thread_cleanup(void);

/* REPL: pasang titik kembali. Pemakaian:
 *   cp_error_arm(1);
 *   if (setjmp(*cp_error_jmp()) != 0) { ...pulihkan state... }  */
jmp_buf *cp_error_jmp(void);
void     cp_error_arm(int on);
/* Capture uncaught reports in this thread instead of printing immediately.
 * Coroutine entry points use this to surface failures when their Task is awaited. */
void     cp_error_capture_unhandled(int on);

/* Fork-safety: reset state error/TLS warisan di proses child. */
void     cp_error_after_fork_child(void);

#endif
