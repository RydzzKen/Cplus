#ifndef CPLUS_PROCESS_H
#define CPLUS_PROCESS_H

#include "env.h"

/* Modul bawaan `process`: kontrol output proses tanpa lapisan `print`.
 *
 *   process.write(teks)     -> tulis byte teks ke stdout tanpa newline, lalu flush
 *   process.write_err(teks) -> tulis byte teks ke stderr tanpa newline, lalu flush
 *   process.flush()         -> flush stdout dan stderr
 *
 * Teks harus string dan boleh berisi byte NUL. Fungsi mengembalikan nil.
 * Dipakai untuk animasi/ketik per karakter yang butuh output langsung. */
Value process_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
