# Requires a C+ build with OpenSSL/libcrypto.
import "crypto"

let message = "The quick brown fox jumps over the lazy dog"
print("HMAC-SHA256:", crypto.hmac_sha256("key", message))

# Use a fresh random salt for each password and store it with the derived key.
let salt = crypto.random_bytes(16)
let derived = crypto.pbkdf2("example password", salt, 600000, 32)
print("Salt:", crypto.hex_encode(salt))
print("PBKDF2-HMAC-SHA256:", derived)

# Simpan hanya string ini; salt dan parameter sudah ikut terenkode.
let stored = crypto.password_hash("example password", {"iterations": 100000})
let valid = crypto.password_verify("example password", stored)
let invalid = crypto.password_verify("wrong password", stored)
print("Password verify:", valid, invalid)
