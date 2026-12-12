#ifndef CPLUS_SYSUTIL_H
#define CPLUS_SYSUTIL_H

#include <stddef.h>

/* Helper filesystem/process kecil yang dipakai package manager dan
 * `cplus upgrade`. Semua path absolut atau relatif terhadap cwd. */

int sys_run(char *const argv[]);
int sys_run_quiet(char *const argv[]);
/* Jalankan perintah dengan stdout+stderr diarahkan ke `log` (dibuat bila
 * belum ada). Mengembalikan 1 bila exit code 0. */
int sys_run_log(char *const argv[], const char *log, int append);
/* Jalankan perintah, tangkap stdout ke `out` (selalu NUL-terminated, dipotong
 * bila melebihi kapasitas). Mengembalikan 1 bila exit code 0. */
int sys_run_capture(char *const argv[], char *out, size_t cap);

int sys_mkdir_p(const char *path);
int sys_join_path(char *out, size_t cap, const char *base, const char *leaf);
int sys_make_temp_dir(char *out, size_t cap, const char *home, const char *tag);
void sys_remove_tree(const char *path);

int sys_is_dir(const char *path);
int sys_is_dir_nosymlink(const char *path);
int sys_is_regular(const char *path);
int sys_is_regular_nosymlink(const char *path);
int sys_copy_file_atomic(const char *source, const char *dest, unsigned mode);

#endif
