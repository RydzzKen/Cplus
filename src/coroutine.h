#ifndef CPLUS_COROUTINE_H
#define CPLUS_COROUTINE_H

#include "env.h"

/* Coroutine stackful untuk batch B5.
 *
 * Model: satu thread per coroutine, tetapi hanya SATU yang boleh menjalankan
 * interpreter pada satu waktu (run token). Perpindahan terjadi di evaluator
 * checkpoints dan await(), jadi Value/Env/AST tidak perlu mutex dan longjmp
 * di evaluator tetap berada di tumpukan C milik coroutine itu sendiri.
 *
 * API ini internal untuk batch B5 (belum diekspos ke script). Hasil await
 * dipindahkan ke pemanggil, jadi handle hanya boleh di-await sekali. Jumlah
 * task aktif dibatasi untuk mencegah proses membuat thread tanpa batas. */

void  cp_co_init(void);                 /* sekali di awal main */
int   cp_co_spawn(Value fn, Value *args, int nargs);  /* mengambil alih fn/args */
Value cp_co_await(int id);              /* hasil coroutine, atau nil */
const char *cp_co_status(int id);       /* "new"/"ready"/"running"/"done"/"failed"/"cancelled"/"invalid" */
void  cp_co_yield(void);                /* beri kesempatan coroutine lain jalan */
void  cp_co_checkpoint(void);           /* scheduler checkpoint jika ada ready lain */
void  cp_co_checkpoint_suspend(void);   /* jangan interleave saat mutasi shared global */
void  cp_co_checkpoint_resume(void);
void  cp_co_drain(void);                /* jalankan semua coroutine yang tersisa */
void  cp_co_shutdown(void);             /* drain lalu join semua thread coroutine */

#endif
