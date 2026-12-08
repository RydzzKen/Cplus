#ifndef CPLUS_DATETIME_H
#define CPLUS_DATETIME_H

#include "env.h"

/* Modul bawaan `time` dan `datetime` (ditulis dalam C).
 * Argumen sudah dihitung oleh evaluator; nilai di args tetap milik pemanggil.
 *
 * time.now()            detik sejak epoch (1970-01-01 UTC)
 * time.clock()          milidetik sejak program mulai (monotonic)
 * time.sleep(detik)     tidur; time.sleep_ms(ms) dalam milidetik
 *
 * datetime.now()        "2026-12-06 14:30:05" (zona waktu lokal)
 * datetime.date()       "2026-12-06"    datetime.time()  "14:30:05"
 * datetime.year/month/day/hour/minute/second([ts])
 * datetime.weekday([ts])   1 = Senin ... 7 = Minggu
 * datetime.yearday([ts])   1..366
 * datetime.format(ts, fmt) format strftime, mis. "%d/%m/%Y"
 * datetime.format_utc(ts, fmt)  format strftime dalam UTC
 * datetime.make(y, m, d [, h, mi, s])   -> ts, nil kalau tanggal tidak valid
 * datetime.parse("YYYY-MM-DD[ HH:MM:SS]") -> ts, nil kalau salah format */
Value time_call(int line, const char *fn, int fnlen, Value *args, int argc);
Value datetime_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
