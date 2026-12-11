#ifndef CPLUS_THREADING_H
#define CPLUS_THREADING_H

#include "env.h"

/* Modul bawaan `threading` (ditulis dalam C).
 * Argumen sudah dihitung oleh evaluator; nilai di args tetap milik pemanggil.
 *
 * Evaluator C+ tetap kooperatif: hanya satu coroutine yang menjalankan
 * interpreter pada satu waktu. Modul ini menyediakan informasi dan operasi
 * yang aman untuk model tersebut, bukan evaluasi paralel.
 *
 * threading.cpu_count()  jumlah CPU logis yang tersedia
 * threading.thread_id()  id thread OS tempat coroutine aktif berjalan
 * threading.yield()      beri kesempatan coroutine lain berjalan
 * threading.sleep(ms)    tidur tanpa menahan run token, jadi coroutine lain
 *                        tetap bisa berjalan selama menunggu */
Value threading_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
