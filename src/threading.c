#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "threading.h"
#include "error.h"
#include "coroutine.h"
#include "eval.h"

#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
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
    while (nanosleep(&ts, &rem) != 0) {
        /* terpotong sinyal: bila Ctrl+C dan kita coroutine utama, lempar
         * KeyboardInterrupt; selain itu lanjutkan sisa tidur */
        if (cp_co_is_main()) cp_sigint_check();
        ts = rem;
    }
}

/* Tabel handle primitif sinkronisasi. Id yang dikembalikan ke skrip adalah
 * indeks tabel; slot tidak pernah dipakai ulang selama proses berjalan. */
enum {
    SYNC_LOCK = 0,
    SYNC_RLOCK,
    SYNC_EVENT,
    SYNC_SEMAPHORE,
    SYNC_CONDITION,
    SYNC_BARRIER,
    SYNC_THREAD,
    SYNC_TIMER,
    SYNC_LOCAL
};

typedef struct {
    int co_id;
    Value dict;
} LocalEntry;

typedef struct SyncHandle {
    int kind;
    int id;
    CpCoWaitQueue *queue;
    int waiters;
    /* lock dan rlock */
    int locked;
    int owner;
    int depth;
    /* event */
    int is_set;
    /* semaphore */
    int value;
    int max_value;
    int bounded;
    /* condition */
    int lock_handle;
    /* barrier */
    int parties;
    int waiting;
    int generation;
    int broken;
    int trip_generation;
    /* thread */
    int co_id;
    char *name;
    int daemon;
    int is_main;
    int started;
    int finished;
    int failed;
    char error[1024];
    /* timer */
    Value fn;
    Value *targs;
    int nargs;
    int delay_ms;
    int cancelled;
    int fired;
    int done;
    /* local */
    LocalEntry *local_entries;
    int local_count;
    int local_cap;
} SyncHandle;

static SyncHandle **g_sync_handles = NULL;
static int g_sync_count = 0;
static int g_sync_capacity = 0;
static int g_thread_counter = 0;
static int g_main_thread_handle = -1;
static int g_hooks_registered = 0;

static const char *sync_kind_name(int kind) {
    switch (kind) {
        case SYNC_LOCK:       return "lock";
        case SYNC_RLOCK:      return "rlock";
        case SYNC_EVENT:      return "event";
        case SYNC_SEMAPHORE:  return "semaphore";
        case SYNC_CONDITION:  return "condition";
        case SYNC_BARRIER:    return "barrier";
        case SYNC_THREAD:     return "thread";
        case SYNC_TIMER:      return "timer";
        case SYNC_LOCAL:      return "local";
        default:              return "sync";
    }
}

static SyncHandle *sync_new(int line, const char *fn, int kind) {
    if (g_sync_count == g_sync_capacity) {
        int capacity = g_sync_capacity ? g_sync_capacity * 2 : 16;
        SyncHandle **grown = realloc(g_sync_handles,
                                     (size_t)capacity * sizeof(*grown));
        if (!grown) {
            cp_report("Error line %d: threading.%s() out of memory\n", line, fn);
            cp_abort();
        }
        g_sync_handles = grown;
        g_sync_capacity = capacity;
    }
    SyncHandle *handle = calloc(1, sizeof(*handle));
    if (!handle) {
        cp_report("Error line %d: threading.%s() out of memory\n", line, fn);
        cp_abort();
    }
    handle->kind = kind;
    handle->id = g_sync_count;
    handle->co_id = -1;
    handle->owner = -1;
    handle->lock_handle = -1;
    handle->queue = cp_co_wait_queue_new();
    if (!handle->queue) {
        cp_report("Error line %d: threading.%s() out of memory\n", line, fn);
        cp_abort();
    }
    g_sync_handles[g_sync_count] = handle;
    return g_sync_handles[g_sync_count++];
}

static SyncHandle *sync_at(int line, const char *fn, Value v, int kind) {
    if (v.type != VAL_NUMBER || v.ival < 0 || v.ival >= g_sync_count ||
        !g_sync_handles[v.ival] || g_sync_handles[v.ival]->kind != kind) {
        cp_report("Error line %d: threading.%s() requires a valid %s handle\n",
                  line, fn, sync_kind_name(kind));
        cp_abort();
    }
    return g_sync_handles[v.ival];
}

static SyncHandle *sync_lock_at(int line, const char *fn, Value v) {
    if (v.type == VAL_NUMBER && v.ival >= 0 && v.ival < g_sync_count &&
        g_sync_handles[v.ival] &&
        (g_sync_handles[v.ival]->kind == SYNC_LOCK ||
         g_sync_handles[v.ival]->kind == SYNC_RLOCK))
        return g_sync_handles[v.ival];
    cp_report("Error line %d: threading.%s() requires a valid lock handle\n",
              line, fn);
    cp_abort();
}

static void thread_finish_hook(int co_id);

static void ensure_sync_hooks(void) {
    if (g_hooks_registered) return;
    cp_co_init();
    cp_co_set_finish_hook(thread_finish_hook);
    g_hooks_registered = 1;
}

static void local_cleanup_co(int co_id) {
    for (int i = 0; i < g_sync_count; i++) {
        SyncHandle *handle = g_sync_handles[i];
        if (!handle || handle->kind != SYNC_LOCAL) continue;
        int j = 0;
        while (j < handle->local_count) {
            if (handle->local_entries[j].co_id == co_id) {
                value_free(handle->local_entries[j].dict);
                handle->local_entries[j] = handle->local_entries[handle->local_count - 1];
                handle->local_count--;
            } else {
                j++;
            }
        }
    }
}

static void timer_release_resources(SyncHandle *handle) {
    value_free(handle->fn);
    handle->fn = value_nil();
    for (int i = 0; i < handle->nargs; i++) value_free(handle->targs[i]);
    free(handle->targs);
    handle->targs = NULL;
    handle->nargs = 0;
}

static void thread_finish_hook(int co_id) {
    for (int i = 0; i < g_sync_count; i++) {
        SyncHandle *handle = g_sync_handles[i];
        if (!handle) continue;
        if (handle->kind == SYNC_THREAD && handle->started &&
            handle->co_id == co_id && !handle->finished) {
            handle->finished = 1;
            handle->failed = cp_co_failed(co_id) == 1;
            cp_co_error_copy(co_id, handle->error, sizeof(handle->error));
            cp_co_wake_all(handle->queue);
        } else if (handle->kind == SYNC_TIMER && handle->started &&
                   handle->co_id == co_id && !handle->done) {
            handle->done = 1;
            timer_release_resources(handle);
        }
    }
    local_cleanup_co(co_id);
}

static void thread_refresh(SyncHandle *handle) {
    if (handle->kind != SYNC_THREAD || !handle->started || handle->finished ||
        handle->co_id < 0)
        return;
    if (cp_co_is_done(handle->co_id) == 1) {
        handle->finished = 1;
        handle->failed = cp_co_failed(handle->co_id) == 1;
        cp_co_error_copy(handle->co_id, handle->error, sizeof(handle->error));
    }
}

static SyncHandle *thread_find_by_co(int co_id) {
    for (int i = 0; i < g_sync_count; i++) {
        SyncHandle *handle = g_sync_handles[i];
        if (handle && handle->kind == SYNC_THREAD && handle->started &&
            handle->co_id == co_id)
            return handle;
    }
    return NULL;
}

static SyncHandle *thread_ensure_main(int line, const char *fn) {
    if (g_main_thread_handle >= 0) return g_sync_handles[g_main_thread_handle];
    ensure_sync_hooks();
    SyncHandle *handle = sync_new(line, fn, SYNC_THREAD);
    handle->co_id = 0;
    handle->started = 1;
    handle->is_main = 1;
    handle->name = malloc(strlen("MainThread") + 1);
    if (!handle->name) {
        cp_report("Error line %d: threading.%s() out of memory\n", line, fn);
        cp_abort();
    }
    strcpy(handle->name, "MainThread");
    g_main_thread_handle = handle->id;
    return handle;
}

static void thread_default_name(SyncHandle *handle) {
    char buf[32];
    snprintf(buf, sizeof(buf), "Thread-%d", ++g_thread_counter);
    handle->name = malloc(strlen(buf) + 1);
    if (handle->name) strcpy(handle->name, buf);
}

static int sync_need_number(int line, const char *fn, Value v, const char *what) {
    if (v.type != VAL_NUMBER) {
        cp_report("Error line %d: threading.%s() requires %s to be a number\n",
                  line, fn, what);
        cp_abort();
    }
    if (v.ival < INT_MIN || v.ival > INT_MAX) {
        cp_report("Error line %d: threading.%s() requires %s between %d and %d\n",
                  line, fn, what, INT_MIN, INT_MAX);
        cp_abort();
    }
    return (int)v.ival;
}

static void want_count_range(int line, const char *name, int argc,
                             int min_args, int max_args) {
    if (argc < min_args || argc > max_args) {
        if (min_args == max_args)
            want_count(line, name, argc, min_args);
        cp_report("Error line %d: threading.%s() requires %d or %d argument(s)\n",
                  line, name, min_args, max_args);
        cp_abort();
    }
}

/* Arg timeout opsional: tanpa argumen berarti tunggu tanpa batas, -1 juga
 * tanpa batas. Nilai lain harus >= 0. */
static int sync_opt_timeout(int line, const char *fn, Value *args, int argc) {
    if (argc < 2) return -1;
    int timeout_ms = sync_need_number(line, fn, args[1], "timeout_ms");
    if (timeout_ms < -1) {
        cp_report("Error line %d: threading.%s() requires timeout_ms >= -1\n",
                  line, fn);
        cp_abort();
    }
    return timeout_ms;
}

typedef struct {
    int has_deadline;
    struct timespec at;
} SyncDeadline;

static void sync_deadline_init(SyncDeadline *deadline, int timeout_ms) {
    deadline->has_deadline = timeout_ms >= 0;
    if (!deadline->has_deadline) return;
    clock_gettime(CLOCK_MONOTONIC, &deadline->at);
    deadline->at.tv_sec += timeout_ms / 1000;
    deadline->at.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline->at.tv_nsec >= 1000000000L) {
        deadline->at.tv_sec++;
        deadline->at.tv_nsec -= 1000000000L;
    }
}

static int sync_deadline_remaining_ms(const SyncDeadline *deadline) {
    if (!deadline->has_deadline) return -1;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int64_t diff_ns = (int64_t)(deadline->at.tv_sec - now.tv_sec) * 1000000000LL +
                      (deadline->at.tv_nsec - now.tv_nsec);
    if (diff_ns <= 0) return 0;
    int64_t ms = (diff_ns + 999999LL) / 1000000LL;
    return ms > INT_MAX ? INT_MAX : (int)ms;
}

/* Hasil park: 1 dibangunkan, 0 timeout. Cancel dan pemakaian dari luar
 * pemegang token adalah error keras. */
static int sync_park(int line, const char *fn, CpCoWaitQueue *queue,
                     int timeout_ms) {
    int r = cp_co_park(queue, timeout_ms);
    if (r == CP_CO_PARK_WOKEN) return 1;
    if (r == CP_CO_PARK_TIMEOUT) return 0;
    if (r == CP_CO_PARK_CANCELLED) {
        cp_report("Error line %d: threading.%s() cancelled\n", line, fn);
        cp_abort();
    }
    cp_report("Error line %d: threading.%s() requires the run token holder\n",
              line, fn);
    cp_abort();
}

/* Salin argumen dari array skrip menjadi array C berisi salinan dalam.
 * Nilai nil diperlakukan sebagai array kosong. */
static Value *sync_copy_args(int line, const char *fn, Value v, int *out_nargs) {
    *out_nargs = 0;
    if (v.type == VAL_NIL) return NULL;
    if (v.type != VAL_ARRAY) {
        cp_report("Error line %d: threading.%s() requires args to be an array\n",
                  line, fn);
        cp_abort();
    }
    int n = value_collection_length(v);
    if (n == 0) return NULL;
    Value *args = malloc(sizeof(Value) * (size_t)n);
    if (!args) {
        cp_report("Error line %d: threading.%s() out of memory\n", line, fn);
        cp_abort();
    }
    for (int i = 0; i < n; i++)
        args[i] = value_clone_deep(*value_collection_at(v, i));
    *out_nargs = n;
    return args;
}

static void sync_need_function(int line, const char *fn, Value v) {
    if (!((v.type == VAL_FUNC && v.fn) || (v.type == VAL_VM_FUNC && v.vmfn))) {
        cp_report("Error line %d: threading.%s() requires a function\n",
                  line, fn);
        cp_abort();
    }
}

static const char *sync_need_string(int line, const char *fn, Value v,
                                    const char *what) {
    if (v.type != VAL_STRING || !v.sval) {
        cp_report("Error line %d: threading.%s() requires %s to be a string\n",
                  line, fn, what);
        cp_abort();
    }
    return v.sval;
}

#ifdef CPLUS_TESTING
/* Antrian park khusus harness uji: hanya tersedia di binary pengujian,
 * tidak menjadi bagian permukaan bahasa pada binary normal. */
static CpCoWaitQueue *g_test_queues[16];

static CpCoWaitQueue *test_queue_at(int line, const char *fn, Value v) {
    if (v.type != VAL_NUMBER || v.ival < 0 || v.ival >= 16 ||
        !g_test_queues[v.ival]) {
        cp_report("Error line %d: threading.%s() requires a valid test queue id\n",
                  line, fn);
        cp_abort();
    }
    return g_test_queues[v.ival];
}
#endif

/* Ambil lock atau rlock. Penunggu yang dibangunkan lewat wake_one menjadi
 * pengeklaim sah berikutnya: ia mengeklaim begitu park kembali, dan yang
 * datang baru harus mengantre di belakang penunggu yang masih tercatat. */
static int sync_lock_acquire(int line, const char *fn, SyncHandle *handle,
                             int timeout_ms) {
    cp_co_init();
    int self = cp_co_self_id();
    if (handle->kind == SYNC_RLOCK && handle->locked && handle->owner == self) {
        handle->depth++;
        return 1;
    }
    SyncDeadline deadline;
    sync_deadline_init(&deadline, timeout_ms);
    for (;;) {
        if (!handle->locked && handle->waiters == 0) {
            handle->locked = 1;
            handle->owner = self;
            handle->depth = 1;
            return 1;
        }
        int remaining = sync_deadline_remaining_ms(&deadline);
        if (remaining == 0) return 0;
        handle->waiters++;
        int woken = sync_park(line, fn, handle->queue, remaining);
        handle->waiters--;
        if (!woken) return 0;
        if (!handle->locked) {
            handle->locked = 1;
            handle->owner = self;
            handle->depth = 1;
            return 1;
        }
    }
}

static void sync_lock_release_state(SyncHandle *handle) {
    handle->locked = 0;
    handle->owner = -1;
    handle->depth = 0;
    cp_co_wake_one(handle->queue);
}

static int sync_event_wait(int line, const char *fn, SyncHandle *handle,
                           int timeout_ms) {
    SyncDeadline deadline;
    sync_deadline_init(&deadline, timeout_ms);
    while (!handle->is_set) {
        int remaining = sync_deadline_remaining_ms(&deadline);
        if (remaining == 0) return 0;
        if (!sync_park(line, fn, handle->queue, remaining)) return 0;
    }
    return 1;
}

static int sync_semaphore_acquire(int line, const char *fn, SyncHandle *handle,
                                  int timeout_ms) {
    SyncDeadline deadline;
    sync_deadline_init(&deadline, timeout_ms);
    for (;;) {
        if (handle->value > 0 && handle->waiters == 0) {
            handle->value--;
            return 1;
        }
        int remaining = sync_deadline_remaining_ms(&deadline);
        if (remaining == 0) return 0;
        handle->waiters++;
        int woken = sync_park(line, fn, handle->queue, remaining);
        handle->waiters--;
        if (!woken) return 0;
        if (handle->value > 0) {
            handle->value--;
            return 1;
        }
    }
}

static SyncHandle *sync_condition_bound_lock(int line, const char *fn,
                                             SyncHandle *condition) {
    SyncHandle *lock = g_sync_handles[condition->lock_handle];
    if (!lock->locked || lock->owner != cp_co_self_id()) {
        cp_report("Error line %d: threading.%s() requires the bound lock to "
                  "be held by the caller\n", line, fn);
        cp_abort();
    }
    return lock;
}

/* Lepas lock terikat lalu park. Sebelum kembali, lock terikat diambil ulang
 * dengan menunggu tanpa batas; untuk rlock kedalaman dipulihkan sesudahnya. */
static int sync_condition_wait(int line, const char *fn, SyncHandle *condition,
                               int timeout_ms) {
    SyncHandle *lock = sync_condition_bound_lock(line, fn, condition);
    int saved_depth = lock->kind == SYNC_RLOCK ? lock->depth : 1;
    sync_lock_release_state(lock);
    int woken = sync_park(line, fn, condition->queue, timeout_ms);
    if (!sync_lock_acquire(line, fn, lock, -1)) {
        cp_report("Error line %d: threading.%s() could not reacquire the "
                  "bound lock\n", line, fn);
        cp_abort();
    }
    if (lock->kind == SYNC_RLOCK) lock->depth = saved_depth;
    return woken;
}

static void sync_barrier_trip(SyncHandle *handle) {
    handle->trip_generation = handle->generation;
    handle->generation++;
    handle->waiting = 0;
    cp_co_wake_all(handle->queue);
}

static void sync_barrier_break(SyncHandle *handle) {
    if (handle->broken) return;
    handle->broken = 1;
    handle->generation++;
    handle->waiting = 0;
    cp_co_wake_all(handle->queue);
}

static void sync_barrier_fail(int line, const char *fn) {
    cp_report("Error line %d: threading.%s() on a broken barrier\n", line, fn);
    cp_abort();
}

static int sync_barrier_wait(int line, const char *fn, SyncHandle *handle,
                             int timeout_ms) {
    if (handle->broken) sync_barrier_fail(line, fn);
    if (handle->parties == 1) return 0;
    int my_generation = handle->generation;
    int my_index = handle->waiting++;
    if (handle->waiting == handle->parties) {
        sync_barrier_trip(handle);
        return my_index;
    }
    SyncDeadline deadline;
    sync_deadline_init(&deadline, timeout_ms);
    for (;;) {
        if (handle->generation != my_generation) {
            if (handle->trip_generation == my_generation) return my_index;
            sync_barrier_fail(line, fn);
        }
        int remaining = sync_deadline_remaining_ms(&deadline);
        if (remaining == 0) {
            sync_barrier_break(handle);
            sync_barrier_fail(line, fn);
        }
        sync_park(line, fn, handle->queue, remaining);
    }
}

typedef struct {
    SyncHandle *handle;
} TimerRun;

static Value timer_native_entry(void *arg) {
    SyncHandle *handle = ((TimerRun *)arg)->handle;
    fflush(stdout);
    cp_co_block_begin();
    sleep_ms(handle->delay_ms);
    cp_co_block_end();
    if (handle->cancelled) return value_nil();
    handle->fired = 1;
    Value result = eval_call_value(handle->fn, handle->targs, handle->nargs, 0);
    value_free(result);
    return value_nil();
}

static int thread_join_impl(int line, const char *fn, SyncHandle *handle,
                            int timeout_ms) {
    thread_refresh(handle);
    if (!handle->started || handle->finished) return 1;
    if (handle->co_id == cp_co_self_id()) {
        cp_report("Error line %d: threading.%s() cannot join the current thread\n",
                  line, fn);
        cp_abort();
    }
    SyncDeadline deadline;
    sync_deadline_init(&deadline, timeout_ms);
    for (;;) {
        thread_refresh(handle);
        if (handle->finished) return 1;
        int remaining = sync_deadline_remaining_ms(&deadline);
        if (remaining == 0) return 0;
        if (!sync_park(line, fn, handle->queue, remaining)) {
            thread_refresh(handle);
            return handle->finished ? 1 : 0;
        }
    }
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
    if (fn_is(fn, fnlen, "switch_interval")) {
        if (argc == 0) {
            cp_co_init();
            return value_number(cp_co_switch_interval());
        }
        want_count(line, "switch_interval", argc, 1);
        int ms = sync_need_number(line, "switch_interval", args[0],
                                  "interval_ms");
        if (ms < 0) {
            cp_report("Error line %d: threading.switch_interval() requires "
                      "interval_ms to be a non-negative number\n", line);
            cp_abort();
        }
        cp_co_init();
        return value_number(cp_co_set_switch_interval(ms));
    }
    if (fn_is(fn, fnlen, "sleep")) {
        want_count(line, "sleep", argc, 1);
        long long ms;
        if (args[0].type == VAL_FLOAT) {
            /* float dalam milidetik diterima, dibulatkan ke ms terdekat;
             * !(v >= 0) juga menolak NaN. */
            double v = args[0].fval;
            if (!(v >= 0)) {
                cp_report("Error line %d: threading.sleep() requires a "
                          "non-negative number\n", line);
                cp_abort();
            }
            ms = v > 9.0e18 ? LLONG_MAX : (long long)(v + 0.5);
        } else if (args[0].type == VAL_NUMBER) {
            if (args[0].ival < 0) {
                cp_report("Error line %d: threading.sleep() requires a "
                          "non-negative number\n", line);
                cp_abort();
            }
            ms = (long long)args[0].ival;
        } else {
            cp_report("Error line %d: threading.sleep() requires milliseconds "
                      "to be a number\n", line);
            cp_abort();
        }
        fflush(stdout);   /* supaya teks sebelum sleep langsung tampil */
        /* Lepaskan run token selama menunggu, seperti operasi worker. */
        cp_co_block_begin();
        sleep_ms(ms);
        cp_co_block_end();
        return value_nil();
    }

    if (fn_is(fn, fnlen, "event_new")) {
        want_count(line, "event_new", argc, 0);
        SyncHandle *handle = sync_new(line, "event_new", SYNC_EVENT);
        return value_number(handle->id);
    }
    if (fn_is(fn, fnlen, "event_set")) {
        want_count(line, "event_set", argc, 1);
        SyncHandle *handle = sync_at(line, "event_set", args[0], SYNC_EVENT);
        handle->is_set = 1;
        cp_co_wake_all(handle->queue);
        return value_nil();
    }
    if (fn_is(fn, fnlen, "event_clear")) {
        want_count(line, "event_clear", argc, 1);
        SyncHandle *handle = sync_at(line, "event_clear", args[0], SYNC_EVENT);
        handle->is_set = 0;
        return value_nil();
    }
    if (fn_is(fn, fnlen, "event_is_set")) {
        want_count(line, "event_is_set", argc, 1);
        SyncHandle *handle = sync_at(line, "event_is_set", args[0], SYNC_EVENT);
        return value_bool(handle->is_set);
    }
    if (fn_is(fn, fnlen, "event_wait")) {
        want_count_range(line, "event_wait", argc, 1, 2);
        SyncHandle *handle = sync_at(line, "event_wait", args[0], SYNC_EVENT);
        int timeout_ms = sync_opt_timeout(line, "event_wait", args, argc);
        return value_bool(sync_event_wait(line, "event_wait", handle, timeout_ms));
    }
    if (fn_is(fn, fnlen, "lock_new") || fn_is(fn, fnlen, "rlock_new")) {
        int kind = fn_is(fn, fnlen, "lock_new") ? SYNC_LOCK : SYNC_RLOCK;
        const char *name = kind == SYNC_LOCK ? "lock_new" : "rlock_new";
        want_count(line, name, argc, 0);
        SyncHandle *handle = sync_new(line, name, kind);
        return value_number(handle->id);
    }
    if (fn_is(fn, fnlen, "lock_acquire")) {
        want_count_range(line, "lock_acquire", argc, 1, 2);
        SyncHandle *handle = sync_at(line, "lock_acquire", args[0], SYNC_LOCK);
        int timeout_ms = sync_opt_timeout(line, "lock_acquire", args, argc);
        return value_bool(sync_lock_acquire(line, "lock_acquire", handle, timeout_ms));
    }
    if (fn_is(fn, fnlen, "rlock_acquire")) {
        want_count_range(line, "rlock_acquire", argc, 1, 2);
        SyncHandle *handle = sync_at(line, "rlock_acquire", args[0], SYNC_RLOCK);
        int timeout_ms = sync_opt_timeout(line, "rlock_acquire", args, argc);
        return value_bool(sync_lock_acquire(line, "rlock_acquire", handle, timeout_ms));
    }
    if (fn_is(fn, fnlen, "lock_release")) {
        want_count(line, "lock_release", argc, 1);
        SyncHandle *handle = sync_at(line, "lock_release", args[0], SYNC_LOCK);
        if (!handle->locked) {
            cp_report("Error line %d: threading.lock_release() of an unlocked lock\n",
                      line);
            cp_abort();
        }
        if (handle->owner != cp_co_self_id()) {
            cp_report("Error line %d: threading.lock_release() by a non-owner\n",
                      line);
            cp_abort();
        }
        sync_lock_release_state(handle);
        return value_nil();
    }
    if (fn_is(fn, fnlen, "rlock_release")) {
        want_count(line, "rlock_release", argc, 1);
        SyncHandle *handle = sync_at(line, "rlock_release", args[0], SYNC_RLOCK);
        if (!handle->locked) {
            cp_report("Error line %d: threading.rlock_release() of an unlocked lock\n",
                      line);
            cp_abort();
        }
        if (handle->owner != cp_co_self_id()) {
            cp_report("Error line %d: threading.rlock_release() by a non-owner\n",
                      line);
            cp_abort();
        }
        if (--handle->depth == 0) sync_lock_release_state(handle);
        return value_nil();
    }
    if (fn_is(fn, fnlen, "lock_locked")) {
        want_count(line, "lock_locked", argc, 1);
        SyncHandle *handle = sync_at(line, "lock_locked", args[0], SYNC_LOCK);
        return value_bool(handle->locked);
    }
    if (fn_is(fn, fnlen, "rlock_locked")) {
        want_count(line, "rlock_locked", argc, 1);
        SyncHandle *handle = sync_at(line, "rlock_locked", args[0], SYNC_RLOCK);
        return value_bool(handle->locked);
    }

    if (fn_is(fn, fnlen, "semaphore_new") ||
        fn_is(fn, fnlen, "bounded_semaphore_new")) {
        int bounded = fn_is(fn, fnlen, "bounded_semaphore_new");
        const char *name = bounded ? "bounded_semaphore_new" : "semaphore_new";
        want_count(line, name, argc, 1);
        int initial = sync_need_number(line, name, args[0], "initial value");
        if (initial < 0) {
            cp_report("Error line %d: threading.%s() requires initial value "
                      "to be a non-negative number\n", line, name);
            cp_abort();
        }
        SyncHandle *handle = sync_new(line, name, SYNC_SEMAPHORE);
        handle->value = initial;
        handle->bounded = bounded;
        handle->max_value = bounded ? initial : 0;
        return value_number(handle->id);
    }
    if (fn_is(fn, fnlen, "semaphore_acquire")) {
        want_count_range(line, "semaphore_acquire", argc, 1, 2);
        SyncHandle *handle = sync_at(line, "semaphore_acquire", args[0],
                                     SYNC_SEMAPHORE);
        int timeout_ms = sync_opt_timeout(line, "semaphore_acquire", args, argc);
        return value_bool(sync_semaphore_acquire(line, "semaphore_acquire",
                                                 handle, timeout_ms));
    }
    if (fn_is(fn, fnlen, "semaphore_release")) {
        want_count(line, "semaphore_release", argc, 1);
        SyncHandle *handle = sync_at(line, "semaphore_release", args[0],
                                     SYNC_SEMAPHORE);
        if (handle->bounded && handle->value >= handle->max_value) {
            cp_report("Error line %d: threading.semaphore_release() released "
                      "semaphore beyond its initial value\n", line);
            cp_abort();
        }
        handle->value++;
        cp_co_wake_one(handle->queue);
        return value_nil();
    }
    if (fn_is(fn, fnlen, "condition_new")) {
        want_count(line, "condition_new", argc, 1);
        SyncHandle *lock = sync_lock_at(line, "condition_new", args[0]);
        SyncHandle *handle = sync_new(line, "condition_new", SYNC_CONDITION);
        handle->lock_handle = lock->id;
        return value_number(handle->id);
    }
    if (fn_is(fn, fnlen, "condition_wait")) {
        want_count_range(line, "condition_wait", argc, 1, 2);
        SyncHandle *handle = sync_at(line, "condition_wait", args[0],
                                     SYNC_CONDITION);
        int timeout_ms = sync_opt_timeout(line, "condition_wait", args, argc);
        return value_bool(sync_condition_wait(line, "condition_wait",
                                              handle, timeout_ms));
    }
    if (fn_is(fn, fnlen, "condition_notify")) {
        want_count(line, "condition_notify", argc, 1);
        SyncHandle *handle = sync_at(line, "condition_notify", args[0],
                                     SYNC_CONDITION);
        sync_condition_bound_lock(line, "condition_notify", handle);
        return value_bool(cp_co_wake_one(handle->queue));
    }
    if (fn_is(fn, fnlen, "condition_notify_all")) {
        want_count(line, "condition_notify_all", argc, 1);
        SyncHandle *handle = sync_at(line, "condition_notify_all", args[0],
                                     SYNC_CONDITION);
        sync_condition_bound_lock(line, "condition_notify_all", handle);
        return value_number(cp_co_wake_all(handle->queue));
    }
    if (fn_is(fn, fnlen, "barrier_new")) {
        want_count(line, "barrier_new", argc, 1);
        int parties = sync_need_number(line, "barrier_new", args[0], "parties");
        if (parties < 1) {
            cp_report("Error line %d: threading.barrier_new() requires "
                      "parties to be a positive number\n", line);
            cp_abort();
        }
        SyncHandle *handle = sync_new(line, "barrier_new", SYNC_BARRIER);
        handle->parties = parties;
        handle->trip_generation = -1;
        return value_number(handle->id);
    }
    if (fn_is(fn, fnlen, "barrier_wait")) {
        want_count_range(line, "barrier_wait", argc, 1, 2);
        SyncHandle *handle = sync_at(line, "barrier_wait", args[0], SYNC_BARRIER);
        int timeout_ms = sync_opt_timeout(line, "barrier_wait", args, argc);
        return value_number(sync_barrier_wait(line, "barrier_wait",
                                              handle, timeout_ms));
    }
    if (fn_is(fn, fnlen, "barrier_abort")) {
        want_count(line, "barrier_abort", argc, 1);
        SyncHandle *handle = sync_at(line, "barrier_abort", args[0], SYNC_BARRIER);
        sync_barrier_break(handle);
        return value_nil();
    }
    if (fn_is(fn, fnlen, "barrier_reset")) {
        want_count(line, "barrier_reset", argc, 1);
        SyncHandle *handle = sync_at(line, "barrier_reset", args[0], SYNC_BARRIER);
        handle->generation++;
        handle->waiting = 0;
        handle->broken = 0;
        cp_co_wake_all(handle->queue);
        return value_nil();
    }
    if (fn_is(fn, fnlen, "barrier_broken")) {
        want_count(line, "barrier_broken", argc, 1);
        SyncHandle *handle = sync_at(line, "barrier_broken", args[0], SYNC_BARRIER);
        return value_bool(handle->broken);
    }
    if (fn_is(fn, fnlen, "barrier_parties")) {
        want_count(line, "barrier_parties", argc, 1);
        SyncHandle *handle = sync_at(line, "barrier_parties", args[0], SYNC_BARRIER);
        return value_number(handle->parties);
    }
    if (fn_is(fn, fnlen, "barrier_n_waiting")) {
        want_count(line, "barrier_n_waiting", argc, 1);
        SyncHandle *handle = sync_at(line, "barrier_n_waiting", args[0], SYNC_BARRIER);
        return value_number(handle->waiting);
    }

    if (fn_is(fn, fnlen, "thread_new")) {
        want_count_range(line, "thread_new", argc, 1, 4);
        sync_need_function(line, "thread_new", args[0]);
        int nargs = 0;
        Value *copied = NULL;
        if (argc >= 2) copied = sync_copy_args(line, "thread_new", args[1], &nargs);
        char *name = NULL;
        if (argc >= 3) {
            const char *s = sync_need_string(line, "thread_new", args[2], "name");
            name = malloc((size_t)args[2].slen + 1);
            if (!name) {
                cp_report("Error line %d: threading.thread_new() out of memory\n", line);
                cp_abort();
            }
            memcpy(name, s, (size_t)args[2].slen);
            name[args[2].slen] = '\0';
        }
        int daemon = 0;
        if (argc >= 4) {
            if (args[3].type != VAL_BOOL) {
                cp_report("Error line %d: threading.thread_new() requires "
                          "daemon to be a boolean\n", line);
                cp_abort();
            }
            daemon = args[3].ival;
        }
        ensure_sync_hooks();
        SyncHandle *handle = sync_new(line, "thread_new", SYNC_THREAD);
        handle->fn = value_copy(args[0]);
        handle->targs = copied;
        handle->nargs = nargs;
        handle->daemon = daemon;
        if (name) handle->name = name;
        else thread_default_name(handle);
        return value_number(handle->id);
    }
    if (fn_is(fn, fnlen, "thread_start")) {
        want_count(line, "thread_start", argc, 1);
        SyncHandle *handle = sync_at(line, "thread_start", args[0], SYNC_THREAD);
        thread_refresh(handle);
        if (handle->started) {
            cp_report("Error line %d: threading.thread_start() thread already started\n",
                      line);
            cp_abort();
        }
        ensure_sync_hooks();
        Value fn_value = handle->fn;
        handle->fn = value_nil();
        Value *targs = handle->targs;
        int nargs = handle->nargs;
        handle->targs = NULL;
        handle->nargs = 0;
        int id = cp_co_spawn(fn_value, targs, nargs);
        if (id < 0) {
            cp_report("Error line %d: threading.thread_start() could not create thread\n",
                      line);
            cp_abort();
        }
        handle->co_id = id;
        handle->started = 1;
        if (handle->daemon) cp_co_set_daemon(id, 1);
        return value_nil();
    }
    if (fn_is(fn, fnlen, "thread_daemon")) {
        want_count(line, "thread_daemon", argc, 1);
        SyncHandle *handle = sync_at(line, "thread_daemon", args[0], SYNC_THREAD);
        return value_bool(handle->daemon);
    }
    if (fn_is(fn, fnlen, "thread_set_daemon")) {
        want_count(line, "thread_set_daemon", argc, 2);
        SyncHandle *handle = sync_at(line, "thread_set_daemon", args[0], SYNC_THREAD);
        if (args[1].type != VAL_BOOL) {
            cp_report("Error line %d: threading.thread_set_daemon() requires "
                      "daemon to be a boolean\n", line);
            cp_abort();
        }
        thread_refresh(handle);
        if (handle->started) {
            cp_report("Error line %d: threading.thread_set_daemon() thread "
                      "already started\n", line);
            cp_abort();
        }
        handle->daemon = args[1].ival;
        return value_nil();
    }
    if (fn_is(fn, fnlen, "thread_join")) {
        want_count_range(line, "thread_join", argc, 1, 2);
        SyncHandle *handle = sync_at(line, "thread_join", args[0], SYNC_THREAD);
        int timeout_ms = sync_opt_timeout(line, "thread_join", args, argc);
        return value_bool(thread_join_impl(line, "thread_join", handle, timeout_ms));
    }
    if (fn_is(fn, fnlen, "thread_is_alive")) {
        want_count(line, "thread_is_alive", argc, 1);
        SyncHandle *handle = sync_at(line, "thread_is_alive", args[0], SYNC_THREAD);
        thread_refresh(handle);
        return value_bool(handle->started && !handle->finished);
    }
    if (fn_is(fn, fnlen, "thread_cancel")) {
        want_count_range(line, "thread_cancel", argc, 1, 2);
        SyncHandle *handle = sync_at(line, "thread_cancel", args[0], SYNC_THREAD);
        if (handle->is_main) {
            cp_report("Error line %d: threading.thread_cancel() cannot cancel the main thread\n",
                      line);
            cp_abort();
        }
        thread_refresh(handle);
        if (!handle->started) return value_bool(0);
        if (handle->finished) return value_bool(1);
        if (handle->co_id == cp_co_self_id()) {
            cp_report("Error line %d: threading.thread_cancel() cannot cancel the current thread\n",
                      line);
            cp_abort();
        }
        int timeout_ms = sync_opt_timeout(line, "thread_cancel", args, argc);
        handle->cancelled = 1;
        cp_co_cancel(handle->co_id);
        return value_bool(thread_join_impl(line, "thread_cancel", handle, timeout_ms));
    }
    if (fn_is(fn, fnlen, "thread_name")) {
        want_count(line, "thread_name", argc, 1);
        SyncHandle *handle = sync_at(line, "thread_name", args[0], SYNC_THREAD);
        if (!handle->name) return value_nil();
        return value_string(handle->name, (int)strlen(handle->name));
    }
    if (fn_is(fn, fnlen, "thread_error")) {
        want_count(line, "thread_error", argc, 1);
        SyncHandle *handle = sync_at(line, "thread_error", args[0], SYNC_THREAD);
        thread_refresh(handle);
        if (!handle->failed && handle->error[0] == '\0') return value_nil();
        return value_string(handle->error, (int)strlen(handle->error));
    }
    if (fn_is(fn, fnlen, "thread_ident")) {
        want_count(line, "thread_ident", argc, 1);
        SyncHandle *handle = sync_at(line, "thread_ident", args[0], SYNC_THREAD);
        if (!handle->started) return value_nil();
        return value_number(handle->co_id);
    }
    if (fn_is(fn, fnlen, "thread_native_id")) {
        want_count(line, "thread_native_id", argc, 1);
        SyncHandle *handle = sync_at(line, "thread_native_id", args[0], SYNC_THREAD);
        if (!handle->started) return value_nil();
        if (handle->co_id == cp_co_self_id()) return value_number(current_thread_id());
        int native_id = cp_co_native_id(handle->co_id);
        if (native_id < 0) return value_nil();
        return value_number(native_id);
    }
    if (fn_is(fn, fnlen, "current_thread")) {
        want_count(line, "current_thread", argc, 0);
        ensure_sync_hooks();
        int self = cp_co_self_id();
        SyncHandle *handle = thread_find_by_co(self);
        if (handle) {
            thread_refresh(handle);
            return value_number(handle->id);
        }
        if (self == 0) return value_number(thread_ensure_main(line, "current_thread")->id);
        handle = sync_new(line, "current_thread", SYNC_THREAD);
        handle->co_id = self;
        handle->started = 1;
        thread_default_name(handle);
        thread_refresh(handle);
        return value_number(handle->id);
    }
    if (fn_is(fn, fnlen, "main_thread")) {
        want_count(line, "main_thread", argc, 0);
        return value_number(thread_ensure_main(line, "main_thread")->id);
    }
    if (fn_is(fn, fnlen, "active_count")) {
        want_count(line, "active_count", argc, 0);
        thread_ensure_main(line, "active_count");
        int count = 0;
        for (int i = 0; i < g_sync_count; i++) {
            SyncHandle *handle = g_sync_handles[i];
            if (!handle || handle->kind != SYNC_THREAD) continue;
            thread_refresh(handle);
            if (handle->started && !handle->finished) count++;
        }
        return value_number(count);
    }
    if (fn_is(fn, fnlen, "thread_enumerate")) {
        want_count(line, "thread_enumerate", argc, 0);
        SyncHandle *main_handle = thread_ensure_main(line, "thread_enumerate");
        Value out = value_collection(VAL_ARRAY);
        value_array_push(&out, value_number(main_handle->id));
        for (int i = 0; i < g_sync_count; i++) {
            SyncHandle *handle = g_sync_handles[i];
            if (!handle || handle->kind != SYNC_THREAD || handle->is_main) continue;
            thread_refresh(handle);
            if (handle->started && !handle->finished)
                value_array_push(&out, value_number(handle->id));
        }
        return out;
    }
    if (fn_is(fn, fnlen, "timer_new")) {
        want_count_range(line, "timer_new", argc, 2, 3);
        int delay_ms = sync_need_number(line, "timer_new", args[0], "interval_ms");
        if (delay_ms < 0) {
            cp_report("Error line %d: threading.timer_new() requires "
                      "interval_ms to be a non-negative number\n", line);
            cp_abort();
        }
        sync_need_function(line, "timer_new", args[1]);
        int nargs = 0;
        Value *copied = NULL;
        if (argc >= 3) copied = sync_copy_args(line, "timer_new", args[2], &nargs);
        ensure_sync_hooks();
        SyncHandle *handle = sync_new(line, "timer_new", SYNC_TIMER);
        handle->fn = value_copy(args[1]);
        handle->targs = copied;
        handle->nargs = nargs;
        handle->delay_ms = delay_ms;
        return value_number(handle->id);
    }
    if (fn_is(fn, fnlen, "timer_start")) {
        want_count(line, "timer_start", argc, 1);
        SyncHandle *handle = sync_at(line, "timer_start", args[0], SYNC_TIMER);
        if (handle->started) {
            cp_report("Error line %d: threading.timer_start() timer already started\n",
                      line);
            cp_abort();
        }
        ensure_sync_hooks();
        handle->started = 1;
        if (handle->cancelled) {
            handle->done = 1;
            timer_release_resources(handle);
            return value_nil();
        }
        TimerRun *run = malloc(sizeof(*run));
        if (!run) {
            cp_report("Error line %d: threading.timer_start() out of memory\n", line);
            cp_abort();
        }
        run->handle = handle;
        int id = cp_co_spawn_native(timer_native_entry, run);
        if (id < 0) {
            cp_report("Error line %d: threading.timer_start() could not create timer\n",
                      line);
            cp_abort();
        }
        handle->co_id = id;
        return value_nil();
    }
    if (fn_is(fn, fnlen, "timer_cancel")) {
        want_count(line, "timer_cancel", argc, 1);
        SyncHandle *handle = sync_at(line, "timer_cancel", args[0], SYNC_TIMER);
        if (handle->fired || handle->done || handle->cancelled) return value_bool(0);
        handle->cancelled = 1;
        return value_bool(1);
    }
    if (fn_is(fn, fnlen, "local_new")) {
        want_count(line, "local_new", argc, 0);
        ensure_sync_hooks();
        SyncHandle *handle = sync_new(line, "local_new", SYNC_LOCAL);
        return value_number(handle->id);
    }
    if (fn_is(fn, fnlen, "local_set")) {
        want_count(line, "local_set", argc, 3);
        SyncHandle *handle = sync_at(line, "local_set", args[0], SYNC_LOCAL);
        sync_need_string(line, "local_set", args[1], "key");
        ensure_sync_hooks();
        int self = cp_co_self_id();
        int index = -1;
        for (int i = 0; i < handle->local_count; i++) {
            if (handle->local_entries[i].co_id == self) { index = i; break; }
        }
        if (index < 0) {
            if (handle->local_count == handle->local_cap) {
                int cap = handle->local_cap ? handle->local_cap * 2 : 4;
                LocalEntry *grown = realloc(handle->local_entries,
                                            (size_t)cap * sizeof(*grown));
                if (!grown) {
                    cp_report("Error line %d: threading.local_set() out of memory\n", line);
                    cp_abort();
                }
                handle->local_entries = grown;
                handle->local_cap = cap;
            }
            index = handle->local_count++;
            handle->local_entries[index].co_id = self;
            handle->local_entries[index].dict = value_collection(VAL_DICT);
        }
        value_dict_set(&handle->local_entries[index].dict, args[1].sval,
                       args[1].slen, value_copy(args[2]));
        return value_nil();
    }
    if (fn_is(fn, fnlen, "local_get")) {
        want_count(line, "local_get", argc, 2);
        SyncHandle *handle = sync_at(line, "local_get", args[0], SYNC_LOCAL);
        sync_need_string(line, "local_get", args[1], "key");
        ensure_sync_hooks();
        int self = cp_co_self_id();
        for (int i = 0; i < handle->local_count; i++) {
            if (handle->local_entries[i].co_id != self) continue;
            Value *found = value_dict_get(handle->local_entries[i].dict,
                                          args[1].sval, args[1].slen);
            return found ? value_copy(*found) : value_nil();
        }
        return value_nil();
    }

#ifdef CPLUS_TESTING
    if (fn_is(fn, fnlen, "_test_park_new")) {
        want_count(line, "_test_park_new", argc, 0);
        for (int i = 0; i < 16; i++) {
            if (!g_test_queues[i]) {
                g_test_queues[i] = cp_co_wait_queue_new();
                if (!g_test_queues[i]) {
                    cp_report("Error line %d: threading._test_park_new() "
                              "out of memory\n", line);
                    cp_abort();
                }
                return value_number(i);
            }
        }
        cp_report("Error line %d: threading._test_park_new() no free test "
                  "queue slot\n", line);
        cp_abort();
    }
    if (fn_is(fn, fnlen, "_test_park")) {
        if (argc != 1 && argc != 2) {
            cp_report("Error line %d: threading._test_park() requires 1 or 2 "
                      "argument(s)\n", line);
            cp_abort();
        }
        CpCoWaitQueue *queue = test_queue_at(line, "_test_park", args[0]);
        int timeout_ms = -1;
        if (argc == 2)
            timeout_ms = sync_need_number(line, "_test_park", args[1],
                                          "timeout_ms");
        int r = cp_co_park(queue, timeout_ms);
        if (r == CP_CO_PARK_WOKEN) return value_bool(1);
        if (r == CP_CO_PARK_TIMEOUT) return value_bool(0);
        if (r == CP_CO_PARK_CANCELLED) {
            cp_report("Error line %d: threading._test_park() cancelled\n", line);
            cp_abort();
        }
        cp_report("Error line %d: threading._test_park() requires the run "
                  "token holder\n", line);
        cp_abort();
    }
    if (fn_is(fn, fnlen, "_test_wake_one")) {
        want_count(line, "_test_wake_one", argc, 1);
        CpCoWaitQueue *queue = test_queue_at(line, "_test_wake_one", args[0]);
        return value_bool(cp_co_wake_one(queue));
    }
    if (fn_is(fn, fnlen, "_test_wake_all")) {
        want_count(line, "_test_wake_all", argc, 1);
        CpCoWaitQueue *queue = test_queue_at(line, "_test_wake_all", args[0]);
        return value_number(cp_co_wake_all(queue));
    }
    if (fn_is(fn, fnlen, "_test_park_free")) {
        want_count(line, "_test_park_free", argc, 1);
        CpCoWaitQueue *queue = test_queue_at(line, "_test_park_free", args[0]);
        g_test_queues[(int)args[0].ival] = NULL;   /* sudah divalidasi test_queue_at */
        cp_co_wait_queue_free(queue);
        return value_nil();
    }
#endif

    cp_report("Error line %d: module 'threading' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
}

/* Fork-safety: handle sinkronisasi tetap dapat dipakai di child, tetapi state
 * transiennya harus bersih: lock yang dipegang parent dianggap unlocked,
 * antrian park tidak boleh menunjuk coroutine yang pthread-nya tak ada. */
void threading_after_fork_child(void) {
    for (int i = 0; i < g_sync_count; i++) {
        SyncHandle *handle = g_sync_handles[i];
        if (!handle) continue;
        cp_co_wait_queue_reset(handle->queue);
        handle->waiters = 0;
        if (handle->kind == SYNC_LOCK || handle->kind == SYNC_RLOCK) {
            handle->locked = 0;
            handle->owner = -1;
            handle->depth = 0;
        } else if (handle->kind == SYNC_BARRIER) {
            handle->waiting = 0;
        } else if (handle->kind == SYNC_THREAD) {
            if (handle->started && !handle->is_main) {
                if (!handle->finished) {
                    handle->finished = 1;
                    handle->failed = 0;
                    handle->error[0] = '\0';
                }
                handle->co_id = -1;
            }
        } else if (handle->kind == SYNC_TIMER) {
            if (handle->started && !handle->done) {
                handle->cancelled = 1;
                handle->done = 1;
                handle->co_id = -1;
                timer_release_resources(handle);
            }
        } else if (handle->kind == SYNC_LOCAL) {
            int j = 0;
            while (j < handle->local_count) {
                if (handle->local_entries[j].co_id != 0) {
                    value_free(handle->local_entries[j].dict);
                    handle->local_entries[j] =
                        handle->local_entries[handle->local_count - 1];
                    handle->local_count--;
                } else {
                    j++;
                }
            }
        }
    }
#ifdef CPLUS_TESTING
    for (int i = 0; i < 16; i++) g_test_queues[i] = NULL;
#endif
    g_thread_counter = 0;
    g_hooks_registered = 0;
    if (g_main_thread_handle < 0 || g_main_thread_handle >= g_sync_count ||
        !g_sync_handles[g_main_thread_handle] ||
        g_sync_handles[g_main_thread_handle]->kind != SYNC_THREAD)
        g_main_thread_handle = -1;
}
