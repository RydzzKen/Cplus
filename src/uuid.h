#ifndef CPLUS_UUID_H
#define CPLUS_UUID_H

#include "env.h"

/* Modul bawaan `uuid` (ditulis dalam C; tanpa dependensi).
 *
 *   uuid.v4()           -> string UUID versi 4 (acak)
 *   uuid.v7()           -> string UUID versi 7 (timestamp Unix milidetik)
 *   uuid.zero()         -> "00000000-0000-0000-0000-000000000000"
 *   uuid.is_valid(s)    -> bool
 *   uuid.parse(s)       -> dictionary atau nil
 *   uuid.to_bytes(s)    -> 16 byte biner atau nil
 *   uuid.from_bytes(s)  -> string kanonik atau nil
 *   uuid.version(s)     -> angka 0..15 atau nil
 *   uuid.variant(s)     -> "ncs", "rfc4122", "microsoft", "future", atau nil
 *
 * Fungsi yang menerima UUID sebagai teks menerima bentuk kanonik
 * (8-4-4-4-12) maupun 32 karakter hex, huruf besar atau kecil, dengan
 * awalan "urn:uuid:" dan tanda kurung kurawal opsional.
 *
 * uuid.parse(s) mengembalikan dictionary berisi:
 *   canonical : string kanonik huruf kecil
 *   hex       : 32 karakter hex huruf kecil
 *   bytes     : 16 byte biner (boleh berisi NUL)
 *   version   : angka 0..15
 *   variant   : "ncs", "rfc4122", "microsoft", atau "future"
 *   is_nil    : true kalau seluruh bit nol
 *
 * Byte acak diambil dari /dev/urandom. Parameter yang salah tipe atau
 * jumlahnya salah menjadi error; teks yang bukan UUID yang valid
 * menghasilkan nil (kecuali uuid.is_valid yang menghasilkan false).
 * Modul ini tidak menyimpan state, jadi aman dipanggil dari beberapa
 * coroutine. */
Value uuid_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
