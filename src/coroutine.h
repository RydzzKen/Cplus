#ifndef CPLUS_COROUTINE_H
#define CPLUS_COROUTINE_H

#include "env.h"
#include <stddef.h>

enum {
    CP_CO_AWAIT_ERROR = -1,
    CP_CO_AWAIT_DONE = 1,
    CP_CO_AWAIT_FAILED = 2
};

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
Value cp_co_await(int id);              /* wrapper internal; error menjadi nil */
int   cp_co_await_checked(int id, Value *result,
                          char *error, size_t error_size);
const char *cp_co_status(int id);       /* "new"/"ready"/"running"/"waiting"/"done"/"failed"/"cancelled"/"invalid" */
void  cp_co_yield(void);                /* beri kesempatan coroutine lain jalan */
void  cp_co_checkpoint(void);           /* scheduler checkpoint jika ada ready lain */
void  cp_co_checkpoint_suspend(void);   /* jangan interleave saat mutasi shared global */
void  cp_co_checkpoint_resume(void);
void  cp_co_block_begin(void);          /* lepaskan run token saat menunggu worker */
void  cp_co_block_end(void);            /* ambil kembali run token setelah worker */
void  cp_co_drain(void);                /* jalankan semua coroutine yang tersisa */
void  cp_co_shutdown(void);             /* drain lalu join semua thread coroutine */

#endif
