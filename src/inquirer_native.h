#ifndef CPLUS_INQUIRER_NATIVE_H
#define CPLUS_INQUIRER_NATIVE_H

#include "env.h"

/* Modul bawaan `inquirer_native`: read_key() membaca satu tombol dari
 * controlling terminal tanpa echo dan mengembalikan nama tombol ("up",
 * "down", "enter", "space", atau satu karakter). Dipakai oleh
 * inquirer. */
Value inquirer_native_call(int line, const char *fn, int fnlen,
                             Value *args, int argc);

#endif
