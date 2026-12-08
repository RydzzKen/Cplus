#ifndef CPLUS_FS_H
#define CPLUS_FS_H

#include "env.h"

/* Modul bawaan `fs` untuk operasi file teks dan direktori.
 *
 *   fs.read/append/write, fs.exists/is_file/is_dir, fs.mkdir/list/rename/remove
 *   fs.size(path)                      -> ukuran file biasa (byte)
 *   fs.mtime(path)                     -> waktu modifikasi (timestamp detik)
 *   fs.read_range(path, offset, length)-> potongan file (dipotong di EOF)
 *
 * read/read_range menolak byte NUL dan file lebih besar dari 64 MiB. */
Value fs_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
