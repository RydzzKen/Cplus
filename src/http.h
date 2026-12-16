#ifndef CPLUS_HTTP_H
#define CPLUS_HTTP_H

#include "env.h"
#include "worker_pool.h"

#include <stddef.h>

/* Modul bawaan `http` (ditulis dalam C, bukan file .cp).
 *   http.get(url [, options])           -> objek respons
 *   http.post(url, data [, options])    -> idem, data dikirim sebagai
 *                                          application/x-www-form-urlencoded
 *   http.post_json(url, body [, options]) -> idem, body (teks JSON) dikirim dengan
 *                                          header "Content-Type: application/json"
 *   http.request(method, url [, options]) -> method apa pun (GET/POST/PUT/...),
 *                                          body diambil dari options.body
 *   http.status()                       -> kode status HTTP request terakhir
 *   http.error()                        -> pesan error request terakhir
 *
 * `options` adalah dictionary opsional:
 *   headers           dictionary nama -> nilai (string, atau array string untuk
 *                     header berulang); nama dipertahankan apa adanya
 *   timeout           detik total per request (default 30)
 *   connect_timeout   detik untuk menyambung (default 10)
 *   max_redirects     jumlah redirect maksimum (default 10; 0 = jangan ikuti)
 *   follow_redirects  boolean (default true)
 *   proxy             URL proxy, mis. "http://127.0.0.1:8080"
 *   user_agent        string User-Agent
 *   body              (khusus http.request) string body
 *   json              (khusus http.request) true = tambah Content-Type: application/json
 *
 * Objek respons: res.status_code (angka), res.text (string), res.ok (true kalau 200-299),
 * res.headers (dictionary; nama header huruf kecil, duplikat memakai nilai terakhir),
 * res.headers_all (dictionary nama -> array semua nilai, termasuk duplikat), dan
 * res.cookies (array nilai header Set-Cookie).
 * print(res) dan "${res}" menampilkan res.text.
 *
 * Dipanggil evaluator dengan argumen yang sudah dihitung; nilai di args
 * tetap milik pemanggil (jangan di-free di sini). */
Value http_call(int line, const char *fn, int fnlen, Value *args, int argc);

/* Worker-only HTTP path. Input/output are byte buffers; this function must
 * never construct Values, touch Env, or report interpreter errors. */
void http_worker_request(CPWorkerJob *job,
                         const unsigned char *url, size_t url_len,
                         const unsigned char *config, size_t config_len,
                         CPWorkerResult *result);

/* Fase 0 fork-safety: reset state http/libcurl warisan di proses child. */
void http_after_fork_child(void);

#endif
