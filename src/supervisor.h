#ifndef CPLUS_SUPERVISOR_H
#define CPLUS_SUPERVISOR_H

#include "env.h"

/* Modul bawaan `supervisor_native` (ditulis dalam C).
 *
 * Driver mesin untuk paket `supervisor` di registry. Modul ini mengelola
 * child sebagai coroutine/thread sendiri (bukan handle `threading`), memantau
 * penyelesaiannya lewat finish hook, lalu menjalankan strategi restart gaya
 * OTP: one_for_one, one_for_all, dan rest_for_one.
 *
 * Supervisor:
 *   start(specs [, opts]) -> handle
 *   run(specs [, opts]) -> status (blocking; raise bila gagal)
 *   stop(handle [, timeout_ms]) -> bool
 *   wait(handle) -> status (blocking; raise bila gagal)
 *   status(handle), reason(handle)
 *   which_children(handle), count_children(handle)
 *   restart_child(handle, id), terminate_child(handle, id)
 *
 * Spec anak: dictionary dengan key
 *   id (string/number, wajib), start (fn biasa, wajib), args (array),
 *   restart ("permanent"|"transient"|"temporary"), shutdown (ms|"brutal_kill"),
 *   type ("worker"|"supervisor").
 * Opsi: strategy, max_restarts (3), max_seconds (5), tick_ms (50), name.
 *
 * Cancel bersifat kooperatif: anak berhenti di checkpoint/park berikutnya,
 * jadi panggilan C yang sedang berjalan (mis. HTTP) baru selesai setelah
 * kembali. Anak dan monitor ditandai daemon supaya supervisor yang menganggur
 * tidak menahan akhir program; saat proses berakhir, anak dibatalkan seperti
 * thread daemon lainnya. */
Value supervisor_call(int line, const char *fn, int fnlen, Value *args, int argc);

/* Fork-safety: reset state supervisor di proses child. */
void supervisor_after_fork_child(void);
int  supervisor_count(void);          /* jumlah supervisor yang sedang aktif */
void supervisor_fork_lock(void);
void supervisor_fork_unlock(void);

#endif
