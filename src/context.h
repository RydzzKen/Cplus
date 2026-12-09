#ifndef CPLUS_CONTEXT_H
#define CPLUS_CONTEXT_H

/* Batas antara state per-eksekusi dan state per-proses (batch B2).
 *
 * Interpreter ini dirancang untuk banyak eksekusi (coroutine) yang hanya
 * SATU berjalan pada satu waktu. State yang berubah selama evaluasi harus
 * per-eksekusi; kalau tidak, dua coroutine yang bergantian akan saling
 * merusak. Gunakan CP_TLS untuk state seperti itu.
 *
 * Per-eksekusi (CP_TLS):
 *   - error.c  : handler try/catch, pesan error, sumber error
 *   - eval.c   : nilai return yang sedang terbang, kedalaman panggilan
 *   - parser.c : sumber node yang sedang di-parse (untuk pesan error)
 *   - module.c : folder file yang sedang dijalankan (import relatif)
 *   - http.c   : status dan pesan error permintaan terakhir
 *   - shell.c  : pesan error perintah terakhir
 *   - net.c    : status operasi socket terakhir (net.last_error())
 *
 * Per-proses, hanya dibaca saat eksekusi berjalan (aman dibagi):
 *   - module.c : g_lib_dirs, g_user_modules, g_script_dir
 *   - eval.c   : argv skrip (argc/arg)
 *
 * Per-proses, resource bersama (aman selama hanya satu eksekusi berjalan;
 * worker paralel di batch B8 harus punya salinan sendiri):
 *   - module.c : cache modul (g_mods) dan env modul bawaan (g_native_envs)
 *   - sqlite.c : registry koneksi database
 */

#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L
#error "C+ membutuhkan C11 untuk _Thread_local (lihat Makefile)"
#endif

#define CP_TLS _Thread_local

#endif
