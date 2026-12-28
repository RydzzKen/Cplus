#define _POSIX_C_SOURCE 200809L
#include "supervisor.h"
#include "vm.h"
#include "ast.h"
#include "coroutine.h"
#include "error.h"

#include <limits.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---------------------------------------------------------------- model */

enum {
    SUP_PERMANENT = 0,
    SUP_TRANSIENT,
    SUP_TEMPORARY
};

enum {
    SUP_ONE_FOR_ONE = 0,
    SUP_ONE_FOR_ALL,
    SUP_REST_FOR_ONE
};

enum {
    SUP_STOPPED = 0,
    SUP_RUNNING,
    SUP_FAILED
};

typedef struct {
    char *id;
    Value start;         /* fungsi anak (closure), dimiliki supervisor */
    Value *args;         /* template argumen, di-clone dalam setiap start */
    int nargs;
    int restart;         /* SUP_PERMANENT/TRANSIENT/TEMPORARY */
    int shutdown_ms;     /* -1 = brutal_kill */
    int is_supervisor;
    int co_id;           /* -1 kalau tidak berjalan */
    int alive;
    int terminating;     /* dihentikan eksplisit: jangan auto-restart */
    int restarts;
    char error[1024];
    int has_error;
} SupChild;

typedef struct {
    int id;
    int line;            /* baris pemanggilan start/run untuk pesan error */
    int strategy;
    int max_restarts;
    int window_ms;
    int tick_ms;
    SupChild *children;
    int nchildren;

    int64_t *marks;      /* timestamp restart di dalam window */
    int nmarks;
    int capmarks;

    int *zombies;        /* co_id yang sudah dibatalkan tapi belum selesai */
    int nzombies;
    int capzombies;

    int monitor_co;
    int inline_run;
    int running;
    int status;
    char reason[1024];
    CpCoWaitQueue *queue;
} Supervisor;

typedef struct {
    Supervisor *sup;
} SupMonitorArg;

static pthread_mutex_t g_sup_mu = PTHREAD_MUTEX_INITIALIZER;
static Supervisor **g_sups = NULL;
static int g_sup_count = 0;
static int g_sup_cap = 0;
static int g_next_sup_id = 1;
static int g_hook_registered = 0;

/* -------------------------------------------------------------- helpers */

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static const char *sup_type_name(Value v) {
    switch (v.type) {
        case VAL_NIL:      return "nil";
        case VAL_NUMBER:   return "number";
        case VAL_FLOAT:    return "float";
        case VAL_STRING:   return "string";
        case VAL_BOOL:     return "boolean";
        case VAL_FUNC:     return "function";
        case VAL_VM_FUNC:  return "function";
        case VAL_TASK:     return "task";
        case VAL_MODULE:   return "module";
        case VAL_ARRAY:    return "array";
        case VAL_DICT:     return "dictionary";
        case VAL_BYTES:    return "bytes";
        case VAL_TUPLE:    return "tuple";
        case VAL_SET:      return "set";
        case VAL_RANGE:    return "range";
        case VAL_BUILTIN:  return "builtin function";
        case VAL_CLASS:    return "class";
        case VAL_INSTANCE: return "instance";
        case VAL_BOUND_METHOD: return "bound method";
        case VAL_PROPERTY: return "property";
    }
    return "value";
}

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static Value sup_string(const char *s) {
    return value_string(s ? s : "", (int)strlen(s ? s : ""));
}

/* Ambil baris pertama pesan error: caret/snippet dari cp_report tidak perlu
 * ikut masuk ke reason supervisor. */
static void first_line(char *dst, size_t size, const char *src) {
    size_t i = 0;
    if (!dst || size == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    while (src[i] && src[i] != '\n' && i + 1 < size) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}


static void sup_report(int line, const char *name, const char *fmt, ...) {
    char detail[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof detail, fmt, ap);
    va_end(ap);
    cp_report("Error line %d: supervisor_native.%s() %s\n", line, name, detail);
    cp_abort();
}

static void need_count(int line, const char *name, int argc, int min, int max) {
    if (argc >= min && argc <= max) return;
    if (min == max)
        sup_report(line, name, "requires %d argument(s)", min);
    sup_report(line, name, "requires %d to %d arguments", min, max);
}

static int need_int(int line, const char *name, Value v, const char *what,
                    long long min, long long max) {
    if (v.type != VAL_NUMBER)
        sup_report(line, name, "requires %s to be a number, got %s",
                   what, sup_type_name(v));
    if (v.ival < min || v.ival > max)
        sup_report(line, name, "requires %s between %lld and %lld",
                   what, min, max);
    return (int)v.ival;
}

static double need_seconds(int line, const char *name, Value v, const char *what) {
    if (v.type == VAL_NUMBER) return (double)v.ival;
    if (v.type == VAL_FLOAT) return v.fval;
    sup_report(line, name, "requires %s to be a number, got %s",
               what, sup_type_name(v));
    return 0;
}

static const char *need_string(int line, const char *name, Value v, const char *what) {
    if (v.type != VAL_STRING)
        sup_report(line, name, "requires %s to be a string, got %s",
                   what, sup_type_name(v));
    return v.sval ? v.sval : "";
}

static Value need_function(int line, const char *name, Value v, const char *what) {
    if (v.type == VAL_BUILTIN)
        sup_report(line, name, "requires %s to be a user-defined function, not a builtin",
                   what);
    if (v.type == VAL_FUNC && v.fn) {
        if (v.fn->is_async)
            sup_report(line, name, "requires %s to be a regular fn, not async fn", what);
        return v;
    }
    if (v.type == VAL_VM_FUNC && v.vmfn) {
        if (vm_value_func_is_async(v))
            sup_report(line, name, "requires %s to be a regular fn, not async fn", what);
        return v;
    }
    sup_report(line, name, "requires %s to be a function, got %s",
               what, sup_type_name(v));
    return v;
}

static char *dup_string(const char *s, int len) {
    if (len < 0) len = (int)strlen(s);
    char *out = malloc((size_t)len + 1);
    if (!out) return NULL;
    memcpy(out, s, (size_t)len);
    out[len] = '\0';
    return out;
}

static char *need_child_id(int line, const char *name, Value v) {
    char buf[64];
    const char *s;
    int len;
    if (v.type == VAL_STRING) {
        s = v.sval ? v.sval : "";
        len = v.slen;
    } else if (v.type == VAL_NUMBER) {
        len = snprintf(buf, sizeof buf, "%lld", (long long)v.ival);
        s = buf;
    } else {
        sup_report(line, name, "requires child id to be a string or number, got %s",
                   sup_type_name(v));
        return NULL;
    }
    char *out = dup_string(s, len);
    if (!out) sup_report(line, name, "out of memory");
    return out;
}

/* ----------------------------------------------------------- supervisor */

static void sup_lock(void)   { pthread_mutex_lock(&g_sup_mu); }
static void sup_unlock(void) { pthread_mutex_unlock(&g_sup_mu); }

static void sup_set_reason(Supervisor *sup, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(sup->reason, sizeof sup->reason, fmt, ap);
    va_end(ap);
}

static void sup_fail(Supervisor *sup, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    sup_lock();
    snprintf(sup->reason, sizeof sup->reason, "%s", buf);
    sup->status = SUP_FAILED;
    sup->running = 0;
    sup_unlock();
}

static void sup_raise(Supervisor *sup, int line) {
    const char *reason = sup->reason[0] ? sup->reason : "supervisor failed";
    cp_report("Error line %d: %s\n", line, reason);
    cp_abort();
}

static const char *sup_status_name(int status) {
    switch (status) {
        case SUP_RUNNING: return "running";
        case SUP_FAILED:  return "failed";
        default:          return "stopped";
    }
}

static Supervisor *sup_find(int line, const char *name, Value v) {
    if (v.type != VAL_NUMBER)
        sup_report(line, name, "requires a supervisor handle, got %s",
                   sup_type_name(v));
    Supervisor *found = NULL;
    sup_lock();
    for (int i = 0; i < g_sup_count; i++) {
        if (g_sups[i]->id == v.ival) {
            found = g_sups[i];
            break;
        }
    }
    sup_unlock();
    if (!found)
        sup_report(line, name, "requires a valid supervisor handle");
    return found;
}

static int sup_find_child(Supervisor *sup, Value v, int line, const char *name) {
    char *id = need_child_id(line, name, v);
    int found = -1;
    sup_lock();
    for (int i = 0; i < sup->nchildren; i++) {
        if (strcmp(sup->children[i].id, id) == 0) {
            found = i;
            break;
        }
    }
    sup_unlock();
    free(id);
    if (found < 0)
        sup_report(line, name, "unknown child id");
    return found;
}

static void sup_add_zombie(Supervisor *sup, int co) {
    sup_lock();
    if (sup->nzombies == sup->capzombies) {
        int cap = sup->capzombies ? sup->capzombies * 2 : 4;
        int *next = realloc(sup->zombies, sizeof(int) * (size_t)cap);
        if (next) {
            sup->zombies = next;
            sup->capzombies = cap;
        }
    }
    if (sup->nzombies < sup->capzombies)
        sup->zombies[sup->nzombies++] = co;
    sup_unlock();
}

/* Finish hook berjalan di thread coroutine yang selesai. Ia hanya mencari
 * supervisor yang menunggu coroutine ini lalu membangunkan monitor. Tidak ada
 * akses Value di sini, jadi aman dipanggil di luar run token. */
static void sup_finish_hook(int co_id) {
    /* Jangan panggil cp_co_wake_all() sambil memegang g_sup_mu: atfork
     * prepare mengunci coroutine lalu supervisor, jadi urutan sebaliknya
     * (supervisor -> coroutine) bisa deadlock dengan fork dari worker thread.
     * Ambil pointer queue di bawah lock, lalu wake di luar lock. */
    int start = 0;
    for (;;) {
        CpCoWaitQueue *queue = NULL;
        sup_lock();
        int count = g_sup_count;
        for (int s = start; s < count; s++) {
            Supervisor *sup = g_sups[s];
            int wake = 0;
            if (sup->monitor_co == co_id) wake = 1;
            for (int i = 0; i < sup->nchildren && !wake; i++)
                if (sup->children[i].co_id == co_id) wake = 1;
            for (int i = 0; i < sup->nzombies && !wake; i++)
                if (sup->zombies[i] == co_id) wake = 1;
            if (wake) {
                queue = sup->queue;
                start = s + 1;
                break;
            }
        }
        sup_unlock();
        if (!queue) break;
        cp_co_wake_all(queue);
    }
}

static void sup_ensure_hook(void) {
    if (g_hook_registered) return;
    g_hook_registered = 1;
    cp_co_add_finish_hook(sup_finish_hook);
}

/* ------------------------------------------------------------- lifecycle */

static int sup_spawn(Supervisor *sup, int idx) {
    SupChild *child = &sup->children[idx];
    Value *args = NULL;
    if (child->nargs > 0) {
        args = malloc(sizeof(Value) * (size_t)child->nargs);
        if (!args) return 0;
        for (int i = 0; i < child->nargs; i++)
            args[i] = value_clone_deep(child->args[i]);
    }
    Value fn = value_copy(child->start);
    int co = cp_co_spawn(fn, args, child->nargs);
    if (co < 0) return 0;               /* cp_co_spawn membebaskan fn/args */
    cp_co_set_daemon(co, 1);
    sup_lock();
    child->co_id = co;
    child->alive = 1;
    child->terminating = 0;
    sup_unlock();
    return 1;
}

static void sup_sweep_zombies(Supervisor *sup) {
    int n;
    sup_lock();
    n = sup->nzombies;
    int *ids = NULL;
    if (n > 0) {
        ids = malloc(sizeof(int) * (size_t)n);
        if (ids) memcpy(ids, sup->zombies, sizeof(int) * (size_t)n);
    }
    sup_unlock();
    if (!ids) return;

    for (int i = 0; i < n; i++) {
        if (cp_co_is_done(ids[i]) != 1) continue;
        cp_co_forget(ids[i]);
        sup_lock();
        for (int j = 0; j < sup->nzombies; j++) {
            if (sup->zombies[j] == ids[i]) {
                sup->zombies[j] = sup->zombies[--sup->nzombies];
                break;
            }
        }
        sup_unlock();
    }
    free(ids);
}

/* Minta satu child berhenti dan tunggu sesuai shutdown spec. Bila tetap hidup,
 * child ditandai daemon dan dipindah ke daftar zombie supaya slot bisa dipakai
 * ulang tanpa menunggu panggilan C yang macet. */
static void sup_stop_child(Supervisor *sup, int idx) {
    int co;
    int shutdown_ms;
    sup_lock();
    sup->children[idx].terminating = 1;
    co = sup->children[idx].co_id;
    shutdown_ms = sup->children[idx].shutdown_ms;
    sup_unlock();
    if (co < 0) return;

    cp_co_cancel(co);
    if (shutdown_ms >= 0) {
        int64_t deadline = now_ms() + shutdown_ms;
        for (;;) {
            if (cp_co_is_done(co) == 1) break;
            int64_t left = deadline - now_ms();
            if (left <= 0) break;
            int slice = left > 20 ? 20 : (int)left;
            if (slice < 1) slice = 1;
            int r = cp_co_park(sup->queue, slice);
            if (r == CP_CO_PARK_CANCELLED) break;
        }
    }

    int done = cp_co_is_done(co) == 1;
    int claimed = 0;
    sup_lock();
    if (sup->children[idx].co_id == co) {
        sup->children[idx].co_id = -1;
        sup->children[idx].alive = 0;
        claimed = 1;
    }
    sup_unlock();

    if (!done && claimed) {
        cp_co_set_daemon(co, 1);
        sup_add_zombie(sup, co);
        return;
    }
    if (done && claimed) cp_co_forget(co);
}

static void sup_terminate_all(Supervisor *sup) {
    for (int i = 0; i < sup->nchildren; i++)
        sup_stop_child(sup, i);
    sup_sweep_zombies(sup);
}

static int sup_record_restart(Supervisor *sup, int idx, const char *error) {
    int64_t now = now_ms();
    sup_lock();
    int keep = 0;
    for (int i = 0; i < sup->nmarks; i++) {
        if (now - sup->marks[i] <= sup->window_ms)
            sup->marks[keep++] = sup->marks[i];
    }
    sup->nmarks = keep;
    if (sup->nmarks >= sup->max_restarts) {
        sup_set_reason(sup,
            "child \"%s\" exceeded restart intensity: more than %d restart(s) "
            "within %d ms%s%s",
            sup->children[idx].id, sup->max_restarts, sup->window_ms,
            error && error[0] ? "; last error: " : "",
            error && error[0] ? error : "");
        sup_unlock();
        return 0;
    }
    if (sup->nmarks == sup->capmarks) {
        int cap = sup->capmarks ? sup->capmarks * 2 : 8;
        int64_t *next = realloc(sup->marks, sizeof(int64_t) * (size_t)cap);
        if (!next) {
            sup_set_reason(sup, "out of memory tracking restarts");
            sup_unlock();
            return 0;
        }
        sup->marks = next;
        sup->capmarks = cap;
    }
    sup->marks[sup->nmarks++] = now;
    sup_unlock();
    sup->children[idx].restarts++;
    return 1;
}

static int sup_restart(Supervisor *sup, int idx, const char *error) {
    int n = sup->nchildren;

    if (sup->strategy == SUP_ONE_FOR_ONE) {
        if (!sup_record_restart(sup, idx, error)) return -1;
        if (!sup_spawn(sup, idx)) {
            sup_fail(sup, "could not restart child \"%s\"", sup->children[idx].id);
            return -1;
        }
        return 0;
    }

    if (sup->strategy == SUP_ONE_FOR_ALL) {
        for (int j = 0; j < n; j++)
            if (j != idx) sup_stop_child(sup, j);
        for (int j = 0; j < n; j++) {
            if (!sup_record_restart(sup, j, error)) return -1;
            if (!sup_spawn(sup, j)) {
                sup_fail(sup, "could not restart child \"%s\"",
                         sup->children[j].id);
                return -1;
            }
        }
        return 0;
    }

    /* rest_for_one: child sesudah yang mati ikut dihentikan dan dimulai ulang. */
    for (int j = n - 1; j > idx; j--)
        sup_stop_child(sup, j);
    for (int j = idx; j < n; j++) {
        if (!sup_record_restart(sup, j, error)) return -1;
        if (!sup_spawn(sup, j)) {
            sup_fail(sup, "could not restart child \"%s\"",
                     sup->children[j].id);
            return -1;
        }
    }
    return 0;
}

/* Inti monitor: satu iterasi memeriksa child yang selesai, menjalankan
 * kebijakan restart, lalu park sampai ada finish hook / tick. */
static int sup_loop(Supervisor *sup) {
    for (;;) {
        int running;
        sup_lock();
        running = sup->running;
        sup_unlock();

        sup_sweep_zombies(sup);

        if (!running) {
            sup_terminate_all(sup);
            sup_lock();
            if (sup->status == SUP_RUNNING) sup->status = SUP_STOPPED;
            sup_unlock();
            return 0;
        }

        int n = sup->nchildren;
        int *cos = NULL;
        if (n > 0) {
            cos = malloc(sizeof(int) * (size_t)n);
            if (!cos) {
                sup_fail(sup, "out of memory monitoring children");
                sup_terminate_all(sup);
                return 1;
            }
        }
        sup_lock();
        for (int i = 0; i < n; i++) cos[i] = sup->children[i].co_id;
        sup_unlock();

        int progressed = 0;
        for (int i = 0; i < n; i++) {
            int co = cos[i];
            if (co < 0) continue;
            if (cp_co_is_done(co) != 1) continue;

            int failed = cp_co_failed(co) == 1;
            char error[1024];
            cp_co_error_copy(co, error, sizeof error);
            char brief[1024];
            first_line(brief, sizeof brief, error);

            int terminating;
            sup_lock();
            terminating = sup->children[i].terminating;
            if (sup->children[i].co_id == co) {
                sup->children[i].co_id = -1;
                sup->children[i].alive = 0;
            }
            sup->children[i].terminating = 0;
            sup->children[i].has_error = failed;
            if (failed)
                snprintf(sup->children[i].error,
                         sizeof sup->children[i].error, "%s", brief);
            sup_unlock();

            cp_co_forget(co);
            progressed = 1;
            if (terminating) continue;

            int policy = sup->children[i].restart;
            int should = policy == SUP_PERMANENT ||
                         (policy == SUP_TRANSIENT && failed);
            if (!should) continue;

            if (sup_restart(sup, i, brief) < 0) {
                sup_terminate_all(sup);
                free(cos);
                return 1;
            }
        }
        free(cos);

        if (!progressed) {
            int r = cp_co_park(sup->queue, sup->tick_ms);
            if (r == CP_CO_PARK_CANCELLED) {
                sup_lock();
                sup->running = 0;
                sup_unlock();
            }
        }
    }
}

static Value sup_monitor_entry(void *arg) {
    SupMonitorArg *box = (SupMonitorArg *)arg;
    Supervisor *sup = box->sup;
    int failed = sup_loop(sup);
    if (failed) {
        const char *reason = sup->reason[0] ? sup->reason : "supervisor failed";
        sup_lock();
        sup->running = 0;
        sup->status = SUP_FAILED;
        if (!sup->reason[0])
            snprintf(sup->reason, sizeof sup->reason, "%s", reason);
        sup_unlock();
        cp_report("Error line %d: %s\n", sup->line, reason);
        cp_abort();
    }
    return value_nil();
}

/* ---------------------------------------------------------------- parsing */

static Supervisor *sup_create(int line, const char *name, Value specs, Value opts) {
    if (specs.type != VAL_ARRAY)
        sup_report(line, name, "requires specs to be an array, got %s",
                   sup_type_name(specs));
    if (opts.type != VAL_NIL && opts.type != VAL_DICT)
        sup_report(line, name, "requires options to be a dictionary or nil, got %s",
                   sup_type_name(opts));

    Supervisor *sup = calloc(1, sizeof(*sup));
    if (!sup) sup_report(line, name, "out of memory");
    sup->id = g_next_sup_id++;
    sup->line = line;
    sup->strategy = SUP_ONE_FOR_ONE;
    sup->max_restarts = 3;
    sup->window_ms = 5000;
    sup->tick_ms = 50;
    sup->monitor_co = -1;
    sup->status = SUP_STOPPED;
    sup->queue = cp_co_wait_queue_new();
    if (!sup->queue) {
        free(sup);
        sup_report(line, name, "out of memory");
    }

    if (opts.type == VAL_DICT) {
        Value *v = value_dict_get(opts, "strategy", 8);
        if (v) {
            const char *s = need_string(line, name, *v, "strategy");
            if (strcmp(s, "one_for_one") == 0) sup->strategy = SUP_ONE_FOR_ONE;
            else if (strcmp(s, "one_for_all") == 0) sup->strategy = SUP_ONE_FOR_ALL;
            else if (strcmp(s, "rest_for_one") == 0) sup->strategy = SUP_REST_FOR_ONE;
            else sup_report(line, name,
                            "requires strategy to be \"one_for_one\", "
                            "\"one_for_all\", or \"rest_for_one\"");
        }
        v = value_dict_get(opts, "max_restarts", 12);
        if (v) sup->max_restarts = need_int(line, name, *v, "max_restarts", 0, INT_MAX);
        v = value_dict_get(opts, "max_seconds", 11);
        if (v) {
            double seconds = need_seconds(line, name, *v, "max_seconds");
            if (!(seconds > 0.0) || seconds > (double)INT_MAX / 1000.0)
                sup_report(line, name, "requires max_seconds to be greater than 0");
            sup->window_ms = (int)(seconds * 1000.0);
            if (sup->window_ms < 1) sup->window_ms = 1;
        }
        v = value_dict_get(opts, "tick_ms", 7);
        if (v) sup->tick_ms = need_int(line, name, *v, "tick_ms", 1, 60000);
    }

    int n = value_collection_length(specs);
    sup->children = calloc((size_t)(n > 0 ? n : 1), sizeof(SupChild));
    if (!sup->children) {
        free(sup);
        sup_report(line, name, "out of memory");
    }
    sup->nchildren = n;

    for (int i = 0; i < n; i++) {
        Value spec = *value_collection_at(specs, i);
        if (spec.type != VAL_DICT)
            sup_report(line, name,
                       "requires each child spec to be a dictionary, got %s",
                       sup_type_name(spec));
        SupChild *child = &sup->children[i];
        child->co_id = -1;
        child->restart = SUP_PERMANENT;
        child->shutdown_ms = 5000;

        Value *id = value_dict_get(spec, "id", 2);
        if (!id || id->type == VAL_NIL)
            sup_report(line, name, "requires every child spec to have an id");
        child->id = need_child_id(line, name, *id);
        if (!child->id) sup_report(line, name, "out of memory");
        for (int j = 0; j < i; j++)
            if (strcmp(sup->children[j].id, child->id) == 0)
                sup_report(line, name, "requires child ids to be unique (duplicate \"%s\")",
                           child->id);

        Value *start = value_dict_get(spec, "start", 5);
        if (!start || start->type == VAL_NIL)
            sup_report(line, name, "requires every child spec to have a start function");
        child->start = value_copy(need_function(line, name, *start, "start"));

        Value *args = value_dict_get(spec, "args", 4);
        if (args && args->type != VAL_NIL) {
            if (args->type != VAL_ARRAY)
                sup_report(line, name, "requires child args to be an array, got %s",
                           sup_type_name(*args));
            child->nargs = value_collection_length(*args);
            if (child->nargs > 0) {
                child->args = malloc(sizeof(Value) * (size_t)child->nargs);
                if (!child->args) sup_report(line, name, "out of memory");
                for (int j = 0; j < child->nargs; j++)
                    child->args[j] = value_clone_deep(*value_collection_at(*args, j));
            }
        }

        Value *restart = value_dict_get(spec, "restart", 7);
        if (restart && restart->type != VAL_NIL) {
            const char *s = need_string(line, name, *restart, "restart");
            if (strcmp(s, "permanent") == 0) child->restart = SUP_PERMANENT;
            else if (strcmp(s, "transient") == 0) child->restart = SUP_TRANSIENT;
            else if (strcmp(s, "temporary") == 0) child->restart = SUP_TEMPORARY;
            else sup_report(line, name,
                            "requires restart to be \"permanent\", "
                            "\"transient\", or \"temporary\"");
        }

        Value *shutdown = value_dict_get(spec, "shutdown", 8);
        if (shutdown && shutdown->type != VAL_NIL) {
            if (shutdown->type == VAL_STRING) {
                if (strcmp(shutdown->sval ? shutdown->sval : "", "brutal_kill") != 0)
                    sup_report(line, name,
                               "requires shutdown to be milliseconds or \"brutal_kill\"");
                child->shutdown_ms = -1;
            } else {
                child->shutdown_ms = need_int(line, name, *shutdown, "shutdown", 0, INT_MAX);
            }
        }

        Value *type = value_dict_get(spec, "type", 4);
        if (type && type->type != VAL_NIL) {
            const char *s = need_string(line, name, *type, "type");
            if (strcmp(s, "worker") == 0) child->is_supervisor = 0;
            else if (strcmp(s, "supervisor") == 0) child->is_supervisor = 1;
            else sup_report(line, name, "requires type to be \"worker\" or \"supervisor\"");
        }
    }

    sup_lock();
    if (g_sup_count == g_sup_cap) {
        int cap = g_sup_cap ? g_sup_cap * 2 : 8;
        Supervisor **next = realloc(g_sups, sizeof(Supervisor *) * (size_t)cap);
        if (!next) {
            sup_unlock();
            sup_report(line, name, "out of memory");
        }
        g_sups = next;
        g_sup_cap = cap;
    }
    g_sups[g_sup_count++] = sup;
    sup_unlock();
    return sup;
}

static void sup_start_children(Supervisor *sup, int line, const char *name) {
    for (int i = 0; i < sup->nchildren; i++) {
        if (sup_spawn(sup, i)) continue;
        sup_fail(sup, "could not start child \"%s\"", sup->children[i].id);
        sup_terminate_all(sup);
        sup_raise(sup, line);
    }
    (void)name;
}

/* ------------------------------------------------------------------- API */

static int sup_wait_stopped(Supervisor *sup, int timeout_ms, int *status_out) {
    int64_t deadline = timeout_ms >= 0 ? now_ms() + timeout_ms : -1;
    for (;;) {
        int status;
        int monitor;
        sup_lock();
        status = sup->status;
        monitor = sup->monitor_co;
        sup_unlock();
        if (status != SUP_RUNNING) {
            *status_out = status;
            return 1;
        }
        if (monitor >= 0 && cp_co_is_done(monitor) == 1) {
            /* Monitor berhenti tanpa sempat memperbarui status (mis. OOM). */
            sup_lock();
            if (sup->status == SUP_RUNNING) {
                snprintf(sup->reason, sizeof sup->reason,
                         "%s", "supervisor monitor stopped unexpectedly");
                sup->status = SUP_FAILED;
            }
            *status_out = sup->status;
            sup_unlock();
            return 1;
        }
        int slice;
        if (deadline >= 0) {
            int64_t left = deadline - now_ms();
            if (left <= 0) return 0;
            slice = left > 20 ? 20 : (int)left;
            if (slice < 1) slice = 1;
        } else {
            slice = sup->tick_ms;
        }
        int r = cp_co_park(sup->queue, slice);
        if (r == CP_CO_PARK_CANCELLED) return 0;
    }
}

static Value sup_api_start(int line, const char *name, Value *args, int argc) {
    need_count(line, name, argc, 1, 2);
    Value opts = argc >= 2 ? args[1] : value_nil();
    Supervisor *sup = sup_create(line, name, args[0], opts);
    sup_start_children(sup, line, name);

    sup_lock();
    sup->running = 1;
    sup->status = SUP_RUNNING;
    sup_unlock();

    SupMonitorArg *box = malloc(sizeof(*box));
    if (!box) {
        sup_fail(sup, "out of memory starting supervisor monitor");
        sup_terminate_all(sup);
        sup_raise(sup, line);
    }
    box->sup = sup;
    int co = cp_co_spawn_native(sup_monitor_entry, box);
    if (co < 0) {
        free(box);
        sup_fail(sup, "could not start supervisor monitor");
        sup_terminate_all(sup);
        sup_raise(sup, line);
    }
    cp_co_set_daemon(co, 1);
    sup_lock();
    sup->monitor_co = co;
    sup_unlock();
    return value_number(sup->id);
}

static Value sup_api_run(int line, const char *name, Value *args, int argc) {
    need_count(line, name, argc, 1, 2);
    Value opts = argc >= 2 ? args[1] : value_nil();
    Supervisor *sup = sup_create(line, name, args[0], opts);
    sup_start_children(sup, line, name);

    sup_lock();
    sup->running = 1;
    sup->status = SUP_RUNNING;
    sup->inline_run = 1;
    sup_unlock();

    int failed = sup_loop(sup);
    int status;
    sup_lock();
    status = sup->status;
    sup_unlock();
    if (failed) sup_raise(sup, line);
    return sup_string(sup_status_name(status));
}

static Value sup_api_stop(int line, const char *name, Value *args, int argc) {
    need_count(line, name, argc, 1, 2);
    Supervisor *sup = sup_find(line, name, args[0]);
    int timeout_ms = -1;
    if (argc >= 2)
        timeout_ms = need_int(line, name, args[1], "timeout_ms", -1, INT_MAX);

    int status;
    sup_lock();
    status = sup->status;
    sup_unlock();
    if (status != SUP_RUNNING) return value_bool(1);

    int self = cp_co_self_id();
    sup_lock();
    if (sup->monitor_co == self) {
        sup_unlock();
        sup_report(line, name, "cannot be called from the supervisor's own monitor");
    }
    sup->running = 0;
    sup_unlock();
    cp_co_wake_all(sup->queue);

    return value_bool(sup_wait_stopped(sup, timeout_ms, &status));
}

static Value sup_api_wait(int line, const char *name, Value *args, int argc) {
    need_count(line, name, argc, 1, 1);
    Supervisor *sup = sup_find(line, name, args[0]);
    int status;
    if (!sup_wait_stopped(sup, -1, &status)) return value_nil();
    if (status == SUP_FAILED) sup_raise(sup, line);
    return sup_string(sup_status_name(status));
}

static Value sup_api_status(int line, const char *name, Value *args, int argc) {
    need_count(line, name, argc, 1, 1);
    Supervisor *sup = sup_find(line, name, args[0]);
    int status;
    sup_lock();
    status = sup->status;
    sup_unlock();
    return sup_string(sup_status_name(status));
}

static Value sup_api_reason(int line, const char *name, Value *args, int argc) {
    need_count(line, name, argc, 1, 1);
    Supervisor *sup = sup_find(line, name, args[0]);
    sup_lock();
    int has = sup->reason[0] != '\0';
    char buf[1024];
    if (has) snprintf(buf, sizeof buf, "%s", sup->reason);
    sup_unlock();
    if (!has) return value_nil();
    return sup_string(buf);
}

static Value sup_api_which_children(int line, const char *name, Value *args, int argc) {
    need_count(line, name, argc, 1, 1);
    Supervisor *sup = sup_find(line, name, args[0]);
    Value out = value_collection(VAL_ARRAY);
    sup_lock();
    for (int i = 0; i < sup->nchildren; i++) {
        SupChild *child = &sup->children[i];
        Value row = value_collection(VAL_DICT);
        value_dict_set(&row, "id", 2, value_string(child->id, (int)strlen(child->id)));
        value_dict_set(&row, "type", 4,
                       value_string(child->is_supervisor ? "supervisor" : "worker",
                                    child->is_supervisor ? 10 : 6));
        value_dict_set(&row, "pid", 3,
                       child->co_id >= 0 ? value_number(child->co_id) : value_nil());
        value_dict_set(&row, "alive", 5, value_bool(child->co_id >= 0));
        value_dict_set(&row, "restarts", 8, value_number(child->restarts));
        value_dict_set(&row, "error", 5,
                       child->has_error ? value_string(child->error,
                                                       (int)strlen(child->error))
                                        : value_nil());
        value_array_push(&out, row);
    }
    sup_unlock();
    return out;
}

static Value sup_api_count_children(int line, const char *name, Value *args, int argc) {
    need_count(line, name, argc, 1, 1);
    Supervisor *sup = sup_find(line, name, args[0]);
    int active = 0, workers = 0, supervisors = 0;
    sup_lock();
    for (int i = 0; i < sup->nchildren; i++) {
        if (sup->children[i].co_id < 0) continue;
        active++;
        if (sup->children[i].is_supervisor) supervisors++;
        else workers++;
    }
    int specs = sup->nchildren;
    sup_unlock();
    Value out = value_collection(VAL_DICT);
    value_dict_set(&out, "specs", 5, value_number(specs));
    value_dict_set(&out, "active", 6, value_number(active));
    value_dict_set(&out, "workers", 7, value_number(workers));
    value_dict_set(&out, "supervisors", 11, value_number(supervisors));
    return out;
}

static Value sup_api_restart_child(int line, const char *name, Value *args, int argc) {
    need_count(line, name, argc, 2, 2);
    Supervisor *sup = sup_find(line, name, args[0]);
    int idx = sup_find_child(sup, args[1], line, name);
    sup_lock();
    int alive = sup->children[idx].co_id >= 0;
    sup_unlock();
    if (alive)
        sup_report(line, name, "child \"%s\" is already running",
                   sup->children[idx].id);
    if (!sup_spawn(sup, idx))
        sup_report(line, name, "could not restart child \"%s\"",
                   sup->children[idx].id);
    return value_bool(1);
}

static Value sup_api_terminate_child(int line, const char *name, Value *args, int argc) {
    need_count(line, name, argc, 2, 2);
    Supervisor *sup = sup_find(line, name, args[0]);
    int idx = sup_find_child(sup, args[1], line, name);
    sup_lock();
    int alive = sup->children[idx].co_id >= 0;
    sup_unlock();
    if (!alive) return value_bool(0);
    sup_stop_child(sup, idx);
    return value_bool(1);
}

Value supervisor_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    sup_ensure_hook();

    if (fn_is(fn, fnlen, "start"))          return sup_api_start(line, "start", args, argc);
    if (fn_is(fn, fnlen, "run"))            return sup_api_run(line, "run", args, argc);
    if (fn_is(fn, fnlen, "stop"))           return sup_api_stop(line, "stop", args, argc);
    if (fn_is(fn, fnlen, "wait"))           return sup_api_wait(line, "wait", args, argc);
    if (fn_is(fn, fnlen, "status"))         return sup_api_status(line, "status", args, argc);
    if (fn_is(fn, fnlen, "reason"))         return sup_api_reason(line, "reason", args, argc);
    if (fn_is(fn, fnlen, "which_children")) return sup_api_which_children(line, "which_children", args, argc);
    if (fn_is(fn, fnlen, "count_children")) return sup_api_count_children(line, "count_children", args, argc);
    if (fn_is(fn, fnlen, "restart_child"))  return sup_api_restart_child(line, "restart_child", args, argc);
    if (fn_is(fn, fnlen, "terminate_child")) return sup_api_terminate_child(line, "terminate_child", args, argc);

    cp_report("Error line %d: module 'supervisor_native' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
    return value_nil();
}

int supervisor_count(void) {
    sup_lock();
    int active = 0;
    for (int i = 0; i < g_sup_count; i++)
        if (g_sups[i] && g_sups[i]->running) active++;
    sup_unlock();
    return active;
}

void supervisor_fork_lock(void) {
    sup_lock();
}

void supervisor_fork_unlock(void) {
    sup_unlock();
}

/* Fork-safety: buang registry/monitor warisan parent di child. Supervisor yang
 * sedang aktif sudah ditolak oleh kontrak quiet fork; entri yang tersisa
 * hanya state henti yang tidak boleh menyentuh coroutine parent. */
void supervisor_after_fork_child(void) {
    g_sups = NULL;
    g_sup_count = 0;
    g_sup_cap = 0;
    g_next_sup_id = 1;
    g_hook_registered = 0;
}
