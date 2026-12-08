#ifndef CPLUS_NET_H
#define CPLUS_NET_H

#include "env.h"

/* Modul bawaan `net` (POSIX socket, IPv4).
 *
 *   net.listen(port [, host]) -> fd server
 *       host default "127.0.0.1"; pakai "*" atau "0.0.0.0" untuk semua interface.
 *       port 0 membuat OS memilih port bebas (lihat net.port).
 *   net.connect(host, port)   -> fd client
 *   net.accept(server)        -> fd client (blocking)
 *   net.port(fd)              -> port yang benar-benar dipakai
 *   net.read(fd [, max])      -> string, atau nil saat koneksi ditutup/error
 *   net.write(fd, data)       -> jumlah byte terkirim, atau nil kalau gagal
 *   net.timeout(fd, ms)       -> true; batas baca/tulis (0 = tanpa batas)
 *   net.close(fd)             -> true
 *   net.select(read_fds, write_fds, timeout_ms)
 *       -> {"read": [...], "write": [...], "error": [...]}; timeout_ms 0 =
 *          langsung kembali. Memungkinkan event loop banyak koneksi tanpa
 *          thread, mis. di modul harbor.
 *
 * Socket diwakili nomor file descriptor (number). Operasi baca/tulis tetap
 * blocking; gunakan net.select untuk menunggu fd siap sebelum membaca.
 *
 * Dipanggil evaluator dengan argumen yang sudah dihitung; nilai di args
 * tetap milik pemanggil (jangan di-free di sini). */
Value net_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
