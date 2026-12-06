#ifndef CPLUS_HTTP_H
#define CPLUS_HTTP_H

#include "env.h"

/* Modul bawaan `http` (ditulis dalam C, bukan file .cp).
 *   http.get(url)          -> objek respons; error (bisa di-catch) kalau gagal terhubung
 *   http.post(url, data)   -> idem, data dikirim sebagai application/x-www-form-urlencoded
 *   http.post_json(url, body) -> idem, body (teks JSON) dikirim dengan header
 *                            "Content-Type: application/json"
 *   http.status()          -> kode status HTTP request terakhir (0 kalau gagal)
 *   http.error()           -> pesan error request terakhir (string kosong kalau sukses)
 *
 * Objek respons: res.status_code (angka), res.text (string), res.ok (true kalau 200-299),
 * dan res.headers (dictionary; nama header huruf kecil, duplikat memakai nilai terakhir).
 * print(res) dan "${res}" menampilkan res.text.
 *
 * Dipanggil evaluator dengan argumen yang sudah dihitung; nilai di args
 * tetap milik pemanggil (jangan di-free di sini). */
Value http_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
