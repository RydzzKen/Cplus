#ifndef CPLUS_SECRET_H
#define CPLUS_SECRET_H

#include "env.h"

/* Modul bawaan `secret`: read([prompt]) membaca satu baris dari /dev/tty
 * tanpa menampilkan karakter yang diketik. */
Value secret_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
