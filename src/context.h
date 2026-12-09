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
 *   - coroutine.c: identitas coroutine aktif pada thread ini
 *
 * Per-proses, hanya dibaca saat eksekusi berjalan (aman dibagi):
 *   - module.c : g_lib_dirs, g_user_modules, g_script_dir
 *   - eval.c   : argv skrip (argc/arg)
 *
 * Per-proses, resource bersama (aman selama hanya satu eksekusi berjalan;
 * worker paralel di batch B8 harus punya salinan sendiri):
 *   - module.c : cache modul (g_mods) dan env modul bawaan (g_native_envs)
 *   - sqlite.c : registry koneksi database
 *   - coroutine.c: registry/ready queue dan run token (dilindungi mutex)
 */

/* B5: setiap coroutine mempunyai pthread/stack sendiri agar setjmp/longjmp
 * selalu berada pada stack yang sama. Scheduler memberi run token hanya ke
 * satu coroutine; mutex hanya melindungi metadata scheduler, BUKAN Value/Env.
 * Evaluator memberi checkpoint di batas statement, sedangkan await menunggu
 * task dan melepas token. Blocking syscall masih menahan token sampai B6. */
/* Mutasi cache/env modul dilakukan tanpa checkpoint (module_import), karena
 * registry modul masih dibagi per proses dan tidak boleh terlihat setengah
 * terinisialisasi oleh coroutine lain. */

#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L
#error "C+ membutuhkan C11 untuk _Thread_local (lihat Makefile)"
#endif

#define CP_TLS _Thread_local

#endif
