# Modul binary: pack/unpack integer, float, string, dan padding.
import "binary"
import "crypto"

print(crypto.hex_encode(binary.pack(">I", 12345)))
print(binary.unpack_one(">I", binary.pack(">I", 12345)))
print(binary.size(">2I"))

print(crypto.hex_encode(binary.pack("<H", 258)))
print(binary.unpack("<h", crypto.hex_decode("feff")))
print(binary.unpack_one("4s", "abcd"))
print(binary.unpack_one(">H", crypto.hex_decode("0102")))

print(binary.unpack(">fd", binary.pack(">fd", 1.5, 2.25)))
print(crypto.hex_encode(binary.pack(">2xI", 1)))

let buf = binary.pack(">H", 4660)
print(binary.unpack(">H", buf, 0))
