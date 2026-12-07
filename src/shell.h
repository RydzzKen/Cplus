#ifndef CPLUS_SHELL_H
#define CPLUS_SHELL_H

#include "env.h"

/* Modul bawaan `shell` (ditulis dalam C, POSIX).
 *   shell.run(cmd)     -> dictionary {status, out, err, ok} setelah menjalankan
 *                         `cmd` lewat "/bin/sh -c"; exit code bukan 0 bukan error,
 *                         cek status/ok. Error hanya kalau proses gagal dijalankan.
 *   shell.exec(cmd)    -> number exit code; stdout/stderr langsung ke proses pemanggil.
 *   shell.which(name)  -> path absolut perintah di PATH, atau nil kalau tidak ada.
 *
 * Dipanggil evaluator dengan argumen yang sudah dihitung; nilai di args
 * tetap milik pemanggil (jangan di-free di sini). */
Value shell_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
