#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "threading.h"
#include "error.h"
#include "coroutine.h"

#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, fnlen) == 0;
}

static void want_count(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: threading.%s() requires %d argument(s)\n",
                  line, name, want);
        cp_abort();
    }
}

/* Id thread OS pemanggil. Satu coroutine C+ berjalan pada satu pthread,
 * jadi nilai ini berganti saat kode berpindah coroutine. */
static int current_thread_id(void) {
#ifdef SYS_gettid
    return (int)syscall(SYS_gettid);
#else
    return (int)(uintptr_t)pthread_self();
#endif
}

static int cpu_count(void) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) n = 1;
    if (n > INT_MAX) n = INT_MAX;
    return (int)n;
}

static void sleep_ms(long long ms) {
    struct timespec ts, rem;
    ts.tv_sec  = (time_t)(ms / 1000);
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &rem) != 0) ts = rem;   /* lanjut kalau terpotong sinyal */
}

Value threading_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "cpu_count")) {
        want_count(line, "cpu_count", argc, 0);
        return value_number(cpu_count());
    }
    if (fn_is(fn, fnlen, "thread_id")) {
        want_count(line, "thread_id", argc, 0);
        return value_number(current_thread_id());
    }
    if (fn_is(fn, fnlen, "yield")) {
        want_count(line, "yield", argc, 0);
        cp_co_yield();
        return value_nil();
    }
    if (fn_is(fn, fnlen, "sleep")) {
        want_count(line, "sleep", argc, 1);
        if (args[0].type != VAL_NUMBER) {
            cp_report("Error line %d: threading.sleep() requires milliseconds "
                      "to be a number\n", line);
            cp_abort();
        }
        if (args[0].ival < 0) {
            cp_report("Error line %d: threading.sleep() requires a "
                      "non-negative number\n", line);
            cp_abort();
        }
        fflush(stdout);   /* supaya teks sebelum sleep langsung tampil */
        /* Lepaskan run token selama menunggu, seperti operasi worker. */
        cp_co_block_begin();
        sleep_ms(args[0].ival);
        cp_co_block_end();
        return value_nil();
    }

    cp_report("Error line %d: module 'threading' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
}
