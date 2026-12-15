#ifndef CPLUS_CRYPTO_H
#define CPLUS_CRYPTO_H

#include "env.h"

/* Modul bawaan `crypto`.
 *
 *   base64_encode(s), base64_decode(s)
 *   base64url_encode(s), base64url_decode(s)
 *   hex_encode(s), hex_decode(s)
 *   xor(data, key) -> byte data di-XOR dengan key yang diulang
 *   url_encode(s), url_decode(s)
 *   random_bytes(n), random_hex(n), random_int(min, max)
 *   repr(s), random_repr(n)
 *   timing_safe_equal(a, b)
 *   hmac_sha256(key, data), pbkdf2(password, salt, iterations, len)
 *   password_hash(password [, options]), password_verify(password, hash)
 *   aes_gcm_encrypt(key, nonce, plaintext [, aad])
 *     -> {ciphertext, tag} (hex); aes_gcm_decrypt(key, nonce, ct, tag [, aad])
 *     -> plaintext or nil when authentication fails
 *   ed25519_keygen() -> {private, public} (hex, 32-byte seed)
 *   ed25519_public_key(private), ed25519_sign(private, data),
 *   ed25519_verify(public, data, signature)
 *   is_md5(s), is_sha1(s), is_sha256(s)
 *   md5(s), sha1(s), sha256(s), sha512(s)
 *
 * Semua fungsi menerima/menghasilkan byte string dengan panjang eksplisit,
 * jadi hasil decode boleh berisi byte NUL. Fungsi decode mengembalikan nil
 * kalau input tidak valid. Sumber acak: /dev/urandom.
 *
 * Hash, HMAC, dan PBKDF2 memakai OpenSSL bila tersedia saat build. Tanpa
 * OpenSSL, fungsi-fungsi itu memberi error jelas; fungsi lain tetap dapat digunakan. */
Value crypto_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
