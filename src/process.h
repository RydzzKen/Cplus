#ifndef CPLUS_PROCESS_H
#define CPLUS_PROCESS_H

#include "env.h"

/* Modul bawaan `process`: output mentah dan pengelolaan proses eksternal.
 *
 * Output:
 *   process.write(teks)       -> tulis byte teks ke stdout tanpa newline, lalu flush
 *   process.write_err(teks)   -> tulis byte teks ke stderr tanpa newline, lalu flush
 *   process.flush()           -> flush stdout dan stderr
 *
 * Proses:
 *   process.spawn(argv)                    -> handle proses, atau nil + last_error
 *   process.read(handle [, max [, timeout]])     -> bytes stdout, atau nil
 *   process.read_err(handle [, max [, timeout]]) -> bytes stderr, atau nil
 *   process.write(handle, data)            -> jumlah byte ke stdin, atau nil
 *   process.wait(handle [, timeout_ms])    -> kode keluar, atau nil saat timeout
 *   process.kill(handle [, signal])        -> true bila sinyal terkirim
 *   process.close(handle)                  -> hentikan (bila masih hidup), reaped, tutup
 *   process.pid(handle)                    -> pid proses
 *   process.last_error()                   -> status operasi terakhir
 *
 * `timeout_ms` -1 (default) berarti tanpa batas; `0` langsung kembali.
 * Keluarga spawn/read/write/wait/kill/close mengembalikan nilai gagal alih-alih
 * melempar error; `last_error()` menjelaskan alasannya. Argumen dengan tipe
 * salah tetap menjadi error C+ yang dapat ditangkap `try`.
 */
Value process_call(int line, const char *fn, int fnlen, Value *args, int argc);
void process_shutdown(void);

#endif
