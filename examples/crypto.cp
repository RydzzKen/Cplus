import "crypto"

let original = "C+ bytes"
let encoded = crypto.base64_encode(original)
print(encoded)
print(crypto.base64url_encode(original))
print(crypto.hex_encode(original))
print(crypto.url_encode("a b+c"))
print(crypto.base64_decode(encoded))

let binary = crypto.hex_decode("0061ff")
print("bytes:", len(binary), "roundtrip:", crypto.hex_decode(crypto.hex_encode(binary)) == binary)

let token = crypto.random_hex(16)
print("token hex length:", len(token))
print("secure compare:", crypto.timing_safe_equal("same", "same"))
print("hash shape:", crypto.is_sha256("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"))

print("repr:", crypto.repr(crypto.hex_decode("36006162ff0a27")))
let shown = crypto.random_repr(4)
print("random repr:", substr(shown, 0, 2) == "b'", len(shown) >= 7)
