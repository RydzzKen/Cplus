#ifndef CPLUS_CSV_H
#define CPLUS_CSV_H

#include "env.h"

/* Modul bawaan `csv` (ditulis dalam C; tanpa dependensi).
 *
 *   csv.parse(text[, opts])             -> array baris (array field string)
 *   csv.parse_objects(text[, opts])     -> array dictionary (baris pertama header)
 *   csv.stringify(rows[, opts])         -> string CSV
 *   csv.read(path[, opts])              -> array baris dari file
 *   csv.read_objects(path[, opts])      -> array dictionary dari file
 *   csv.write(path, rows[, opts])       -> true
 *
 * Opsi dictionary:
 *   delimiter    satu byte, default ","
 *   quote        satu byte, default '"'
 *   newline      "\n" (default) atau "\r\n" saat stringify
 *   quote_all    true untuk mengutip semua field saat stringify
 *   columns      array nama kolom
 *   header       true/false; untuk baris dictionary default true
 *
 * Parser mengikuti RFC 4180: field boleh mengandung delimiter, newline, dan
 * kutip yang di-escape sebagai dua kutip. Baris kosong di akhir tidak
 * menghasilkan baris tambahan; kutip yang tidak ditutup menjadi error.
 * `stringify` menerima array baris (array field) maupun array dictionary.
 * Untuk array dictionary, kolom diambil dari opsi `columns` atau kunci
 * dictionary pertama; header ditulis kecuali `header` bernilai false.
 *
 * Semua field hasil parse berupa string; nilai non-string saat stringify
 * diubah menjadi teks (number/float/bool), sedangkan nil menjadi field
 * kosong. Byte NUL diizinkan di dalam field. */
Value csv_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
