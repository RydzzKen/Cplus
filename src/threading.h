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
 * threading.switch_interval([ms])  baca interval saklar checkpoint (ms);
 *                        dengan argumen, set dan kembalikan nilai lama.
 *                        Default 5 ms; 0 berarti saklar di tiap checkpoint
 * threading.sleep(ms)    tidur tanpa menahan run token, jadi coroutine lain
 *                        tetap bisa berjalan selama menunggu
 *
 * Primitif sinkronisasi (handle integer dari tabel di threading.c):
 * event_new/set/clear/wait/is_set, lock_new/acquire/release/locked,
 * rlock_new/acquire/release/locked, semaphore_new,
 * bounded_semaphore_new, semaphore_acquire/release,
 * condition_new(lock)/wait/notify/notify_all,
 * barrier_new/parties/n_waiting/wait/abort/reset/broken.
 * Operasi tunggu menerima timeout_ms opsional (-1 atau tanpa argumen berarti
 * tanpa batas) dan mengembalikan false bila tenggat habis; pemakaian salah
 * menghasilkan error keras.
 *
 * Thread sebagai objek (handle dari tabel yang sama):
 * thread_new(fn [, args [, name [, daemon]]]), thread_start(t),
 * thread_daemon(t), thread_set_daemon(t, bool) (hanya sebelum start),
 * thread_join(t [, timeout_ms]) -> bool, thread_is_alive(t),
 * thread_cancel(t [, timeout_ms]) -> bool (minta berhenti di checkpoint/park,
 * lalu tunggu sampai selesai; thread yang dibatalkan bukan error),
 * thread_name(t), thread_error(t) (nil bila tidak ada error),
 * thread_ident(t), thread_native_id(t),
 * current_thread(), main_thread(), active_count(), thread_enumerate().
 * thread_new hanya menyimpan fungsi dan salinan argumen; badan fungsi baru
 * berjalan di coroutine thread sesudah thread_start. Saat program berakhir,
 * thread non-daemon ditunggu sampai selesai; thread daemon dibatalkan pada
 * checkpoint/park berikutnya dan tidak ditunggu pekerjaannya selesai.
 *
 * Timer: timer_new(ms, fn [, args]), timer_start(t), timer_cancel(t).
 * Cancel menandai timer yang belum menembak supaya fungsi target dilewati.
 *
 * Local thread: local_new(), local_set(l, key, value), local_get(l, key)
 * (nil bila kunci belum diset pada coroutine pemanggil). */
Value threading_call(int line, const char *fn, int fnlen, Value *args, int argc);

/* Fase 0 fork-safety: reset state sinkronisasi warisan di proses child. */
void threading_after_fork_child(void);

#endif
