# Contoh ini membutuhkan build C+ dengan OpenSSL/libcrypto.
import "crypto"

let message = "abc"
print("md5:", crypto.md5(message))
print("sha1:", crypto.sha1(message))
print("sha256:", crypto.sha256(message))
print("sha512:", crypto.sha512(message))
