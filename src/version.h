#ifndef CPLUS_VERSION_H
#define CPLUS_VERSION_H

/* Perbandingan versi sederhana: "0.10" > "0.9", "v1.2.3" == "1.2.3".
 * Mengembalikan <0, 0, >0 seperti strcmp. Bagian non-numerik setelah '-'
 * diperlakukan sebagai pre-release (lebih kecil dari rilis final). */
int cp_version_cmp(const char *a, const char *b);

/* Sarankan tag terdekat untuk tag yang tidak ditemukan. `tags` diurutkan dari
 * terbaru ke terlama (seperti respons GitHub API). Utamakan kecocokan prefix
 * (pilih yang terbaru), lalu jarak Levenshtein <= 2 (jarak terkecil; seri
 * memilih yang terbaru). Mengembalikan NULL bila tidak ada yang dekat. */
const char *cp_suggest_tag(const char *requested,
                           const char *const *tags, int count);

#endif
