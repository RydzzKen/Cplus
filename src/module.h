#ifndef CPLUS_MODULE_H
#define CPLUS_MODULE_H

#include "ast.h"
#include "env.h"

typedef void (*ModuleRunner)(Node *prog, Env *env);

/* Siapkan jalur pencarian modul.
 *   argv0       : untuk menemukan folder binary (lib/ ada di sebelahnya)
 *   script_path : file .cp yang dijalankan (NULL kalau REPL) */
void module_init(const char *argv0, const char *script_path);

/* Ganti runner eksekusi modul (default: evaluator AST). VM memasang runner
 * bytecode agar import/modul memakai backend yang sama. */
void module_set_runner(ModuleRunner runner);

/* Jalankan `import "..."`: cari file, muat sekali (cache), lalu
 * daftarkan sebagai variabel bernama sama dengan nama file. */
void module_import(Node *n, Env *into);
void module_import_spec(const char *spec, int spec_len,
                        const char *symbol, int symbol_len,
                        const char *alias, int alias_len,
                        Env *into, int line);

/* try/catch: simpan keadaan pemuat modul, dan kembalikan kalau error terjadi
 * di tengah import (modul setengah jadi dibuang, folder sekarang dipulihkan). */
typedef struct { int count; char dir[4096]; } ModMark;
void module_mark(ModMark *m);
void module_rollback(const ModMark *m);

/* REPL: bersihkan state modul setelah error di tengah import */
void module_reset(void);

/* Spawn/forkserver: muat file .cp sebagai modul dan kembalikan Env
 * top-level-nya. __name__ berisi nama file tanpa ekstensi dan .cp (bukan
 * "__main__"), sehingga guard if __name__ == "__main__" tidak ikut jalan.
 * Mengembalikan NULL kalau file tidak dapat dibuka. */
Env *module_env_for_file(const char *path);
const char *module_main_path(void);

/* Fork-safety: bersihkan flag loading warisan di proses child. */
void module_after_fork_child(void);

#endif
