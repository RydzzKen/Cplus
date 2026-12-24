#ifndef CPLUS_COROUTINE_H
#define CPLUS_COROUTINE_H

#include "env.h"
#include <stddef.h>

enum {
    CP_CO_AWAIT_ERROR = -1,
    CP_CO_AWAIT_DONE = 1,
    CP_CO_AWAIT_FAILED = 2
};

enum {
    CP_CO_PARK_INVALID = -2,
    CP_CO_PARK_CANCELLED = -1,
    CP_CO_PARK_TIMEOUT = 0,
    CP_CO_PARK_WOKEN = 1
};

typedef struct CpCoWaitQueue CpCoWaitQueue;

/* Coroutine stackful; language surface tersedia lewat async fn/await/spawn.
 *
 * Model: satu thread per coroutine, tetapi hanya SATU yang boleh menjalankan
 * interpreter pada satu waktu (run token). Perpindahan terjadi di evaluator
 * checkpoints dan await, jadi Value/Env/AST tidak perlu mutex dan longjmp
 * di evaluator tetap berada di tumpukan C milik coroutine itu sendiri.
 *
 * Hasil checked-await disalin ke pemanggil, sehingga handle dapat di-await
 * berulang. Jumlah task aktif dibatasi untuk mencegah proses membuat thread
 * tanpa batas. */

void  cp_co_init(void);                 /* init sekali; juga lazy saat spawn */
int   cp_co_spawn(Value fn, Value *args, int nargs);  /* mengambil alih fn/args */
int   cp_co_spawn_ex(Value fn, Value *args, int nargs,
                     const char **names, int *lens);
typedef Value (*CpCoNativeEntry)(void *arg);
int   cp_co_spawn_native(CpCoNativeEntry entry, void *arg); /* arg berpindah ke coroutine */
typedef void (*CpCoFinishHook)(int co_id);
void  cp_co_set_finish_hook(CpCoFinishHook hook); /* tambah hook (idempoten); dipanggil setelah coroutine selesai */
void  cp_co_add_finish_hook(CpCoFinishHook hook); /* seperti cp_co_set_finish_hook */
void  cp_co_remove_finish_hook(CpCoFinishHook hook);
int   cp_co_is_done(int id);            /* 1 selesai, 0 belum, -1 invalid */
int   cp_co_cancel(int id);             /* minta coroutine berhenti di checkpoint/park; 1 bila ditandai */
int   cp_co_forget(int id);             /* lepas coroutine yang sudah selesai (join + free); 1 bila dilepas */
int   cp_co_failed(int id);             /* 1 error tak tertangkap, 0 tidak, -1 invalid */
void  cp_co_error_copy(int id, char *buf, size_t size); /* pesan error coroutine, kosong bila tidak ada */
int   cp_co_native_id(int id);          /* id thread OS coroutine, -1 belum diketahui */
void  cp_co_set_daemon(int id, int daemon); /* tandai daemon untuk drain saat shutdown */
int   cp_co_is_daemon(int id);          /* 1 daemon, 0 bukan, -1 invalid */
Value cp_co_await(int id);              /* wrapper internal; error menjadi nil */
int   cp_co_await_checked(int id, Value *result,
                          char *error, size_t error_size);
const char *cp_co_status(int id);       /* "new"/"ready"/"running"/"waiting"/"parked"/"done"/"failed"/"cancelled"/"invalid" */
CpCoWaitQueue *cp_co_wait_queue_new(void);   /* antrian tunggu baru, kosong */
void cp_co_wait_queue_free(CpCoWaitQueue *queue); /* bangunkan semua penunggu lalu bebaskan */
int  cp_co_park(CpCoWaitQueue *queue, int timeout_ms); /* park coroutine aktif; timeout_ms < 0 = tanpa batas */
int  cp_co_poll_fd(int fd, short events, int timeout_ms); /* tunggu fd sambil melepas run token (park saat menunggu) */
int  cp_co_wake_one(CpCoWaitQueue *queue);  /* bangunkan penunggu paling depan (FIFO) */
int  cp_co_wake_all(CpCoWaitQueue *queue);  /* bangunkan semua penunggu, urut FIFO */
void cp_co_wait_queue_reset(CpCoWaitQueue *queue); /* Fork-safety: kosongkan queue di child */
int   cp_co_self_id(void);              /* id coroutine aktif, -1 bila tidak ada */
int   cp_co_is_main(void);              /* 1 bila coroutine aktif adalah utama */
void  cp_co_sigint_check(void);         /* lempar KeyboardInterrupt, hanya di utama */
void  cp_co_yield(void);                /* beri kesempatan coroutine lain jalan */
int   cp_co_set_switch_interval(int ms); /* set interval saklar checkpoint; kembali nilai lama */
int   cp_co_switch_interval(void);      /* interval saklar saat ini (ms, 0 = tiap checkpoint) */
void  cp_co_checkpoint(void);           /* scheduler checkpoint jika ada ready lain */
void  cp_co_checkpoint_suspend(void);   /* jangan interleave saat mutasi shared global */
void  cp_co_checkpoint_resume(void);
void  cp_co_block_begin(void);          /* lepaskan run token saat menunggu worker */
void  cp_co_block_end(void);            /* ambil kembali run token setelah worker */
void  cp_co_drain(void);                /* jalankan coroutine non-daemon yang tersisa */
void  cp_co_shutdown(void);             /* drain non-daemon, batalkan daemon, join thread OS */

/* Fork-safety: helper internal untuk fork diam. */
void  cp_co_after_fork_child(void);     /* reset scheduler di proses child */
int   cp_co_live_nonmain(void);         /* jumlah coroutine non-main yang belum selesai */
void  cp_co_fork_lock(void);            /* kunci scheduler untuk pthread_atfork prepare */
void  cp_co_fork_unlock(void);          /* lepas kunci scheduler (parent/child) */

#endif
