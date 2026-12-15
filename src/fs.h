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
 *   fs.truncate(path, size)            -> potong/perpanjang file ke size byte
 *   fs.chmod(path, mode)               -> ubah permission (0..07777)
 *   fs.write_atomic(path, text)        -> tulis lewat file sementara + rename
 *
 * read/read_range mendukung byte NUL dan membatasi ukuran ke 64 MiB.
 * write_atomic menulis ke file sementara di direktori yang sama, memakai mode
 * file lama bila ada, lalu me-rename-nya secara atomik. Hard link ke file lama
 * tidak dipertahankan (inode baru), dan symlink ditulis ke targetnya.
 * Argumen path harus string tanpa NUL. */
Value fs_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
