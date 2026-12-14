# Modul uuid: v4, v7, validasi, parsing, dan format.
import "uuid"

let a = uuid.v4()
let b = uuid.v4()
print(len(a), uuid.version(a), uuid.variant(a))
print(b != a)

let c = uuid.v7()
print(len(c), uuid.version(c), uuid.variant(c))

print(uuid.zero())
print(uuid.is_valid(uuid.zero()))
print(uuid.is_valid("550e8400-e29b-41d4-a716-446655440000"))
print(uuid.is_valid("550e8400e29b41d4a716446655440000"))
print(uuid.is_valid("550e8400-e29b-41d4-a716-44665544000"))
print(uuid.is_valid("URN:UUID:{550E8400-E29B-41D4-A716-446655440000}"))

let p = uuid.parse("550e8400-e29b-41d4-a716-446655440000")
print(p.version, p.variant, p.is_nil)
print(p.canonical)
print(p.hex)
print(len(p.bytes))

let raw = uuid.to_bytes("550e8400-e29b-41d4-a716-446655440000")
print(uuid.from_bytes(raw))

print(uuid.version("bukan-uuid"))
print(uuid.from_bytes("pendek"))
