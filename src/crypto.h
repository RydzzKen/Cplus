#ifndef CPLUS_CRYPTO_H
#define CPLUS_CRYPTO_H

#include "env.h"

/* Modul bawaan `crypto` (fase 1: encoding dan data acak).
 *
 *   base64_encode(s), base64_decode(s)
 *   base64url_encode(s), base64url_decode(s)
 *   hex_encode(s), hex_decode(s)
 *   url_encode(s), url_decode(s)
 *   random_bytes(n), random_hex(n), random_int(min, max)
 *   timing_safe_equal(a, b)
 *   is_md5(s), is_sha1(s), is_sha256(s)
 *
 * Semua fungsi menerima/menghasilkan byte string dengan panjang eksplisit,
 * jadi hasil decode boleh berisi byte NUL. Fungsi decode mengembalikan nil
 * kalau input tidak valid. Sumber acak: /dev/urandom.
 *
 * Fase 2 (hash md5/sha1/sha256/sha512) belum ada di modul ini. */
Value crypto_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
