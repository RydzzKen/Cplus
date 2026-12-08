#ifndef CPLUS_CRYPTO_H
#define CPLUS_CRYPTO_H

#include "env.h"

/* Modul bawaan `crypto`.
 *
 *   base64_encode(s), base64_decode(s)
 *   base64url_encode(s), base64url_decode(s)
 *   hex_encode(s), hex_decode(s)
 *   url_encode(s), url_decode(s)
 *   random_bytes(n), random_hex(n), random_int(min, max)
 *   timing_safe_equal(a, b)
 *   is_md5(s), is_sha1(s), is_sha256(s)
 *   md5(s), sha1(s), sha256(s), sha512(s)
 *
 * Semua fungsi menerima/menghasilkan byte string dengan panjang eksplisit,
 * jadi hasil decode boleh berisi byte NUL. Fungsi decode mengembalikan nil
 * kalau input tidak valid. Sumber acak: /dev/urandom.
 *
 * Fungsi hash memakai OpenSSL EVP bila tersedia saat build. Tanpa OpenSSL,
 * fungsi hash memberi error jelas; fungsi lain tetap dapat digunakan. */
Value crypto_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
