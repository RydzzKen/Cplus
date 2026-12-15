#ifndef CPLUS_FS_H
#define CPLUS_FS_H

#include "env.h"

/* Modul bawaan `fs` untuk operasi file biner dan direktori.
 *
 *   fs.read/append/write, fs.exists/is_file/is_dir, fs.mkdir/list/rename/remove
 *   fs.size(path)                      -> ukuran file biasa (byte)
 *   fs.mtime(path)                     -> waktu modifikasi (timestamp detik)
 *   fs.read_range(path, offset, length)-> potongan file (dipotong di EOF)
 *   fs.realpath(path)                  -> path absolut tanpa symlink, atau nil
 *   fs.is_symlink(path)                -> apakah path itu symlink
 *   fs.stat(path)                      -> {mode, size, mtime, is_file, is_dir, is_symlink}
 *
 * read/read_range mendukung byte NUL dan membatasi ukuran ke 64 MiB.
 * Argumen path harus string tanpa NUL. */
Value fs_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
