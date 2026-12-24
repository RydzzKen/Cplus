#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "coroutine.h"
#include "context.h"
#include "error.h"
#include "eval.h"
#include "env.h"
#include <pthread.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdint.h>
#include <sys/syscall.h>
#include <unistd.h>

/* Samakan dengan stack POSIX default supaya kedalaman evaluator/ASan tidak
 * berubah saat fungsi berpindah ke coroutine. Pages stack tetap demand-paged. */
#define CO_STACK_SIZE (8 * 1024 * 1024)
#define CO_MAX_COROUTINES 4096 /* batas runnable/unfinished thread */

enum {
    CO_NEW = 0,
    CO_READY,
    CO_RUNNING,
    CO_WAITING,
    CO_PARKED,
    CO_DONE,
    CO_CANCELLED
};

struct CpCoWaitQueue {
    struct CpCo *head;
    struct CpCo *tail;
    int count;
};

typedef struct CpCo {
    int id;
    int state;
    int done;              /* thread sudah keluar (dibaca di bawah mutex) */
    int failed;            /* error tak tertangkap di dalam coroutine */
    int started;
    int cancel;
    int joined;
    int daemon;
    pthread_t thread;
    int thread_valid;
    pthread_cond_t cv;

    Value fn;
    Value *args;
    const char **arg_names;
    int *arg_name_lens;
    int nargs;
    CpCoNativeEntry native_entry;
    void *native_arg;
    int native_id;
    Value result;
    char error[1024];

    struct CpCo *registry_next;
    struct CpCo *ready_next;
    struct CpCo *park_next;
    CpCoWaitQueue *park_queue;
    struct timespec park_deadline;
    int park_has_deadline;
} CpCo;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static CpCo *g_list = NULL;
static CpCo *g_main = NULL;
static CpCo *g_current = NULL;
static CpCo *g_ready_head = NULL;
static CpCo *g_ready_tail = NULL;
static int g_next_id = 1;
static int g_active = 0;
static int g_shutdown = 0;
static int g_inited = 0;
#define CP_MAX_FINISH_HOOKS 8
static CpCoFinishHook g_finish_hooks[CP_MAX_FINISH_HOOKS];
static int g_finish_hook_count = 0;

/* Coroutine pemilik thread ini (main thread ikut sebagai coroutine 0). */
static CP_TLS CpCo *tls_co = NULL;
static CP_TLS int tls_checkpoint_suppression = 0;
static CP_TLS int tls_blocked = 0;
static CP_TLS struct timespec tls_slice_start;
static CP_TLS int tls_slice_started = 0;
static int g_switch_interval_ms = 5;

/* Waktu slice token coroutine ini mulai dihitung ulang setiap kali ia
 * mengambil run token sebagai coroutine berjalan. */
static void co_slice_reset(void) {
    clock_gettime(CLOCK_MONOTONIC, &tls_slice_start);
    tls_slice_started = 1;
}

static int co_slice_elapsed_ms(void) {
    if (!tls_slice_started) return INT_MAX;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int64_t diff_ns = (int64_t)(now.tv_sec - tls_slice_start.tv_sec) * 1000000000LL +
                      (now.tv_nsec - tls_slice_start.tv_nsec);
    if (diff_ns <= 0) return 0;
    int64_t ms = diff_ns / 1000000LL;
    return ms > INT_MAX ? INT_MAX : (int)ms;
}
static void ready_push(CpCo *co) {
    co->ready_next = NULL;
    if (g_ready_tail) g_ready_tail->ready_next = co;
    else g_ready_head = co;
    g_ready_tail = co;
}

static CpCo *ready_pop(void) {
    CpCo *co = g_ready_head;
    if (!co) return NULL;
    g_ready_head = co->ready_next;
    if (!g_ready_head) g_ready_tail = NULL;
    co->ready_next = NULL;
    return co;
}

/* Pilih coroutine READY berikutnya. Harus dipanggil sambil memegang g_mu. */
static void pick_next_locked(void) {
    CpCo *next = ready_pop();
    if (!next) {
        g_current = NULL;
        return;
    }
    g_current = next;
    next->state = CO_RUNNING;
    pthread_cond_signal(&next->cv);
}

/* Semua condvar coroutine memakai jam monotonik supaya tenggat park tidak
 * ikut lompatan jam dinding. */
static int co_cond_init(pthread_cond_t *cv) {
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) != 0) return pthread_cond_init(cv, NULL);
    int rc = pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    if (rc == 0) rc = pthread_cond_init(cv, &attr);
    pthread_condattr_destroy(&attr);
    if (rc == 0) return 0;
    return pthread_cond_init(cv, NULL);
}

static int co_current_native_id(void) {
#ifdef SYS_gettid
    return (int)syscall(SYS_gettid);
#else
    return (int)(uintptr_t)pthread_self();
#endif
}

static void park_enqueue_locked(CpCoWaitQueue *queue, CpCo *co) {
    co->park_next = NULL;
    co->park_queue = queue;
    if (queue->tail) queue->tail->park_next = co;
    else queue->head = co;
    queue->tail = co;
    queue->count++;
}

static void park_remove_locked(CpCoWaitQueue *queue, CpCo *co) {
    CpCo *prev = NULL;
    for (CpCo *it = queue->head; it; it = it->park_next) {
        if (it == co) {
            if (prev) prev->park_next = co->park_next;
            else queue->head = co->park_next;
            if (queue->tail == co) queue->tail = prev;
            queue->count--;
            break;
        }
        prev = it;
    }
    co->park_next = NULL;
    co->park_queue = NULL;
    co->park_has_deadline = 0;
}

static CpCo *park_pop_head_locked(CpCoWaitQueue *queue) {
    CpCo *co = queue->head;
    if (!co) return NULL;
    queue->head = co->park_next;
    if (!queue->head) queue->tail = NULL;
    queue->count--;
    co->park_next = NULL;
    co->park_queue = NULL;
    co->park_has_deadline = 0;
    return co;
}

/* Pindahkan satu coroutine yang keluar dari park ke ready queue. Pemanggil
 * memegang g_mu. Sinyal nudge membangunkan thread yang sedang menunggu di
 * condvar miliknya supaya ia pindah ke fase menunggu giliran token. */
static void park_to_ready_locked(CpCo *co) {
    co->state = CO_READY;
    ready_push(co);
    pthread_cond_signal(&co->cv);
}

static CpCo *co_find_locked(int id) {
    for (CpCo *co = g_list; co; co = co->registry_next)
        if (co->id == id) return co;
    return NULL;
}

void cp_co_init(void) {
    if (g_inited) return;
    CpCo *main_co = calloc(1, sizeof(CpCo));
    if (!main_co) {
        fprintf(stderr, "cplus: out of memory creating main coroutine\n");
        exit(1);
    }
    if (co_cond_init(&main_co->cv) != 0) {
        free(main_co);
        fprintf(stderr, "cplus: could not initialize main coroutine\n");
        exit(1);
    }
    main_co->id = 0;
    main_co->native_id = co_current_native_id();
    main_co->state = CO_RUNNING;
    main_co->result = value_nil();
    main_co->fn = value_nil();
    g_main = main_co;
    g_current = main_co;
    g_list = main_co;
    g_active = 0;
    tls_co = main_co;
    tls_checkpoint_suppression = 0;
    tls_blocked = 0;
    g_switch_interval_ms = 5;
    co_slice_reset();
    g_shutdown = 0;
    g_inited = 1;
}

static void co_entry_cleanup(CpCo *co) {
    free(co->native_arg);
    co->native_arg = NULL;
    co->native_entry = NULL;
    value_free(co->fn);
    co->fn = value_nil();
    for (int i = 0; i < co->nargs; i++) value_free(co->args[i]);
    free(co->args);
    free(co->arg_names);
    free(co->arg_name_lens);
    co->args = NULL;
    co->arg_names = NULL;
    co->arg_name_lens = NULL;
    co->nargs = 0;
}

static void co_finish(CpCo *co) {
    CpCoFinishHook hooks[CP_MAX_FINISH_HOOKS];
    int hook_count;
    pthread_mutex_lock(&g_mu);
    if (!co->done) {
        co->done = 1;
        if (g_active > 0) g_active--;
    }
    if (co->state != CO_CANCELLED) co->state = CO_DONE;
    if (g_current == co) g_current = NULL;
    if (!g_shutdown) pick_next_locked();
    hook_count = g_finish_hook_count;
    memcpy(hooks, g_finish_hooks, sizeof(CpCoFinishHook) * (size_t)hook_count);
    pthread_mutex_unlock(&g_mu);
    for (int i = 0; i < hook_count; i++)
        if (hooks[i]) hooks[i](co->id);
}

static void *co_entry(void *arg) {
    CpCo *co = (CpCo *)arg;
    tls_co = co;
    co->native_id = co_current_native_id();

    pthread_mutex_lock(&g_mu);
    while (g_current != co && !g_shutdown)
        pthread_cond_wait(&co->cv, &g_mu);
    if (g_shutdown && g_current != co) {
        co->state = CO_CANCELLED;
        pthread_mutex_unlock(&g_mu);
        co_entry_cleanup(co);
        cp_cleanup_thread_cleanup();
        env_thread_cleanup();
        co_finish(co);
        return NULL;
    }
    co->state = CO_RUNNING;
    co->started = 1;
    pthread_mutex_unlock(&g_mu);
    co_slice_reset();

    /* Error tak tertangkap hanya membunuh coroutine ini, bukan proses. */
    cp_try_reset();
    cp_error_capture_unhandled(1);
    cp_error_arm(1);
    if (setjmp(*cp_error_jmp()) == 0) {
        Value r;
        if (co->native_entry) {
            r = co->native_entry(co->native_arg);
            free(co->native_arg);
            co->native_arg = NULL;
            co->native_entry = NULL;
        } else {
            r = eval_call_value_ex(co->fn, co->args, co->arg_names, co->arg_name_lens, co->nargs, 0);
        }
        co->result = r;
        co->failed = 0;
    } else {
        co->result = value_nil();
        co->failed = co->cancel ? 0 : 1;
        if (co->failed) {
            const char *message = cp_last_error();
            snprintf(co->error, sizeof(co->error), "%s",
                     message[0] ? message : "uncaught error in async task");
        }
        eval_reset();
    }
    cp_error_capture_unhandled(0);
    cp_error_arm(0);

    co_entry_cleanup(co);
    cp_cleanup_thread_cleanup();
    env_thread_cleanup();
    co_finish(co);
    return NULL;
}

static int cp_co_spawn_common(Value fn, Value *args, int nargs,
                              const char **arg_names, int *arg_name_lens,
                              CpCoNativeEntry entry, void *arg) {
    if (!g_inited) cp_co_init();

    if (nargs < 0 || (nargs > 0 && !args)) {
        value_free(fn);
        for (int i = 0; i < nargs; i++) value_free(args[i]);
        free(args);
        free(arg_names); free(arg_name_lens);
        free(arg);
        return -1;
    }
    CpCo *co = calloc(1, sizeof(CpCo));
    if (!co) {
        value_free(fn);
        for (int i = 0; i < nargs; i++) value_free(args[i]);
        free(args);
        free(arg_names); free(arg_name_lens);
        free(arg);
        return -1;
    }
    if (co_cond_init(&co->cv) != 0) {
        value_free(fn);
        for (int i = 0; i < nargs; i++) value_free(args[i]);
        free(args);
        free(arg_names); free(arg_name_lens);
        free(arg);
        free(co);
        return -1;
    }
    co->fn = fn;
    co->args = args;
    co->arg_names = arg_names;
    co->arg_name_lens = arg_name_lens;
    co->nargs = nargs;
    co->native_entry = entry;
    co->native_arg = arg;
    co->result = value_nil();
    co->state = CO_NEW;

    pthread_attr_t attr;
    int attr_rc = pthread_attr_init(&attr);
    if (attr_rc != 0) {
        value_free(co->fn);
        for (int i = 0; i < co->nargs; i++) value_free(co->args[i]);
        free(co->args);
        free(co->arg_names);
        free(co->arg_name_lens);
        pthread_cond_destroy(&co->cv);
        free(co);
        return -1;
    }
    attr_rc = pthread_attr_setstacksize(&attr, CO_STACK_SIZE);
    if (attr_rc != 0) {
        pthread_attr_destroy(&attr);
        value_free(co->fn);
        for (int i = 0; i < co->nargs; i++) value_free(co->args[i]);
        free(co->args);
        free(co->arg_names);
        free(co->arg_name_lens);
        pthread_cond_destroy(&co->cv);
        free(co);
        return -1;
    }

    pthread_mutex_lock(&g_mu);
    if (g_active >= CO_MAX_COROUTINES || g_next_id <= 0) {
        pthread_mutex_unlock(&g_mu);
        pthread_attr_destroy(&attr);
        co_entry_cleanup(co);
        pthread_cond_destroy(&co->cv);
        free(co);
        return -1;
    }
    co->id = g_next_id;
    g_next_id = g_next_id == INT_MAX ? 0 : g_next_id + 1;
    co->registry_next = g_list;
    g_list = co;
    int rc = pthread_create(&co->thread, &attr, co_entry, co);
    if (rc == 0) {
        co->thread_valid = 1;
        co->state = CO_READY;
        g_active++;
        ready_push(co);
    }
    pthread_mutex_unlock(&g_mu);
    pthread_attr_destroy(&attr);

    if (rc != 0) {
        pthread_mutex_lock(&g_mu);
        if (g_list == co) g_list = co->registry_next;
        else {
            CpCo *p = g_list;
            while (p && p->registry_next != co) p = p->registry_next;
            if (p) p->registry_next = co->registry_next;
        }
        pthread_mutex_unlock(&g_mu);
        co_entry_cleanup(co);
        pthread_cond_destroy(&co->cv);
        free(co);
        return -1;
    }
    return co->id;
}

int cp_co_spawn(Value fn, Value *args, int nargs) {
    return cp_co_spawn_common(fn, args, nargs, NULL, NULL, NULL, NULL);
}

int cp_co_spawn_ex(Value fn, Value *args, int nargs,
                   const char **names, int *lens) {
    return cp_co_spawn_common(fn, args, nargs, names, lens, NULL, NULL);
}

int cp_co_spawn_native(CpCoNativeEntry entry, void *arg) {
    if (!entry) {
        free(arg);
        return -1;
    }
    return cp_co_spawn_common(value_nil(), NULL, 0, NULL, NULL, entry, arg);
}

void cp_co_set_finish_hook(CpCoFinishHook hook) {
    cp_co_add_finish_hook(hook);
}

void cp_co_add_finish_hook(CpCoFinishHook hook) {
    if (!hook) return;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_finish_hook_count; i++) {
        if (g_finish_hooks[i] == hook) {
            pthread_mutex_unlock(&g_mu);
            return;
        }
    }
    if (g_finish_hook_count < CP_MAX_FINISH_HOOKS)
        g_finish_hooks[g_finish_hook_count++] = hook;
    pthread_mutex_unlock(&g_mu);
}

void cp_co_remove_finish_hook(CpCoFinishHook hook) {
    if (!hook) return;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_finish_hook_count; i++) {
        if (g_finish_hooks[i] != hook) continue;
        for (int j = i + 1; j < g_finish_hook_count; j++)
            g_finish_hooks[j - 1] = g_finish_hooks[j];
        g_finish_hook_count--;
        break;
    }
    pthread_mutex_unlock(&g_mu);
}

/* Minta coroutine berhenti. Cancel bersifat kooperatif: coroutine yang sedang
 * park langsung dipindah ke ready queue, sedangkan yang READY/RUNNING akan
 * memeriksa flag di checkpoint, yield, park, atau akhir operasi blocking.
 * Coroutine yang dibatalkan tidak ditandai failed (lihat co_entry). */
int cp_co_cancel(int id) {
    if (!g_inited) return 0;
    pthread_mutex_lock(&g_mu);
    CpCo *co = co_find_locked(id);
    if (!co || co == g_main || co->done) {
        pthread_mutex_unlock(&g_mu);
        return 0;
    }
    co->cancel = 1;
    if (co->state == CO_PARKED) {
        if (co->park_queue) park_remove_locked(co->park_queue, co);
        park_to_ready_locked(co);
        if (!g_current) pick_next_locked();
    }
    pthread_mutex_unlock(&g_mu);
    return 1;
}

/* Lepas coroutine yang sudah selesai: join thread OS lalu bebaskan struct.
 * Hanya boleh dipanggil untuk coroutine yang sudah done dan bukan coroutine
 * pemanggil. Slot id tidak dipakai ulang, jadi id lama otomatis invalid. */
int cp_co_forget(int id) {
    if (!g_inited) return 0;
    pthread_t thread;
    int do_join = 0;
    pthread_mutex_lock(&g_mu);
    CpCo *co = co_find_locked(id);
    if (!co || co == g_main || !co->done) {
        pthread_mutex_unlock(&g_mu);
        return 0;
    }
    if (co->thread_valid && !co->joined) {
        co->joined = 1;
        thread = co->thread;
        do_join = 1;
    }
    if (g_list == co) {
        g_list = co->registry_next;
    } else {
        CpCo *prev = g_list;
        while (prev && prev->registry_next != co) prev = prev->registry_next;
        if (prev) prev->registry_next = co->registry_next;
    }
    pthread_mutex_unlock(&g_mu);

    if (do_join) pthread_join(thread, NULL);
    value_free(co->fn);
    for (int i = 0; i < co->nargs; i++) value_free(co->args[i]);
    free(co->args);
    free(co->arg_names);
    free(co->arg_name_lens);
    value_free(co->result);
    pthread_cond_destroy(&co->cv);
    free(co);
    return 1;
}

int cp_co_is_done(int id) {
    if (!g_inited) return -1;
    pthread_mutex_lock(&g_mu);
    CpCo *co = co_find_locked(id);
    if (!co) {
        pthread_mutex_unlock(&g_mu);
        return -1;
    }
    int done = co->done;
    pthread_mutex_unlock(&g_mu);
    return done ? 1 : 0;
}

int cp_co_failed(int id) {
    if (!g_inited) return -1;
    pthread_mutex_lock(&g_mu);
    CpCo *co = co_find_locked(id);
    int failed = co ? co->failed : -1;
    pthread_mutex_unlock(&g_mu);
    return failed;
}

void cp_co_error_copy(int id, char *buf, size_t size) {
    if (!buf || size == 0) return;
    buf[0] = '\0';
    if (!g_inited) return;
    pthread_mutex_lock(&g_mu);
    CpCo *co = co_find_locked(id);
    if (co) snprintf(buf, size, "%s", co->error);
    pthread_mutex_unlock(&g_mu);
}

int cp_co_native_id(int id) {
    if (!g_inited) return -1;
    pthread_mutex_lock(&g_mu);
    CpCo *co = co_find_locked(id);
    int native_id = co ? co->native_id : -1;
    pthread_mutex_unlock(&g_mu);
    return native_id ? native_id : -1;
}

void cp_co_set_daemon(int id, int daemon) {
    if (!g_inited) return;
    pthread_mutex_lock(&g_mu);
    CpCo *co = co_find_locked(id);
    if (co && co != g_main) co->daemon = daemon ? 1 : 0;
    pthread_mutex_unlock(&g_mu);
}

int cp_co_is_daemon(int id) {
    if (!g_inited) return -1;
    pthread_mutex_lock(&g_mu);
    CpCo *co = co_find_locked(id);
    int daemon = co ? co->daemon : -1;
    pthread_mutex_unlock(&g_mu);
    return daemon;
}

int cp_co_self_id(void) {
    return tls_co ? tls_co->id : -1;
}

int cp_co_is_main(void) {
    return !tls_co || tls_co == g_main;
}

void cp_co_sigint_check(void) {
    /* Seperti Python: KeyboardInterrupt hanya dilempar di coroutine utama.
     * Coroutine lain tidak mengonsumsi flag; checkpoint utama berikutnya
     * yang akan melemparnya. */
    if (cp_co_is_main()) cp_sigint_check();
}

void cp_co_yield(void) {
    CpCo *self = tls_co;
    if (!self) return;

    pthread_mutex_lock(&g_mu);
    if (g_shutdown && self != g_main) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    self->state = CO_READY;
    ready_push(self);
    pick_next_locked();
    while (g_current != self && !g_shutdown)
        pthread_cond_wait(&self->cv, &g_mu);
    if (g_shutdown && self != g_main && g_current != self) {
        self->cancel = 1;
        pthread_mutex_unlock(&g_mu);
        return;
    }
    self->state = CO_RUNNING;
    co_slice_reset();
    pthread_mutex_unlock(&g_mu);
    cp_co_sigint_check();
    if (self->cancel) cp_abort();
}

void cp_co_checkpoint(void) {
    cp_co_sigint_check();   /* Ctrl+C: error catchable, bahkan saat tersupresi */
    if (!tls_co || tls_checkpoint_suppression > 0) return;
    pthread_mutex_lock(&g_mu);
    int shutting_down = g_shutdown && tls_co != g_main;
    int cancelled = tls_co->cancel;
    pthread_mutex_unlock(&g_mu);
    if (cancelled) {
        /* Cancel eksplisit (thread_cancel/supervisor) atau shutdown: keluar
         * lewat jalur error yang sama tanpa ditandai failed. */
        cp_abort();
    }
    if (shutting_down) {
        /* Batalkan coroutine ini di checkpoint pertama sesudah shutdown:
         * keluar lewat jalur error yang sama, tanpa ditandai failed. */
        tls_co->cancel = 1;
        cp_abort();
    }
    pthread_mutex_lock(&g_mu);
    int has_ready = g_current == tls_co && g_ready_head != NULL;
    int interval_ms = g_switch_interval_ms;
    pthread_mutex_unlock(&g_mu);
    if (!has_ready) return;
    /* Interval saklar: coroutine berjalan meneruskan slice sampai interval
     * habis, kecuali interval 0 yang menyerahkan token di setiap checkpoint
     * yang punya coroutine ready lain. Yield/await/block tetap langsung. */
    if (interval_ms > 0 && co_slice_elapsed_ms() < interval_ms) return;
    cp_co_yield();
}

int cp_co_set_switch_interval(int ms) {
    pthread_mutex_lock(&g_mu);
    int old = g_switch_interval_ms;
    g_switch_interval_ms = ms;
    pthread_mutex_unlock(&g_mu);
    return old;
}

int cp_co_switch_interval(void) {
    pthread_mutex_lock(&g_mu);
    int interval_ms = g_switch_interval_ms;
    pthread_mutex_unlock(&g_mu);
    return interval_ms;
}

void cp_co_checkpoint_suspend(void) {
    tls_checkpoint_suppression++;
}

void cp_co_checkpoint_resume(void) {
    if (tls_checkpoint_suppression > 0) tls_checkpoint_suppression--;
}

void cp_co_block_begin(void) {
    CpCo *self = tls_co;
    tls_blocked = 0;
    if (!self) return;
    pthread_mutex_lock(&g_mu);
    if (g_current == self && self->state == CO_RUNNING) {
        self->state = CO_WAITING;
        g_current = NULL;
        pick_next_locked();
        tls_blocked = 1;
    }
    pthread_mutex_unlock(&g_mu);
}

void cp_co_block_end(void) {
    CpCo *self = tls_co;
    if (!self || !tls_blocked) return;
    pthread_mutex_lock(&g_mu);
    if (self->state == CO_WAITING) {
        self->state = CO_READY;
        ready_push(self);
        if (!g_current) pick_next_locked();
        while (g_current != self && !g_shutdown)
            pthread_cond_wait(&self->cv, &g_mu);
        if (!g_shutdown || g_current == self) {
            self->state = CO_RUNNING;
            co_slice_reset();
        }
    }
    tls_blocked = 0;
    pthread_mutex_unlock(&g_mu);
    if (self->cancel) cp_abort();
}

CpCoWaitQueue *cp_co_wait_queue_new(void) {
    CpCoWaitQueue *queue = calloc(1, sizeof(*queue));
    return queue;
}

/* Fork-safety: child tidak boleh menyentuh coroutine parent yang tercatat di
 * antrian; cukup buang seluruh isi antrian (pemanggil ada di child satu thread). */
void cp_co_wait_queue_reset(CpCoWaitQueue *queue) {
    if (!queue) return;
    queue->head = NULL;
    queue->tail = NULL;
    queue->count = 0;
}

void cp_co_wait_queue_free(CpCoWaitQueue *queue) {
    if (!queue) return;
    cp_co_wake_all(queue);
    free(queue);
}

int cp_co_wake_one(CpCoWaitQueue *queue) {
    if (!queue) return 0;
    pthread_mutex_lock(&g_mu);
    CpCo *co = park_pop_head_locked(queue);
    if (!co) {
        pthread_mutex_unlock(&g_mu);
        return 0;
    }
    park_to_ready_locked(co);
    if (!g_current) pick_next_locked();
    pthread_mutex_unlock(&g_mu);
    return 1;
}

int cp_co_wake_all(CpCoWaitQueue *queue) {
    if (!queue) return 0;
    pthread_mutex_lock(&g_mu);
    int woken = 0;
    CpCo *co;
    while ((co = park_pop_head_locked(queue)) != NULL) {
        park_to_ready_locked(co);
        woken++;
    }
    if (woken > 0 && !g_current) pick_next_locked();
    pthread_mutex_unlock(&g_mu);
    return woken;
}

/* Park hanya boleh dipanggil pemegang run token. Urutan token mengikuti jalur
 * block yang sudah ada: coroutine melepas token saat park, lalu menunggu
 * giliran lagi di ready queue setelah dibangunkan atau tenggatnya habis.
 * Setiap penunggu menunggu di condvar miliknya sampai tenggatnya sendiri,
 * jadi skema semua coroutine park tetap hidup lewat timeout masing-masing. */
int cp_co_park(CpCoWaitQueue *queue, int timeout_ms) {
    if (!g_inited) cp_co_init();
    CpCo *self = tls_co;
    if (!queue || !self) return CP_CO_PARK_INVALID;
    if (timeout_ms == 0) return CP_CO_PARK_TIMEOUT;

    struct timespec deadline;
    int has_deadline = timeout_ms > 0;
    if (has_deadline) {
        clock_gettime(CLOCK_MONOTONIC, &deadline);
        deadline.tv_sec += timeout_ms / 1000;
        deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
        if (deadline.tv_nsec >= 1000000000L) {
            deadline.tv_sec++;
            deadline.tv_nsec -= 1000000000L;
        }
    }

    pthread_mutex_lock(&g_mu);
    if (g_shutdown) {
        pthread_mutex_unlock(&g_mu);
        return CP_CO_PARK_CANCELLED;
    }
    if (self->cancel) {
        pthread_mutex_unlock(&g_mu);
        return CP_CO_PARK_CANCELLED;
    }
    if (g_current != self || self->state != CO_RUNNING) {
        pthread_mutex_unlock(&g_mu);
        return CP_CO_PARK_INVALID;
    }

    self->state = CO_PARKED;
    self->park_has_deadline = has_deadline;
    if (has_deadline) self->park_deadline = deadline;
    park_enqueue_locked(queue, self);
    g_current = NULL;
    pick_next_locked();

    int result = CP_CO_PARK_WOKEN;
    for (;;) {
        if (self->state != CO_PARKED) {
            result = CP_CO_PARK_WOKEN;
            break;
        }
        if (cp_sigint_pending()) {
            /* Ctrl+C saat park/sleep: bangun sekarang seperti timeout;
             * cp_sigint_check() di checkpoint berikutnya yang melempar. */
            park_remove_locked(queue, self);
            park_to_ready_locked(self);
            result = CP_CO_PARK_TIMEOUT;
            break;
        }
        if (g_shutdown) {
            park_remove_locked(queue, self);
            self->cancel = 1;
            result = CP_CO_PARK_CANCELLED;
            break;
        }
        {
            /* Tunggu dalam irisan 25ms (atau sampai deadline park, mana yang
             * lebih dulu) supaya flag SIGINT bisa dicek di kepala loop.
             * pthread_cond_timedwait/wait sendiri tidak dibangunkan oleh
             * handler sinyal secara andal. */
            struct timespec slice;
            clock_gettime(CLOCK_MONOTONIC, &slice);
            slice.tv_nsec += 25L * 1000L * 1000L;
            if (slice.tv_nsec >= 1000000000L) {
                slice.tv_sec++;
                slice.tv_nsec -= 1000000000L;
            }
            if (self->park_has_deadline &&
                (slice.tv_sec > self->park_deadline.tv_sec ||
                 (slice.tv_sec == self->park_deadline.tv_sec &&
                  slice.tv_nsec > self->park_deadline.tv_nsec)))
                slice = self->park_deadline;
            int rc = pthread_cond_timedwait(&self->cv, &g_mu, &slice);
            if (rc == ETIMEDOUT && self->state == CO_PARKED && !g_shutdown &&
                self->park_has_deadline &&
                slice.tv_sec == self->park_deadline.tv_sec &&
                slice.tv_nsec == self->park_deadline.tv_nsec) {
                park_remove_locked(queue, self);
                park_to_ready_locked(self);
                result = CP_CO_PARK_TIMEOUT;
                break;
            }
            /* irisan habis / EINTR: loop atas memeriksa state, shutdown, SIGINT */
        }
    }
    if (result == CP_CO_PARK_CANCELLED) {
        pthread_mutex_unlock(&g_mu);
        return result;
    }

    if (!g_current) pick_next_locked();
    while (!g_shutdown && g_current != self)
        pthread_cond_wait(&self->cv, &g_mu);
    if (g_current == self) {
        self->state = CO_RUNNING;
        co_slice_reset();
        int cancelled = self->cancel;
        pthread_mutex_unlock(&g_mu);
        return cancelled ? CP_CO_PARK_CANCELLED : result;
    }
    self->cancel = 1;
    pthread_mutex_unlock(&g_mu);
    return CP_CO_PARK_CANCELLED;
}

/* Hapus coroutine yang sudah di-ready-kan dari ready queue (dipakai
 * ketika shutdown membatalkan penunggu fd sebelum ia sempat dapat token). */
static void ready_remove_locked(CpCo *co) {
    CpCo *prev = NULL;
    for (CpCo *it = g_ready_head; it; prev = it, it = it->ready_next) {
        if (it != co) continue;
        if (prev) prev->ready_next = co->ready_next;
        else g_ready_head = co->ready_next;
        if (g_ready_tail == co) g_ready_tail = prev;
        co->ready_next = NULL;
        break;
    }
}

/* Varian park untuk menunggu fd. Coroutine melepas run token,
 * memblokir thread-nya di poll() (bukan tidur irisan tetap seperti park),
 * lalu mengambil kembali token. Saat fd siap, poll langsung bangun tanpa
 * perlu dibangunkan coroutine lain; saat shutdown, irisan 25ms memeriksa
 * g_shutdown/cancel. waktu habis -> TIMEOUT, event -> WOKEN. */
int cp_co_poll_fd(int fd, short events, int timeout_ms) {
    if (!g_inited) cp_co_init();
    CpCo *self = tls_co;
    if (!self || fd < 0) return CP_CO_PARK_INVALID;
    if (timeout_ms == 0) return CP_CO_PARK_TIMEOUT;
    if (cp_sigint_pending()) return CP_CO_PARK_TIMEOUT;

    struct timespec deadline;
    int has_deadline = timeout_ms > 0;
    if (has_deadline) {
        clock_gettime(CLOCK_MONOTONIC, &deadline);
        deadline.tv_sec += timeout_ms / 1000;
        deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
        if (deadline.tv_nsec >= 1000000000L) {
            deadline.tv_sec++;
            deadline.tv_nsec -= 1000000000L;
        }
    }

    pthread_mutex_lock(&g_mu);
    if (g_shutdown) {
        pthread_mutex_unlock(&g_mu);
        return CP_CO_PARK_CANCELLED;
    }
    if (self->cancel) {
        pthread_mutex_unlock(&g_mu);
        return CP_CO_PARK_CANCELLED;
    }
    if (g_current != self || self->state != CO_RUNNING) {
        pthread_mutex_unlock(&g_mu);
        return CP_CO_PARK_INVALID;
    }
    /* Sama seperti park: CO_PARKED tanpa park_queue; drain memakai
     * park_has_deadline untuk membedakan tunggu bertenggat dan selamanya. */
    self->state = CO_PARKED;
    self->park_has_deadline = has_deadline;
    if (has_deadline) self->park_deadline = deadline;
    g_current = NULL;
    pick_next_locked();
    pthread_mutex_unlock(&g_mu);

    int result = CP_CO_PARK_TIMEOUT;
    for (;;) {
        int slice_ms = 25;
        if (has_deadline) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            int64_t diff_ns = (int64_t)(deadline.tv_sec - now.tv_sec) * 1000000000LL +
                              (deadline.tv_nsec - now.tv_nsec);
            if (diff_ns <= 0) {
                result = CP_CO_PARK_TIMEOUT;
                break;
            }
            int64_t rem_ms = (diff_ns + 999999LL) / 1000000LL;
            if (rem_ms < slice_ms) slice_ms = (int)rem_ms;
        }
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = events;
        pfd.revents = 0;
        int rc = poll(&pfd, 1, slice_ms);
        if (rc > 0) {
            result = CP_CO_PARK_WOKEN;
            break;
        }
        if (rc < 0 && errno == EINTR) {
            if (cp_sigint_pending()) {
                result = CP_CO_PARK_TIMEOUT;
                break;
            }
            continue;
        }
        if (rc < 0) {
            /* Biarkan pemanggil melihat errno lewat read()/write(). */
            result = CP_CO_PARK_WOKEN;
            break;
        }
        pthread_mutex_lock(&g_mu);
        int stopping = (g_shutdown && self != g_main) || self->cancel;
        pthread_mutex_unlock(&g_mu);
        if (stopping) {
            result = CP_CO_PARK_CANCELLED;
            break;
        }
        if (has_deadline) {
            struct timespec now;
            clock_gettime(CLOCK_MONOTONIC, &now);
            if (now.tv_sec > deadline.tv_sec ||
                (now.tv_sec == deadline.tv_sec &&
                 now.tv_nsec >= deadline.tv_nsec)) {
                result = CP_CO_PARK_TIMEOUT;
                break;
            }
        }
    }

    pthread_mutex_lock(&g_mu);
    self->park_has_deadline = 0;
    self->park_deadline.tv_sec = 0;
    self->park_deadline.tv_nsec = 0;
    int shutting_down = (g_shutdown && self != g_main);
    if (shutting_down) self->cancel = 1;
    if (self->cancel) result = CP_CO_PARK_CANCELLED;
    if (shutting_down) {
        if (self->state == CO_READY) ready_remove_locked(self);
        self->cancel = 1;
        self->state = CO_CANCELLED;
        pthread_mutex_unlock(&g_mu);
        return CP_CO_PARK_CANCELLED;
    }

    /* Ambil kembali run token. cp_co_cancel bisa sudah memindahkan state ke
     * CO_READY (masuk ready queue) atau pick_next sudah menjadikannya
     * pemegang token; jangan menunggu di token tanpa state yang benar. */
    if (self->state == CO_PARKED) {
        if (g_current == NULL) {
            g_current = self;
            self->state = CO_RUNNING;
            co_slice_reset();
            int cancelled = self->cancel;
            pthread_mutex_unlock(&g_mu);
            return cancelled ? CP_CO_PARK_CANCELLED : result;
        }
        self->state = CO_READY;
        ready_push(self);
    } else if (self->state == CO_READY) {
        /* Sudah di ready queue karena cancel. */
    } else if (!(self->state == CO_RUNNING && g_current == self)) {
        self->state = CO_READY;
        ready_push(self);
    }
    if (g_current != self) {
        while (!g_shutdown && g_current != self)
            pthread_cond_wait(&self->cv, &g_mu);
        if (g_current == self) {
            self->state = CO_RUNNING;
            co_slice_reset();
            int cancelled = self->cancel;
            pthread_mutex_unlock(&g_mu);
            return cancelled ? CP_CO_PARK_CANCELLED : result;
        }
        if (self->state == CO_READY) ready_remove_locked(self);
        self->cancel = 1;
        self->state = CO_CANCELLED;
        pthread_mutex_unlock(&g_mu);
        return CP_CO_PARK_CANCELLED;
    }
    co_slice_reset();
    int cancelled = self->cancel;
    pthread_mutex_unlock(&g_mu);
    return cancelled ? CP_CO_PARK_CANCELLED : result;
}

int cp_co_await_checked(int id, Value *result,
                        char *error, size_t error_size) {
    if (result) *result = value_nil();
    if (error && error_size) error[0] = '\0';
    if (!result) return CP_CO_AWAIT_ERROR;
    CpCo *self = tls_co;
    if (!self) {
        if (error && error_size)
            snprintf(error, error_size, "await requires an active scheduler");
        return CP_CO_AWAIT_ERROR;
    }
    pthread_mutex_lock(&g_mu);
    CpCo *target = co_find_locked(id);
    pthread_mutex_unlock(&g_mu);

    if (!target || target == self) {
        if (error && error_size)
            snprintf(error, error_size, "invalid task or task awaited itself");
        return CP_CO_AWAIT_ERROR;
    }

    for (;;) {
        pthread_mutex_lock(&g_mu);
        int done = target->done;
        int shutdown = g_shutdown;
        pthread_mutex_unlock(&g_mu);
        if (done || shutdown) break;
        cp_co_yield();
    }

    pthread_t join_thread;
    int do_join = 0;
    int status = CP_CO_AWAIT_DONE;
    pthread_mutex_lock(&g_mu);
    if (target->done) {
        if (target->failed) {
            status = CP_CO_AWAIT_FAILED;
            if (error && error_size)
                snprintf(error, error_size, "%s", target->error);
        } else {
            *result = value_copy(target->result);
        }
        if (target->thread_valid && !target->joined) {
            target->joined = 1;
            join_thread = target->thread;
            do_join = 1;
        }
    } else {
        status = CP_CO_AWAIT_ERROR;
        if (error && error_size)
            snprintf(error, error_size, "task stopped before completing");
    }
    pthread_mutex_unlock(&g_mu);
    if (do_join) pthread_join(join_thread, NULL);
    return status;
}

Value cp_co_await(int id) {
    Value result = value_nil();
    (void)cp_co_await_checked(id, &result, NULL, 0);
    return result;
}

const char *cp_co_status(int id) {
    if (!g_inited) return "invalid";
    const char *s = "invalid";
    pthread_mutex_lock(&g_mu);
    CpCo *co = co_find_locked(id);
    if (co) {
        if (co->failed) s = "failed";
        else switch (co->state) {
            case CO_NEW:       s = "new"; break;
            case CO_READY:     s = "ready"; break;
            case CO_RUNNING:   s = "running"; break;
            case CO_WAITING:   s = "waiting"; break;
            case CO_PARKED:    s = "parked"; break;
            case CO_DONE:      s = "done"; break;
            case CO_CANCELLED: s = "cancelled"; break;
            default:           s = "unknown"; break;
        }
    }
    pthread_mutex_unlock(&g_mu);
    return s;
}

void cp_co_drain(void) {
    if (!g_inited) return;
    for (;;) {
        int id = -1;
        int only_parked_forever = 1;
        pthread_mutex_lock(&g_mu);
        for (CpCo *co = g_list; co; co = co->registry_next) {
            /* Drain hanya menunggu coroutine non-daemon; daemon dibatalkan
             * pada fase shutdown sesudah drain dan tidak ditunggu selesai. */
            if (co != g_main && !co->done && !co->daemon) {
                if (id < 0) id = co->id;
                if (!(co->state == CO_PARKED && !co->park_has_deadline))
                    only_parked_forever = 0;
            }
        }
        if (id >= 0 && only_parked_forever) {
            /* Semua yang tersisa park tanpa tenggat: tidak ada yang bisa
             * membangunkan mereka. Tandai shutdown agar park kembali dengan
             * hasil cancelled alih-alih menggantung drain. */
            g_shutdown = 1;
            for (CpCo *co = g_list; co; co = co->registry_next)
                if (co->state == CO_PARKED) pthread_cond_signal(&co->cv);
            pthread_mutex_unlock(&g_mu);
            break;
        }
        pthread_mutex_unlock(&g_mu);
        if (id < 0) break;
        Value result = cp_co_await(id);
        value_free(result);
    }
}

void cp_co_shutdown(void) {
    if (!g_inited) return;
    cp_co_drain();
    pthread_mutex_lock(&g_mu);
    g_shutdown = 1;
    for (CpCo *co = g_list; co; co = co->registry_next)
        if (co != g_main && !co->done) pthread_cond_signal(&co->cv);
    pthread_mutex_unlock(&g_mu);

    for (CpCo *co = g_list; co; co = co->registry_next) {
        if (co != g_main && co->thread_valid && !co->joined) {
            pthread_join(co->thread, NULL);
            co->joined = 1;
        }
    }

    pthread_mutex_lock(&g_mu);
    CpCo *co = g_list;
    while (co) {
        CpCo *next = co->registry_next;
        value_free(co->fn);
        for (int i = 0; i < co->nargs; i++) value_free(co->args[i]);
        free(co->args);
        free(co->arg_names);
        free(co->arg_name_lens);
        value_free(co->result);
        pthread_cond_destroy(&co->cv);
        if (co == g_main) {
            tls_co = NULL;
            tls_checkpoint_suppression = 0;
        }
        free(co);
        co = next;
    }
    g_list = NULL;
    g_main = NULL;
    g_current = NULL;
    g_active = 0;
    g_ready_head = g_ready_tail = NULL;
    g_inited = 0;
    pthread_mutex_unlock(&g_mu);
}

/* Fork-safety: setelah fork di child, hanya coroutine aktif (tls_co) yang
 * diwarisi maknanya. Pointer coroutine lain sengaja dibuang (bukan
 * di-free) karena pthread-nya tidak ada di child dan child berumur pendek. */
void cp_co_after_fork_child(void) {
    CpCo *self = tls_co;
    if (!g_inited || !self) {
        g_list = NULL;
        g_main = NULL;
        g_current = NULL;
        g_active = 0;
        g_ready_head = g_ready_tail = NULL;
        g_shutdown = 0;
        g_inited = 0;
        tls_blocked = 0;
        tls_checkpoint_suppression = 0;
        tls_slice_started = 0;
        return;
    }

    self->registry_next = NULL;
    self->ready_next = NULL;
    self->park_next = NULL;
    self->park_queue = NULL;
    self->park_has_deadline = 0;
    self->park_deadline.tv_sec = 0;
    self->park_deadline.tv_nsec = 0;
    self->state = CO_RUNNING;
    self->cancel = 0;
    /* Kondvar warisan bisa menyimpan penunggu parent; buat ulang di alamat
     * yang sama. Child hanya punya satu thread, jadi aman. */
    (void)co_cond_init(&self->cv);

    g_list = self;
    g_main = self;
    g_current = self;
    g_active = 1;
    g_ready_head = NULL;
    g_ready_tail = NULL;
    g_shutdown = 0;
    g_inited = 1;
    tls_blocked = 0;
    tls_checkpoint_suppression = 0;
    co_slice_reset();
}

int cp_co_live_nonmain(void) {
    if (!g_inited) return 0;
    pthread_mutex_lock(&g_mu);
    int live = 0;
    for (CpCo *co = g_list; co; co = co->registry_next)
        if (co != g_main && !co->done) live++;
    pthread_mutex_unlock(&g_mu);
    return live;
}

void cp_co_fork_lock(void) {
    pthread_mutex_lock(&g_mu);
}

void cp_co_fork_unlock(void) {
    pthread_mutex_unlock(&g_mu);
}
