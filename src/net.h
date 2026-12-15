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
 *   net.close(fd)             -> true; ikut menutup sesi TLS pada fd
 *   net.select(read_fds, write_fds, timeout_ms)
 *       -> {"read": [...], "write": [...], "error": [...]}; timeout_ms 0 =
 *          langsung kembali. Memungkinkan event loop banyak koneksi tanpa
 *          thread, mis. di modul harbor.
 *
 * Primitif tingkat fd (dipakai facade external `socket`):
 *   net.socket(family, type [, protocol]) -> fd
 *       family hanya AF_INET (2); type SOCK_STREAM (1), SOCK_DGRAM (2),
 *       atau SOCK_RAW (3); protocol 0-255 (mis. 1 = ICMP untuk raw).
 *       SOCK_RAW tetap mengikuti izin OS (CAP_NET_RAW/root).
 *   net.bind(fd, host, port) -> true                host "*" = semua interface.
 *   net.listen_fd(fd [, backlog]) -> true
 *   net.connect_fd(fd, host, port [, timeout_ms]) -> true
 *       timeout_ms -1 (default) = blocking; gagal/timeout/refused -> nil,
 *       beda dari net.connect yang abort.
 *   net.accept_addr(fd) -> [fd_client, [host, port]]
 *   net.sendto(fd, data, host, port) -> byte terkirim
 *   net.recvfrom(fd [, max]) -> [data, [host, port]]
 *   net.getsockname(fd) / net.getpeername(fd) -> [host, port]
 *   net.shutdown(fd, how) -> true                   how 0/1/2 = RD/WR/RDWR
 *   Kegagalan primitif ini mengembalikan nil dengan net.last_error()
 *   ("timeout", "connection_refused", "resolve_error", "would_block",
 *   "closed", "error"); kesalahan pemakaian (tipe/jumlah argumen) tetap abort.
 *
 * TLS (opsional; butuh OpenSSL libssl saat build):
 *   net.tls_available() -> bool
 *   net.connect_tls(host, port [, options]) -> fd   client + handshake
 *   net.tls_wrap(fd [, options]) -> fd              bungkus fd client/server;
 *       mengembalikan fd yang sama sehingga read/write/close otomatis TLS.
 *   net.tls_accept(server_fd [, options]) -> [fd, [host, port]]
 *       accept + handshake sisi server (options.server selalu true).
 *   net.tls_peer_cert(fd) -> dict, atau nil         sertifikat peer
 *   net.tls_info(fd) -> dict                        protokol, cipher, ALPN,
 *       server_name, verified, session_reused
 *   net.tls_last_error() -> string                  detail error OpenSSL
 *   options: server, verify, server_name, ca_file, ca_path, cert_file,
 *   key_file, min_version, max_version, ciphers, ciphersuites, alpn, timeout.
 *   Client default verify=true dan memakai CA sistem; server default
 *   verify=false dan wajib cert_file+key_file. Handshake selalu melepas run
 *   token selama menunggu dan menghormati timeout (ms, -1 = tanpa batas).
 *   Kegagalan handshake mengembalikan nil dengan last_error "tls_error" atau
 *   "tls_verify"; fd tidak ditutup oleh tls_wrap (connect_tls menutupnya).
 *
 * Socket diwakili nomor file descriptor (number). Operasi baca/tulis tetap
 * blocking; gunakan net.select untuk menunggu fd siap sebelum membaca.
 *
 * Dipanggil evaluator dengan argumen yang sudah dihitung; nilai di args
 * tetap milik pemanggil (jangan di-free di sini). */
Value net_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
