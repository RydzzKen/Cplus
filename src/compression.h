#ifndef CPLUS_COMPRESSION_H
#define CPLUS_COMPRESSION_H

#include "env.h"

/* Driver native `compression_native` (ditulis dalam C; butuh zlib saat build).
 *
 *   gzip_compress(data[, level])       -> string biner
 *   gzip_decompress(data)              -> string atau nil
 *   zlib_compress(data[, level])       -> string biner
 *   zlib_decompress(data)              -> string atau nil
 *   deflate_compress(data[, level])    -> string biner (raw deflate)
 *   deflate_decompress(data)           -> string atau nil
 *   crc32(data) / adler32(data)        -> angka
 *   last_error()                       -> pesan kegagalan terakhir ("" kalau sukses)
 *
 * `level` adalah -1 (default zlib) sampai 9. Kompresi yang gagal (mis. kehabisan
 * memori) dan dekompresi data tidak valid mengembalikan nil; alasannya dibaca
 * lewat `last_error()`, mengikuti pola modul `socket`. Ukuran input dibatasi
 * 64 MiB dan hasil dekompresi 256 MiB untuk mencegah data bomb.
 *
 * Paket C+ `compression` di registry membungkus driver ini; modul ini tersedia
 * langsung tanpa `cplus install`. Tanpa zlib saat build, semua fungsi
 * kompresi memberi error jelas sementara modul lain tetap bekerja. */
Value compression_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
