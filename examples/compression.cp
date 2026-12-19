# Modul compression_native: gzip, zlib, deflate, dan checksum.
import "compression_native"

let text = "hello hello hello hello hello hello"
let gz = compression_native.gzip_compress(text, 9)
print(len(gz) > 0, len(gz) < len(text))
print(compression_native.gzip_decompress(gz) == bytes(text))

let zl = compression_native.zlib_compress(text)
print(compression_native.zlib_decompress(zl) == bytes(text))

let df = compression_native.deflate_compress(text)
print(compression_native.deflate_decompress(df) == bytes(text))

print(compression_native.crc32("abc"))
print(compression_native.adler32("abc"))

print(compression_native.gzip_decompress("bukan data"))
print(compression_native.last_error() != "")
