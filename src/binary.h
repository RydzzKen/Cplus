#ifndef CPLUS_BINARY_H
#define CPLUS_BINARY_H

#include "env.h"

/* Modul bawaan `binary` (ditulis dalam C; tanpa dependensi).
 *
 *   binary.pack(fmt, ...nilai)          -> string biner
 *   binary.unpack(fmt, data[, offset])  -> array nilai
 *   binary.unpack_one(fmt, data[, offset]) -> satu nilai
 *   binary.size(fmt)                    -> jumlah byte
 *
 * Format mengikuti gaya Python `struct`:
 *   b/B  int8/uint8        h/H  int16/uint16
 *   i/I  int32/uint32      q/Q  int64/uint64
 *   f    float32           d    float64
 *   c    1 byte string     s    string mentah (wajib diberi panjang: 4s)
 *   x    padding (tidak memakai nilai)
 *
 * Awalan urutan byte opsional: "<" little-endian, ">" big-endian,
 * "=" native, "!" network (big-endian). Tanpa awalan, big-endian dipakai
 * agar hasil sama di semua mesin. Angka sebelum kode berarti pengulangan,
 * mis. ">2I" atau "16B".
 *
 * Nilai integer harus muat di rentang kodenya. Nilai di luar rentang,
 * format tidak dikenal, dan data yang terlalu pendek menjadi error yang
 * dapat ditangkap try/catch. `unpack` mengembalikan setiap nilai sebagai
 * elemen array; `unpack_one` mewajibkan format menghasilkan tepat satu
 * nilai dan mengembalikannya langsung. */
Value binary_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
