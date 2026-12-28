#define _XOPEN_SOURCE 700
#include "eval.h"
#include "module.h"
#include "http.h"
#include "datetime.h"
#include "json.h"
#include "dotenv.h"
#include "shell.h"
#include "net.h"
#include "fs.h"
#include "crypto.h"
#include "uuid.h"
#include "binary.h"
#include "csv.h"
#include "compression.h"
#include "secret.h"
#include "inquirer_native.h"
#include "sqlite.h"
#include "threading.h"
#include "supervisor.h"
#include "regexp.h"
#include "process.h"
#include "multiprocessing_native.h"
#include "argparse.h"
#include "error.h"
#include "context.h"
#include "coroutine.h"
#include "object.h"
#include "vm.h"
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* sinyal kontrol alur dari eksekusi statement */
enum { SIG_NONE = 0, SIG_BREAK, SIG_CONTINUE, SIG_RETURN };

#if defined(__GNUC__)
#define CP_NOINLINE __attribute__((noinline))
#else
#define CP_NOINLINE
#endif

#if defined(__SANITIZE_ADDRESS__)
/* Frame ASan jauh lebih besar; batas lebih rendah mencegah stack overflow
 * sebelum error rekursi sempat dilaporkan, termasuk untuk hook operator
 * yang melewati beberapa bingkai C per level. */
#define MAX_DEPTH 1200
#else
#define MAX_DEPTH 2000
#endif

static CP_TLS Value g_ret;        /* nilai return yang sedang "terbang" */
static CP_TLS int   g_depth = 0;  /* kedalaman panggilan fungsi */

/* Konteks method sementara (owner + self) untuk super.member. Tidak disimpan
 * di class/method supaya tidak membentuk siklus refcount. */
typedef struct MethodCtx {
    ClassObj *owner;
    Value self;
    struct MethodCtx *prev;
} MethodCtx;
static CP_TLS MethodCtx *g_method_ctx = NULL;

static Value eval_expr(Node *n, Env *env);
static int   eval_stmt(Node *n, Env *env);
static Value builtin_spawn(Node *call, Env *env);

static void cleanup_method_ctx(void *arg) {
    MethodCtx *ctx = (MethodCtx *)arg;
    g_method_ctx = ctx->prev;
    value_free(ctx->self);
    ctx->self = value_nil();
}

static void method_ctx_enter(MethodCtx *ctx, ClassObj *owner, Env *scope) {
    Value self = value_nil();
    if (scope) {
        Value *slot = env_get_local(scope, "self", 4);
        if (slot) self = value_copy(*slot);
    }
    ctx->owner = owner;
    ctx->self = self;
    ctx->prev = g_method_ctx;
    g_method_ctx = ctx;
    cp_cleanup_push(cleanup_method_ctx, ctx);
}

static Value make_bound_method_value(Value fn, Value self, ClassObj *owner,
                                     int is_unbound, const char *name, int name_len) {
    BoundMethod *bm = cp_bound_method_new(fn, self, owner, is_unbound, name, name_len);
    Value out = value_bound_method(bm);
    cp_bound_method_release(bm);
    return out;
}

static int instance_find_method_value(Value obj, const char *name, int name_len,
                                      Value *out) {
    if (obj.type != VAL_INSTANCE || !obj.inst) return 0;
    ClassObj *owner = NULL;
    MethodEntry *m = cp_class_find_method(obj.inst->klass, name, name_len, &owner);
    if (!m) return 0;
    if (out) {
        if (m->is_static) *out = value_copy(m->fn);
        else *out = make_bound_method_value(m->fn, obj, owner, 0, name, name_len);
    }
    return 1;
}

int cp_value_truthy_ex(Value c, int line, int col);
char *cp_value_to_text_ex(Value v, int line, int col, int *out_len);
static void cp_print_value_ex(Value v, int line, int col);
static Value call_instance_hook(Value self, const char *name, int name_len,
                                Value *args, int argc, int line, int col,
                                int *found);

static int value_equals_ex(Value a, Value b, int line, int col);
static int value_not_equals_ex(Value a, Value b, int line, int col);
static int value_hashable_ex(Value v, int line, int col);
static int value_set_contains_ex(Value set, Value v, int line, int col);
static int value_set_remove_ex(Value set, Value v, int line, int col);

static void cleanup_env_release(void *arg) {
    env_release((Env *)arg);
}

static void cleanup_value_free(void *arg) {
    Value *value = (Value *)arg;
    value_free(*value);
    *value = value_nil();
}

typedef struct {
    Value *values;
    int count;
} ValueArgsCleanup;

static void cleanup_value_args(void *arg) {
    ValueArgsCleanup *cleanup = (ValueArgsCleanup *)arg;
    for (int i = 0; i < cleanup->count; i++)
        value_free(cleanup->values[i]);
    free(cleanup->values);
    cleanup->values = NULL;
    cleanup->count = 0;
}

static Env *eval_scope_new(Env *parent) {
    Env *scope = env_new(parent);
    cp_cleanup_push(cleanup_env_release, scope);
    return scope;
}

static void eval_scope_release(Env *scope) {
    (void)scope;
    cp_cleanup_pop(1);
}

static void use_node_source(Node *n) {
    if (n && n->source) {
        cp_error_source_set(n->source->path, n->source->text);
        cp_error_pos_set(n->line, n->col);
    }
}

/* Titik error = node pelapor (mis. operator biner), bukan node operand
 * terakhir yang dievaluasi sebelum error dilaporkan. */
static void err_node_pos(Node *n) {
    if (n) cp_error_pos_set(n->line, n->col);
}

int eval_depth_enter(int line) {
    if (g_depth >= MAX_DEPTH) {
        cp_report("Error line %d: recursion too deep (max %d)\n", line, MAX_DEPTH);
        return 0;
    }
    g_depth++;
    return 1;
}

void eval_depth_leave(void) {
    if (g_depth > 0) g_depth--;
}

int eval_depth_get(void) {
    return g_depth;
}

void eval_depth_set(int depth) {
    if (depth < 0) depth = 0;
    g_depth = depth;
}

static int    g_argc = 0;      /* argumen skrip (setelah nama file) */
static char **g_argv = NULL;
void eval_set_args(int argc, char **argv) { g_argc = argc; g_argv = argv; }
int eval_arg_count(void) { return g_argc; }
const char *eval_arg_at(int index) {
    if (index < 0 || index >= g_argc || !g_argv) return NULL;
    return g_argv[index];
}
static int   is_truthy_ex(Value c, int line, int col);

/* teks dari sebuah nilai (hasil malloc, caller free); panjang di *out_len */
char *cp_value_to_text_ex(Value v, int line, int col, int *out_len) {
    char tmp[512];
    const char *t = "";
    int len = 0;
    if (v.type == VAL_INSTANCE) {
        Value hook;
        if (instance_find_method_value(v, "__str__", 7, &hook)) {
            cp_cleanup_push(cleanup_value_free, &hook);
            cp_error_pos_set(line, col);
            Value res = eval_call_value(hook, NULL, 0, line);
            cp_cleanup_pop(1);
            if (res.type != VAL_STRING) {
                const char *got = cp_value_type_name(res);
                value_free(res);
                cp_error_pos_set(line, col);
                cp_report("Error line %d: __str__() must return a string, got %s\n",
                          line, got);
                cp_abort();
            }
            char *r = malloc((size_t)res.slen + 1);
            if (!r) {
                value_free(res);
                cp_report("Error line %d: out of memory in __str__()\n", line);
                cp_abort();
            }
            if (res.slen > 0 && res.sval)
                memcpy(r, res.sval, (size_t)res.slen);
            r[res.slen] = '\0';
            if (out_len) *out_len = res.slen;
            value_free(res);
            return r;
        }
    }
    switch (v.type) {
        case VAL_NIL:    t = "nil"; break;
        case VAL_NUMBER: snprintf(tmp, sizeof tmp, "%" PRId64, v.ival); t = tmp; break;
        case VAL_FLOAT:  snprintf(tmp, sizeof tmp, "%.15g", v.fval); t = tmp; break;
        case VAL_BOOL:   t = v.ival ? "true" : "false"; break;
        case VAL_STRING:
        case VAL_BYTES:  t = v.sval ? v.sval : ""; len = v.slen; break;
        case VAL_FUNC:   t = "<fn>"; break;
        case VAL_VM_FUNC: t = "<fn>"; break;
        case VAL_BUILTIN: t = "<fn>"; break;
        case VAL_TASK:   t = "<task>"; break;
        case VAL_CLASS:
            snprintf(tmp, sizeof tmp, "<class %s>",
                     v.klass && v.klass->name ? v.klass->name : "?");
            t = tmp;
            break;
        case VAL_INSTANCE:
            snprintf(tmp, sizeof tmp, "<instance %s>",
                     v.inst && v.inst->klass && v.inst->klass->name
                         ? v.inst->klass->name : "?");
            t = tmp;
            break;
        case VAL_BOUND_METHOD:
            if (v.bound && v.bound->owner) {
                snprintf(tmp, sizeof tmp, "<bound method %s.%.*s>",
                         v.bound->owner->name ? v.bound->owner->name : "?",
                         v.bound->name_len, v.bound->name ? v.bound->name : "");
                t = tmp;
            } else {
                t = "<bound method>";
            }
            break;
        case VAL_PROPERTY: t = "<property>"; break;
        case VAL_MODULE: {
            const char *rt = value_response_text(v);
            t = rt ? rt : "<module>";
            if (rt) len = value_response_text_length(v);
            break;
        }
        case VAL_ARRAY: t = "<array>"; break;
        case VAL_DICT: t = "<dictionary>"; break;
        case VAL_TUPLE: t = "<tuple>"; break;
        case VAL_SET: t = "<set>"; break;
        case VAL_RANGE: t = "<range>"; break;
    }
    if (v.type != VAL_STRING && v.type != VAL_BYTES &&
        !(v.type == VAL_MODULE && value_response_text(v)))
        len = (int)strlen(t);
    char *r = malloc((size_t)len + 1);
    memcpy(r, t, (size_t)len);
    r[len] = '\0';
    if (out_len) *out_len = len;
    return r;
}

char *cp_value_to_text(Value v, int *out_len) {
    return cp_value_to_text_ex(v, 0, 0, out_len);
}

static void cp_print_value_ex(Value v, int line, int col) {
    if (v.type == VAL_INSTANCE) {
        int found = 0;
        Value res = call_instance_hook(v, "__str__", 7, NULL, 0,
                                       line, col, &found);
        if (found) {
            if (res.type != VAL_STRING) {
                const char *got = cp_value_type_name(res);
                value_free(res);
                cp_error_pos_set(line, col);
                cp_report("Error line %d: __str__() must return a string, got %s\n",
                          line, got);
                cp_abort();
            }
            if (res.slen > 0 && res.sval)
                fwrite(res.sval, 1, (size_t)res.slen, stdout);
            value_free(res);
            return;
        }
        value_print(v);
        return;
    }
    switch (v.type) {
        case VAL_ARRAY: {
            int n = value_collection_length(v);
            printf("[");
            for (int i = 0; i < n; i++) {
                if (i) printf(", ");
                Value *item = value_collection_at(v, i);
                if (item) cp_print_value_ex(*item, line, col);
            }
            printf("]");
            return;
        }
        case VAL_DICT: {
            int n = value_collection_length(v);
            printf("{");
            for (int i = 0; i < n; i++) {
                if (i) printf(", ");
                const char *k = value_collection_key(v, i);
                int kl = value_collection_key_length(v, i);
                if (k) fwrite(k, 1, (size_t)kl, stdout);
                printf(": ");
                Value *item = value_collection_at(v, i);
                if (item) cp_print_value_ex(*item, line, col);
            }
            printf("}");
            return;
        }
        case VAL_TUPLE: {
            int n = value_collection_length(v);
            printf("(");
            for (int i = 0; i < n; i++) {
                if (i) printf(", ");
                Value *item = value_collection_at(v, i);
                if (item) cp_print_value_ex(*item, line, col);
            }
            if (n == 1) printf(",");
            printf(")");
            return;
        }
        case VAL_SET: {
            int n = value_collection_length(v);
            if (n == 0) {
                printf("set()");
                return;
            }
            printf("{");
            for (int i = 0; i < n; i++) {
                if (i) printf(", ");
                Value *item = value_collection_at(v, i);
                if (item) cp_print_value_ex(*item, line, col);
            }
            printf("}");
            return;
        }
        default:
            value_print(v);
            return;
    }
}

/* nama tipe yang dipakai di pesan error dan type() */
const char *cp_value_type_name(Value v) {
    switch (v.type) {
        case VAL_NIL:    return "nil";
        case VAL_NUMBER: return "number";
        case VAL_FLOAT:  return "float";
        case VAL_STRING: return "string";
        case VAL_BOOL:   return "boolean";
        case VAL_FUNC:   return "function";
        case VAL_VM_FUNC: return "function";
        case VAL_BUILTIN: return "function";
        case VAL_TASK:   return "task";
        case VAL_MODULE: return "module";
        case VAL_ARRAY:  return "array";
        case VAL_DICT:   return "dictionary";
        case VAL_BYTES:  return "bytes";
        case VAL_TUPLE:  return "tuple";
        case VAL_SET:    return "set";
        case VAL_RANGE:  return "range";
        case VAL_CLASS:  return "class";
        case VAL_INSTANCE:
            return (v.inst && v.inst->klass && v.inst->klass->name)
                ? v.inst->klass->name : "instance";
        case VAL_BOUND_METHOD: return "function";
        case VAL_PROPERTY: return "property";
        default:         return "unknown";
    }
}

int cp_value_is_callable(Value v) {
    switch (v.type) {
        case VAL_FUNC:         return v.fn != NULL;
        case VAL_VM_FUNC:      return v.vmfn != NULL;
        case VAL_BOUND_METHOD: return v.bound != NULL;
        case VAL_CLASS:        return v.klass != NULL;
        default:               return 0;
    }
}

/* simbol operator untuk pesan error */
static const char *op_symbol(TokenType op) {
    switch (op) {
        case TOK_PLUS:    return "+";
        case TOK_MINUS:   return "-";
        case TOK_STAR:    return "*";
        case TOK_SLASH:   return "/";
        case TOK_PERCENT: return "%";
        case TOK_GT:      return ">";
        case TOK_LT:      return "<";
        case TOK_GE:      return ">=";
        case TOK_LE:      return "<=";
        case TOK_EQEQ:    return "==";
        case TOK_NEQ:     return "!=";
        case TOK_AND:     return "and";
        case TOK_OR:      return "or";
        case TOK_NOT:     return "not";
        case TOK_IN:      return "in";
        default:          return "?";
    }
}

/* Aritmetika integer 64-bit dicek: hasil di luar INT64_MIN..INT64_MAX
 * adalah error "integer overflow", bukan wrap diam-diam. Hitung di
 * __int128 supaya tidak memicu signed overflow. */
static int checked_add(int64_t a, int64_t b, int64_t *out) {
    __int128 r = (__int128)a + (__int128)b;
    if (r > INT64_MAX || r < INT64_MIN) return 0;
    *out = (int64_t)r;
    return 1;
}

static int checked_sub(int64_t a, int64_t b, int64_t *out) {
    __int128 r = (__int128)a - (__int128)b;
    if (r > INT64_MAX || r < INT64_MIN) return 0;
    *out = (int64_t)r;
    return 1;
}

static int checked_mul(int64_t a, int64_t b, int64_t *out) {
    __int128 r = (__int128)a * (__int128)b;
    if (r > INT64_MAX || r < INT64_MIN) return 0;
    *out = (int64_t)r;
    return 1;
}

static void overflow_abort_line(int line) {
    cp_report("Error line %d: integer overflow\n", line);
    cp_abort();
}

static Value call_instance_hook(Value self, const char *name, int name_len,
                                Value *args, int argc, int line, int col,
                                int *found) {
    Value hook;
    if (!instance_find_method_value(self, name, name_len, &hook)) {
        if (found) *found = 0;
        return value_nil();
    }
    if (found) *found = 1;
    cp_cleanup_push(cleanup_value_free, &hook);
    cp_error_pos_set(line, col);
    Value res = eval_call_value(hook, args, argc, line);
    cp_cleanup_pop(1);
    return res;
}

int cp_value_iter_hook(Value v, Value *out, int line, int col) {
    if (v.type != VAL_INSTANCE) return 0;
    int found = 0;
    Value res = call_instance_hook(v, "__iter__", 8, NULL, 0,
                                   line, col, &found);
    if (!found) return 0;
    if (res.type == VAL_INSTANCE) {
        value_free(res);
        cp_error_pos_set(line, col);
        cp_report("Error line %d: __iter__() must return an iterable value\n",
                  line);
        cp_abort();
    }
    if (out) *out = res;
    else value_free(res);
    return 1;
}

static int value_equals_ex(Value a, Value b, int line, int col) {
    if (a.type == VAL_INSTANCE) {
        int found = 0;
        Value args[1] = { b };
        Value res = call_instance_hook(a, "__eq__", 6, args, 1, line, col, &found);
        if (found) {
            int truth = cp_value_truthy_ex(res, line, col);
            value_free(res);
            return truth;
        }
    }
    if (b.type == VAL_INSTANCE) {
        int found = 0;
        Value args[1] = { a };
        Value res = call_instance_hook(b, "__eq__", 6, args, 1, line, col, &found);
        if (found) {
            int truth = cp_value_truthy_ex(res, line, col);
            value_free(res);
            return truth;
        }
    }
    if (a.type == VAL_TUPLE && b.type == VAL_TUPLE) {
        int n = value_collection_length(a);
        if (n != value_collection_length(b)) return 0;
        for (int i = 0; i < n; i++) {
            Value *x = value_collection_at(a, i);
            Value *y = value_collection_at(b, i);
            if (!x || !y || !value_equals_ex(*x, *y, line, col)) return 0;
        }
        return 1;
    }
    if (a.type == VAL_SET && b.type == VAL_SET) {
        int n = value_collection_length(a);
        if (n != value_collection_length(b)) return 0;
        for (int i = 0; i < n; i++) {
            Value *x = value_collection_at(a, i);
            int found = 0;
            for (int j = 0; j < n; j++) {
                Value *y = value_collection_at(b, j);
                if (x && y && value_equals_ex(*x, *y, line, col)) {
                    found = 1;
                    break;
                }
            }
            if (!found) return 0;
        }
        return 1;
    }
    return value_equals(a, b);
}

static int value_not_equals_ex(Value a, Value b, int line, int col) {
    if (a.type == VAL_INSTANCE) {
        int found = 0;
        Value args[1] = { b };
        Value res = call_instance_hook(a, "__ne__", 6, args, 1, line, col, &found);
        if (found) {
            int truth = cp_value_truthy_ex(res, line, col);
            value_free(res);
            return truth;
        }
    }
    if (b.type == VAL_INSTANCE) {
        int found = 0;
        Value args[1] = { a };
        Value res = call_instance_hook(b, "__ne__", 6, args, 1, line, col, &found);
        if (found) {
            int truth = cp_value_truthy_ex(res, line, col);
            value_free(res);
            return truth;
        }
    }
    return !value_equals_ex(a, b, line, col);
}

static int value_hashable_ex(Value v, int line, int col) {
    switch (v.type) {
        case VAL_NIL:
        case VAL_BOOL:
        case VAL_NUMBER:
        case VAL_FLOAT:
        case VAL_STRING:
        case VAL_BYTES:
        case VAL_RANGE:
            return 1;
        case VAL_TUPLE: {
            int n = value_collection_length(v);
            for (int i = 0; i < n; i++) {
                Value *item = value_collection_at(v, i);
                if (item && !value_hashable_ex(*item, line, col)) return 0;
            }
            return 1;
        }
        case VAL_INSTANCE: {
            int found = 0;
            Value res = call_instance_hook(v, "__hash__", 8, NULL, 0,
                                           line, col, &found);
            if (!found) return 0;
            if (res.type != VAL_NUMBER) {
                const char *got = cp_value_type_name(res);
                value_free(res);
                cp_error_pos_set(line, col);
                cp_report("Error line %d: __hash__() must return a number, got %s\n",
                          line, got);
                cp_abort();
            }
            value_free(res);
            return 1;
        }
        default:
            return 0;
    }
}

static int value_set_contains_ex(Value set, Value v, int line, int col) {
    if (set.type != VAL_SET) return 0;
    int n = value_collection_length(set);
    for (int i = 0; i < n; i++) {
        Value *item = value_collection_at(set, i);
        if (item && value_equals_ex(*item, v, line, col)) return 1;
    }
    return 0;
}

static int value_set_add_unchecked_ex(Value *set, Value v, int line, int col) {
    if (!set || set->type != VAL_SET || !set->collection) {
        value_free(v);
        return -1;
    }
    if (value_set_contains_ex(*set, v, line, col)) {
        value_free(v);
        return 0;
    }
    value_array_push(set, v);
    return 1;
}


static int value_set_remove_ex(Value set, Value v, int line, int col) {
    if (set.type != VAL_SET) return 0;
    int n = value_collection_length(set);
    for (int i = 0; i < n; i++) {
        Value *item = value_collection_at(set, i);
        if (item && value_equals_ex(*item, v, line, col))
            return value_collection_remove_at(set, i);
    }
    return 0;
}

static int membership_check(Value container, Value item, int line) {
    if (container.type == VAL_INSTANCE) {
        Value iterable = value_nil();
        if (cp_value_iter_hook(container, &iterable, line, 0)) {
            cp_cleanup_push(cleanup_value_free, &iterable);
            int found = membership_check(iterable, item, line);
            cp_cleanup_pop(1);
            return found;
        }
    }
    switch (container.type) {
        case VAL_SET:
            return value_set_contains_ex(container, item, line, 0);
        case VAL_ARRAY:
        case VAL_TUPLE: {
            int count = value_collection_length(container);
            for (int i = 0; i < count; i++) {
                Value *v = value_collection_at(container, i);
                if (v && value_equals_ex(*v, item, line, 0)) return 1;
            }
            return 0;
        }
        case VAL_DICT: {
            if (item.type == VAL_STRING)
                return value_dict_get(container, item.sval, item.slen) != NULL;
            if (item.type == VAL_BYTES)
                return value_dict_get_bytes(container, item.sval, item.slen) != NULL;
            return 0;
        }
        case VAL_STRING: {
            if (item.type != VAL_STRING) return 0;
            if (item.slen == 0) return 1;
            if (item.slen > container.slen) return 0;
            for (int i = 0; i + item.slen <= container.slen; i++)
                if (memcmp(container.sval + i, item.sval, (size_t)item.slen) == 0)
                    return 1;
            return 0;
        }
        case VAL_BYTES: {
            if (item.type == VAL_NUMBER) {
                if (item.ival < 0 || item.ival > 255) return 0;
                return memchr(container.sval, (int)item.ival, (size_t)container.slen) != NULL;
            }
            if (item.type != VAL_BYTES) return 0;
            if (item.slen == 0) return 1;
            if (item.slen > container.slen) return 0;
            for (int i = 0; i + item.slen <= container.slen; i++)
                if (memcmp(container.sval + i, item.sval, (size_t)item.slen) == 0)
                    return 1;
            return 0;
        }
        case VAL_RANGE: {
            if (item.type != VAL_NUMBER) return 0;
            __int128 start = container.rstart, stop = container.rstop,
                     step = container.rstep, x = item.ival;
            if (step > 0) return x >= start && x < stop && (x - start) % step == 0;
            return x <= start && x > stop && (start - x) % (-step) == 0;
        }
        default:
            cp_report("Error line %d: operator 'in' requires an array, dictionary, string, "
                      "bytes, tuple, set, or range on the right, got %s\n",
                      line, cp_value_type_name(container));
            cp_abort();
            return 0;
    }
}

static Value repeat_bytes_or_tuple(Value seq, int64_t count, int line) {
    if (count <= 0) return seq.type == VAL_BYTES ? value_bytes("", 0)
                                                 : value_collection(VAL_TUPLE);
    int len = seq.type == VAL_BYTES ? seq.slen : value_collection_length(seq);
    if (len == 0) return seq.type == VAL_BYTES ? value_bytes("", 0)
                                               : value_collection(VAL_TUPLE);
    if (count > INT_MAX / len) {
        cp_report("Error line %d: repetition result is too large\n", line);
        cp_abort();
    }
    int total = len * (int)count;
    if (seq.type == VAL_BYTES) {
        char *buf = malloc((size_t)total + 1);
        if (!buf) {
            cp_report("Error line %d: out of memory in bytes repetition\n", line);
            cp_abort();
        }
        for (int i = 0; i < (int)count; i++)
            memcpy(buf + (size_t)i * len, seq.sval, (size_t)len);
        Value out = value_bytes(buf, total);
        free(buf);
        return out;
    }
    Value out = value_collection(VAL_TUPLE);
    for (int i = 0; i < (int)count; i++)
        for (int j = 0; j < len; j++) {
            Value *item = value_collection_at(seq, j);
            value_array_push(&out, item ? value_copy(*item) : value_nil());
        }
    return out;
}

static int op_method_base(TokenType op, const char **base) {
    switch (op) {
        case TOK_PLUS:    *base = "add"; return 1;
        case TOK_MINUS:   *base = "sub"; return 1;
        case TOK_STAR:    *base = "mul"; return 1;
        case TOK_SLASH:   *base = "truediv"; return 1;
        case TOK_PERCENT: *base = "mod"; return 1;
        case TOK_LT:      *base = "lt"; return 1;
        case TOK_LE:      *base = "le"; return 1;
        case TOK_GT:      *base = "gt"; return 1;
        case TOK_GE:      *base = "ge"; return 1;
        default: return 0;
    }
}

static int apply_operator_hook(TokenType op, Value l, Value r,
                               int line, int col, Value *out) {
    const char *base = NULL;
    if (!op_method_base(op, &base)) return 0;
    char name[32];
    if (l.type == VAL_INSTANCE) {
        snprintf(name, sizeof name, "__%s__", base);
        int found = 0;
        Value args[1] = { r };
        Value res = call_instance_hook(l, name, (int)strlen(name),
                                       args, 1, line, col, &found);
        if (found) {
            if (op == TOK_LT || op == TOK_LE || op == TOK_GT || op == TOK_GE) {
                int truth = cp_value_truthy_ex(res, line, col);
                value_free(res);
                *out = value_bool(truth);
            } else {
                *out = res;
            }
            return 1;
        }
    }
    if (r.type == VAL_INSTANCE) {
        snprintf(name, sizeof name, "__r%s__", base);
        int found = 0;
        Value args[1] = { l };
        Value res = call_instance_hook(r, name, (int)strlen(name),
                                       args, 1, line, col, &found);
        if (found) {
            if (op == TOK_LT || op == TOK_LE || op == TOK_GT || op == TOK_GE) {
                int truth = cp_value_truthy_ex(res, line, col);
                value_free(res);
                *out = value_bool(truth);
            } else {
                *out = res;
            }
            return 1;
        }
    }
    return 0;
}

/* Terapkan operator biner pada dua nilai yang sudah dievaluasi.
 * Pemanggil tetap memiliki l/r dan harus membebaskannya. */
Value cp_binary_apply(TokenType op, Value l, Value r, int line, int col) {
    cp_error_pos_set(line, col);
    Value out = value_nil();

    if (op == TOK_EQEQ) {
        out = value_bool(value_equals_ex(l, r, line, col));
    } else if (op == TOK_NEQ) {
        out = value_bool(value_not_equals_ex(l, r, line, col));
    } else if (op == TOK_IN) {
        out = value_bool(membership_check(r, l, line));
    } else if (apply_operator_hook(op, l, r, line, col, &out)) {
        /* hook operator sudah mengisi out */
    } else if (op == TOK_PLUS && l.type == VAL_BYTES && r.type == VAL_BYTES) {
        if (l.slen > INT_MAX - r.slen) {
            cp_report("Error line %d: bytes concatenation is too large\n", line);
            cp_abort();
        }
        int total = l.slen + r.slen;
        char *buf = malloc((size_t)total + 1);
        if (!buf) {
            cp_report("Error line %d: out of memory in bytes concatenation\n", line);
            cp_abort();
        }
        if (l.slen) memcpy(buf, l.sval, (size_t)l.slen);
        if (r.slen) memcpy(buf + l.slen, r.sval, (size_t)r.slen);
        out = value_bytes(buf, total);
        free(buf);
    } else if (op == TOK_PLUS && l.type == VAL_TUPLE && r.type == VAL_TUPLE) {
        int ln = value_collection_length(l), rn = value_collection_length(r);
        if (ln > INT_MAX - rn) {
            cp_report("Error line %d: tuple concatenation is too large\n", line);
            cp_abort();
        }
        out = value_collection(VAL_TUPLE);
        for (int i = 0; i < ln; i++) {
            Value *item = value_collection_at(l, i);
            value_array_push(&out, item ? value_copy(*item) : value_nil());
        }
        for (int i = 0; i < rn; i++) {
            Value *item = value_collection_at(r, i);
            value_array_push(&out, item ? value_copy(*item) : value_nil());
        }
    } else if (op == TOK_STAR &&
               ((l.type == VAL_BYTES && r.type == VAL_NUMBER) ||
                (l.type == VAL_NUMBER && r.type == VAL_BYTES))) {
        out = l.type == VAL_BYTES
            ? repeat_bytes_or_tuple(l, r.ival, line)
            : repeat_bytes_or_tuple(r, l.ival, line);
    } else if (op == TOK_STAR &&
               ((l.type == VAL_TUPLE && r.type == VAL_NUMBER) ||
                (l.type == VAL_NUMBER && r.type == VAL_TUPLE))) {
        out = l.type == VAL_TUPLE
            ? repeat_bytes_or_tuple(l, r.ival, line)
            : repeat_bytes_or_tuple(r, l.ival, line);
    } else if (op == TOK_PLUS && (l.type == VAL_STRING || r.type == VAL_STRING)) {
        int lx = 0, ly = 0;
        char *x = cp_value_to_text_ex(l, line, col, &lx),
             *y = cp_value_to_text_ex(r, line, col, &ly);
        char *buf = malloc((size_t)lx + (size_t)ly + 1);
        if (!buf) {
            free(x); free(y);
            cp_report("Error line %d: out of memory in string concatenation\n", line);
            cp_abort();
        }
        memcpy(buf, x, (size_t)lx);
        memcpy(buf + lx, y, (size_t)ly);
        buf[lx + ly] = '\0';
        out = value_string(buf, lx + ly);
        free(x); free(y); free(buf);
    } else {
        int ln = l.type == VAL_NUMBER || l.type == VAL_FLOAT;
        int rn = r.type == VAL_NUMBER || r.type == VAL_FLOAT;
        if (!ln || !rn) {
            cp_report("Error line %d: operator '%s' requires numbers, got %s and %s\n",
                      line, op_symbol(op), cp_value_type_name(l), cp_value_type_name(r));
            cp_abort();
        }
        double lv = l.type == VAL_FLOAT ? l.fval : l.ival;
        double rv = r.type == VAL_FLOAT ? r.fval : r.ival;
        if (op == TOK_PERCENT && (l.type == VAL_FLOAT || r.type == VAL_FLOAT)) {
            cp_report("Error line %d: modulo '%' requires integers, got %s and %s\n",
                      line, cp_value_type_name(l), cp_value_type_name(r));
            cp_abort();
        }
        switch (op) {
            case TOK_PLUS:
                if (l.type == VAL_FLOAT || r.type == VAL_FLOAT) out = value_float(lv + rv);
                else {
                    int64_t v;
                    if (!checked_add(l.ival, r.ival, &v)) overflow_abort_line(line);
                    out = value_number(v);
                }
                break;
            case TOK_MINUS:
                if (l.type == VAL_FLOAT || r.type == VAL_FLOAT) out = value_float(lv - rv);
                else {
                    int64_t v;
                    if (!checked_sub(l.ival, r.ival, &v)) overflow_abort_line(line);
                    out = value_number(v);
                }
                break;
            case TOK_STAR:
                if (l.type == VAL_FLOAT || r.type == VAL_FLOAT) out = value_float(lv * rv);
                else {
                    int64_t v;
                    if (!checked_mul(l.ival, r.ival, &v)) overflow_abort_line(line);
                    out = value_number(v);
                }
                break;
            case TOK_SLASH:
                if (rv == 0) { cp_report("Error line %d: division by zero\n", line); cp_abort(); }
                if (l.type == VAL_NUMBER && r.type == VAL_NUMBER &&
                    l.ival == INT64_MIN && r.ival == -1)
                    overflow_abort_line(line);
                out = (l.type == VAL_NUMBER && r.type == VAL_NUMBER) ? value_number(l.ival / r.ival) : value_float(lv / rv);
                break;
            case TOK_PERCENT:
                if (r.ival == 0) { cp_report("Error line %d: modulo by zero\n", line); cp_abort(); }
                if (l.ival == INT64_MIN && r.ival == -1)
                    overflow_abort_line(line);
                out = value_number(l.ival % r.ival);
                break;
            case TOK_GT: out = value_bool(l.type == VAL_NUMBER && r.type == VAL_NUMBER ? l.ival >  r.ival : lv >  rv); break;
            case TOK_LT: out = value_bool(l.type == VAL_NUMBER && r.type == VAL_NUMBER ? l.ival <  r.ival : lv <  rv); break;
            case TOK_GE: out = value_bool(l.type == VAL_NUMBER && r.type == VAL_NUMBER ? l.ival >= r.ival : lv >= rv); break;
            case TOK_LE: out = value_bool(l.type == VAL_NUMBER && r.type == VAL_NUMBER ? l.ival <= r.ival : lv <= rv); break;
            default: break;
        }
    }
    return out;
}

static Value eval_binary(Node *n, Env *env) {
    Value l = eval_expr(n->left, env);

    /* and / or: short-circuit, hasilnya salah satu operand (seperti Lua) */
    if (n->op == TOK_AND || n->op == TOK_OR) {
        int truthy = is_truthy_ex(value_copy(l), n->line, n->col);
        if (n->op == TOK_AND ? !truthy : truthy) return l;
        value_free(l);
        return eval_expr(n->right, env);
    }

    cp_cleanup_push(cleanup_value_free, &l);
    Value r = eval_expr(n->right, env);
    cp_cleanup_push(cleanup_value_free, &r);
    Value out = cp_binary_apply(n->op, l, r, n->line, n->col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    return out;
}

/* gabungkan semua bagian string interpolasi jadi satu string */
static Value eval_interp(Node *n, Env *env) {
    int cap = 64, len = 0;
    char *buf = malloc(cap);
    for (int i = 0; i < n->arg_count; i++) {
        Value v = eval_expr(n->args[i], env);
        int tlen = 0;
        char *txt = cp_value_to_text_ex(v, n->line, n->col, &tlen);
        while (len + tlen + 1 > cap) { cap *= 2; buf = realloc(buf, cap); }
        memcpy(buf + len, txt, (size_t)tlen);
        len += tlen;
        free(txt);
        value_free(v);
    }
    buf[len] = '\0';
    Value out = value_string(buf, len);
    free(buf);
    return out;
}

static int call_has_kwargs(Node *call) {
    if (!call->arg_names) return 0;
    for (int i = 0; i < call->arg_count; i++)
        if (call->arg_names[i]) return 1;
    return 0;
}

static int function_required_args(Node *fn) {
    int required = fn->arg_count;
    while (required > 0 && fn->args[required - 1]->value) required--;
    return required;
}

static int function_arity_valid(Node *fn, int nargs, int line) {
    int required = function_required_args(fn);
    if (nargs >= required && nargs <= fn->arg_count) return 1;
    if (required == fn->arg_count) {
        cp_report("Error line %d: function expects %d argument(s), got %d\n",
                  line, fn->arg_count, nargs);
    } else {
        cp_report("Error line %d: function expects %d to %d argument(s), got %d\n",
                  line, required, fn->arg_count, nargs);
    }
    return 0;
}

static int function_param_index(Node *fn, const char *name, int len) {
    for (int i = 0; i < fn->arg_count; i++) {
        Node *p = fn->args[i];
        if (p->name_len == len &&
            memcmp(p->name, name, (size_t)len) == 0)
            return i;
    }
    return -1;
}

/* Validasi arity/kwargs sebelum argumen dievaluasi (paritas urutan AST). */
void cp_ast_validate_call(Value fn_value, const char *const *names,
                          const int *lens, int nargs, int line, int col) {
    cp_error_pos_set(line, col);
    Node *fn = fn_value.fn;
    if (!fn) return;
    int has_kw = 0;
    if (names)
        for (int i = 0; i < nargs; i++)
            if (names[i]) { has_kw = 1; break; }
    if (!has_kw) {
        if (!function_arity_valid(fn, nargs, line)) cp_abort();
        return;
    }
    int nparams = fn->arg_count;
    int npos = 0;
    while (npos < nargs && !(names && names[npos])) npos++;
    if (npos > nparams) {
        cp_report("Error line %d: function expects at most %d argument(s), got %d positional\n",
                  line, nparams, npos);
        cp_abort();
    }
    for (int i = npos; i < nargs; i++) {
        if (!(names && names[i])) {
            cp_report("Error line %d: positional argument follows keyword argument\n",
                      line);
            cp_abort();
        }
        const char *nm = names[i];
        int nl = lens ? lens[i] : (int)strlen(nm);
        int idx = function_param_index(fn, nm, nl);
        if (idx < 0) {
            cp_report("Error line %d: function got an unexpected keyword argument '%.*s'\n",
                      line, nl, nm);
            cp_abort();
        }
        int dup = idx < npos;
        for (int j = npos; j < i && !dup; j++) {
            if (!(names && names[j])) continue;
            const char *jm = names[j];
            int jl = lens ? lens[j] : (int)strlen(jm);
            if (function_param_index(fn, jm, jl) == idx) dup = 1;
        }
        if (dup) {
            cp_report("Error line %d: function got multiple values for argument '%.*s'\n",
                      line, nl, nm);
            cp_abort();
        }
    }
    int required = function_required_args(fn);
    for (int i = 0; i < required; i++) {
        int provided = i < npos;
        for (int j = npos; j < nargs && !provided; j++) {
            if (!(names && names[j])) continue;
            const char *nm = names[j];
            int nl = lens ? lens[j] : (int)strlen(nm);
            if (function_param_index(fn, nm, nl) == i) provided = 1;
        }
        if (!provided) {
            Node *p = fn->args[i];
            cp_report("Error line %d: function missing required argument '%.*s'\n",
                      line, p->name_len, p->name);
            cp_abort();
        }
    }
}

typedef struct {
    Value *slots;
    int *provided;
    int *targets;
    int slot_count;
} ParamBind;

static void cleanup_param_bind(void *arg) {
    ParamBind *b = (ParamBind *)arg;
    if (b->slots) {
        for (int i = 0; i < b->slot_count; i++) value_free(b->slots[i]);
        free(b->slots);
        b->slots = NULL;
    }
    free(b->provided);
    b->provided = NULL;
    free(b->targets);
    b->targets = NULL;
    b->slot_count = 0;
}

/* Evaluasi argumen (posisional + keyword) lalu ikat ke parameter fungsi.
 * Mengembalikan scope fungsi dengan cleanup_env_release masih di stack;
 * pemanggil wajib memanggil eval_scope_release(scope). */
static Env *bind_function_scope(Node *fn, Node **arg_nodes,
                                const char **arg_names, const int *arg_name_lens,
                                int nargs, Env *caller, Env *closure, int line) {
    int has_kw = 0;
    if (arg_names)
        for (int i = 0; i < nargs; i++)
            if (arg_names[i]) { has_kw = 1; break; }
    if (!has_kw && !function_arity_valid(fn, nargs, line)) cp_abort();

    int nparams = fn->arg_count;
    int slot_alloc = nparams ? nparams : 1;
    int arg_alloc = nargs ? nargs : 1;
    ParamBind b;
    b.slots = malloc(sizeof(Value) * (size_t)slot_alloc);
    b.provided = calloc((size_t)slot_alloc, sizeof(int));
    b.targets = malloc(sizeof(int) * (size_t)arg_alloc);
    b.slot_count = nparams;
    if (!b.slots || !b.provided || !b.targets) {
        free(b.slots);
        free(b.provided);
        free(b.targets);
        cp_report("Error line %d: out of memory binding function arguments\n", line);
        cp_abort();
    }
    for (int i = 0; i < nparams; i++) b.slots[i] = value_nil();
    cp_cleanup_push(cleanup_param_bind, &b);

    if (has_kw) {
        int npos = 0;
        while (npos < nargs && !(arg_names && arg_names[npos])) npos++;
        if (npos > nparams) {
            cp_report("Error line %d: function expects at most %d argument(s), got %d positional\n",
                      line, nparams, npos);
            cp_abort();
        }
        for (int i = 0; i < npos; i++) {
            b.targets[i] = i;
            b.provided[i] = 1;
        }
        for (int i = npos; i < nargs; i++) {
            if (!(arg_names && arg_names[i])) {
                cp_report("Error line %d: positional argument follows keyword argument\n",
                          line);
                cp_abort();
            }
            const char *nm = arg_names[i];
            int nl = arg_name_lens ? arg_name_lens[i] : (int)strlen(nm);
            int idx = function_param_index(fn, nm, nl);
            if (idx < 0) {
                cp_report("Error line %d: function got an unexpected keyword argument '%.*s'\n",
                          line, nl, nm);
                cp_abort();
            }
            if (idx < npos || b.provided[idx]) {
                cp_report("Error line %d: function got multiple values for argument '%.*s'\n",
                          line, nl, nm);
                cp_abort();
            }
            b.provided[idx] = 1;
            b.targets[i] = idx;
        }
        int required = function_required_args(fn);
        for (int i = 0; i < required; i++) {
            if (!b.provided[i]) {
                Node *p = fn->args[i];
                cp_report("Error line %d: function missing required argument '%.*s'\n",
                          line, p->name_len, p->name);
                cp_abort();
            }
        }
    } else {
        for (int i = 0; i < nargs; i++) {
            b.targets[i] = i;
            b.provided[i] = 1;
        }
    }

    /* Argumen eksplisit dihitung di scope pemanggil. */
    for (int i = 0; i < nargs; i++) {
        Value v = eval_expr(arg_nodes[i], caller);
        b.slots[b.targets[i]] = v;
    }

    /* Simpan array sementara di luar stack cleanup scope, lalu pasang lagi
     * di atas cleanup scope agar error default tetap membebaskan keduanya. */
    cp_cleanup_pop(0);
    Env *scope = eval_scope_new(closure);
    cp_cleanup_push(cleanup_param_bind, &b);
    for (int i = 0; i < nparams; i++) {
        Value a;
        if (b.provided[i]) {
            a = b.slots[i];
            b.slots[i] = value_nil();
        } else if (fn->args[i]->value) {
            /* Default dihitung di scope fungsi, bisa memakai parameter sebelumnya. */
            a = eval_expr(fn->args[i]->value, scope);
        } else {
            Node *p = fn->args[i];
            cp_report("Error line %d: function missing required argument '%.*s'\n",
                      line, p->name_len, p->name);
            cp_abort();
        }
        env_define(scope, fn->args[i]->name, fn->args[i]->name_len, a);
    }
    cp_cleanup_pop(1);
    return scope;
}

static Value spawn_function_call(Value fn, Node **arg_nodes,
                                 const char **arg_names, const int *arg_name_lens,
                                 int nargs, Env *env, int line) {
    cp_cleanup_push(cleanup_value_free, &fn);
    int has_kw = 0;
    if (arg_names)
        for (int i = 0; i < nargs; i++)
            if (arg_names[i]) { has_kw = 1; break; }
    if (!has_kw && !function_arity_valid(fn.fn, nargs, line)) cp_abort();

    if (has_kw) {
        Env *scope = bind_function_scope(fn.fn, arg_nodes, arg_names,
                                         arg_name_lens, nargs, env, fn.env, line);
        int nparams = fn.fn->arg_count;
        Value *args = malloc(sizeof(Value) * (size_t)(nparams ? nparams : 1));
        if (!args) {
            cp_report("Error line %d: out of memory preparing async call\n", line);
            cp_abort();
        }
        for (int i = 0; i < nparams; i++) {
            Node *param = fn.fn->args[i];
            Value *slot = env_get_local(scope, param->name, param->name_len);
            args[i] = slot ? value_copy(*slot) : value_nil();
        }
        eval_scope_release(scope);
        int id = cp_co_spawn(fn, args, nparams); /* mengambil alih fn dan args */
        fn = value_nil();
        cp_cleanup_pop(0);
        if (id < 0) {
            cp_report("Error line %d: could not create async task\n", line);
            cp_abort();
        }
        return value_task(id);
    }

    Value *args = nargs ? malloc(sizeof(Value) * (size_t)nargs) : NULL;
    if (nargs && !args) {
        cp_report("Error line %d: out of memory preparing async call\n", line);
        cp_abort();
    }
    ValueArgsCleanup cleanup = { .values = args, .count = 0 };
    cp_cleanup_push(cleanup_value_args, &cleanup);
    for (int i = 0; i < nargs; i++) {
        args[i] = eval_expr(arg_nodes[i], env);
        cleanup.count++;
    }

    int id = cp_co_spawn(fn, args, nargs); /* mengambil alih fn dan args */
    fn = value_nil();
    cleanup.values = NULL;
    cleanup.count = 0;
    cp_cleanup_pop(0);
    cp_cleanup_pop(0);
    if (id < 0) {
        cp_report("Error line %d: could not create async task\n", line);
        cp_abort();
    }
    return value_task(id);
}

/* panggil fungsi buatan user */
static Value call_function(Node *call, Value f, Env *env) {
    err_node_pos(call->left);
    Node *fn = f.fn;
    if (!call_has_kwargs(call) &&
        !function_arity_valid(fn, call->arg_count, call->line)) {
        value_free(f);
        cp_abort();
    }
    if (!eval_depth_enter(call->line)) {
        value_free(f);
        cp_abort();
    }

    cp_cleanup_push(cleanup_value_free, &f);
    Env *scope = bind_function_scope(fn, call->args, call->arg_names,
                                     call->arg_name_lens, call->arg_count,
                                     env, f.env, call->line);

    Value result = value_nil();
    for (int i = 0; i < fn->then_branch->stmt_count; i++) {
        int sig = eval_stmt(fn->then_branch->stmts[i], scope);
        if (sig == SIG_RETURN) { result = g_ret; g_ret = value_nil(); break; }
        if (sig != SIG_NONE) {
            cp_report("Error line %d: break/continue outside while\n",
                      fn->then_branch->stmts[i]->line);
            cp_abort();
        }
        cp_co_checkpoint();
    }
    eval_depth_leave();
    eval_scope_release(scope);
    cp_cleanup_pop(1);
    return result;
}

/* Panggil Value fungsi dari scheduler / C. Argumen dipinjam (caller tetap
 * memilikinya); binding parameter mengambil salinan Value. */
static Env *bind_eval_function_scope(Node *fn, Value *args,
                                     const char *const *arg_names,
                                     const int *arg_name_lens,
                                     int nargs, Env *closure,
                                     int line, int col) {
    cp_error_pos_set(line, col);
    int has_kw = 0;
    if (arg_names)
        for (int i = 0; i < nargs; i++)
            if (arg_names[i]) { has_kw = 1; break; }
    if (!has_kw && !function_arity_valid(fn, nargs, line)) cp_abort();

    int nparams = fn->arg_count;
    int slot_alloc = nparams ? nparams : 1;
    int arg_alloc = nargs ? nargs : 1;
    ParamBind b;
    b.slots = malloc(sizeof(Value) * (size_t)slot_alloc);
    b.provided = calloc((size_t)slot_alloc, sizeof(int));
    b.targets = malloc(sizeof(int) * (size_t)arg_alloc);
    b.slot_count = nparams;
    if (!b.slots || !b.provided || !b.targets) {
        free(b.slots); free(b.provided); free(b.targets);
        cp_report("Error line %d: out of memory binding function arguments\n", line);
        cp_abort();
    }
    for (int i = 0; i < nparams; i++) b.slots[i] = value_nil();
    cp_cleanup_push(cleanup_param_bind, &b);

    if (has_kw) {
        int npos = 0;
        while (npos < nargs && !(arg_names && arg_names[npos])) npos++;
        if (npos > nparams) {
            cp_report("Error line %d: function expects at most %d argument(s), got %d positional\n",
                      line, nparams, npos);
            cp_abort();
        }
        for (int i = 0; i < npos; i++) {
            b.targets[i] = i;
            b.provided[i] = 1;
        }
        for (int i = npos; i < nargs; i++) {
            if (!(arg_names && arg_names[i])) {
                cp_report("Error line %d: positional argument follows keyword argument\n", line);
                cp_abort();
            }
            const char *nm = arg_names[i];
            int nl = arg_name_lens ? arg_name_lens[i] : (int)strlen(nm);
            int idx = function_param_index(fn, nm, nl);
            if (idx < 0) {
                cp_report("Error line %d: function got an unexpected keyword argument '%.*s'\n",
                          line, nl, nm);
                cp_abort();
            }
            if (idx < npos || b.provided[idx]) {
                cp_report("Error line %d: function got multiple values for argument '%.*s'\n",
                          line, nl, nm);
                cp_abort();
            }
            b.provided[idx] = 1;
            b.targets[i] = idx;
        }
        int required = function_required_args(fn);
        for (int i = 0; i < required; i++) {
            if (!b.provided[i]) {
                Node *p = fn->args[i];
                cp_report("Error line %d: function missing required argument '%.*s'\n",
                          line, p->name_len, p->name);
                cp_abort();
            }
        }
    } else {
        for (int i = 0; i < nargs; i++) {
            b.targets[i] = i;
            b.provided[i] = 1;
        }
    }

    for (int i = 0; i < nargs; i++)
        b.slots[b.targets[i]] = value_copy(args[i]);

    cp_cleanup_pop(0);
    Env *scope = eval_scope_new(closure);
    cp_cleanup_push(cleanup_param_bind, &b);
    for (int i = 0; i < nparams; i++) {
        Value a;
        if (b.provided[i]) {
            a = b.slots[i];
            b.slots[i] = value_nil();
        } else if (fn->args[i]->value) {
            a = eval_expr(fn->args[i]->value, scope);
        } else {
            Node *p = fn->args[i];
            cp_report("Error line %d: function missing required argument '%.*s'\n",
                      line, p->name_len, p->name);
            cp_abort();
        }
        env_define(scope, fn->args[i]->name, fn->args[i]->name_len, a);
    }
    cp_cleanup_pop(1);
    return scope;
}

static Value run_ast_body(Node *fn, Env *scope, ClassObj *owner) {
    MethodCtx ctx;
    int has_ctx = owner != NULL;
    if (has_ctx) method_ctx_enter(&ctx, owner, scope);
    Value result = value_nil();
    for (int i = 0; i < fn->then_branch->stmt_count; i++) {
        int sig = eval_stmt(fn->then_branch->stmts[i], scope);
        if (sig == SIG_RETURN) { result = g_ret; g_ret = value_nil(); break; }
        if (sig != SIG_NONE) {
            cp_report("Error line %d: break/continue outside while\n",
                      fn->then_branch->stmts[i]->line);
            cp_abort();
        }
        cp_co_checkpoint();
    }
    if (has_ctx) cp_cleanup_pop(1);
    return result;
}

static Value cp_call_ast_values_ctx(Value fn_value, Value *args,
                                    const char *const *names, const int *lens,
                                    int nargs, int line, int col,
                                    ClassObj *owner) {
    cp_error_pos_set(line, col);
    Node *fn = fn_value.fn;
    if (!fn) {
        cp_report("Error line %d: not a function, cannot be called (got %s)\n",
                  line, cp_value_type_name(fn_value));
        cp_abort();
    }
    int has_kw = 0;
    if (names)
        for (int i = 0; i < nargs; i++)
            if (names[i]) { has_kw = 1; break; }
    if (!has_kw && !function_arity_valid(fn, nargs, line)) cp_abort();
    if (!eval_depth_enter(line)) cp_abort();

    Value f = value_copy(fn_value);
    cp_cleanup_push(cleanup_value_free, &f);
    Env *scope = bind_eval_function_scope(fn, args, names, lens,
                                          nargs, f.env, line, col);
    Value result = run_ast_body(fn, scope, owner);
    eval_depth_leave();
    eval_scope_release(scope);
    cp_cleanup_pop(1);
    return result;
}

Value cp_call_ast_values(Value fn_value, Value *args,
                         const char *const *names, const int *lens,
                         int nargs, int line, int col) {
    return cp_call_ast_values_ctx(fn_value, args, names, lens, nargs,
                                  line, col, NULL);
}

typedef struct {
    Value *vals;
    int count;
    const char **names;
    int *lens;
} EvalCallArgs;

static void cleanup_eval_call_args(void *arg) {
    EvalCallArgs *c = (EvalCallArgs *)arg;
    for (int i = 0; i < c->count; i++) value_free(c->vals[i]);
    free(c->vals);
    free(c->names);
    free(c->lens);
    c->vals = NULL;
    c->names = NULL;
    c->lens = NULL;
    c->count = 0;
}

static int call_names_have_kw(const char *const *names, int nargs) {
    if (!names) return 0;
    for (int i = 0; i < nargs; i++)
        if (names[i]) return 1;
    return 0;
}

/* Validasi panggilan yang menyisipkan self implisit (bound method) atau
 * konstruktor sebelum argumen dievaluasi, menyerupai panggilan fungsi biasa. */
static void validate_ast_call_effective(Value fn_value, int prepend_self,
                                        const char *const *names, const int *lens,
                                        int nargs, int line, int col) {
    if (fn_value.type != VAL_FUNC || !fn_value.fn) return;
    if (!prepend_self) {
        cp_ast_validate_call(fn_value, names, lens, nargs, line, col);
        return;
    }
    int total = nargs + 1;
    const char **eff_names = NULL;
    int *eff_lens = NULL;
    if (names) {
        eff_names = calloc((size_t)(total > 0 ? total : 1), sizeof(const char *));
        eff_lens = calloc((size_t)(total > 0 ? total : 1), sizeof(int));
        if (!eff_names || !eff_lens) {
            free(eff_names);
            free(eff_lens);
            cp_report("Error line %d: out of memory preparing call\n", line);
            cp_abort();
        }
        eff_names[0] = NULL;
        eff_lens[0] = 0;
        for (int i = 0; i < nargs; i++) {
            eff_names[i + 1] = names[i];
            eff_lens[i + 1] = lens ? lens[i] : (names[i] ? (int)strlen(names[i]) : 0);
        }
    }
    cp_ast_validate_call(fn_value, eff_names, eff_lens, total, line, col);
    free(eff_names);
    free(eff_lens);
}

static Value invoke_bound_method_value(Value bm_value, Value *args,
                                       const char *const *names, const int *lens,
                                       int nargs, int line, int col) {
    if (bm_value.type != VAL_BOUND_METHOD || !bm_value.bound) {
        cp_report("Error line %d: not a method (got %s)\n",
                  line, cp_value_type_name(bm_value));
        cp_abort();
    }
    BoundMethod *bm = bm_value.bound;
    if (bm->fn.type != VAL_VM_FUNC && (bm->fn.type != VAL_FUNC || !bm->fn.fn)) {
        cp_report("Error line %d: method target is not callable (got %s)\n",
                  line, cp_value_type_name(bm->fn));
        cp_abort();
    }
    /* Bound method menambah satu lapis bingkai evaluator di atas pemanggilan
     * fungsi biasa; hitung satu kedalaman tambahan agar rekursi method
     * tertangkap sebagai error sebelum tumpukan C habis. */
    if (!eval_depth_enter(line)) cp_abort();
    if (bm->fn.type == VAL_VM_FUNC && bm->fn.vmfn) {
        Value vm_result = vm_call_bound_method(bm_value, args, names, lens,
                                               nargs, line, col);
        eval_depth_leave();
        return vm_result;
    }

    int prepend = bm->is_unbound ? 0 : 1;
    int total = nargs + prepend;
    EvalCallArgs eff;
    memset(&eff, 0, sizeof eff);
    eff.vals = calloc((size_t)(total > 0 ? total : 1), sizeof(Value));
    if (total > 0 && !eff.vals) {
        cp_report("Error line %d: out of memory preparing method call\n", line);
        cp_abort();
    }
    if (names) {
        eff.names = calloc((size_t)(total > 0 ? total : 1), sizeof(const char *));
        eff.lens = calloc((size_t)(total > 0 ? total : 1), sizeof(int));
        if (!eff.names || !eff.lens) {
            free(eff.vals);
            free(eff.names);
            free(eff.lens);
            cp_report("Error line %d: out of memory preparing method call\n", line);
            cp_abort();
        }
    }
    eff.count = total;
    cp_cleanup_push(cleanup_eval_call_args, &eff);
    if (prepend) {
        eff.vals[0] = value_copy(bm->self);
        if (names) {
            eff.names[0] = NULL;
            eff.lens[0] = 0;
        }
    }
    for (int i = 0; i < nargs; i++) {
        int dst = i + prepend;
        eff.vals[dst] = value_copy(args[i]);
        if (names) {
            eff.names[dst] = names[i];
            eff.lens[dst] = lens ? lens[i] : (names[i] ? (int)strlen(names[i]) : 0);
        }
    }
    Value result = cp_call_ast_values_ctx(bm->fn, eff.vals, eff.names, eff.lens,
                                          total, line, col, bm->owner);
    eval_depth_leave();
    cp_cleanup_pop(1);
    return result;
}

static void instance_init_default_fields(Instance *inst) {
    if (!inst || !inst->klass) return;
    int depth = 0;
    for (ClassObj *c = inst->klass; c; c = c->parent) depth++;
    ClassObj **chain = malloc(sizeof(ClassObj *) * (size_t)(depth > 0 ? depth : 1));
    if (!chain) {
        cp_report("Error: out of memory preparing class defaults\n");
        cp_abort();
    }
    int n = 0;
    for (ClassObj *c = inst->klass; c; c = c->parent) chain[n++] = c;
    for (int i = n - 1; i >= 0; i--) {
        ClassObj *c = chain[i];
        for (int j = 0; j < c->attr_count; j++) {
            AttrEntry *a = &c->attrs[j];
            if (a->is_field) {
                Value v = value_clone_deep(a->value);
                cp_instance_set_field_take(inst, a->name, a->name_len, v);
            } else {
                cp_instance_remove_field(inst, a->name, a->name_len);
            }
        }
        for (int j = 0; j < c->method_count; j++) {
            MethodEntry *m = &c->methods[j];
            cp_instance_remove_field(inst, m->name, m->name_len);
        }
    }
    free(chain);
}

static Value class_construct(Value cls_value, Value *args,
                             const char *const *names, const int *lens,
                             int nargs, int line, int col) {
    cp_error_pos_set(line, col);
    if (cls_value.type != VAL_CLASS || !cls_value.klass) {
        cp_report("Error line %d: not a class (got %s)\n",
                  line, cp_value_type_name(cls_value));
        cp_abort();
    }
    ClassObj *klass = cls_value.klass;
    ClassObj *owner = NULL;
    MethodEntry *init = cp_class_find_method(klass, "__init__", 8, &owner);

    if (!init) {
        if (nargs > 0 || call_names_have_kw(names, nargs)) {
            cp_report("Error line %d: class \"%s\" takes no arguments, got %d\n",
                      line, klass->name ? klass->name : "?", nargs);
            cp_abort();
        }
    } else if ((init->fn.type == VAL_FUNC && init->fn.fn && init->fn.fn->is_async) ||
               (init->fn.type == VAL_VM_FUNC && vm_value_func_is_async(init->fn))) {
        cp_report("Error line %d: method '__init__' cannot be async\n", line);
        cp_abort();
    }

    Instance *inst = cp_instance_new(klass);
    instance_init_default_fields(inst);
    Value instv = value_instance(inst);
    cp_instance_release(inst);
    cp_cleanup_push(cleanup_value_free, &instv);
    if (!init) {
        cp_cleanup_pop(0);
        return instv;
    }

    Value bmv = make_bound_method_value(init->fn, instv, owner, 0, "__init__", 8);
    cp_cleanup_push(cleanup_value_free, &bmv);
    Value init_result = invoke_bound_method_value(bmv, args, names, lens,
                                                  nargs, line, col);
    cp_cleanup_pop(1);   /* bmv */
    if (init_result.type != VAL_NIL) {
        value_free(init_result);
        cp_error_pos_set(line, col);
        cp_report("Error line %d: __init__() must return nil\n", line);
        cp_abort();
    }
    value_free(init_result);
    cp_cleanup_pop(0);   /* instv: kembalikan ke pemanggil */
    return instv;
}

Value cp_construct_class(Value cls_value, Value *args,
                         const char *const *names, const int *lens,
                         int nargs, int line, int col) {
    return class_construct(cls_value, args, names, lens, nargs, line, col);
}

Value cp_invoke_bound_method(Value bm_value, Value *args,
                             const char *const *names, const int *lens,
                             int nargs, int line, int col) {
    return invoke_bound_method_value(bm_value, args, names, lens, nargs,
                                     line, col);
}

/* Panggil Value fungsi dari scheduler / C. Argumen dipinjam (caller tetap
 * memilikinya); binding parameter mengambil salinan Value. */
Value eval_call_value(Value fn_value, const Value *args, int nargs, int line) {
    return eval_call_value_ex(fn_value, args, NULL, NULL, nargs, line);
}

Value eval_call_value_ex(Value fn_value, const Value *args,
                         const char *const *names, const int *lens,
                         int nargs, int line) {
    if (fn_value.type == VAL_VM_FUNC && fn_value.vmfn) {
        return vm_call_function(fn_value, (Value *)args, names, lens,
                                nargs, line, 1);
    }
    if (fn_value.type == VAL_BOUND_METHOD)
        return invoke_bound_method_value(fn_value, (Value *)args, names, lens,
                                         nargs, line, 1);
    if (fn_value.type == VAL_CLASS)
        return class_construct(fn_value, (Value *)args, names, lens,
                               nargs, line, 1);
    cp_error_pos_set(line, 1);
    if (fn_value.type != VAL_FUNC || !fn_value.fn) {
        cp_report("Error: coroutine target must be a function (got %s)\n",
                  cp_value_type_name(fn_value));
        cp_abort();
    }
    return cp_call_ast_values(fn_value, (Value *)args, names, lens, nargs, line, 1);
}

/* Nama fungsi bawaan global -> id CP_BI_*. */
int cp_builtin_id_for_name(const char *name, int len) {
    static const char *const names[CP_BI_COUNT] = {
        "print", "input", "int", "float", "str", "type", "len", "argc", "arg",
        "substr", "push", "keys", "chr", "ord", "spawn", "exit", "error",
        "bytes", "tuple", "set", "range", "add", "remove", "discard", "contains",
        "set_add", "set_remove", "set_discard", "set_contains", "raw_setattr",
        "property", "isinstance", "classof"
    };
    for (int i = 0; i < CP_BI_COUNT; i++)
        if ((int)strlen(names[i]) == len && strncmp(name, names[i], (size_t)len) == 0)
            return i;
    return -1;
}

const char *cp_builtin_name(int id) {
    static const char *const names[CP_BI_COUNT] = {
        "print", "input", "int", "float", "str", "type", "len", "argc", "arg",
        "substr", "push", "keys", "chr", "ord", "spawn", "exit", "error",
        "bytes", "tuple", "set", "range", "add", "remove", "discard", "contains",
        "set_add", "set_remove", "set_discard", "set_contains", "raw_setattr",
        "property", "isinstance", "classof"
    };
    if (id < 0 || id >= CP_BI_COUNT) return "?";
    return names[id];
}

static void bi_need_args(const char *name, int want, int argc, int line) {
    if (argc != want) {
        cp_report("Error line %d: %s() requires %d argument(s)\n",
                  line, name, want);
        cp_abort();
    }
}

static void append_iter_values(Value src, const char *fn,
                               Value *out, int as_set, int line) {
    #define APPEND_ONE(val) do { \
        Value _iv = (val); \
        if (as_set) { \
            if (!value_hashable_ex(_iv, line, 0)) { \
                const char *_it = cp_value_type_name(_iv); \
                value_free(_iv); value_free(*out); \
                cp_report("Error line %d: %s() elements must be hashable, got %s\n", \
                          line, fn, _it); \
                cp_abort(); \
            } \
            int _r = value_set_add_unchecked_ex(out, _iv, line, 0); \
            if (_r < 0) { value_free(*out); \
                cp_report("Error line %d: %s() cannot add element\n", line, fn); \
                cp_abort(); } \
        } else { \
            value_array_push(out, _iv); \
        } \
    } while (0)

    if (src.type == VAL_INSTANCE) {
        int found = 0;
        Value res = call_instance_hook(src, "__iter__", 8, NULL, 0,
                                       line, 0, &found);
        if (found) {
            if (res.type == VAL_INSTANCE) {
                value_free(res);
                value_free(*out);
                cp_report("Error line %d: %s() __iter__() must return an iterable value\n",
                          line, fn);
                cp_abort();
            }
            cp_cleanup_push(cleanup_value_free, &res);
            append_iter_values(res, fn, out, as_set, line);
            cp_cleanup_pop(1);
            return;
        }
    }

    switch (src.type) {
        case VAL_STRING:
            for (int i = 0; i < src.slen; i++) {
                APPEND_ONE(value_string(src.sval ? src.sval + i : "", 1));
            }
            break;
        case VAL_BYTES:
            for (int i = 0; i < src.slen; i++) {
                unsigned char c = src.sval ? (unsigned char)src.sval[i] : 0;
                APPEND_ONE(value_number(c));
            }
            break;
        case VAL_ARRAY:
        case VAL_TUPLE:
        case VAL_SET: {
            int n = value_collection_length(src);
            for (int i = 0; i < n; i++) {
                Value *v = value_collection_at(src, i);
                if (v) APPEND_ONE(value_copy(*v));
            }
            break;
        }
        case VAL_DICT: {
            int n = value_collection_length(src);
            for (int i = 0; i < n; i++) {
                const char *k = value_collection_key(src, i);
                int kl = value_collection_key_length(src, i);
                if (value_collection_key_is_bytes(src, i))
                    APPEND_ONE(value_bytes(k, kl));
                else
                    APPEND_ONE(value_string(k, kl));
            }
            break;
        }
        case VAL_RANGE: {
            int64_t len = 0;
            if (!value_range_length(src, &len) || len > INT_MAX) {
                value_free(*out);
                cp_report("Error line %d: %s() range is too large\n", line, fn);
                cp_abort();
            }
            __int128 i = src.rstart, stop = src.rstop, step = src.rstep;
            for (; step > 0 ? i < stop : i > stop; i += step)
                APPEND_ONE(value_number((int64_t)i));
            break;
        }
        default: {
            const char *got = cp_value_type_name(src);
            value_free(*out);
            cp_report("Error line %d: %s() requires an iterable value, got %s\n",
                      line, fn, got);
            cp_abort();
        }
    }
    #undef APPEND_ONE
}

static Value core_input(Value *args, int argc, int line) {
    if (argc > 1) {
        cp_report("Error line %d: input() takes at most 1 argument (prompt)\n", line);
        cp_abort();
    }
    if (argc == 1) cp_print_value_ex(args[0], line, 0);
    fflush(stdout);

    int cap = 64, len = 0, c, got = 0;
    char *buf = malloc(cap);
    while ((c = fgetc(stdin)) != EOF) {
        got = 1;
        if (c == '\n') break;
        if (len + 1 >= cap) { cap *= 2; buf = realloc(buf, cap); }
        buf[len++] = (char)c;
    }
    if (!got) { free(buf); return value_nil(); }
    if (len > 0 && buf[len - 1] == '\r') len--;
    Value v = value_string(buf, len);
    free(buf);
    return v;
}

static Value core_int(Value v, int line) {
    (void)line;
    Value out = value_nil();
    if (v.type == VAL_NUMBER || v.type == VAL_BOOL) {
        out = value_number(v.ival);
    } else if (v.type == VAL_FLOAT) {
        if (v.fval >= -9223372036854775808.0 && v.fval < 9223372036854775808.0)
            out = value_number((int64_t)v.fval);
    } else if (v.type == VAL_STRING || v.type == VAL_BYTES) {
        const char *s = v.sval;
        const char *end = v.sval + v.slen;
        while (s < end && (*s == ' ' || *s == '\t')) s++;
        int neg = 0;
        if (s < end && (*s == '-' || *s == '+')) { neg = (*s == '-'); s++; }
        const unsigned long long limit =
            neg ? 9223372036854775808ULL : 9223372036854775807ULL;
        unsigned long long acc = 0;
        int digits = 0, ok = 1;
        while (s < end && *s >= '0' && *s <= '9') {
            unsigned int digit = (unsigned int)(*s - '0');
            if (acc > (limit - digit) / 10) { ok = 0; break; }
            acc = acc * 10 + digit;
            digits++; s++;
        }
        while (s < end && (*s == ' ' || *s == '\t')) s++;
        if (ok && digits > 0 && s == end)
            out = value_number(neg
                ? (acc == 9223372036854775808ULL ? INT64_MIN : -(int64_t)acc)
                : (int64_t)acc);
    }
    return out;
}

static int ascii_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' ||
           c == '\r' || c == '\v' || c == '\f';
}

static int float_syntax(const char *s, const char *end) {
    const char *p = s;
    int digits = 0;
    if (p < end && (*p == '+' || *p == '-')) p++;
    while (p < end && *p >= '0' && *p <= '9') { p++; digits++; }
    if (p < end && *p == '.') {
        p++;
        while (p < end && *p >= '0' && *p <= '9') { p++; digits++; }
    }
    if (digits == 0) return 0;
    if (p < end && (*p == 'e' || *p == 'E')) {
        p++;
        if (p < end && (*p == '+' || *p == '-')) p++;
        int exp_digits = 0;
        while (p < end && *p >= '0' && *p <= '9') { p++; exp_digits++; }
        if (exp_digits == 0) return 0;
    }
    return p == end;
}

static Value core_float(Value v) {
    Value out = value_nil();
    if (v.type == VAL_FLOAT) {
        out = value_float(v.fval);
    } else if (v.type == VAL_NUMBER || v.type == VAL_BOOL) {
        out = value_float((double)v.ival);
    } else if (v.type == VAL_STRING || v.type == VAL_BYTES) {
        const char *s = v.sval;
        const char *end = v.sval + v.slen;
        while (s < end && ascii_space(*s)) s++;
        while (end > s && ascii_space(end[-1])) end--;
        if (s < end && float_syntax(s, end)) {
            char *after = NULL;
            double parsed = strtod(s, &after);
            if (after == end)
                out = value_float(parsed);
        }
    }
    return out;
}

static Value core_len(Value v, int line) {
    int64_t native_len = 0;
    if (mp_native_len(v, &native_len))
        return value_number(native_len);
    if (v.type == VAL_DICT) {
        Value *hook = value_dict_get(v, "__len__", 7);
        if (hook && (hook->type == VAL_FUNC || hook->type == VAL_VM_FUNC))
            return eval_call_value(*hook, NULL, 0, line);
    }
    if (v.type == VAL_INSTANCE) {
        Value hook;
        if (instance_find_method_value(v, "__len__", 7, &hook)) {
            cp_cleanup_push(cleanup_value_free, &hook);
            Value res = eval_call_value(hook, NULL, 0, line);
            cp_cleanup_pop(1);
            if (res.type != VAL_NUMBER) {
                value_free(res);
                cp_error_pos_set(line, 0);
                cp_report("Error line %d: __len__() must return a number\n", line);
                cp_abort();
            }
            return res;
        }
        const char *cls = (v.inst && v.inst->klass && v.inst->klass->name)
            ? v.inst->klass->name : "?";
        cp_report("Error line %d: instance of \"%s\" has no __len__ method\n",
                  line, cls);
        cp_abort();
    }
    if (v.type == VAL_STRING || v.type == VAL_BYTES)
        return value_number(v.slen);
    if (v.type == VAL_ARRAY || v.type == VAL_DICT ||
        v.type == VAL_TUPLE || v.type == VAL_SET)
        return value_number(value_collection_length(v));
    if (v.type == VAL_RANGE) {
        int64_t n = 0;
        if (!value_range_length(v, &n)) {
            cp_report("Error line %d: len() range is too large\n", line);
            cp_abort();
        }
        return value_number(n);
    }
    const char *got = cp_value_type_name(v);
    cp_report("Error line %d: len() requires a string, array, or dictionary "
              "(or bytes, tuple, set, range), got %s\n", line, got);
    cp_abort();
    return value_nil();
}

static Value core_bytes(Value *args, int argc, int line) {
    if (argc > 1) {
        cp_report("Error line %d: bytes() takes at most 1 argument\n", line);
        cp_abort();
    }
    if (argc == 0) return value_bytes("", 0);
    Value v = args[0];
    if (v.type == VAL_STRING || v.type == VAL_BYTES)
        return value_bytes(v.sval ? v.sval : "", v.slen);
    if (v.type == VAL_NUMBER) {
        if (v.ival < 0 || v.ival > INT_MAX - 1) {
            cp_report("Error line %d: bytes() length must be a non-negative integer\n", line);
            cp_abort();
        }
        int n = (int)v.ival;
        char *buf = n ? calloc((size_t)n, 1) : NULL;
        if (n && !buf) {
            cp_report("Error line %d: bytes() out of memory\n", line);
            cp_abort();
        }
        Value out = value_bytes(buf ? buf : "", n);
        free(buf);
        return out;
    }
    if (v.type == VAL_ARRAY || v.type == VAL_TUPLE || v.type == VAL_SET ||
        v.type == VAL_RANGE || v.type == VAL_INSTANCE) {
        Value items = value_collection(VAL_ARRAY);
        append_iter_values(v, "bytes", &items, 0, line);
        int n = value_collection_length(items);
        char *buf = n ? malloc((size_t)n) : NULL;
        if (n && !buf) {
            value_free(items);
            cp_report("Error line %d: bytes() out of memory\n", line);
            cp_abort();
        }
        for (int i = 0; i < n; i++) {
            Value *item = value_collection_at(items, i);
            if (!item || item->type != VAL_NUMBER ||
                item->ival < 0 || item->ival > 255) {
                const char *got = item ? cp_value_type_name(*item) : "nil";
                if (item && item->type == VAL_NUMBER && (item->ival < 0 || item->ival > 255))
                    got = "number outside 0..255";
                free(buf); value_free(items);
                cp_report("Error line %d: bytes() requires byte values 0..255, got %s\n",
                          line, got);
                cp_abort();
            }
            buf[i] = (char)item->ival;
        }
        Value out = value_bytes(buf ? buf : "", n);
        free(buf);
        value_free(items);
        return out;
    }
    const char *got = cp_value_type_name(v);
    cp_report("Error line %d: bytes() requires a string, bytes, number, or iterable of bytes, got %s\n",
              line, got);
    cp_abort();
    return value_nil();
}

static Value core_tuple(Value *args, int argc, int line) {
    if (argc > 1) {
        cp_report("Error line %d: tuple() takes at most 1 argument\n", line);
        cp_abort();
    }
    Value out = value_collection(VAL_TUPLE);
    if (argc == 1) append_iter_values(args[0], "tuple", &out, 0, line);
    return out;
}

static Value core_set(Value *args, int argc, int line) {
    if (argc > 1) {
        cp_report("Error line %d: set() takes at most 1 argument\n", line);
        cp_abort();
    }
    Value out = value_collection(VAL_SET);
    if (argc == 1) append_iter_values(args[0], "set", &out, 1, line);
    return out;
}

static Value core_range(Value *args, int argc, int line) {
    if (argc < 1 || argc > 3) {
        cp_report("Error line %d: range() takes 1 to 3 arguments (stop | start, stop | start, step)\n",
                  line);
        cp_abort();
    }
    int64_t vals[3] = {0, 0, 1};
    for (int i = 0; i < argc; i++) {
        if (args[i].type != VAL_NUMBER) {
            const char *got = cp_value_type_name(args[i]);
            cp_report("Error line %d: range() argument %d must be a number, got %s\n",
                      line, i + 1, got);
            cp_abort();
        }
        vals[i] = args[i].ival;
    }
    int64_t start = 0, stop = 0, step = 1;
    if (argc == 1) stop = vals[0];
    else if (argc == 2) { start = vals[0]; stop = vals[1]; }
    else { start = vals[0]; stop = vals[1]; step = vals[2]; }
    if (step == 0) {
        cp_report("Error line %d: range() step cannot be 0\n", line);
        cp_abort();
    }
    return value_range(start, stop, step);
}

static Value core_set_add(Value *args, int argc, const char *name, int line) {
    bi_need_args(name, 2, argc, line);
    Value s = args[0];
    if (s.type != VAL_SET) {
        const char *got = cp_value_type_name(s);
        cp_report("Error line %d: %s() requires a set as first argument, got %s\n",
                  line, name, got);
        cp_abort();
    }
    Value v = args[1];
    if (!value_hashable_ex(v, line, 0)) {
        const char *got = cp_value_type_name(v);
        cp_report("Error line %d: %s() element must be hashable, got %s\n",
                  line, name, got);
        cp_abort();
    }
    int r = value_set_add_unchecked_ex(&s, value_copy(v), line, 0);
    if (r < 0) {
        cp_report("Error line %d: %s() cannot add element\n", line, name);
        cp_abort();
    }
    return value_nil();
}

static Value core_set_remove(Value *args, int argc, const char *name, int line) {
    bi_need_args(name, 2, argc, line);
    Value s = args[0];
    if (s.type != VAL_SET) {
        const char *got = cp_value_type_name(s);
        cp_report("Error line %d: %s() requires a set as first argument, got %s\n",
                  line, name, got);
        cp_abort();
    }
    Value v = args[1];
    int removed = value_set_contains_ex(s, v, line, 0)
        ? value_set_remove_ex(s, v, line, 0) : 0;
    if (!removed) {
        cp_report("Error line %d: %s(): value not found in set\n", line, name);
        cp_abort();
    }
    return value_nil();
}

static Value core_set_discard(Value *args, int argc, const char *name, int line) {
    bi_need_args(name, 2, argc, line);
    Value s = args[0];
    if (s.type != VAL_SET) {
        const char *got = cp_value_type_name(s);
        cp_report("Error line %d: %s() requires a set as first argument, got %s\n",
                  line, name, got);
        cp_abort();
    }
    if (value_set_contains_ex(s, args[1], line, 0))
        value_set_remove_ex(s, args[1], line, 0);
    return value_nil();
}

static Value core_contains(Value *args, int argc, int line) {
    bi_need_args("contains", 2, argc, line);
    return value_bool(membership_check(args[0], args[1], line));
}

static Value core_substr(Value *args, int argc, int line) {
    bi_need_args("substr", 3, argc, line);
    Value s = args[0], a = args[1], c = args[2];
    if ((s.type != VAL_STRING && s.type != VAL_BYTES) ||
        a.type != VAL_NUMBER || c.type != VAL_NUMBER) {
        const char *st = cp_value_type_name(s), *at = cp_value_type_name(a), *ct = cp_value_type_name(c);
        cp_report("Error line %d: substr() requires (string/bytes, number, number), got (%s, %s, %s)\n",
                  line, st, at, ct);
        cp_abort();
    }
    int len = s.slen;
    int start = a.ival < 0 ? 0 : (a.ival > len ? len : (int)a.ival);
    int64_t count = c.ival < 0 ? 0 : c.ival;
    if (count > len - start) count = len - start;
    return s.type == VAL_BYTES
        ? value_bytes(s.sval ? s.sval + start : "", (int)count)
        : value_string(s.sval ? s.sval + start : "", (int)count);
}

static Value core_push(Value *args, int argc, int line) {
    bi_need_args("push", 2, argc, line);
    Value arr = args[0];
    if (arr.type == VAL_DICT) {
        Value *hook = value_dict_get(arr, "__push__", 8);
        if (hook && (hook->type == VAL_FUNC || hook->type == VAL_VM_FUNC)) {
            Value a1 = args[1];
            Value res = eval_call_value(*hook, &a1, 1, line);
            value_free(res);
            return value_nil();
        }
    }
    if (arr.type != VAL_ARRAY) {
        const char *got = cp_value_type_name(arr);
        cp_report("Error line %d: push() requires an array as first argument, got %s\n",
                  line, got);
        cp_abort();
    }
    value_array_push(&arr, value_copy(args[1]));
    return value_nil();
}

static Value core_keys(Value *args, int argc, int line) {
    bi_need_args("keys", 1, argc, line);
    Value d = args[0];
    if (d.type != VAL_DICT) {
        const char *got = cp_value_type_name(d);
        cp_report("Error line %d: keys() requires a dictionary, got %s\n", line, got);
        cp_abort();
    }
    int n = value_collection_length(d);
    Value out = value_collection(VAL_ARRAY);
    for (int i = 0; i < n; i++) {
        const char *k = value_collection_key(d, i);
        int kl = value_collection_key_length(d, i);
        if (value_collection_key_is_bytes(d, i))
            value_array_push(&out, value_bytes(k, kl));
        else
            value_array_push(&out, value_string(k, kl));
    }
    return out;
}

static Value core_chr(Value *args, int argc, int line) {
    bi_need_args("chr", 1, argc, line);
    Value v = args[0];
    if (v.type != VAL_NUMBER) {
        const char *got = cp_value_type_name(v);
        cp_report("Error line %d: chr() requires a number byte, got %s\n", line, got);
        cp_abort();
    }
    int64_t c = v.ival;
    if (c < 0 || c > 255) {
        cp_report("Error line %d: chr() requires a byte between 0 and 255, got %" PRId64 "\n",
                  line, c);
        cp_abort();
    }
    char buf[2] = { (char)c, '\0' };
    return value_string(buf, 1);
}

static Value core_ord(Value *args, int argc, int line) {
    bi_need_args("ord", 1, argc, line);
    Value v = args[0];
    if ((v.type == VAL_STRING || v.type == VAL_BYTES) && v.slen > 0)
        return value_number((unsigned char)v.sval[0]);
    return value_nil();
}

static int value_is_property_callable(Value v) {
    return v.type == VAL_FUNC || v.type == VAL_VM_FUNC ||
           v.type == VAL_BOUND_METHOD;
}

static Value core_property(Value *args, int argc, int line) {
    if (argc < 1 || argc > 2) {
        cp_report("Error line %d: property() requires 1 or 2 arguments (getter [, setter])\n",
                  line);
        cp_abort();
    }
    if (!value_is_property_callable(args[0])) {
        const char *got = cp_value_type_name(args[0]);
        cp_report("Error line %d: property() requires a callable getter, got %s\n",
                  line, got);
        cp_abort();
    }
    if (argc == 2 && !value_is_property_callable(args[1])) {
        const char *got = cp_value_type_name(args[1]);
        cp_report("Error line %d: property() requires a callable setter, got %s\n",
                  line, got);
        cp_abort();
    }
    PropertyObj *prop = cp_property_new(value_copy(args[0]),
                                       argc == 2 ? value_copy(args[1]) : value_nil());
    Value out = value_property(prop);
    cp_property_release(prop);
    return out;
}

static Value core_isinstance(Value *args, int argc, int line) {
    bi_need_args("isinstance", 2, argc, line);
    if (args[1].type != VAL_CLASS || !args[1].klass) {
        const char *got = cp_value_type_name(args[1]);
        cp_report("Error line %d: isinstance() second argument must be a class, got %s\n",
                  line, got);
        cp_abort();
    }
    if (args[0].type != VAL_INSTANCE || !args[0].inst || !args[0].inst->klass)
        return value_bool(0);
    for (ClassObj *cur = args[0].inst->klass; cur; cur = cur->parent)
        if (cur == args[1].klass) return value_bool(1);
    return value_bool(0);
}

static Value core_classof(Value *args, int argc, int line) {
    bi_need_args("classof", 1, argc, line);
    if (args[0].type == VAL_INSTANCE && args[0].inst && args[0].inst->klass)
        return value_class(args[0].inst->klass);
    if (args[0].type == VAL_CLASS && args[0].klass)
        return value_class(args[0].klass);
    return value_nil();
}

Value cp_builtin_core(int id, Value *args, int argc, int line) {
    switch (id) {
        case CP_BI_PRINT:
            for (int i = 0; i < argc; i++) {
                if (i > 0) printf(" ");
                cp_print_value_ex(args[i], line, 0);
            }
            printf("\n");
            return value_nil();
        case CP_BI_INPUT:  return core_input(args, argc, line);
        case CP_BI_INT:
            bi_need_args("int", 1, argc, line);
            return core_int(args[0], line);
        case CP_BI_FLOAT:
            bi_need_args("float", 1, argc, line);
            return core_float(args[0]);
        case CP_BI_STR: {
            bi_need_args("str", 1, argc, line);
            int len = 0;
            char *t = cp_value_to_text_ex(args[0], line, 0, &len);
            Value out = value_string(t, len);
            free(t);
            return out;
        }
        case CP_BI_TYPE: {
            bi_need_args("type", 1, argc, line);
            const char *name = cp_value_type_name(args[0]);
            return value_string(name, (int)strlen(name));
        }
        case CP_BI_LEN:
            bi_need_args("len", 1, argc, line);
            return core_len(args[0], line);
        case CP_BI_ARGC:
            bi_need_args("argc", 0, argc, line);
            return value_number(g_argc);
        case CP_BI_ARG: {
            bi_need_args("arg", 1, argc, line);
            Value a = args[0];
            if (a.type != VAL_NUMBER) {
                const char *got = cp_value_type_name(a);
                cp_report("Error line %d: arg() requires a number index, got %s\n", line, got);
                cp_abort();
            }
            if (a.ival < 0 || a.ival >= g_argc) return value_nil();
            return value_string(g_argv[a.ival], (int)strlen(g_argv[a.ival]));
        }
        case CP_BI_SUBSTR: return core_substr(args, argc, line);
        case CP_BI_PUSH:   return core_push(args, argc, line);
        case CP_BI_KEYS:   return core_keys(args, argc, line);
        case CP_BI_CHR:    return core_chr(args, argc, line);
        case CP_BI_ORD:    return core_ord(args, argc, line);
        case CP_BI_SPAWN:
            cp_report("Error line %d: spawn() is not supported in bytecode VM\n", line);
            cp_abort();
            return value_nil();
        case CP_BI_EXIT: {
            int64_t code = 0;
            if (argc > 1) {
                cp_report("Error line %d: exit() takes at most 1 argument (status code)\n", line);
                cp_abort();
            }
            if (argc == 1) {
                Value v = args[0];
                if (v.type != VAL_NUMBER) {
                    const char *got = cp_value_type_name(v);
                    cp_report("Error line %d: exit() requires a number status code, got %s\n",
                              line, got);
                    cp_abort();
                }
                code = v.ival;
                if (code < 0 || code > 255) {
                    cp_report("Error line %d: exit() status code must be between 0 and 255\n", line);
                    cp_abort();
                }
            }
            cp_exit_request((int)code);
            return value_nil();
        }
        case CP_BI_ERROR:
            bi_need_args("error", 1, argc, line);
            if (args[0].type != VAL_STRING) {
                const char *got = cp_value_type_name(args[0]);
                cp_report("Error line %d: error() requires a string message, got %s\n",
                          line, got);
                cp_abort();
            }
            cp_report("Error line %d: %.*s\n", line,
                      args[0].slen, args[0].sval ? args[0].sval : "");
            cp_abort();
            return value_nil();
        case CP_BI_BYTES:  return core_bytes(args, argc, line);
        case CP_BI_TUPLE:  return core_tuple(args, argc, line);
        case CP_BI_SET:    return core_set(args, argc, line);
        case CP_BI_RANGE:  return core_range(args, argc, line);
        case CP_BI_ADD:
        case CP_BI_SET_ADD: return core_set_add(args, argc, "add", line);
        case CP_BI_REMOVE:
        case CP_BI_SET_REMOVE: return core_set_remove(args, argc, "remove", line);
        case CP_BI_DISCARD:
        case CP_BI_SET_DISCARD: return core_set_discard(args, argc, "discard", line);
        case CP_BI_CONTAINS:
        case CP_BI_SET_CONTAINS: return core_contains(args, argc, line);
        case CP_BI_PROPERTY:
            return core_property(args, argc, line);
        case CP_BI_ISINSTANCE:
            return core_isinstance(args, argc, line);
        case CP_BI_CLASSOF:
            return core_classof(args, argc, line);
        case CP_BI_RAW_SETATTR: {
            bi_need_args("raw_setattr", 3, argc, line);
            Value obj = args[0], name = args[1];
            if (obj.type != VAL_INSTANCE || !obj.inst) {
                const char *got = cp_value_type_name(obj);
                cp_report("Error line %d: raw_setattr() requires an instance as first argument, got %s\n",
                          line, got);
                cp_abort();
            }
            if (name.type != VAL_STRING && name.type != VAL_BYTES) {
                const char *got = cp_value_type_name(name);
                cp_report("Error line %d: raw_setattr() requires a string member name, got %s\n",
                          line, got);
                cp_abort();
            }
            cp_instance_set_field_copy(obj.inst, name.sval ? name.sval : "",
                                       name.slen, args[2]);
            return value_nil();
        }
        default:
            cp_report("Error line %d: unknown builtin function\n", line);
            cp_abort();
    }
    return value_nil();
}

static Value builtin_spawn(Node *call, Env *env) {
    if (call->arg_count < 1) {
        cp_report("Error line %d: spawn() requires a function\n", call->line);
        cp_abort();
    }
    Value fn = eval_expr(call->args[0], env);
    if (fn.type == VAL_BUILTIN) {
        value_free(fn);
        cp_report("Error line %d: spawn() cannot spawn a builtin function\n",
                  call->line);
        cp_abort();
    }
    if (fn.type != VAL_FUNC && fn.type != VAL_VM_FUNC &&
        fn.type != VAL_BOUND_METHOD) {
        const char *got = cp_value_type_name(fn);
        value_free(fn);
        cp_report("Error line %d: spawn() requires a function, got %s\n",
                  call->line, got);
        cp_abort();
    }
    if (fn.type == VAL_VM_FUNC || fn.type == VAL_BOUND_METHOD) {
        /* jalur VM/bound method: jalankan target via eval_call_value yang
         * mendukung VM, class, dan bound method. */
        int nargs = call->arg_count - 1;
        Value *args = nargs > 0 ? malloc(sizeof(Value) * (size_t)nargs) : NULL;
        for (int i = 0; i < nargs; i++) args[i] = eval_expr(call->args[i + 1], env);
        Value fn_copy = value_copy(fn);
        value_free(fn);
        int id = cp_co_spawn(fn_copy, args, nargs);
        if (id < 0) {
            cp_report("Error line %d: could not create async task\n", call->line);
            cp_abort();
        }
        return value_task(id);
    }
    return spawn_function_call(fn, call->args + 1, NULL, NULL,
                               call->arg_count - 1, env, call->line);
}

typedef struct {
    int kind;            /* 1 = attr, 2 = method */
    AttrEntry *attr;
    MethodEntry *method;
    ClassObj *owner;
} MemberLookup;

static int class_lookup_member(ClassObj *start, const char *name, int name_len,
                               MemberLookup *out) {
    for (ClassObj *cur = start; cur; cur = cur->parent) {
        AttrEntry *a = cp_class_find_own_attr(cur, name, name_len);
        if (a) {
            out->kind = 1;
            out->attr = a;
            out->method = NULL;
            out->owner = cur;
            return 1;
        }
        MethodEntry *m = cp_class_find_own_method(cur, name, name_len);
        if (m) {
            out->kind = 2;
            out->attr = NULL;
            out->method = m;
            out->owner = cur;
            return 1;
        }
    }
    return 0;
}

static int property_callable(Value v) {
    return v.type == VAL_FUNC || v.type == VAL_VM_FUNC ||
           v.type == VAL_BOUND_METHOD;
}

static Value invoke_property_getter(Value self, PropertyObj *prop,
                                    const char *clsname,
                                    const char *name, int name_len,
                                    int line, int col) {
    cp_error_pos_set(line, col);
    if (!prop) {
        cp_report("Error line %d: invalid property '%.*s' on \"%s\"\n",
                  line, name_len, name, clsname ? clsname : "?");
        cp_abort();
    }
    if (!property_callable(prop->getter)) {
        const char *got = cp_value_type_name(prop->getter);
        cp_report("Error line %d: property '%.*s' on \"%s\" has no callable getter (got %s)\n",
                  line, name_len, name, clsname ? clsname : "?", got);
        cp_abort();
    }
    Value args[1] = { self };
    return eval_call_value(prop->getter, args, 1, line);
}

static void invoke_property_setter(Value self, PropertyObj *prop,
                                   Value value, const char *clsname,
                                   const char *name, int name_len,
                                   int line, int col) {
    cp_error_pos_set(line, col);
    if (!prop || prop->setter.type == VAL_NIL) {
        cp_report("Error line %d: property '%.*s' on instance of \"%s\" has no setter\n",
                  line, name_len, name, clsname ? clsname : "?");
        cp_abort();
    }
    if (!property_callable(prop->setter)) {
        const char *got = cp_value_type_name(prop->setter);
        cp_report("Error line %d: property '%.*s' on \"%s\" has no callable setter (got %s)\n",
                  line, name_len, name, clsname ? clsname : "?", got);
        cp_abort();
    }
    Value args[2] = { self, value };
    Value res = eval_call_value(prop->setter, args, 2, line);
    value_free(res);
}

/* ambil anggota `o.nama` dari nilai modul/dictionary/native */
Value cp_member_get(Value o, const char *name, int name_len, int line, int col) {
    cp_error_pos_set(line, col);
    {
        Value out = value_nil();
        int found = 0;
        if (mp_native_member_get(o, name, name_len, &out, &found)) {
            if (found) return out;
            value_free(out);
        }
    }
    if (o.type == VAL_INSTANCE) {
        Instance *inst = o.inst;
        if (!inst || !inst->klass) {
            cp_report("Error line %d: invalid instance\n", line);
            cp_abort();
        }
        Value *field = cp_instance_get_field(inst, name, name_len);
        if (field) return value_copy(*field);
        MemberLookup lk;
        if (class_lookup_member(inst->klass, name, name_len, &lk)) {
            const char *cname = inst->klass->name ? inst->klass->name : "?";
            if (lk.kind == 1) {
                if (lk.attr->value.type == VAL_PROPERTY) {
                    if (!lk.attr->value.prop) {
                        cp_report("Error line %d: invalid property '%.*s' on \"%s\"\n",
                                  line, name_len, name, cname);
                        cp_abort();
                    }
                    return invoke_property_getter(o, lk.attr->value.prop,
                                                  cname, name, name_len,
                                                  line, col);
                }
                return value_copy(lk.attr->value);
            }
            if (lk.method->is_static)
                return value_copy(lk.method->fn);
            return make_bound_method_value(lk.method->fn, o, lk.owner, 0,
                                           name, name_len);
        }
        Value getattr_hook;
        if (instance_find_method_value(o, "__getattr__", 11, &getattr_hook)) {
            cp_cleanup_push(cleanup_value_free, &getattr_hook);
            Value key = value_string(name, name_len);
            cp_cleanup_push(cleanup_value_free, &key);
            Value args[1] = { key };
            Value res = eval_call_value(getattr_hook, args, 1, line);
            cp_cleanup_pop(1);
            cp_cleanup_pop(1);
            return res;
        }
        cp_report("Error line %d: instance of \"%s\" has no member \"%.*s\"\n",
                  line, inst->klass->name ? inst->klass->name : "?", name_len, name);
        cp_abort();
    }
    if (o.type == VAL_CLASS) {
        ClassObj *klass = o.klass;
        if (!klass) {
            cp_report("Error line %d: invalid class\n", line);
            cp_abort();
        }
        MemberLookup lk;
        if (class_lookup_member(klass, name, name_len, &lk)) {
            const char *cname = klass->name ? klass->name : "?";
            if (lk.kind == 1) {
                if (lk.attr->value.type == VAL_PROPERTY) {
                    if (!lk.attr->value.prop) {
                        cp_report("Error line %d: invalid property '%.*s' on \"%s\"\n",
                                  line, name_len, name, cname);
                        cp_abort();
                    }
                    return value_property(lk.attr->value.prop);
                }
                return value_copy(lk.attr->value);
            }
            if (lk.method->is_static)
                return value_copy(lk.method->fn);
            return make_bound_method_value(lk.method->fn, value_nil(),
                                           lk.owner, 1, name, name_len);
        }
        cp_report("Error line %d: class \"%s\" has no member \"%.*s\"\n",
                  line, klass->name ? klass->name : "?", name_len, name);
        cp_abort();
    }
    if (o.type == VAL_DICT) {
        Value *v = value_dict_get(o, name, name_len);
        if (v) return value_copy(*v);
        Value *hook = value_dict_get(o, "__getattr__", 11);
        if (hook && (hook->type == VAL_FUNC || hook->type == VAL_VM_FUNC)) {
            Value key = value_string(name, name_len);
            cp_cleanup_push(cleanup_value_free, &key);
            Value args[1] = { key };
            Value res = eval_call_value(*hook, args, 1, line);
            cp_cleanup_pop(1);
            return res;
        }
        return value_nil();
    }
    if (o.type != VAL_MODULE) {
        cp_report("Error line %d: '.%.*s' can only be used on a module\n",
                  line, name_len, name);
        cp_abort();
    }
    Value *v = env_get_local(o.env, name, name_len);
    if (!v) {
        cp_report("Error line %d: module has no member '%.*s'\n",
                  line, name_len, name);
        cp_abort();
    }
    if (!env_is_exported(o.env, name, name_len)) {
        cp_report("Error line %d: module does not export member '%.*s'\n",
                  line, name_len, name);
        cp_abort();
    }
    return value_copy(*v);
}

void cp_member_set(Value obj, const char *name, int name_len, Value rhs,
                   int line, int col) {
    cp_error_pos_set(line, col);
    {
        int found = 0;
        if (mp_native_member_set(obj, name, name_len, rhs, &found)) return;
        if (found) {
            cp_report("Error line %d: cannot assign '.%.*s' on this native object\n",
                      line, name_len, name);
            cp_abort();
        }
    }
    if (obj.type == VAL_INSTANCE) {
        Value setattr_hook;
        if (instance_find_method_value(obj, "__setattr__", 11, &setattr_hook)) {
            cp_cleanup_push(cleanup_value_free, &setattr_hook);
            Value key = value_string(name, name_len);
            cp_cleanup_push(cleanup_value_free, &key);
            Value args[2] = { key, rhs };
            Value res = eval_call_value(setattr_hook, args, 2, line);
            value_free(res);
            cp_cleanup_pop(1);
            cp_cleanup_pop(1);
            return;
        }
        if (!obj.inst) {
            cp_report("Error line %d: invalid instance\n", line);
            cp_abort();
        }
        MemberLookup lk;
        if (obj.inst->klass &&
            class_lookup_member(obj.inst->klass, name, name_len, &lk) &&
            lk.kind == 1 && lk.attr->value.type == VAL_PROPERTY) {
            const char *cname = obj.inst->klass->name ? obj.inst->klass->name : "?";
            invoke_property_setter(obj, lk.attr->value.prop, rhs, cname,
                                   name, name_len, line, col);
            return;
        }
        cp_instance_set_field_copy(obj.inst, name, name_len, rhs);
        return;
    }
    if (obj.type == VAL_CLASS) {
        ClassObj *klass = obj.klass;
        if (!klass) {
            cp_report("Error line %d: invalid class\n", line);
            cp_abort();
        }
        cp_class_set_attr(klass, name, name_len, value_copy(rhs));
        return;
    }
    if (obj.type == VAL_DICT) {
        Value *hook = value_dict_get(obj, "__setattr__", 11);
        if (hook && (hook->type == VAL_FUNC || hook->type == VAL_VM_FUNC)) {
            Value key = value_string(name, name_len);
            cp_cleanup_push(cleanup_value_free, &key);
            Value args[2] = { key, rhs };
            Value res = eval_call_value(*hook, args, 2, line);
            value_free(res);
            cp_cleanup_pop(1);
            return;
        }
        value_dict_set(&obj, name, name_len, value_copy(rhs));
        return;
    }
    if (obj.type == VAL_MODULE) {
        if (!env_is_exported(obj.env, name, name_len)) {
            cp_report("Error line %d: module does not export member '%.*s'\n",
                      line, name_len, name);
            cp_abort();
        }
        env_define(obj.env, name, name_len, value_copy(rhs));
        return;
    }
    const char *ot = cp_value_type_name(obj);
    cp_report("Error line %d: member assignment '.%.*s' requires a dictionary or module, got %s\n",
              line, name_len, name, ot);
    cp_abort();
}

Value cp_index_get(Value obj, Value key, int line, int col) {
    cp_error_pos_set(line, col);
    Value out = value_nil();
    if (mp_native_index_get(obj, key, &out)) return out;
    if (obj.type == VAL_INSTANCE) {
        Value hook;
        if (!instance_find_method_value(obj, "__getindex__", 12, &hook)) {
            const char *cls = (obj.inst && obj.inst->klass && obj.inst->klass->name)
                ? obj.inst->klass->name : "?";
            cp_report("Error line %d: instance of \"%s\" has no __getindex__ method\n",
                      line, cls);
            cp_abort();
        }
        cp_cleanup_push(cleanup_value_free, &hook);
        Value args[1] = { key };
        out = eval_call_value(hook, args, 1, line);
        cp_cleanup_pop(1);
        return out;
    }
    if (obj.type == VAL_ARRAY && key.type == VAL_NUMBER) {
        int64_t i = key.ival;
        int64_t len = value_collection_length(obj);
        if (i < 0) i += len;
        Value *v = (i >= 0 && i < len && i <= INT_MAX)
            ? value_collection_at(obj, (int)i) : NULL;
        if (v) out = value_copy(*v);
    } else if (obj.type == VAL_TUPLE && key.type == VAL_NUMBER) {
        int64_t i = key.ival;
        int64_t len = value_collection_length(obj);
        if (i < 0) i += len;
        Value *v = (i >= 0 && i < len && i <= INT_MAX)
            ? value_collection_at(obj, (int)i) : NULL;
        if (v) out = value_copy(*v);
    } else if (obj.type == VAL_BYTES && key.type == VAL_NUMBER) {
        int64_t i = key.ival;
        if (i < 0) i += obj.slen;
        if (i >= 0 && i < obj.slen)
            out = value_number((unsigned char)obj.sval[i]);
    } else if (obj.type == VAL_RANGE && key.type == VAL_NUMBER) {
        int64_t len = 0;
        if (!value_range_length(obj, &len)) {
            cp_report("Error line %d: range is too large to index\n", line);
            cp_abort();
        }
        int64_t idx = key.ival;
        if (idx < 0) idx += len;
        if (idx >= 0 && idx < len) {
            __int128 val = (__int128)obj.rstart + (__int128)idx * obj.rstep;
            out = value_number((int64_t)val);
        }
    } else if (obj.type == VAL_DICT) {
        Value *hook = value_dict_get(obj, "__getindex__", 12);
        if (hook && (hook->type == VAL_FUNC || hook->type == VAL_VM_FUNC)) {
            Value args[1] = { key };
            out = eval_call_value(*hook, args, 1, line);
        } else if (key.type == VAL_STRING) {
            Value *v = value_dict_get(obj, key.sval, key.slen);
            if (v) out = value_copy(*v);
        } else if (key.type == VAL_BYTES) {
            Value *v = value_dict_get_bytes(obj, key.sval, key.slen);
            if (v) out = value_copy(*v);
        } else {
            const char *ot = cp_value_type_name(obj), *kt = cp_value_type_name(key);
            cp_report("Error line %d: index requires array[number] or dictionary[string] "
                      "(also tuple/bytes/range[number], dictionary[bytes]), got %s[%s]\n",
                      line, ot, kt);
            cp_abort();
        }
    } else {
        const char *ot = cp_value_type_name(obj), *kt = cp_value_type_name(key);
        cp_report("Error line %d: index requires array[number] or dictionary[string] "
                  "(also tuple/bytes/range[number], dictionary[bytes]), got %s[%s]\n",
                  line, ot, kt);
        cp_abort();
    }
    return out;
}

void cp_index_set(Value obj, Value key, Value rhs, int line, int col) {
    cp_error_pos_set(line, col);
    if (mp_native_index_set(obj, key, rhs)) return;
    if (obj.type == VAL_INSTANCE) {
        Value hook;
        if (!instance_find_method_value(obj, "__setindex__", 12, &hook)) {
            const char *cls = (obj.inst && obj.inst->klass && obj.inst->klass->name)
                ? obj.inst->klass->name : "?";
            cp_report("Error line %d: instance of \"%s\" has no __setindex__ method\n",
                      line, cls);
            cp_abort();
        }
        cp_cleanup_push(cleanup_value_free, &hook);
        Value args[2] = { key, rhs };
        Value res = eval_call_value(hook, args, 2, line);
        value_free(res);
        cp_cleanup_pop(1);
        return;
    }
    if (obj.type == VAL_BYTES || obj.type == VAL_TUPLE || obj.type == VAL_RANGE) {
        const char *ot = cp_value_type_name(obj);
        cp_report("Error line %d: cannot assign to %s (immutable)\n", line, ot);
        cp_abort();
    }
    int ok = 0;
    if (obj.type == VAL_ARRAY && key.type == VAL_NUMBER) {
        int64_t i = key.ival;
        int64_t len = value_collection_length(obj);
        if (i < 0) i += len;
        ok = i >= 0 && i < len && i <= INT_MAX &&
             value_array_set(obj, (int)i, value_copy(rhs));
    } else if (obj.type == VAL_DICT) {
        Value *hook = value_dict_get(obj, "__setindex__", 12);
        if (hook && (hook->type == VAL_FUNC || hook->type == VAL_VM_FUNC)) {
            Value args[2] = { key, rhs };
            Value res = eval_call_value(*hook, args, 2, line);
            value_free(res);
            return;
        }
        if (key.type != VAL_STRING && key.type != VAL_BYTES) {
            const char *ot = cp_value_type_name(obj), *kt = cp_value_type_name(key);
            cp_report("Error line %d: assignment requires array[number] or dictionary[string] "
                      "(also dictionary[bytes]), got %s[%s]\n", line, ot, kt);
            cp_abort();
        }
        if (key.type == VAL_BYTES)
            value_dict_set_bytes(&obj, key.sval, key.slen, value_copy(rhs));
        else
            value_dict_set(&obj, key.sval, key.slen, value_copy(rhs));
        ok = 1;
    } else {
        const char *ot = cp_value_type_name(obj), *kt = cp_value_type_name(key);
        cp_report("Error line %d: assignment requires array[number] or dictionary[string] "
                  "(also dictionary[bytes]), got %s[%s]\n", line, ot, kt);
        cp_abort();
    }
    if (!ok) {
        cp_report("Error line %d: array index is out of range\n", line);
        cp_abort();
    }
}

static Value member_of(Node *n, Value o) {
    return cp_member_get(o, n->name, n->name_len, n->line, n->col);
}

static Value index_of(Node *n, Env *env) {
    Value obj = eval_expr(n->left, env);
    cp_cleanup_push(cleanup_value_free, &obj);
    Value key = eval_expr(n->right, env);
    cp_cleanup_push(cleanup_value_free, &key);
    Value out = cp_index_get(obj, key, n->line, n->col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    return out;
}

static int assign_index(Node *n, Env *env) {
    Value obj = eval_expr(n->left->left, env);
    cp_cleanup_push(cleanup_value_free, &obj);
    Value key;
    if (n->left->type == NODE_INDEX) key = eval_expr(n->left->right, env);
    else key = value_string(n->left->name, n->left->name_len);
    cp_cleanup_push(cleanup_value_free, &key);
    Value rhs = eval_expr(n->value, env);
    cp_cleanup_push(cleanup_value_free, &rhs);
    cp_index_set(obj, key, rhs, n->line, n->col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    return SIG_NONE;
}

/* Member assignment: tulis ke dict (dengan hook opsional "__setattr__")
 * atau ke Env modul melalui pointer modul. */
static int assign_member(Node *n, Env *env) {
    Node *m = n->left;
    Value obj = eval_expr(m->left, env);
    cp_cleanup_push(cleanup_value_free, &obj);
    Value rhs = eval_expr(n->value, env);
    cp_cleanup_push(cleanup_value_free, &rhs);
    cp_member_set(obj, m->name, m->name_len, rhs, n->line, n->col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    return SIG_NONE;
}

/* Assignment majemuk (x += e, a[i] *= e, d.k -= e): target dibaca satu kali,
 * lalu hasilnya diterapkan dengan operator dasar yang sama seperti biner
 * biasa (termasuk overflow/string +=) dan ditulis kembali satu kali. */
static int assign_compound(Node *n, Env *env) {
    if (!n->left) {
        Value *slot = env_get(env, n->name, n->name_len);
        Value cur;
        if (slot) {
            cur = value_copy(*slot);
        } else {
            int bid = cp_builtin_id_for_name(n->name, n->name_len);
            if (bid < 0) {
                cp_report("Error line %d: variable '%.*s' is not defined (use let first)\n",
                          n->line, n->name_len, n->name);
                cp_abort();
            }
            cur = value_builtin(bid);
        }
        cp_cleanup_push(cleanup_value_free, &cur);
        Value rhs = eval_expr(n->value, env);
        cp_cleanup_push(cleanup_value_free, &rhs);
        Value out = cp_binary_apply(n->op, cur, rhs, n->line, n->col);
        int ok = env_assign(env, n->name, n->name_len, out);
        if (!ok) {
            value_free(out);
            cp_report("Error line %d: variable '%.*s' is not defined (use let first)\n",
                      n->line, n->name_len, n->name);
            cp_abort();
        }
        cp_cleanup_pop(1);
        cp_cleanup_pop(1);
        return SIG_NONE;
    }

    Value obj = eval_expr(n->left->left, env);
    cp_cleanup_push(cleanup_value_free, &obj);
    Value key;
    if (n->left->type == NODE_INDEX) key = eval_expr(n->left->right, env);
    else key = value_string(n->left->name, n->left->name_len);
    cp_cleanup_push(cleanup_value_free, &key);

    int member_obj = n->left->type == NODE_MEMBER &&
                     (obj.type == VAL_INSTANCE || obj.type == VAL_CLASS);
    Value cur = member_obj
        ? cp_member_get(obj, n->left->name, n->left->name_len,
                        n->line, n->col)
        : cp_compound_get(obj, key, n->line, n->col);
    cp_cleanup_push(cleanup_value_free, &cur);
    Value rhs = eval_expr(n->value, env);
    cp_cleanup_push(cleanup_value_free, &rhs);
    Value out = cp_binary_apply(n->op, cur, rhs, n->line, n->col);
    cp_cleanup_push(cleanup_value_free, &out);
    if (member_obj)
        cp_member_set(obj, n->left->name, n->left->name_len, out,
                      n->line, n->col);
    else
        cp_compound_set(obj, key, out, n->line, n->col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    return SIG_NONE;
}

/* Fase baca/tulis compound assignment. Posisi caret tidak direset di sini:
 * AST mempertahankan posisi node terakhir yang dievaluasi sebelum error,
 * sedangkan VM menyetel posisi instruksi sebelum memanggil helper. */
static int dict_both_index_hooks(Value obj, Value **get_out, Value **set_out) {
    if (obj.type != VAL_DICT) return 0;
    Value *gethook = value_dict_get(obj, "__getindex__", 12);
    Value *sethook = value_dict_get(obj, "__setindex__", 12);
    if (gethook && (gethook->type == VAL_FUNC || gethook->type == VAL_VM_FUNC) &&
        sethook && (sethook->type == VAL_FUNC || sethook->type == VAL_VM_FUNC)) {
        if (get_out) *get_out = gethook;
        if (set_out) *set_out = sethook;
        return 1;
    }
    return 0;
}

Value cp_compound_get(Value obj, Value key, int line, int col) {
    (void)col;
    if (mp_native_is_indexable(obj)) {
        Value cur = value_nil();
        if (!mp_native_index_get(obj, key, &cur))
            cur = value_nil();
        return cur;
    }
    if (obj.type == VAL_INSTANCE) {
        Value hook;
        if (!instance_find_method_value(obj, "__getindex__", 12, &hook)) {
            const char *cls = (obj.inst && obj.inst->klass && obj.inst->klass->name)
                ? obj.inst->klass->name : "?";
            cp_report("Error line %d: instance of \"%s\" has no __getindex__ method\n",
                      line, cls);
            cp_abort();
        }
        cp_cleanup_push(cleanup_value_free, &hook);
        Value gargs[1] = { key };
        Value cur = eval_call_value(hook, gargs, 1, line);
        cp_cleanup_pop(1);
        return cur;
    }
    if (obj.type == VAL_BYTES || obj.type == VAL_TUPLE || obj.type == VAL_RANGE) {
        const char *ot = cp_value_type_name(obj);
        cp_report("Error line %d: cannot assign to %s (immutable)\n", line, ot);
        cp_abort();
    }
    Value *gethook = NULL;
    if (dict_both_index_hooks(obj, &gethook, NULL)) {
        Value gargs[1] = { key };
        return eval_call_value(*gethook, gargs, 1, line);
    }
    int is_array = obj.type == VAL_ARRAY && key.type == VAL_NUMBER;
    int is_dict = obj.type == VAL_DICT &&
                  (key.type == VAL_STRING || key.type == VAL_BYTES);
    if (!is_array && !is_dict) {
        const char *ot = cp_value_type_name(obj), *kt = cp_value_type_name(key);
        cp_report("Error line %d: compound assignment requires array[number] or dictionary[string] "
                  "(also dictionary[bytes]), got %s[%s]\n", line, ot, kt);
        cp_abort();
    }
    Value cur = value_nil();
    if (is_array) {
        int64_t ai = key.ival;
        int64_t alen = value_collection_length(obj);
        if (ai < 0) ai += alen;
        if (ai >= 0 && ai < alen && ai <= INT_MAX) {
            Value *v = value_collection_at(obj, (int)ai);
            if (v) cur = value_copy(*v);
        }
    } else {
        Value *v = key.type == VAL_BYTES
            ? value_dict_get_bytes(obj, key.sval, key.slen)
            : value_dict_get(obj, key.sval, key.slen);
        if (v) cur = value_copy(*v);
    }
    return cur;
}

void cp_compound_set(Value obj, Value key, Value rhs, int line, int col) {
    (void)col;
    if (mp_native_is_indexable(obj)) {
        if (!mp_native_index_set(obj, key, rhs)) {
            cp_report("Error line %d: native index is out of range\n", line);
            cp_abort();
        }
        return;
    }
    if (obj.type == VAL_INSTANCE) {
        Value hook;
        if (!instance_find_method_value(obj, "__setindex__", 12, &hook)) {
            const char *cls = (obj.inst && obj.inst->klass && obj.inst->klass->name)
                ? obj.inst->klass->name : "?";
            cp_report("Error line %d: instance of \"%s\" has no __setindex__ method\n",
                      line, cls);
            cp_abort();
        }
        cp_cleanup_push(cleanup_value_free, &hook);
        Value sargs[2] = { key, rhs };
        Value res = eval_call_value(hook, sargs, 2, line);
        value_free(res);
        cp_cleanup_pop(1);
        return;
    }
    Value *sethook = NULL;
    if (dict_both_index_hooks(obj, NULL, &sethook)) {
        Value sargs[2] = { key, rhs };
        Value res = eval_call_value(*sethook, sargs, 2, line);
        value_free(res);
        return;
    }
    int is_array = obj.type == VAL_ARRAY && key.type == VAL_NUMBER;
    int is_dict = obj.type == VAL_DICT &&
                  (key.type == VAL_STRING || key.type == VAL_BYTES);
    if (!is_array && !is_dict) {
        const char *ot = cp_value_type_name(obj), *kt = cp_value_type_name(key);
        cp_report("Error line %d: compound assignment requires array[number] or dictionary[string] "
                  "(also dictionary[bytes]), got %s[%s]\n", line, ot, kt);
        cp_abort();
    }
    if (is_array) {
        int64_t ai = key.ival;
        int64_t alen = value_collection_length(obj);
        if (ai < 0) ai += alen;
        int ok = ai >= 0 && ai <= INT_MAX &&
                 value_array_set(obj, (int)ai, value_copy(rhs));
        if (!ok) {
            cp_report("Error line %d: array index is out of range\n", line);
            cp_abort();
        }
    } else {
        if (key.type == VAL_BYTES)
            value_dict_set_bytes(&obj, key.sval, key.slen, value_copy(rhs));
        else
            value_dict_set(&obj, key.sval, key.slen, value_copy(rhs));
    }
}

/* panggil fungsi dari modul bawaan (mis. http.get(...), time.now()) */
static Value call_native(Node *call, Env *env, const char *mod) {
    Node *m = call->left;
    if (call_has_kwargs(call)) {
        err_node_pos(m);
        cp_report("Error line %d: native function '%.*s.%.*s' does not accept keyword arguments\n",
                  call->line, (int)strlen(mod), mod,
                  m->name_len, m->name);
        cp_abort();
    }
    int argc = call->arg_count;
    Value *args = calloc((size_t)(argc ? argc : 1), sizeof(Value));
    if (!args) {
        cp_report("Error line %d: out of memory preparing native call\n", call->line);
        cp_abort();
    }
    ValueArgsCleanup cleanup = { .values = args, .count = argc };
    cp_cleanup_push(cleanup_value_args, &cleanup);
    for (int i = 0; i < argc; i++) args[i] = eval_expr(call->args[i], env);
    err_node_pos(m);   /* error modul native menunjuk nama fungsinya */
    Value r;
    if      (strcmp(mod, "http") == 0) r = http_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "time") == 0) r = time_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "json") == 0) r = json_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "env") == 0) r = dotenv_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "shell") == 0) r = shell_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "net") == 0)   r = net_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "fs") == 0)    r = fs_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "crypto") == 0) r = crypto_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "uuid") == 0)   r = uuid_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "binary") == 0) r = binary_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "csv") == 0)    r = csv_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "compression_native") == 0)
        r = compression_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "secret") == 0) r = secret_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "inquirer_native") == 0)
        r = inquirer_native_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "sqlite_native") == 0)
        r = sqlite_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "threading") == 0)
        r = threading_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "supervisor_native") == 0)
        r = supervisor_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "multiprocessing_native") == 0)
        r = mp_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "regex") == 0)
        r = regex_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "process") == 0)
        r = process_call(call->line, m->name, m->name_len, args, argc);
    else if (strcmp(mod, "argparse") == 0)
        r = argparse_call(call->line, m->name, m->name_len, args, argc);
    else                               r = datetime_call(call->line, m->name, m->name_len, args, argc);
    cp_cleanup_pop(1);
    return r;
}

Value cp_call_native_value(Value obj, const char *name, int name_len,
                           Value *args, int argc,
                           const char *const *names,
                           int line, int col) {
    const char *mod = (obj.type == VAL_MODULE && obj.env) ? obj.env->native : NULL;
    if (!mod) {
        cp_error_pos_set(line, col);
        cp_report("Error line %d: '.%.*s' can only be used on a module\n",
                  line, name_len, name);
        cp_abort();
    }
    int has_kw = 0;
    if (names)
        for (int i = 0; i < argc; i++)
            if (names[i]) { has_kw = 1; break; }
    if (strncmp(mod, "mp_", 3) == 0) {
        if (has_kw) {
            cp_error_pos_set(line, col);
            cp_report("Error line %d: native object method does not accept keyword arguments\n",
                      line);
            cp_abort();
        }
        /* Objek native mp_*: seperti AST, error runtime memakai posisi node
         * terakhir yang dievaluasi (objek/argumen terakhir), bukan nama method. */
        return mp_native_object_call(line, obj, name, name_len, args, argc);
    }
    cp_error_pos_set(line, col);
    if (has_kw) {
        cp_report("Error line %d: native function '%.*s.%.*s' does not accept keyword arguments\n",
                  line, (int)strlen(mod), mod, name_len, name);
        cp_abort();
    }
    Value r;
    if      (strcmp(mod, "http") == 0) r = http_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "time") == 0) r = time_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "json") == 0) r = json_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "env") == 0) r = dotenv_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "shell") == 0) r = shell_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "net") == 0)   r = net_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "fs") == 0)    r = fs_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "crypto") == 0) r = crypto_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "uuid") == 0)   r = uuid_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "binary") == 0) r = binary_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "csv") == 0)    r = csv_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "compression_native") == 0)
        r = compression_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "secret") == 0) r = secret_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "inquirer_native") == 0)
        r = inquirer_native_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "sqlite_native") == 0)
        r = sqlite_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "threading") == 0)
        r = threading_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "supervisor_native") == 0)
        r = supervisor_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "multiprocessing_native") == 0)
        r = mp_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "regex") == 0)
        r = regex_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "process") == 0)
        r = process_call(line, name, name_len, args, argc);
    else if (strcmp(mod, "argparse") == 0)
        r = argparse_call(line, name, name_len, args, argc);
    else                               r = datetime_call(line, name, name_len, args, argc);
    return r;
}

/* Panggil fungsi bawaan dari nilai VAL_BUILTIN (termasuk panggilan
 * langsung `print(...)`, yang sekarang lewat jalur nilai biasa). Nama
 * yang didefinisikan user mengalahkan builtin karena NODE_IDENT mengecek
 * env lebih dulu (lihat builtin_id_for_name). */
static Value call_builtin_value(int id, Node *call, Env *env) {
    err_node_pos(call->left);   /* error jumlah argumen menunjuk nama builtin */
    if (call_has_kwargs(call)) {
        if (call->left->type == NODE_IDENT)
            cp_report("Error line %d: builtin function '%.*s' does not accept keyword arguments\n",
                      call->line, call->left->name_len, call->left->name);
        else
            cp_report("Error line %d: builtin function does not accept keyword arguments\n",
                      call->line);
        cp_abort();
    }
    if (id == CP_BI_SPAWN) return builtin_spawn(call, env);
    int argc = call->arg_count;
    Value *vals = calloc((size_t)(argc ? argc : 1), sizeof(Value));
    if (!vals) {
        cp_report("Error line %d: out of memory preparing builtin call\n", call->line);
        cp_abort();
    }
    ValueArgsCleanup cleanup = { .values = vals, .count = 0 };
    cp_cleanup_push(cleanup_value_args, &cleanup);
    for (int i = 0; i < argc; i++) {
        vals[i] = eval_expr(call->args[i], env);
        cleanup.count++;
    }
    err_node_pos(call->left);
    Value out = cp_builtin_core(id, vals, argc, call->line);
    cp_cleanup_pop(1);
    return out;
}

static int name_is(const char *s, int len, const char *lit) {
    return len == (int)strlen(lit) && strncmp(s, lit, (size_t)len) == 0;
}

void cp_set_method_validate(const char *name, int len, int argc,
                            int line, int has_kwargs) {
    if (has_kwargs) {
        cp_report("Error line %d: set method does not accept keyword arguments\n", line);
        cp_abort();
    }
    int is_add = name_is(name, len, "add");
    int is_remove = name_is(name, len, "remove");
    int is_discard = name_is(name, len, "discard");
    int is_contains = name_is(name, len, "contains");
    if (!is_add && !is_remove && !is_discard && !is_contains) {
        cp_report("Error line %d: set has no method '%.*s'\n", line, len, name);
        cp_abort();
    }
    if (argc != 1) {
        cp_report("Error line %d: set.%.*s() requires 1 argument\n", line, len, name);
        cp_abort();
    }
}

Value cp_set_method_core(Value set, const char *name, int len,
                         Value *args, int argc, int line, int has_kwargs) {
    cp_set_method_validate(name, len, argc, line, has_kwargs);
    int is_add = name_is(name, len, "add");
    int is_remove = name_is(name, len, "remove");
    int is_contains = name_is(name, len, "contains");
    Value v = args[0];
    if (is_contains)
        return value_bool(value_set_contains_ex(set, v, line, 0));
    if (is_add) {
        if (!value_hashable_ex(v, line, 0)) {
            const char *got = cp_value_type_name(v);
            cp_report("Error line %d: set.add() element must be hashable, got %s\n",
                      line, got);
            cp_abort();
        }
        value_set_add_unchecked_ex(&set, value_copy(v), line, 0);
        return value_nil();
    }
    if (is_remove) {
        int found = value_set_contains_ex(set, v, line, 0);
        if (found) value_set_remove_ex(set, v, line, 0);
        if (!found) {
            cp_report("Error line %d: set.remove(): value not found in set\n", line);
            cp_abort();
        }
        return value_nil();
    }
    if (value_set_contains_ex(set, v, line, 0))
        value_set_remove_ex(set, v, line, 0);
    return value_nil();
}

static Value call_set_method(Node *n, Env *env, Value set) {
    Node *m = n->left;
    err_node_pos(m);
    cp_set_method_validate(m->name, m->name_len, n->arg_count, n->line,
                           call_has_kwargs(n));
    Value v = eval_expr(n->args[0], env);
    cp_cleanup_push(cleanup_value_free, &v);
    err_node_pos(m);
    Value out = cp_set_method_core(set, m->name, m->name_len, &v, 1, n->line, 0);
    cp_cleanup_pop(1);
    return out;
}

static int value_callable_is_async(Value v) {
    if (v.type == VAL_FUNC && v.fn) return v.fn->is_async ? 1 : 0;
    if (v.type == VAL_VM_FUNC && v.vmfn) return vm_value_func_is_async(v);
    if (v.type == VAL_BOUND_METHOD && v.bound)
        return value_callable_is_async(v.bound->fn);
    return 0;
}

static Value call_class_node(Value f, Node *n, Env *env) {
    cp_cleanup_push(cleanup_value_free, &f);
    int argc = n->arg_count;
    Value *vals = calloc((size_t)(argc ? argc : 1), sizeof(Value));
    if (!vals) {
        cp_report("Error line %d: out of memory preparing call\n", n->line);
        cp_abort();
    }
    ValueArgsCleanup cleanup = { .values = vals, .count = 0 };
    cp_cleanup_push(cleanup_value_args, &cleanup);
    for (int i = 0; i < argc; i++) {
        vals[i] = eval_expr(n->args[i], env);
        cleanup.count++;
    }
    err_node_pos(n->left);
    Value result = class_construct(f, vals, n->arg_names, n->arg_name_lens,
                                   argc, n->line, n->left->col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    return result;
}

static Value call_bound_method_node(Value f, Node *n, Env *env) {
    cp_cleanup_push(cleanup_value_free, &f);
    if (!f.bound) {
        cp_report("Error line %d: invalid bound method\n", n->line);
        cp_abort();
    }
    BoundMethod *bm = f.bound;
    int argc = n->arg_count;
    validate_ast_call_effective(bm->fn, bm->is_unbound ? 0 : 1,
                                n->arg_names, n->arg_name_lens,
                                argc, n->line, n->left->col);
    if (value_callable_is_async(f)) {
        Value *vals = calloc((size_t)(argc ? argc : 1), sizeof(Value));
        if (!vals) {
            cp_report("Error line %d: out of memory preparing async call\n", n->line);
            cp_abort();
        }
        ValueArgsCleanup cleanup = { .values = vals, .count = 0 };
        cp_cleanup_push(cleanup_value_args, &cleanup);
        for (int i = 0; i < argc; i++) {
            vals[i] = eval_expr(n->args[i], env);
            cleanup.count++;
        }
        const char **names_copy = NULL;
        int *lens_copy = NULL;
        if (call_has_kwargs(n)) {
            names_copy = calloc((size_t)argc, sizeof(const char *));
            lens_copy = calloc((size_t)argc, sizeof(int));
            if (!names_copy || !lens_copy) {
                free(names_copy); free(lens_copy);
                cp_report("Error line %d: out of memory preparing async call\n", n->line);
                cp_abort();
            }
            for (int i = 0; i < argc; i++) {
                names_copy[i] = n->arg_names ? n->arg_names[i] : NULL;
                lens_copy[i] = n->arg_name_lens ? n->arg_name_lens[i] : 0;
            }
        }
        Value fn_copy = value_copy(f);
        int id = cp_co_spawn_ex(fn_copy, vals, argc, names_copy, lens_copy);
        cleanup.values = NULL;
        cleanup.count = 0;
        cp_cleanup_pop(1);
        cp_cleanup_pop(1);
        if (id < 0) {
            cp_report("Error line %d: could not create async task\n", n->line);
            cp_abort();
        }
        return value_task(id);
    }
    Value *vals = calloc((size_t)(argc ? argc : 1), sizeof(Value));
    if (!vals) {
        cp_report("Error line %d: out of memory preparing method call\n", n->line);
        cp_abort();
    }
    ValueArgsCleanup cleanup = { .values = vals, .count = 0 };
    cp_cleanup_push(cleanup_value_args, &cleanup);
    for (int i = 0; i < argc; i++) {
        vals[i] = eval_expr(n->args[i], env);
        cleanup.count++;
    }
    err_node_pos(n->left);
    Value result = invoke_bound_method_value(f, vals, n->arg_names,
                                             n->arg_name_lens, argc,
                                             n->line, n->left->col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    return result;
}

static Value eval_call(Node *n, Env *env) {
    Value f;
    if (n->left->type == NODE_MEMBER) {
        Value o = eval_expr(n->left->left, env);   /* objek dihitung sekali saja */
        cp_cleanup_push(cleanup_value_free, &o);
        if (o.type == VAL_SET) {
            Value r = call_set_method(n, env, o);
            cp_cleanup_pop(1);
            return r;
        }
        if (o.type == VAL_MODULE && o.env->native &&
            strcmp(o.env->native, "response") != 0) {
            /* Objek native ber-instance (mp_array/mp_value/mp_lock)
             * menerima receiver; modul native biasa tetap lewat call_native. */
            if (strncmp(o.env->native, "mp_", 3) == 0) {
                if (call_has_kwargs(n)) {
                    err_node_pos(n->left);
                    cp_report("Error line %d: native object method does not accept keyword arguments\n",
                              n->line);
                    cp_abort();
                }
                int argc = n->arg_count;
                Value *args = calloc((size_t)(argc ? argc : 1), sizeof(Value));
                if (!args) {
                    cp_report("Error line %d: out of memory preparing native call\n", n->line);
                    cp_abort();
                }
                ValueArgsCleanup cleanup = { .values = args, .count = argc };
                cp_cleanup_push(cleanup_value_args, &cleanup);
                for (int i = 0; i < argc; i++) args[i] = eval_expr(n->args[i], env);
                Value r = mp_native_object_call(n->line, o, n->left->name,
                                                n->left->name_len, args, argc);
                cp_cleanup_pop(1);
                cp_cleanup_pop(1);
                return r;
            }
            Value r = call_native(n, env, o.env->native);
            cp_cleanup_pop(1);
            return r;
        }
        f = member_of(n->left, o);
        cp_cleanup_pop(1);
    } else {
        f = eval_expr(n->left, env);
    }
    if (f.type == VAL_BUILTIN) {
        int id = (int)f.ival;
        value_free(f);
        return call_builtin_value(id, n, env);
    }
    if (f.type == VAL_CLASS) {
        return call_class_node(f, n, env);
    }
    if (f.type == VAL_BOUND_METHOD) {
        return call_bound_method_node(f, n, env);
    }
    if (f.type == VAL_VM_FUNC && f.vmfn) {
        cp_cleanup_push(cleanup_value_free, &f);
        int argc = n->arg_count;
        Value *vals = calloc((size_t)(argc ? argc : 1), sizeof(Value));
        if (!vals) {
            cp_report("Error line %d: out of memory preparing call\n", n->line);
            cp_abort();
        }
        ValueArgsCleanup cleanup = { .values = vals, .count = 0 };
        cp_cleanup_push(cleanup_value_args, &cleanup);
        for (int i = 0; i < argc; i++) {
            vals[i] = eval_expr(n->args[i], env);
            cleanup.count++;
        }
        err_node_pos(n->left);
        Value result = vm_call_function(f, vals, n->arg_names,
                                        n->arg_name_lens, argc,
                                        n->line, n->left->col);
        cp_cleanup_pop(1);
        cp_cleanup_pop(1);
        return result;
    }
    if (f.type != VAL_FUNC) {
        err_node_pos(n->left);
        const char *got = cp_value_type_name(f);
        if (n->left->type == NODE_IDENT)
            cp_report("Error line %d: '%.*s' is not a function (got %s)\n",
                      n->line, n->left->name_len, n->left->name, got);
        else
            cp_report("Error line %d: not a function, cannot be called (got %s)\n",
                      n->line, got);
        value_free(f);
        cp_abort();
    }
    err_node_pos(n->left);   /* error aritmetika panggilan menunjuk callee */
    Value result = f.fn->is_async
        ? spawn_function_call(f, n->args, n->arg_names, n->arg_name_lens,
                              n->arg_count, env, n->line)
        : call_function(n, f, env);
    return result;
}

static CP_NOINLINE Value eval_await(Node *n, Env *env) {
    Value v = eval_expr(n->operand, env);
    if (v.type != VAL_TASK) return v;
    int64_t id64 = v.ival;
    value_free(v);
    if (id64 < INT_MIN || id64 > INT_MAX) {
        cp_report("Error line %d: await failed: invalid task\n", n->line);
        cp_abort();
    }
    int id = (int)id64;
    Value result = value_nil();
    char error[1024];
    int status = cp_co_await_checked(id, &result, error, sizeof(error));
    if (status == CP_CO_AWAIT_DONE) return result;
    if (status == CP_CO_AWAIT_FAILED) {
        cp_report("Error line %d: awaited task failed: %s\n", n->line, error);
    } else {
        cp_report("Error line %d: await failed: %s\n", n->line,
                  error[0] ? error : "invalid task");
    }
    cp_abort();
}

static int eval_class_stmt(Node *n, Env *env) {
    ClassObj *parent = NULL;
    if (n->left) {
        Value pv = eval_expr(n->left, env);
        if (pv.type != VAL_CLASS || !pv.klass) {
            const char *got = cp_value_type_name(pv);
            cp_report("Error line %d: class '%.*s' can only extend another class, got %s\n",
                      n->line, n->name_len, n->name, got);
            value_free(pv);
            cp_abort();
        }
        parent = pv.klass;
        cp_class_retain(parent);
        value_free(pv);
    }
    ClassObj *klass = cp_class_new(n->name, n->name_len, parent);
    cp_class_release(parent);
    Value cls_value = value_class(klass);
    cp_class_release(klass);
    cp_cleanup_push(cleanup_value_free, &cls_value);
    for (int i = 0; i < n->arg_count; i++) {
        Node *m = n->args[i];
        if (m->type == NODE_FUNC) {
            Value fn = value_func(m, env);
            cp_class_add_method(klass, m->name, m->name_len, fn, m->is_static);
        } else {
            Value v = eval_expr(m->value, env);
            cp_cleanup_push(cleanup_value_free, &v);
            int is_field = !m->is_static && v.type != VAL_PROPERTY;
            cp_class_add_attr(klass, m->name, m->name_len, v, is_field);
            v = value_nil();
            cp_cleanup_pop(0);
        }
    }
    env_define(env, n->name, n->name_len, value_copy(cls_value));
    cp_cleanup_pop(1);
    return SIG_NONE;
}

Value cp_super_member(ClassObj *owner, Value self, const char *name,
                      int name_len, int line, int col) {
    if (!owner) {
        cp_error_pos_set(line, col);
        cp_report("Error line %d: super can only be used inside a class method\n",
                  line);
        cp_abort();
    }
    MemberLookup lk;
    if (!owner->parent ||
        !class_lookup_member(owner->parent, name, name_len, &lk)) {
        cp_error_pos_set(line, col);
        cp_report("Error line %d: super in class \"%s\" has no member '%.*s'\n",
                  line, owner->name ? owner->name : "?", name_len, name);
        cp_abort();
    }
    if (lk.kind == 1) {
        if (lk.attr->value.type == VAL_PROPERTY) {
            const char *cname = owner->name ? owner->name : "?";
            if (!lk.attr->value.prop) {
                cp_error_pos_set(line, col);
                cp_report("Error line %d: invalid property '%.*s' on \"%s\"\n",
                          line, name_len, name, cname);
                cp_abort();
            }
            return invoke_property_getter(self, lk.attr->value.prop, cname,
                                          name, name_len, line, col);
        }
        return value_copy(lk.attr->value);
    }
    if (lk.method->is_static) return value_copy(lk.method->fn);
    return make_bound_method_value(lk.method->fn, self, lk.owner, 0,
                                   name, name_len);
}

static Value eval_super_member(Node *n) {
    if (!g_method_ctx || !g_method_ctx->owner) {
        cp_error_pos_set(n->line, n->col);
        cp_report("Error line %d: super can only be used inside a class method\n",
                  n->line);
        cp_abort();
    }
    return cp_super_member(g_method_ctx->owner, g_method_ctx->self,
                           n->name, n->name_len, n->line, n->col);
}

static Value eval_expr(Node *n, Env *env) {
    use_node_source(n);
    switch (n->type) {
        case NODE_NUMBER: return value_number(n->ival);
        case NODE_FLOAT:  return value_float(n->fval);
        case NODE_STRING: return value_string(n->start, n->length);
        case NODE_BYTES:  return value_bytes(n->start, n->length);
        case NODE_INTERP: return eval_interp(n, env);
        case NODE_BOOL:   return value_bool((int)n->ival);
        case NODE_NIL:    return value_nil();
        case NODE_IDENT: {
            Value *v = env_get(env, n->name, n->name_len);
            if (!v) {
                /* fungsi bawaan sebagai nilai (`let f = len`); nama yang
                 * didefinisikan user sudah menang lewat env di atas */
                int bid = cp_builtin_id_for_name(n->name, n->name_len);
                if (bid >= 0) return value_builtin(bid);
                cp_report("Error line %d: unknown variable '%.*s'\n",
                        n->line, n->name_len, n->name);
                cp_abort();
            }
            return value_copy(*v);
        }
        case NODE_MEMBER: {
            Value o = eval_expr(n->left, env);
            Value m = member_of(n, o);
            value_free(o);   /* member_of mengembalikan salinan */
            return m;
        }
        case NODE_SUPER_MEMBER: return eval_super_member(n);
        case NODE_INDEX: return index_of(n, env);
        case NODE_ARRAY: {
            Value a = value_collection(VAL_ARRAY);
            for (int i = 0; i < n->arg_count; i++)
                value_array_push(&a, eval_expr(n->args[i], env));
            return a;
        }
        case NODE_TUPLE: {
            Value tup = value_collection(VAL_TUPLE);
            for (int i = 0; i < n->arg_count; i++)
                value_array_push(&tup, eval_expr(n->args[i], env));
            return tup;
        }
        case NODE_DICT: {
            Value d = value_collection(VAL_DICT);
            for (int i = 0; i + 1 < n->arg_count; i += 2) {
                Value k = eval_expr(n->args[i], env);
                if (k.type != VAL_STRING && k.type != VAL_BYTES) {
                    value_free(k); value_free(d);
                    cp_report("Error line %d: dictionary keys must be strings or bytes\n", n->line);
                    cp_abort();
                }
                Value v = eval_expr(n->args[i + 1], env);
                if (k.type == VAL_BYTES)
                    value_dict_set_bytes(&d, k.sval, k.slen, v);
                else
                    value_dict_set(&d, k.sval, k.slen, v);
                value_free(k);
            }
            return d;
        }
        case NODE_UNARY: {
            if (n->op == TOK_AWAIT) return eval_await(n, env);
            Value v = eval_expr(n->operand, env);
            if (n->op == TOK_NOT) return value_bool(!is_truthy_ex(v, n->line, n->col));
            if (v.type != VAL_NUMBER && v.type != VAL_FLOAT) {
                cp_report("Error line %d: unary '-' requires a number, got %s\n",
                          n->line, cp_value_type_name(v));
                cp_abort();
            }
            if (v.type == VAL_FLOAT) v.fval = -v.fval;
            /* -INT64_MIN tidak muat di int64: overflow, bukan wrap.
             * Literal -9223372036854775808 tidak melewati jalur ini
             * (dilipat parser). */
            else if (v.ival == INT64_MIN) overflow_abort_line(n->line);
            else v.ival = -v.ival;
            return v;
        }
        case NODE_BINARY: return eval_binary(n, env);
        case NODE_CALL:   return eval_call(n, env);
        case NODE_FUNC:   /* fungsi anonim / nilai fungsi */
            return value_func(n, env);
        case NODE_PREVAL:
            return n->preval ? value_copy(*(Value *)n->preval) : value_nil();
        default:
            cp_report("Eval error: unexpected node\n");
            cp_abort();
    }
}

int cp_value_truthy_ex(Value c, int line, int col) {
    switch (c.type) {
        case VAL_NIL: return 0;
        case VAL_BOOL:
        case VAL_NUMBER: return c.ival != 0;
        case VAL_FLOAT: return c.fval != 0;
        case VAL_STRING:
        case VAL_BYTES: return c.slen > 0;
        case VAL_ARRAY: case VAL_DICT:
        case VAL_TUPLE: case VAL_SET:
            return value_collection_length(c) != 0;
        case VAL_RANGE: {
            int64_t n = 0;
            return value_range_length(c, &n) ? n > 0 : 1;
        }
        case VAL_INSTANCE: {
            int found = 0;
            Value res = call_instance_hook(c, "__len__", 7, NULL, 0,
                                           line, col, &found);
            if (!found) return 1;
            if (res.type != VAL_NUMBER) {
                const char *got = cp_value_type_name(res);
                value_free(res);
                cp_error_pos_set(line, col);
                cp_report("Error line %d: __len__() must return a number, got %s\n",
                          line, got);
                cp_abort();
            }
            int truth = res.ival != 0;
            value_free(res);
            return truth;
        }
        default: return 1;
    }
}

int cp_value_truthy(Value c) {
    return cp_value_truthy_ex(c, 0, 0);
}

static int is_truthy_ex(Value c, int line, int col) {
    int t = cp_value_truthy_ex(c, line, col);
    value_free(c);
    return t;
}



/* jalankan blok di scope anak; berhenti kalau ada break/continue/return */
static int eval_block(Node *block, Env *env) {
    Env *child = eval_scope_new(env);
    int sig = SIG_NONE;
    for (int i = 0; i < block->stmt_count && sig == SIG_NONE; i++) {
        sig = eval_stmt(block->stmts[i], child);
        if (sig == SIG_NONE) cp_co_checkpoint();
    }
    eval_scope_release(child);
    return sig;
}

/* Jalankan blok finally. Blok ini tidak dilindungi try-entry miliknya sendiri,
 * jadi error/exit di dalamnya diteruskan langsung ke luar (menggantikan alur
 * sebelumnya). return/break/continue yang lolos keluar dari finally ditolak. */
static void run_finally(Node *n, Env *env) {
    int sig = eval_block(n->finally_branch, env);
    if (sig == SIG_NONE) return;
    cp_report("Error line %d: %s inside finally is not allowed\n",
              n->finally_branch->line, sig == SIG_RETURN ? "return" : "break/continue");
    cp_abort();
}

/* try { ... } [catch nama { ... }] [finally { ... }]
 * Sengaja fungsi tersendiri (bukan di dalam eval_stmt): jmp_buf dan ModMark besar,
 * dan eval_stmt dipanggil rekursif, jadi frame-nya harus tetap kecil. */
static CP_NOINLINE int eval_try(Node *n, Env *env) {
    jmp_buf jb;
    jmp_buf catch_jb;
    ModMark mark;
    int saved_depth = g_depth;
    char pending[1024];
    pending[0] = '\0';
    module_mark(&mark);
    cp_try_push(&jb);
    if (setjmp(jb) == 0) {
        int sig = eval_block(n->then_branch, env);
        cp_try_pop();
        if (n->finally_branch) run_finally(n, env);
        return sig;
    }

    /* blok try gagal: exit tidak ditangkap, error normal masuk catch */
    g_depth = saved_depth;
    module_rollback(&mark);

    if (cp_exit_pending()) {
        if (n->finally_branch) run_finally(n, env);
        cp_abort();                  /* teruskan exit ke luar */
    }

    snprintf(pending, sizeof pending, "%s", cp_last_error());

    if (n->else_branch) {
        if (!n->finally_branch) {
            /* perilaku lama: error di blok catch langsung diteruskan */
            Env *scope = eval_scope_new(env);
            env_define(scope, n->name, n->name_len,
                       value_string(pending, (int)strlen(pending)));
            int sig = eval_block(n->else_branch, scope);
            eval_scope_release(scope);
            return sig;
        }
        /* ada finally: error di blok catch pun harus menjalankan finally */
        cp_try_push(&catch_jb);
        if (setjmp(catch_jb) == 0) {
            Env *scope = eval_scope_new(env);
            env_define(scope, n->name, n->name_len,
                       value_string(pending, (int)strlen(pending)));
            int sig = eval_block(n->else_branch, scope);
            eval_scope_release(scope);
            cp_try_pop();
            run_finally(n, env);
            return sig;
        }
        g_depth = saved_depth;
        module_rollback(&mark);
        if (cp_exit_pending()) {
            run_finally(n, env);
            cp_abort();
        }
        snprintf(pending, sizeof pending, "%s", cp_last_error());
        run_finally(n, env);
        if (strcmp(pending, "KeyboardInterrupt") == 0) cp_sigint_mark_exit();
        cp_report("%s", pending);
        cp_abort();
    }

    /* tidak ada catch: jalankan finally lalu teruskan error asli */
    if (n->finally_branch) run_finally(n, env);
    if (strcmp(pending, "KeyboardInterrupt") == 0) cp_sigint_mark_exit();
    cp_report("%s", pending);
    cp_abort();
    return SIG_NONE;                 /* unreachable */
}

/* Ambil field protokol with; harus ada dan berupa fungsi user. */
static Value *with_protocol_field(Node *n, Value obj, const char *name, int len) {
    Value *v = value_dict_get(obj, name, len);
    if (!v) {
        cp_report("Error line %d: with protocol requires '%s' in context manager\n",
                  n->line, name);
        cp_abort();
    }
    if (v->type != VAL_FUNC && v->type != VAL_VM_FUNC) {
        cp_report("Error line %d: with protocol field '%s' must be a function, got %s\n",
                  n->line, name, cp_value_type_name(*v));
        cp_abort();
    }
    return v;
}

/* Panggil __exit__(nil|pesan); hasilnya diabaikan (tidak suppress error). */
static void with_call_exit(Value exit_fn, const char *msg, int line) {
    Value arg = msg ? value_string(msg, (int)strlen(msg)) : value_nil();
    cp_cleanup_push(cleanup_value_free, &arg);
    Value args[1] = { arg };
    Value res = eval_call_value(exit_fn, args, 1, line);
    value_free(res);
    cp_cleanup_pop(1);
}

/* Satu level with: enter → (manager berikutnya / body) → exit.
 * Beberapa manager diproses rekursif sehingga urutan enter kiri→kanan dan
 * exit kanan→kiri. Saat error, __exit__ menerima pesan lalu error diteruskan.
 * cp_cleanup_* menjaga obj/exit_fn/scope tetap hidup melewati longjmp. */
static CP_NOINLINE int eval_with_item(Node *n, int idx, Env *env) {
    if (idx >= n->manager_count) return eval_block(n->then_branch, env);

    use_node_source(n);
    Value obj = eval_expr(n->managers[idx], env);
    cp_cleanup_push(cleanup_value_free, &obj);
    err_node_pos(n);
    Value enter_fn = value_nil();
    Value exit_fn = value_nil();
    if (obj.type == VAL_INSTANCE) {
        ClassObj *towner = NULL;
        MethodEntry *em = obj.inst && obj.inst->klass
            ? cp_class_find_method(obj.inst->klass, "__enter__", 9, &towner)
            : NULL;
        if (!em) {
            const char *cls = (obj.inst && obj.inst->klass && obj.inst->klass->name)
                ? obj.inst->klass->name : "?";
            cp_report("Error line %d: instance of \"%s\" has no __enter__ method\n",
                      n->line, cls);
            cp_abort();
        }
        ClassObj *xowner = NULL;
        MethodEntry *xm = cp_class_find_method(obj.inst->klass, "__exit__", 8, &xowner);
        if (!xm) {
            const char *cls = (obj.inst && obj.inst->klass && obj.inst->klass->name)
                ? obj.inst->klass->name : "?";
            cp_report("Error line %d: instance of \"%s\" has no __exit__ method\n",
                      n->line, cls);
            cp_abort();
        }
        enter_fn = make_bound_method_value(em->fn, obj, towner, 0, "__enter__", 9);
        cp_cleanup_push(cleanup_value_free, &enter_fn);
        exit_fn = make_bound_method_value(xm->fn, obj, xowner, 0, "__exit__", 8);
        cp_cleanup_push(cleanup_value_free, &exit_fn);
    } else if (obj.type == VAL_DICT) {
        Value *enter = with_protocol_field(n, obj, "__enter__", 9);
        Value *exitp = with_protocol_field(n, obj, "__exit__", 8);
        /* Simpan salinan hook agar tetap valid walau __enter__ mengubah dict. */
        enter_fn = value_copy(*enter);
        cp_cleanup_push(cleanup_value_free, &enter_fn);
        exit_fn = value_copy(*exitp);
        cp_cleanup_push(cleanup_value_free, &exit_fn);
    } else {
        cp_report("Error line %d: with protocol requires a dictionary with '__enter__' and '__exit__', got %s\n",
                  n->line, cp_value_type_name(obj));
        cp_abort();
    }
    Env *scope = eval_scope_new(env);
    Value entered = eval_call_value(enter_fn, NULL, 0, n->line);
    if (n->manager_aliases[idx]) {
        env_define(scope, n->manager_aliases[idx],
                   n->manager_alias_lens[idx], entered);
    } else {
        value_free(entered);
    }

    jmp_buf jb;
    ModMark mark;
    int saved_depth = g_depth;
    module_mark(&mark);
    cp_try_push(&jb);
    if (setjmp(jb) == 0) {
        int sig = eval_with_item(n, idx + 1, scope);
        cp_try_pop();
        /* return di body menitipkan nilainya di g_ret; jangan sampai
         * tertimpa nilai return milik __exit__. */
        Value saved_ret = value_nil();
        if (sig == SIG_RETURN) {
            saved_ret = g_ret;
            g_ret = value_nil();
            cp_cleanup_push(cleanup_value_free, &saved_ret);
        }
        with_call_exit(exit_fn, NULL, n->line);
        if (sig == SIG_RETURN) {
            cp_cleanup_pop(0);
            g_ret = saved_ret;
        }
        eval_scope_release(scope);
        cp_cleanup_pop(1);   /* exit_fn */
        cp_cleanup_pop(1);   /* enter_fn */
        cp_cleanup_pop(1);   /* obj */
        return sig;
    }

    g_depth = saved_depth;
    module_rollback(&mark);
    char pending[1024];
    int exiting = cp_exit_pending();
    if (exiting) {
        snprintf(pending, sizeof pending, "%s", "exit");
    } else {
        snprintf(pending, sizeof pending, "%s", cp_last_error());
    }
    with_call_exit(exit_fn, pending, n->line);
    eval_scope_release(scope);
    cp_cleanup_pop(1);       /* exit_fn */
    cp_cleanup_pop(1);       /* enter_fn */
    cp_cleanup_pop(1);       /* obj */
    if (exiting) cp_abort();
    if (strcmp(pending, "KeyboardInterrupt") == 0) cp_sigint_mark_exit();
    cp_report("%s", pending);
    cp_abort();
    return SIG_NONE;         /* unreachable */
}

static CP_NOINLINE int eval_with(Node *n, Env *env) {
    return eval_with_item(n, 0, env);
}

static int eval_for_iterable(Node *n, Env *env, Value items) {
    if (items.type == VAL_INSTANCE) {
        int found = 0;
        Value res = call_instance_hook(items, "__iter__", 8, NULL, 0,
                                       n->line, n->col, &found);
        if (found) {
            value_free(items);
            if (res.type == VAL_INSTANCE) {
                value_free(res);
                cp_report("Error line %d: __iter__() must return an iterable value\n",
                          n->line);
                cp_abort();
            }
            return eval_for_iterable(n, env, res);
        }
    }
    if (items.type == VAL_DICT) {
        int count = value_collection_length(items);
        Value *keys = calloc((size_t)(count ? count : 1), sizeof(Value));
        for (int i = 0; i < count; i++) {
            const char *k = value_collection_key(items, i);
            int kl = value_collection_key_length(items, i);
            keys[i] = value_collection_key_is_bytes(items, i)
                ? value_bytes(k, kl) : value_string(k, kl);
        }
        int result = SIG_NONE;
        for (int i = 0; i < count; i++) {
            cp_co_sigint_check();
            Env *iter = eval_scope_new(env);
            env_define(iter, n->name, n->name_len, value_copy(keys[i]));
            int sig = eval_block(n->then_branch, iter);
            eval_scope_release(iter);
            if (sig == SIG_BREAK) break;
            if (sig == SIG_RETURN) { result = sig; break; }
        }
        for (int i = 0; i < count; i++) value_free(keys[i]);
        free(keys);
        value_free(items);
        return result;
    }
    if (items.type == VAL_STRING) {
        int len = items.slen;
        for (int i = 0; i < len; i++) {
            cp_co_sigint_check();
            Env *iter = eval_scope_new(env);
            env_define(iter, n->name, n->name_len,
                       value_string(items.sval ? items.sval + i : "", 1));
            int sig = eval_block(n->then_branch, iter);
            eval_scope_release(iter);
            if (sig == SIG_BREAK) break;
            if (sig == SIG_RETURN) { value_free(items); return sig; }
        }
        value_free(items);
        return SIG_NONE;
    }
    if (items.type == VAL_BYTES) {
        int len = items.slen;
        for (int i = 0; i < len; i++) {
            cp_co_sigint_check();
            Env *iter = eval_scope_new(env);
            unsigned char c = items.sval ? (unsigned char)items.sval[i] : 0;
            env_define(iter, n->name, n->name_len, value_number(c));
            int sig = eval_block(n->then_branch, iter);
            eval_scope_release(iter);
            if (sig == SIG_BREAK) break;
            if (sig == SIG_RETURN) { value_free(items); return sig; }
        }
        value_free(items);
        return SIG_NONE;
    }
    if (items.type == VAL_ARRAY || items.type == VAL_TUPLE) {
        int count = value_collection_length(items);
        for (int i = 0; i < count; i++) {
            cp_co_sigint_check();
            Value *item = value_collection_at(items, i);
            if (!item) break;
            Env *iter = eval_scope_new(env);
            env_define(iter, n->name, n->name_len, value_copy(*item));
            int sig = eval_block(n->then_branch, iter);
            eval_scope_release(iter);
            if (sig == SIG_BREAK) break;
            if (sig == SIG_RETURN) { value_free(items); return sig; }
        }
        value_free(items);
        return SIG_NONE;
    }
    if (items.type == VAL_SET) {
        int count = value_collection_length(items);
        Value *snap = calloc((size_t)(count ? count : 1), sizeof(Value));
        for (int i = 0; i < count; i++) {
            Value *item = value_collection_at(items, i);
            snap[i] = item ? value_copy(*item) : value_nil();
        }
        int result = SIG_NONE;
        for (int i = 0; i < count; i++) {
            cp_co_sigint_check();
            Env *iter = eval_scope_new(env);
            env_define(iter, n->name, n->name_len, value_copy(snap[i]));
            int sig = eval_block(n->then_branch, iter);
            eval_scope_release(iter);
            if (sig == SIG_BREAK) break;
            if (sig == SIG_RETURN) { result = sig; break; }
        }
        for (int i = 0; i < count; i++) value_free(snap[i]);
        free(snap);
        value_free(items);
        return result;
    }
    if (items.type == VAL_RANGE) {
        __int128 i = items.rstart, stop = items.rstop, step = items.rstep;
        for (; step > 0 ? i < stop : i > stop; i += step) {
            cp_co_sigint_check();
            Env *iter = eval_scope_new(env);
            env_define(iter, n->name, n->name_len, value_number((int64_t)i));
            int sig = eval_block(n->then_branch, iter);
            eval_scope_release(iter);
            if (sig == SIG_BREAK) break;
            if (sig == SIG_RETURN) { value_free(items); return sig; }
        }
        value_free(items);
        return SIG_NONE;
    }
    const char *got = cp_value_type_name(items);
    value_free(items);
    cp_report("Error line %d: for-in requires an array, dictionary, or string (or bytes, tuple, set, range), got %s\n",
              n->line, got);
    cp_abort();
    return SIG_NONE;
}

static int eval_stmt(Node *n, Env *env) {
    use_node_source(n);
    switch (n->type) {
        case NODE_LET: {
            Value v = eval_expr(n->value, env);
            env_define(env, n->name, n->name_len, v);
            return SIG_NONE;
        }
        case NODE_ASSIGN: {
            Value v = eval_expr(n->value, env);
            if (!env_assign(env, n->name, n->name_len, v)) {
                value_free(v);
                cp_report("Error line %d: variable '%.*s' is not defined (use let first)\n",
                        n->line, n->name_len, n->name);
                cp_abort();
            }
            return SIG_NONE;
        }
        case NODE_INDEX_ASSIGN:
            return assign_index(n, env);
        case NODE_MEMBER_ASSIGN:
            return assign_member(n, env);
        case NODE_COMPOUND_ASSIGN:
            return assign_compound(n, env);
        case NODE_FUNC: {
            if (n->name) {
                env_define(env, n->name, n->name_len, value_func(n, env));
            }
            return SIG_NONE;
        }
        case NODE_CLASS:
            return eval_class_stmt(n, env);
        case NODE_RETURN: {
            value_free(g_ret);
            g_ret = n->value ? eval_expr(n->value, env) : value_nil();
            return SIG_RETURN;
        }
        case NODE_IMPORT:
            module_import(n, env);
            return SIG_NONE;
        case NODE_IF: {
            int truthy = is_truthy_ex(eval_expr(n->cond, env), n->line, n->col);
            if (truthy && n->then_branch) return eval_block(n->then_branch, env);
            if (!truthy && n->else_branch) return eval_block(n->else_branch, env);
            return SIG_NONE;
        }
        case NODE_WHILE: {
            while (is_truthy_ex(eval_expr(n->cond, env), n->line, n->col)) {
                cp_co_sigint_check();
                int sig = eval_block(n->then_branch, env);
                if (sig == SIG_BREAK) break;
                if (sig == SIG_RETURN) return sig;
            }
            return SIG_NONE;
        }
        case NODE_FOR: {
            if (!n->value) return SIG_NONE;
            Value items = eval_expr(n->value, env);
            return eval_for_iterable(n, env, items);
        }
        case NODE_TRY:      return eval_try(n, env);
        case NODE_WITH:     return eval_with(n, env);
        case NODE_BREAK:    return SIG_BREAK;
        case NODE_CONTINUE: return SIG_CONTINUE;
        default: {
            Value v = eval_expr(n, env);
            value_free(v);
            return SIG_NONE;
        }
    }
}

static void exec_top(Node *stmt, Env *env, int echo) {
    if (echo) {
        switch (stmt->type) {
            case NODE_LET: case NODE_ASSIGN: case NODE_INDEX_ASSIGN: case NODE_MEMBER_ASSIGN: case NODE_COMPOUND_ASSIGN: case NODE_FUNC: case NODE_CLASS: case NODE_RETURN:
            case NODE_IMPORT: case NODE_IF: case NODE_WHILE: case NODE_FOR: case NODE_TRY:
            case NODE_WITH: case NODE_BREAK: case NODE_CONTINUE:
                break;
            default: {
                /* REPL: ekspresi polos -> tampilkan hasilnya (kecuali nil) */
                Value v = eval_expr(stmt, env);
                if (v.type == VAL_STRING) {
                    printf("\"");
                    if (v.sval) fwrite(v.sval, 1, (size_t)v.slen, stdout);
                    printf("\"\n");
                }
                else if (v.type != VAL_NIL) { cp_print_value_ex(v, stmt->line, stmt->col); printf("\n"); }
                value_free(v);
                return;
            }
        }
    }
    int sig = eval_stmt(stmt, env);
    if (sig == SIG_NONE) cp_co_checkpoint();
    if (sig != SIG_NONE) {
        cp_report("Error line %d: %s outside %s\n", stmt->line,
                sig == SIG_RETURN ? "return" : "break/continue",
                sig == SIG_RETURN ? "function" : "while");
        cp_abort();
    }
}

/* Isi `__FILE__` sekali per env (script utama, modul, atau REPL). Path
 * diubah ke absolut lewat realpath supaya `let app = __FILE__` memberi path
 * lengkap; sumber semu seperti "<repl>" dibiarkan apa adanya. Modul punya
 * env sendiri, jadi nilai ini mengikuti file tempat kode ditulis. */
void eval_bind_file_constant(Env *env) {
    /* __name__ = "__main__" untuk skrip langsung/-e/REPL; modul
     * mengisi __name__ sendiri sebelum eval_program. */
    if (!env_get_local(env, "__name__", 8))
        env_define(env, "__name__", 8, value_string("__main__", 8));
    if (env_get_local(env, "__FILE__", 8)) return;
    CPErrorSource source;
    cp_error_source_get(&source);
    if (!source.path[0]) return;   /* harness/embed tanpa sumber */
    char resolved[PATH_MAX];
    const char *path = source.path;
    if (source.path[0] != '<' && realpath(source.path, resolved))
        path = resolved;
    env_define(env, "__FILE__", 8, value_string(path, (int)strlen(path)));
}

void eval_program(Node *prog, Env *env) {
    eval_bind_file_constant(env);
    for (int i = 0; i < prog->stmt_count; i++)
        exec_top(prog->stmts[i], env, 0);
}

void eval_repl(Node *prog, Env *env) {
    eval_bind_file_constant(env);
    for (int i = 0; i < prog->stmt_count; i++)
        exec_top(prog->stmts[i], env, 1);
}

/* dipanggil REPL setelah error, supaya state internal bersih lagi */
void eval_reset(void) {
    g_depth = 0;
    cp_try_reset();
    value_free(g_ret);
    g_ret = value_nil();
    cp_cleanup_thread_cleanup();
    env_thread_cleanup();
}

/* Fork-safety: nilai return yang "terbang" dan kedalaman panggilan milik parent
 * tidak boleh diwarisi child. */
void eval_after_fork_child(void) {
    g_depth = 0;
    value_free(g_ret);
    g_ret = value_nil();
}
