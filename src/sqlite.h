#ifndef CPLUS_SQLITE_H
#define CPLUS_SQLITE_H

#include "env.h"

/* Modul bawaan `sqlite`. SQLite dimuat dinamis agar header pengembang
 * SQLite tidak dibutuhkan saat membangun C+. */
Value sqlite_call(int line, const char *fn, int fnlen, Value *args, int argc);

/* Fase 0 fork-safety: buang handle database warisan tanpa menutupnya. */
void sqlite_after_fork_child(void);

#endif
