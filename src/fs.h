#ifndef CPLUS_FS_H
#define CPLUS_FS_H

#include "env.h"

/* Modul bawaan `fs` untuk operasi file teks dan direktori. */
Value fs_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
