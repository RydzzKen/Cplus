#ifndef CPLUS_DOWNLOAD_H
#define CPLUS_DOWNLOAD_H

#include <stddef.h>

/* Unduh `url` ke `dest`. Mengembalikan 1 saat sukses. `err` (bila tidak NULL)
 * diisi pesan singkat untuk ditampilkan ke pengguna. */
int cp_download(const char *url, const char *dest, char *err, size_t errcap);

#endif
