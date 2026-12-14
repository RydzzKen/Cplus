#ifndef CPLUS_REGEXP_H
#define CPLUS_REGEXP_H

#include "env.h"

/* Modul bawaan `regex` (POSIX ERE, ditulis dalam C).
 *
 *   regex.match(pola, teks [, flag])        -> dictionary match atau nil
 *   regex.search(pola, teks [, flag])       -> dictionary match atau nil
 *   regex.find_all(pola, teks [, flag])     -> array dictionary match
 *   regex.replace(pola, teks, ganti [, flag]) -> string
 *   regex.split(pola, teks [, flag])        -> array string
 *
 * Match dictionary berisi:
 *   text   : substring yang cocok
 *   index  : offset byte awal (0-based)
 *   length : panjang byte
 *   groups : array; groups[0] adalah seluruh match, groups[i] grup ke-i
 *            (nil kalau grup tidak ikut cocok)
 *
 * `flag` berupa string: "i" = case-insensitive, "m" = REG_NEWLINE
 * (`.` tidak cocok newline; `^`/`$` cocok di batas baris). Tanpa "m",
 * perilaku POSIX ERE biasa: `.` juga cocok newline dan `^`/`$` hanya
 * menunjuk awal/akhir seluruh teks.
 *
 * Pengganti mendukung `$0`..`$9` (grup; `$0` = seluruh match) dan `$$`
 * untuk tanda dolar literal. Grup yang tidak cocok menjadi string kosong.
 *
 * Pola dan teks tidak boleh mengandung byte NUL (regexec memakai string C).
 * Dipanggil evaluator dengan argumen yang sudah dihitung; nilai di args
 * tetap milik pemanggil (jangan di-free di sini). */
Value regex_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
