#define _POSIX_C_SOURCE 200809L
#include "coroutine.h"
#include "context.h"
#include "error.h"
#include "eval.h"
#include "env.h"
#include <pthread.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Samakan dengan stack POSIX default supaya kedalaman evaluator/ASan tidak
 * berubah saat fungsi berpindah ke coroutine. Pages stack tetap demand-paged. */
#define CO_STACK_SIZE (8 * 1024 * 1024)
#define CO_MAX_COROUTINES 4096 /* batas runnable/unfinished thread */

enum {
    CO_NEW = 0,
    CO_READY,
    CO_RUNNING,
    CO_WAITING,
    CO_DONE,
    CO_CANCELLED
};

typedef struct CpCo {
    int id;
    int state;
    int done;              /* thread sudah keluar (dibaca di bawah mutex) */
    int failed;            /* error tak tertangkap di dalam coroutine */
    int started;
    int cancel;
    int joined;
    pthread_t thread;
    int thread_valid;
    pthread_cond_t cv;

    Value fn;
    Value *args;
    int nargs;
    Value result;
    char error[1024];

    struct CpCo *registry_next;
    struct CpCo *ready_next;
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

/* Coroutine pemilik thread ini (main thread ikut sebagai coroutine 0). */
static CP_TLS CpCo *tls_co = NULL;
static CP_TLS int tls_checkpoint_suppression = 0;
static CP_TLS int tls_blocked = 0;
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
    if (pthread_cond_init(&main_co->cv, NULL) != 0) {
        free(main_co);
        fprintf(stderr, "cplus: could not initialize main coroutine\n");
        exit(1);
    }
    main_co->id = 0;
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
    g_shutdown = 0;
    g_inited = 1;
}

static void co_entry_cleanup(CpCo *co) {
    value_free(co->fn);
    co->fn = value_nil();
    for (int i = 0; i < co->nargs; i++) value_free(co->args[i]);
    free(co->args);
    co->args = NULL;
    co->nargs = 0;
}

static void co_finish(CpCo *co) {
    pthread_mutex_lock(&g_mu);
    if (!co->done) {
        co->done = 1;
        if (g_active > 0) g_active--;
    }
    if (co->state != CO_CANCELLED) co->state = CO_DONE;
    if (g_current == co) g_current = NULL;
    if (!g_shutdown) pick_next_locked();
    pthread_mutex_unlock(&g_mu);
}

static void *co_entry(void *arg) {
    CpCo *co = (CpCo *)arg;
    tls_co = co;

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

    /* Error tak tertangkap hanya membunuh coroutine ini, bukan proses. */
    cp_try_reset();
    cp_error_capture_unhandled(1);
    cp_error_arm(1);
    co->cancel = 0;
    if (setjmp(*cp_error_jmp()) == 0) {
        Value r = eval_call_value(co->fn, co->args, co->nargs, 0);
        co->result = r;
        co->failed = 0;
    } else {
        co->result = value_nil();
        co->failed = co->cancel ? 0 : 1;
        const char *message = cp_last_error();
        snprintf(co->error, sizeof(co->error), "%s",
                 message[0] ? message : "uncaught error in async task");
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

int cp_co_spawn(Value fn, Value *args, int nargs) {
    if (!g_inited) cp_co_init();

    if (nargs < 0 || (nargs > 0 && !args)) {
        value_free(fn);
        free(args);
        return -1;
    }
    CpCo *co = calloc(1, sizeof(CpCo));
    if (!co) {
        value_free(fn);
        for (int i = 0; i < nargs; i++) value_free(args[i]);
        free(args);
        return -1;
    }
    if (pthread_cond_init(&co->cv, NULL) != 0) {
        value_free(fn);
        for (int i = 0; i < nargs; i++) value_free(args[i]);
        free(args);
        free(co);
        return -1;
    }
    co->fn = fn;
    co->args = args;
    co->nargs = nargs;
    co->result = value_nil();
    co->state = CO_NEW;

    pthread_attr_t attr;
    int attr_rc = pthread_attr_init(&attr);
    if (attr_rc != 0) {
        value_free(co->fn);
        for (int i = 0; i < co->nargs; i++) value_free(co->args[i]);
        free(co->args);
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
    pthread_mutex_unlock(&g_mu);
}

void cp_co_checkpoint(void) {
    if (!tls_co || tls_checkpoint_suppression > 0) return;
    pthread_mutex_lock(&g_mu);
    int has_ready = g_current == tls_co && g_ready_head != NULL;
    pthread_mutex_unlock(&g_mu);
    if (has_ready) cp_co_yield();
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
        if (!g_shutdown || g_current == self) self->state = CO_RUNNING;
    }
    tls_blocked = 0;
    pthread_mutex_unlock(&g_mu);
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
        pthread_mutex_lock(&g_mu);
        for (CpCo *co = g_list; co; co = co->registry_next) {
            if (co != g_main && !co->done) { id = co->id; break; }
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
