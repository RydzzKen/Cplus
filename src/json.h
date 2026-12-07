#ifndef CPLUS_JSON_H
#define CPLUS_JSON_H

#include "env.h"

/* Modul bawaan `json` (ditulis dalam C, bukan file .cp).
 *   json.get(teks, path)  -> nilai di `path` dalam string JSON `teks`
 *   json.parse(teks)      -> seluruh dokumen sebagai nilai C+
 *   json.read(path)       -> parse isi file JSON sebagai nilai C+
 *
 * path memakai titik sebagai pemisah: "user.name", "items.0.title"
 * (angka dipakai sebagai indeks kalau yang dilewati adalah array).
 * path "" menunjuk ke seluruh dokumen.
 *
 * Hasil:
 *   string JSON            -> string (escape \n, \uXXXX, dst. sudah diurai)
 *   angka bulat 32-bit     -> angka
 *   true / false           -> boolean
 *   null                   -> nil
 *   angka desimal/eksponen/di luar 32-bit -> string berisi teks aslinya
 *                            (C+ belum punya float)
 *   json.get: objek/array -> teks JSON mentah, bisa dipanggil json.get lagi
 *   json.parse/read       -> objek/array menjadi dictionary/array C+
 *   path tidak ada, atau `teks` bukan JSON yang valid -> nil
 *
 *   json.quote(teks)      -> teks sebagai literal string JSON, lengkap dengan
 *                            tanda kutip; " \ dan karakter kontrol di-escape.
 *                            Dipakai untuk menyusun body JSON dari teks bebas.
 *   json.stringify(nilai) -> teks JSON untuk nilai C+ (string, number, float,
 *                            boolean, nil, array, dictionary).
 *
 * Dipanggil evaluator dengan argumen yang sudah dihitung; nilai di args
 * tetap milik pemanggil (jangan di-free di sini). */
Value json_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
