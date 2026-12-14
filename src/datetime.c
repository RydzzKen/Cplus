#define _POSIX_C_SOURCE 200809L
#include "datetime.h"
#include "error.h"
#include "coroutine.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, fnlen) == 0;
}

static void die_args(int line, const char *mod, const char *name, const char *want) {
    cp_report("Error line %d: %s.%s() requires %s\n", line, mod, name, want);
    cp_abort();
}

static void want_count(int line, const char *mod, const char *name, int argc, int lo, int hi) {
    if (argc < lo || argc > hi) {
        char msg[48];
        if (lo == hi) snprintf(msg, sizeof msg, "%d argument(s)", lo);
        else          snprintf(msg, sizeof msg, "%d to %d arguments", lo, hi);
        die_args(line, mod, name, msg);
    }
}

static void want_number(int line, const char *mod, const char *name, Value v, const char *what) {
    if (v.type != VAL_NUMBER) {
        cp_report("Error line %d: %s.%s() requires %s to be a number\n", line, mod, name, what);
        cp_abort();
    }
}

/* ---------------------------------------------------------------- time */

static long long mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void sleep_ms(long long ms) {
    struct timespec ts, rem;
    ts.tv_sec  = (time_t)(ms / 1000);
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &rem) != 0) {
        if (cp_co_is_main()) cp_sigint_check();
        ts = rem;
    }
}

Value time_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    static long long start_ms = -1;
    if (start_ms < 0) start_ms = mono_ms();

    if (fn_is(fn, fnlen, "now")) {
        want_count(line, "time", "now", argc, 0, 0);
        return value_number((int64_t)time(NULL));
    }
    if (fn_is(fn, fnlen, "clock")) {
        want_count(line, "time", "clock", argc, 0, 0);
        return value_number((int64_t)(mono_ms() - start_ms));
    }
    if (fn_is(fn, fnlen, "sleep") || fn_is(fn, fnlen, "sleep_ms")) {
        int ms_unit = fn_is(fn, fnlen, "sleep_ms");
        const char *name = ms_unit ? "sleep_ms" : "sleep";
        want_count(line, "time", name, argc, 1, 1);
        if (args[0].type != VAL_NUMBER && args[0].type != VAL_FLOAT) {
            cp_report("Error line %d: time.%s() requires %s to be a number\n",
                      line, name, ms_unit ? "milliseconds" : "seconds");
            cp_abort();
        }
        fflush(stdout);   /* supaya teks sebelum sleep langsung tampil */
        {
            __int128 ms;
            if (args[0].type == VAL_FLOAT) {
                /* float diterima (mis. time.sleep(0.5)): konversi ke ms dan
                 * bulatkan ke milidetik terdekat; nilai negatif/NaN ditolak
                 * karena !(v >= 0). Jepit ke maksimum supaya tak overflow. */
                double v = args[0].fval;
                if (!(v >= 0)) die_args(line, "time", name, "a non-negative number");
                double ms_d = ms_unit ? v : v * 1000.0;
                long long r = ms_d > 9.0e18 ? INT64_MAX
                                            : (long long)(ms_d + 0.5);
                ms = r;
            } else {
                if (args[0].ival < 0) die_args(line, "time", name, "a non-negative number");
                /* *1000 untuk satuan detik bisa overflow int64; jepit di
                 * __int128 ke maksimum (tidur "selamanya" tetap tidur). */
                ms = ms_unit ? (__int128)args[0].ival
                             : (__int128)args[0].ival * 1000;
                if (ms > INT64_MAX) ms = INT64_MAX;
            }
            sleep_ms((long long)ms);
        }
        return value_nil();
    }
    cp_report("Error line %d: module 'time' has no function '%.*s'\n", line, fnlen, fn);
    cp_abort();
}

/* ------------------------------------------------------------ datetime */

/* ts opsional (args[0]); tanpa argumen = sekarang */
static struct tm tm_of(int line, const char *name, Value *args, int argc) {
    want_count(line, "datetime", name, argc, 0, 1);
    time_t t = time(NULL);
    if (argc == 1) {
        want_number(line, "datetime", name, args[0], "the timestamp");
        t = (time_t)args[0].ival;
    }
    struct tm tmv;
    if (!localtime_r(&t, &tmv)) {
        cp_report("Error line %d: datetime.%s() timestamp is out of range\n",
                  line, name);
        cp_abort();
    }
    return tmv;
}

static Value str_of(const char *fmt, const struct tm *tmv) {
    char buf[256];
    size_t n = strftime(buf, sizeof buf, fmt, tmv);
    return value_string(buf, (int)n);
}

/* y/m/d/h/mi/s -> ts; hasil dicek balik supaya 30 Februari, jam 25, dll ditolak */
static Value make_ts(int y, int mo, int d, int h, int mi, int s) {
    int64_t yy = (int64_t)y - 1900;
    if (yy < INT_MIN || yy > INT_MAX) return value_nil();
    struct tm tmv;
    memset(&tmv, 0, sizeof tmv);
    tmv.tm_year = (int)yy; tmv.tm_mon = mo - 1; tmv.tm_mday = d;
    tmv.tm_hour = h; tmv.tm_min = mi; tmv.tm_sec = s;
    tmv.tm_isdst = -1;
    time_t t = mktime(&tmv);
    if (t == (time_t)-1 && !(y == 1969 && mo == 12 && d == 31)) return value_nil();
    if (tmv.tm_year != (int)yy || tmv.tm_mon != mo - 1 || tmv.tm_mday != d ||
        tmv.tm_hour != h || tmv.tm_min != mi || tmv.tm_sec != s) return value_nil();
    return value_number((int64_t)t);
}

Value datetime_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    struct tm tmv;

    if (fn_is(fn, fnlen, "now")) { want_count(line, "datetime", "now", argc, 0, 0); tmv = tm_of(line, "now", args, 0); return str_of("%Y-%m-%d %H:%M:%S", &tmv); }
    if (fn_is(fn, fnlen, "date")) { want_count(line, "datetime", "date", argc, 0, 1); tmv = tm_of(line, "date", args, argc); return str_of("%Y-%m-%d", &tmv); }
    if (fn_is(fn, fnlen, "time")) { want_count(line, "datetime", "time", argc, 0, 1); tmv = tm_of(line, "time", args, argc); return str_of("%H:%M:%S", &tmv); }

    if (fn_is(fn, fnlen, "year"))   { tmv = tm_of(line, "year",   args, argc); return value_number(tmv.tm_year + 1900); }
    if (fn_is(fn, fnlen, "month"))  { tmv = tm_of(line, "month",  args, argc); return value_number(tmv.tm_mon + 1); }
    if (fn_is(fn, fnlen, "day"))    { tmv = tm_of(line, "day",    args, argc); return value_number(tmv.tm_mday); }
    if (fn_is(fn, fnlen, "hour"))   { tmv = tm_of(line, "hour",   args, argc); return value_number(tmv.tm_hour); }
    if (fn_is(fn, fnlen, "minute")) { tmv = tm_of(line, "minute", args, argc); return value_number(tmv.tm_min); }
    if (fn_is(fn, fnlen, "second")) { tmv = tm_of(line, "second", args, argc); return value_number(tmv.tm_sec); }
    if (fn_is(fn, fnlen, "weekday")) {
        tmv = tm_of(line, "weekday", args, argc);
        return value_number(tmv.tm_wday == 0 ? 7 : tmv.tm_wday);   /* 1 = Senin ... 7 = Minggu */
    }
    if (fn_is(fn, fnlen, "yearday")) { tmv = tm_of(line, "yearday", args, argc); return value_number(tmv.tm_yday + 1); }

    if (fn_is(fn, fnlen, "format")) {
        want_count(line, "datetime", "format", argc, 2, 2);
        want_number(line, "datetime", "format", args[0], "the timestamp");
        if (args[1].type != VAL_STRING) die_args(line, "datetime", "format", "the format to be a string");
        if (memchr(args[1].sval, '\0', (size_t)args[1].slen))
            die_args(line, "datetime", "format", "the format not to contain NUL bytes");
        time_t t = (time_t)args[0].ival;
        if (!localtime_r(&t, &tmv))
            die_args(line, "datetime", "format", "a timestamp in range");
        return str_of(args[1].sval, &tmv);
    }

    if (fn_is(fn, fnlen, "format_utc")) {
        want_count(line, "datetime", "format_utc", argc, 2, 2);
        want_number(line, "datetime", "format_utc", args[0], "the timestamp");
        if (args[1].type != VAL_STRING) die_args(line, "datetime", "format_utc", "the format to be a string");
        if (memchr(args[1].sval, '\0', (size_t)args[1].slen))
            die_args(line, "datetime", "format_utc", "the format not to contain NUL bytes");
        time_t t = (time_t)args[0].ival;
        if (!gmtime_r(&t, &tmv))
            die_args(line, "datetime", "format_utc", "a timestamp in range");
        return str_of(args[1].sval, &tmv);
    }

    if (fn_is(fn, fnlen, "make")) {
        if (argc != 3 && argc != 6) die_args(line, "datetime", "make", "3 (y, m, d) or 6 (y, m, d, h, mi, s) arguments");
        int v[6] = {0, 0, 0, 0, 0, 0};
        for (int i = 0; i < argc; i++) {
            want_number(line, "datetime", "make", args[i], "every argument");
            if (args[i].ival < INT_MIN || args[i].ival > INT_MAX)
                return value_nil();   /* komponen tanggal muat di field int struct tm */
            v[i] = (int)args[i].ival;
        }
        return make_ts(v[0], v[1], v[2], v[3], v[4], v[5]);
    }

    if (fn_is(fn, fnlen, "parse")) {
        want_count(line, "datetime", "parse", argc, 1, 1);
        if (args[0].type != VAL_STRING) die_args(line, "datetime", "parse", "a string");
        if (memchr(args[0].sval, '\0', (size_t)args[0].slen)) return value_nil();
        int y, mo, d, h = 0, mi = 0, s = 0, used = 0;
        const char *str = args[0].sval;
        if (sscanf(str, "%d-%d-%d %d:%d:%d%n", &y, &mo, &d, &h, &mi, &s, &used) == 6 && str[used] == '\0')
            return make_ts(y, mo, d, h, mi, s);
        used = 0;
        if (sscanf(str, "%d-%d-%d%n", &y, &mo, &d, &used) == 3 && used > 0 && str[used] == '\0')
            return make_ts(y, mo, d, 0, 0, 0);
        return value_nil();
    }

    cp_report("Error line %d: module 'datetime' has no function '%.*s'\n", line, fnlen, fn);
    cp_abort();
}
