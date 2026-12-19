#ifndef CPLUS_ARGPARSE_H
#define CPLUS_ARGPARSE_H

#include "env.h"

/* Modul bawaan `argparse` (ditulis dalam C; tanpa dependensi).
 *
 *   argparse.create([desc])                    -> objek parser
 *   argparse.add(p, name [, opts])             -> daftarkan flag
 *   argparse.find_spec(p, name)                -> spec flag atau nil
 *   argparse.usage(p)                          -> cetak bantuan (nil)
 *   argparse.convert_value(flag, spec, raw)    -> nilai sesuai tipe spec
 *   argparse.parse(p)                          -> {values, args}
 *
 * Opsi `add`: type ("string"|"int"|"float"|"bool", default "string"),
 * short (mis. "-p"), default, required (boolean), help (string).
 *
 * `parse` membaca argumen skrip lewat argc()/arg(i), mendukung `--`,
 * `--flag=nilai`, `-h`/`--help`, tipe int/float, flag wajib, dan nilai
 * default. Error argumen dilaporkan sebagai error C+ yang dapat ditangkap
 * try/catch dengan exit code 1; `-h`/`--help` mencetak usage lalu exit 0. */
Value argparse_call(int line, const char *fn, int fnlen,
                    Value *args, int argc);

#endif
