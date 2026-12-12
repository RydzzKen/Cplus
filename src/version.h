#ifndef CPLUS_VERSION_H
#define CPLUS_VERSION_H

/* Perbandingan versi sederhana: "0.10" > "0.9", "v1.2.3" == "1.2.3".
 * Mengembalikan <0, 0, >0 seperti strcmp. Bagian non-numerik setelah '-'
 * diperlakukan sebagai pre-release (lebih kecil dari rilis final). */
int cp_version_cmp(const char *a, const char *b);

#endif
