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
 * sebelum error rekursi sempat dilaporkan. */
#define MAX_DEPTH 1500
#else
#define MAX_DEPTH 2000
#endif

static CP_TLS Value g_ret;        /* nilai return yang sedang "terbang" */
static CP_TLS int   g_depth = 0;  /* kedalaman panggilan fungsi */

static Value eval_expr(Node *n, Env *env);
static int   eval_stmt(Node *n, Env *env);
static Value builtin_print(Node *call, Env *env);
static Value builtin_push(Node *call, Env *env);
static Value builtin_keys(Node *call, Env *env);
static Value builtin_chr(Node *call, Env *env);
static Value builtin_ord(Node *call, Env *env);
static Value builtin_spawn(Node *call, Env *env);
static Value builtin_exit(Node *call, Env *env);
static Value builtin_error(Node *call, Env *env);
static Value builtin_bytes(Node *call, Env *env);
static Value builtin_tuple(Node *call, Env *env);
static Value builtin_set(Node *call, Env *env);
static Value builtin_range(Node *call, Env *env);
static Value builtin_set_add_fn(Node *call, Env *env, const char *name);
static Value builtin_set_remove_fn(Node *call, Env *env, const char *name);
static Value builtin_set_discard_fn(Node *call, Env *env, const char *name);
static Value builtin_contains_fn(Node *call, Env *env);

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

static int    g_argc = 0;      /* argumen skrip (setelah nama file) */
static char **g_argv = NULL;
void eval_set_args(int argc, char **argv) { g_argc = argc; g_argv = argv; }
int eval_arg_count(void) { return g_argc; }
const char *eval_arg_at(int index) {
    if (index < 0 || index >= g_argc || !g_argv) return NULL;
    return g_argv[index];
}
static int   is_truthy(Value c);   /* consumes (frees) its argument */

/* teks dari sebuah nilai (hasil malloc, caller free); panjang di *out_len */
static char *to_text(Value v, int *out_len) {
    char tmp[32];
    const char *t = "";
    int len = 0;
    switch (v.type) {
        case VAL_NIL:    t = "nil"; break;
        case VAL_NUMBER: snprintf(tmp, sizeof tmp, "%" PRId64, v.ival); t = tmp; break;
        case VAL_FLOAT:  snprintf(tmp, sizeof tmp, "%.15g", v.fval); t = tmp; break;
        case VAL_BOOL:   t = v.ival ? "true" : "false"; break;
        case VAL_STRING:
        case VAL_BYTES:  t = v.sval ? v.sval : ""; len = v.slen; break;
        case VAL_FUNC:   t = "<fn>"; break;
        case VAL_BUILTIN: t = "<fn>"; break;
        case VAL_TASK:   t = "<task>"; break;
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

static int values_equal(Value a, Value b) {
    return value_equals(a, b);
}

/* nama tipe yang dipakai di pesan error dan type() */
static const char *value_type_name(Value v) {
    switch (v.type) {
        case VAL_NIL:    return "nil";
        case VAL_NUMBER: return "number";
        case VAL_FLOAT:  return "float";
        case VAL_STRING: return "string";
        case VAL_BOOL:   return "boolean";
        case VAL_FUNC:   return "function";
        case VAL_BUILTIN: return "function";
        case VAL_TASK:   return "task";
        case VAL_MODULE: return "module";
        case VAL_ARRAY:  return "array";
        case VAL_DICT:   return "dictionary";
        case VAL_BYTES:  return "bytes";
        case VAL_TUPLE:  return "tuple";
        case VAL_SET:    return "set";
        case VAL_RANGE:  return "range";
        default:         return "unknown";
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

static void overflow_abort(Node *n) {
    err_node_pos(n);
    cp_report("Error line %d: integer overflow\n", n->line);
    cp_abort();
}

static int membership_check(Node *n, Value container, Value item) {
    switch (container.type) {
        case VAL_SET:
            return value_set_contains(container, item);
        case VAL_ARRAY:
        case VAL_TUPLE: {
            int count = value_collection_length(container);
            for (int i = 0; i < count; i++) {
                Value *v = value_collection_at(container, i);
                if (v && value_equals(*v, item)) return 1;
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
            err_node_pos(n);
            cp_report("Error line %d: operator 'in' requires an array, dictionary, string, "
                      "bytes, tuple, set, or range on the right, got %s\n",
                      n->line, value_type_name(container));
            cp_abort();
            return 0;
    }
}

static Value repeat_bytes_or_tuple(Node *n, Value seq, int64_t count) {
    if (count <= 0) return seq.type == VAL_BYTES ? value_bytes("", 0)
                                                 : value_collection(VAL_TUPLE);
    int len = seq.type == VAL_BYTES ? seq.slen : value_collection_length(seq);
    if (len == 0) return seq.type == VAL_BYTES ? value_bytes("", 0)
                                               : value_collection(VAL_TUPLE);
    if (count > INT_MAX / len) {
        err_node_pos(n);
        cp_report("Error line %d: repetition result is too large\n", n->line);
        cp_abort();
    }
    int total = len * (int)count;
    if (seq.type == VAL_BYTES) {
        char *buf = malloc((size_t)total + 1);
        if (!buf) {
            err_node_pos(n);
            cp_report("Error line %d: out of memory in bytes repetition\n", n->line);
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

/* Terapkan operator biner pada dua nilai yang sudah dievaluasi.
 * Pemanggil tetap memiliki l/r dan harus membebaskannya. */
static Value binary_values(Node *n, Value l, Value r) {
    Value out = value_nil();

    if (n->op == TOK_EQEQ || n->op == TOK_NEQ) {          /* == dan != untuk semua tipe */
        int eq = values_equal(l, r);
        out = value_bool(n->op == TOK_EQEQ ? eq : !eq);
    } else if (n->op == TOK_IN) {
        out = value_bool(membership_check(n, r, l));
    } else if (n->op == TOK_PLUS && l.type == VAL_BYTES && r.type == VAL_BYTES) {
        if (l.slen > INT_MAX - r.slen) {
            err_node_pos(n);
            cp_report("Error line %d: bytes concatenation is too large\n", n->line);
            cp_abort();
        }
        int total = l.slen + r.slen;
        char *buf = malloc((size_t)total + 1);
        if (!buf) {
            err_node_pos(n);
            cp_report("Error line %d: out of memory in bytes concatenation\n", n->line);
            cp_abort();
        }
        if (l.slen) memcpy(buf, l.sval, (size_t)l.slen);
        if (r.slen) memcpy(buf + l.slen, r.sval, (size_t)r.slen);
        out = value_bytes(buf, total);
        free(buf);
    } else if (n->op == TOK_PLUS && l.type == VAL_TUPLE && r.type == VAL_TUPLE) {
        int ln = value_collection_length(l), rn = value_collection_length(r);
        if (ln > INT_MAX - rn) {
            err_node_pos(n);
            cp_report("Error line %d: tuple concatenation is too large\n", n->line);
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
    } else if (n->op == TOK_STAR &&
               ((l.type == VAL_BYTES && r.type == VAL_NUMBER) ||
                (l.type == VAL_NUMBER && r.type == VAL_BYTES))) {
        out = l.type == VAL_BYTES
            ? repeat_bytes_or_tuple(n, l, r.ival)
            : repeat_bytes_or_tuple(n, r, l.ival);
    } else if (n->op == TOK_STAR &&
               ((l.type == VAL_TUPLE && r.type == VAL_NUMBER) ||
                (l.type == VAL_NUMBER && r.type == VAL_TUPLE))) {
        out = l.type == VAL_TUPLE
            ? repeat_bytes_or_tuple(n, l, r.ival)
            : repeat_bytes_or_tuple(n, r, l.ival);
    } else if (n->op == TOK_PLUS && (l.type == VAL_STRING || r.type == VAL_STRING)) {
        int lx = 0, ly = 0;
        char *x = to_text(l, &lx), *y = to_text(r, &ly);     /* string + apa saja = gabung */
        char *buf = malloc((size_t)lx + (size_t)ly + 1);
        memcpy(buf, x, (size_t)lx);
        memcpy(buf + lx, y, (size_t)ly);
        buf[lx + ly] = '\0';
        out = value_string(buf, lx + ly);
        free(x); free(y); free(buf);
    } else {
        err_node_pos(n);   /* error operator menunjuk operatornya */
        int ln = l.type == VAL_NUMBER || l.type == VAL_FLOAT;
        int rn = r.type == VAL_NUMBER || r.type == VAL_FLOAT;
        if (!ln || !rn) {
            cp_report("Error line %d: operator '%s' requires numbers, got %s and %s\n",
                      n->line, op_symbol(n->op), value_type_name(l), value_type_name(r));
            cp_abort();
        }
        double lv = l.type == VAL_FLOAT ? l.fval : l.ival;
        double rv = r.type == VAL_FLOAT ? r.fval : r.ival;
        if (n->op == TOK_PERCENT && (l.type == VAL_FLOAT || r.type == VAL_FLOAT)) {
            cp_report("Error line %d: modulo '%' requires integers, got %s and %s\n",
                      n->line, value_type_name(l), value_type_name(r));
            cp_abort();
        }
        switch (n->op) {
            case TOK_PLUS:
                if (l.type == VAL_FLOAT || r.type == VAL_FLOAT) out = value_float(lv + rv);
                else {
                    int64_t v;
                    if (!checked_add(l.ival, r.ival, &v)) overflow_abort(n);
                    out = value_number(v);
                }
                break;
            case TOK_MINUS:
                if (l.type == VAL_FLOAT || r.type == VAL_FLOAT) out = value_float(lv - rv);
                else {
                    int64_t v;
                    if (!checked_sub(l.ival, r.ival, &v)) overflow_abort(n);
                    out = value_number(v);
                }
                break;
            case TOK_STAR:
                if (l.type == VAL_FLOAT || r.type == VAL_FLOAT) out = value_float(lv * rv);
                else {
                    int64_t v;
                    if (!checked_mul(l.ival, r.ival, &v)) overflow_abort(n);
                    out = value_number(v);
                }
                break;
            case TOK_SLASH:
                if (rv == 0) { cp_report("Error line %d: division by zero\n", n->line); cp_abort(); }
                /* INT64_MIN / -1 tidak muat int64 dan menjebak SIGFPE di C. */
                if (l.type == VAL_NUMBER && r.type == VAL_NUMBER &&
                    l.ival == INT64_MIN && r.ival == -1)
                    overflow_abort(n);
                out = (l.type == VAL_NUMBER && r.type == VAL_NUMBER) ? value_number(l.ival / r.ival) : value_float(lv / rv);
                break;
            case TOK_PERCENT:
                if (r.ival == 0) { cp_report("Error line %d: modulo by zero\n", n->line); cp_abort(); }
                if (l.ival == INT64_MIN && r.ival == -1)
                    overflow_abort(n);
                out = value_number(l.ival % r.ival);
                break;
            /* Dua integer dibandingkan eksak sebagai int64; campuran
             * int/float lewat double (lv/rv). */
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
        int truthy = is_truthy(value_copy(l));
        if (n->op == TOK_AND ? !truthy : truthy) return l;
        value_free(l);
        return eval_expr(n->right, env);
    }

    Value r = eval_expr(n->right, env);
    Value out = binary_values(n, l, r);
    value_free(l);
    value_free(r);
    return out;
}

/* gabungkan semua bagian string interpolasi jadi satu string */
static Value eval_interp(Node *n, Env *env) {
    int cap = 64, len = 0;
    char *buf = malloc(cap);
    for (int i = 0; i < n->arg_count; i++) {
        Value v = eval_expr(n->args[i], env);
        int tlen = 0;
        char *txt = to_text(v, &tlen);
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
    if (g_depth >= MAX_DEPTH) {
        cp_report("Error line %d: recursion too deep (max %d)\n", call->line, MAX_DEPTH);
        value_free(f);
        cp_abort();
    }

    cp_cleanup_push(cleanup_value_free, &f);
    Env *scope = bind_function_scope(fn, call->args, call->arg_names,
                                     call->arg_name_lens, call->arg_count,
                                     env, f.env, call->line);

    Value result = value_nil();
    g_depth++;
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
    g_depth--;
    eval_scope_release(scope);
    cp_cleanup_pop(1);
    return result;
}

/* Panggil Value fungsi dari scheduler / C. Argumen dipinjam (caller tetap
 * memilikinya); binding parameter mengambil salinan Value. */
Value eval_call_value(Value fn_value, const Value *args, int nargs, int line) {
    if (fn_value.type != VAL_FUNC || !fn_value.fn) {
        cp_report("Error: coroutine target must be a function (got %s)\n",
                  value_type_name(fn_value));
        cp_abort();
    }
    Node *fn = fn_value.fn;
    if (!function_arity_valid(fn, nargs, line)) cp_abort();
    if (g_depth >= MAX_DEPTH) {
        cp_report("Error line %d: recursion too deep (max %d)\n", line, MAX_DEPTH);
        cp_abort();
    }

    Value f = value_copy(fn_value);
    cp_cleanup_push(cleanup_value_free, &f);
    Env *scope = eval_scope_new(f.env);
    for (int i = 0; i < fn->arg_count; i++) {
        Value a = i < nargs
            ? value_copy(args[i])
            : eval_expr(fn->args[i]->value, scope);
        env_define(scope, fn->args[i]->name, fn->args[i]->name_len, a);
    }

    Value result = value_nil();
    g_depth++;
    for (int i = 0; i < fn->then_branch->stmt_count; i++) {
        int sig = eval_stmt(fn->then_branch->stmts[i], scope);
        if (sig == SIG_RETURN) {
            result = g_ret;
            g_ret = value_nil();
            break;
        }
        if (sig != SIG_NONE) {
            cp_report("Error line %d: break/continue outside while\n",
                      fn->then_branch->stmts[i]->line);
            cp_abort();
        }
        cp_co_checkpoint();
    }
    g_depth--;
    eval_scope_release(scope);
    cp_cleanup_pop(1);
    return result;
}

/* Nama fungsi bawaan global -> id CP_BI_* (urutan sama dengan enum di
 * env.h); -1 kalau bukan builtin. Dipakai agar builtin bisa menjadi
 * nilai: `let f = len`. Nama yang didefinisikan user tetap menang karena
 * env dicek lebih dulu sebelum fallback ini. */
static int builtin_id_for_name(const char *name, int len) {
    static const char *const names[CP_BI_COUNT] = {
        "print", "input", "int", "float", "str", "type", "len", "argc", "arg",
        "substr", "push", "keys", "chr", "ord", "spawn", "exit", "error",
        "bytes", "tuple", "set", "range", "add", "remove", "discard", "contains",
        "set_add", "set_remove", "set_discard", "set_contains"
    };
    for (int i = 0; i < CP_BI_COUNT; i++)
        if ((int)strlen(names[i]) == len && strncmp(name, names[i], (size_t)len) == 0)
            return i;
    return -1;
}

static void need_args(Node *call, const char *name, int n) {
    if (call->arg_count != n) {
        cp_report("Error line %d: %s() requires %d argument(s)\n", call->line, name, n);
        cp_abort();
    }
}

/* input("prompt") -> string satu baris; nil kalau input habis (Ctrl+D) */
static Value builtin_input(Node *call, Env *env) {
    if (call->arg_count > 1) {
        cp_report("Error line %d: input() takes at most 1 argument (prompt)\n", call->line);
        cp_abort();
    }
    if (call->arg_count == 1) {
        Value p = eval_expr(call->args[0], env);
        value_print(p);
        value_free(p);
    }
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

/* int(x) -> angka; nil kalau tidak bisa diubah */
static Value builtin_int(Node *call, Env *env) {
    need_args(call, "int", 1);
    Value v = eval_expr(call->args[0], env);
    Value out = value_nil();
    if (v.type == VAL_NUMBER || v.type == VAL_BOOL) {
        out = value_number(v.ival);
    } else if (v.type == VAL_FLOAT) {
        /* 9223372036854775807.0 sebagai double adalah 2^63, jadi batas
         * atas harus `< 2^63` agar cast ke int64 tidak UB. */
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
    value_free(v);
    return out;
}

static int ascii_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' ||
           c == '\r' || c == '\v' || c == '\f';
}

/* Sintaks desimal yang diterima float(): [+-]? digit* [. digit*] [(e|E)[+-]?digit+],
 * dengan sedikitnya satu digit di mantissa. Menolak hex/inf/nan dan NUL. */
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

/* float(x) -> float; nil kalau tidak bisa diubah.
 * String boleh memakai tanda, titik desimal, dan eksponen (desimal saja). */
static Value builtin_float(Node *call, Env *env) {
    need_args(call, "float", 1);
    Value v = eval_expr(call->args[0], env);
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
    value_free(v);
    return out;
}

static Value builtin_str(Node *call, Env *env) {
    need_args(call, "str", 1);
    Value v = eval_expr(call->args[0], env);
    int len = 0;
    char *t = to_text(v, &len);
    Value out = value_string(t, len);
    free(t);
    value_free(v);
    return out;
}

static Value builtin_type(Node *call, Env *env) {
    need_args(call, "type", 1);
    Value v = eval_expr(call->args[0], env);
    const char *name = value_type_name(v);
    Value out = value_string(name, (int)strlen(name));
    value_free(v);
    return out;
}

static Value builtin_len(Node *call, Env *env) {
    need_args(call, "len", 1);
    Value v = eval_expr(call->args[0], env);
    int64_t native_len = 0;
    if (mp_native_len(v, &native_len)) {
        value_free(v);
        return value_number(native_len);
    }
    if (v.type == VAL_DICT) {
        Value *hook = value_dict_get(v, "__len__", 7);
        if (hook && hook->type == VAL_FUNC) {
            Value res = eval_call_value(*hook, NULL, 0, call->line);
            value_free(v);
            return res;
        }
    }
    if (v.type == VAL_STRING || v.type == VAL_BYTES) {
        Value out = value_number(v.slen);
        value_free(v);
        return out;
    }
    if (v.type == VAL_ARRAY || v.type == VAL_DICT ||
        v.type == VAL_TUPLE || v.type == VAL_SET) {
        Value out = value_number(value_collection_length(v));
        value_free(v);
        return out;
    }
    if (v.type == VAL_RANGE) {
        int64_t n = 0;
        if (!value_range_length(v, &n)) {
            value_free(v);
            cp_report("Error line %d: len() range is too large\n", call->line);
            cp_abort();
        }
        value_free(v);
        return value_number(n);
    }
    const char *got = value_type_name(v);
    value_free(v);
    cp_report("Error line %d: len() requires a string, array, or dictionary (or bytes, tuple, set, range), got %s\n",
              call->line, got);
    cp_abort();
    return value_nil();
}

/* argc() -> jumlah argumen skrip */
static Value builtin_argc(Node *call, Env *env) {
    (void)env;
    need_args(call, "argc", 0);
    return value_number(g_argc);
}

/* arg(i) -> argumen ke-i (mulai dari 0) sebagai string; nil kalau tidak ada */
static Value builtin_arg(Node *call, Env *env) {
    need_args(call, "arg", 1);
    Value a = eval_expr(call->args[0], env);
    if (a.type != VAL_NUMBER) {
        const char *got = value_type_name(a);
        value_free(a);
        cp_report("Error line %d: arg() requires a number index, got %s\n", call->line, got);
        cp_abort();
    }
    int64_t i = a.ival;
    value_free(a);
    if (i < 0 || i >= g_argc) return value_nil();
    return value_string(g_argv[i], (int)strlen(g_argv[i]));
}

/* exit([code]) -> akhiri program. Kode status default 0 (rentang 0..255).
 * Berjalan melewati finally tetapi tidak dapat ditangkap catch. */
static Value builtin_exit(Node *call, Env *env) {
    int64_t code = 0;
    if (call->arg_count > 1) {
        cp_report("Error line %d: exit() takes at most 1 argument (status code)\n",
                  call->line);
        cp_abort();
    }
    if (call->arg_count == 1) {
        Value v = eval_expr(call->args[0], env);
        if (v.type != VAL_NUMBER) {
            const char *got = value_type_name(v);
            value_free(v);
            cp_report("Error line %d: exit() requires a number status code, got %s\n",
                      call->line, got);
            cp_abort();
        }
        code = v.ival;
        value_free(v);
        if (code < 0 || code > 255) {
            cp_report("Error line %d: exit() status code must be between 0 and 255\n",
                      call->line);
            cp_abort();
        }
    }
    cp_exit_request((int)code);
    return value_nil();              /* unreachable */
}

/* error(msg) -> runtime error yang bisa ditangkap try/catch. */
static Value builtin_error(Node *call, Env *env) {
    need_args(call, "error", 1);
    Value v = eval_expr(call->args[0], env);
    if (v.type != VAL_STRING) {
        const char *got = value_type_name(v);
        value_free(v);
        cp_report("Error line %d: error() requires a string message, got %s\n",
                  call->line, got);
        cp_abort();
    }
    cp_report("Error line %d: %.*s\n", call->line, v.slen,
              v.sval ? v.sval : "");
    value_free(v);
    cp_abort();
    return value_nil();              /* unreachable */
}

static void append_iter_values(Node *call, Value src, const char *fn,
                               Value *out, int as_set) {
    #define APPEND_ONE(val) do { \
        Value _iv = (val); \
        if (as_set) { \
            if (!value_hashable(_iv)) { \
                const char *_it = value_type_name(_iv); \
                value_free(_iv); value_free(*out); \
                cp_report("Error line %d: %s() elements must be hashable, got %s\n", \
                          call->line, fn, _it); \
                cp_abort(); \
            } \
            int _r = value_set_add(out, _iv); \
            if (_r < 0) { value_free(*out); \
                cp_report("Error line %d: %s() cannot add element\n", call->line, fn); \
                cp_abort(); } \
        } else { \
            value_array_push(out, _iv); \
        } \
    } while (0)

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
                cp_report("Error line %d: %s() range is too large\n", call->line, fn);
                cp_abort();
            }
            __int128 i = src.rstart, stop = src.rstop, step = src.rstep;
            for (; step > 0 ? i < stop : i > stop; i += step)
                APPEND_ONE(value_number((int64_t)i));
            break;
        }
        default: {
            const char *got = value_type_name(src);
            cp_report("Error line %d: %s() requires an iterable value, got %s\n",
                      call->line, fn, got);
            cp_abort();
        }
    }
    #undef APPEND_ONE
}

static Value builtin_bytes(Node *call, Env *env) {
    if (call->arg_count > 1) {
        cp_report("Error line %d: bytes() takes at most 1 argument\n", call->line);
        cp_abort();
    }
    if (call->arg_count == 0) return value_bytes("", 0);
    Value v = eval_expr(call->args[0], env);
    if (v.type == VAL_STRING || v.type == VAL_BYTES) {
        Value out = value_bytes(v.sval ? v.sval : "", v.slen);
        value_free(v);
        return out;
    }
    if (v.type == VAL_NUMBER) {
        if (v.ival < 0 || v.ival > INT_MAX - 1) {
            cp_report("Error line %d: bytes() length must be a non-negative integer\n",
                      call->line);
            value_free(v);
            cp_abort();
        }
        int n = (int)v.ival;
        char *buf = n ? calloc((size_t)n, 1) : NULL;
        if (n && !buf) {
            value_free(v);
            cp_report("Error line %d: bytes() out of memory\n", call->line);
            cp_abort();
        }
        Value out = value_bytes(buf ? buf : "", n);
        free(buf);
        value_free(v);
        return out;
    }
    if (v.type == VAL_ARRAY || v.type == VAL_TUPLE || v.type == VAL_SET ||
        v.type == VAL_RANGE) {
        Value items = value_collection(VAL_ARRAY);
        append_iter_values(call, v, "bytes", &items, 0);
        int n = value_collection_length(items);
        char *buf = n ? malloc((size_t)n) : NULL;
        if (n && !buf) {
            value_free(items); value_free(v);
            cp_report("Error line %d: bytes() out of memory\n", call->line);
            cp_abort();
        }
        for (int i = 0; i < n; i++) {
            Value *item = value_collection_at(items, i);
            if (!item || item->type != VAL_NUMBER ||
                item->ival < 0 || item->ival > 255) {
                const char *got = item ? value_type_name(*item) : "nil";
                if (item && item->type == VAL_NUMBER && (item->ival < 0 || item->ival > 255))
                    got = "number outside 0..255";
                free(buf); value_free(items); value_free(v);
                cp_report("Error line %d: bytes() requires byte values 0..255, got %s\n",
                          call->line, got);
                cp_abort();
            }
            buf[i] = (char)item->ival;
        }
        Value out = value_bytes(buf ? buf : "", n);
        free(buf);
        value_free(items); value_free(v);
        return out;
    }
    const char *got = value_type_name(v);
    value_free(v);
    cp_report("Error line %d: bytes() requires a string, bytes, number, or iterable of bytes, got %s\n",
              call->line, got);
    cp_abort();
    return value_nil();
}

static Value builtin_tuple(Node *call, Env *env) {
    if (call->arg_count > 1) {
        cp_report("Error line %d: tuple() takes at most 1 argument\n", call->line);
        cp_abort();
    }
    Value out = value_collection(VAL_TUPLE);
    if (call->arg_count == 0) return out;
    Value v = eval_expr(call->args[0], env);
    append_iter_values(call, v, "tuple", &out, 0);
    value_free(v);
    return out;
}

static Value builtin_set(Node *call, Env *env) {
    if (call->arg_count > 1) {
        cp_report("Error line %d: set() takes at most 1 argument\n", call->line);
        cp_abort();
    }
    Value out = value_collection(VAL_SET);
    if (call->arg_count == 0) return out;
    Value v = eval_expr(call->args[0], env);
    append_iter_values(call, v, "set", &out, 1);
    value_free(v);
    return out;
}

static Value builtin_range(Node *call, Env *env) {
    if (call->arg_count < 1 || call->arg_count > 3) {
        cp_report("Error line %d: range() takes 1 to 3 arguments (stop | start, stop | start, step)\n",
                  call->line);
        cp_abort();
    }
    int64_t vals[3] = {0, 0, 1};
    for (int i = 0; i < call->arg_count; i++) {
        Value a = eval_expr(call->args[i], env);
        if (a.type != VAL_NUMBER) {
            const char *got = value_type_name(a);
            value_free(a);
            cp_report("Error line %d: range() argument %d must be a number, got %s\n",
                      call->line, i + 1, got);
            cp_abort();
        }
        vals[i] = a.ival;
    }
    int64_t start = 0, stop = 0, step = 1;
    if (call->arg_count == 1) stop = vals[0];
    else if (call->arg_count == 2) { start = vals[0]; stop = vals[1]; }
    else { start = vals[0]; stop = vals[1]; step = vals[2]; }
    if (step == 0) {
        cp_report("Error line %d: range() step cannot be 0\n", call->line);
        cp_abort();
    }
    return value_range(start, stop, step);
}

static Value builtin_set_add_fn(Node *call, Env *env, const char *name) {
    need_args(call, name, 2);
    Value s = eval_expr(call->args[0], env);
    if (s.type != VAL_SET) {
        const char *got = value_type_name(s);
        value_free(s);
        cp_report("Error line %d: %s() requires a set as first argument, got %s\n",
                  call->line, name, got);
        cp_abort();
    }
    Value v = eval_expr(call->args[1], env);
    if (!value_hashable(v)) {
        const char *got = value_type_name(v);
        value_free(v); value_free(s);
        cp_report("Error line %d: %s() element must be hashable, got %s\n",
                  call->line, name, got);
        cp_abort();
    }
    int r = value_set_add(&s, v);
    value_free(s);
    if (r < 0) {
        cp_report("Error line %d: %s() cannot add element\n", call->line, name);
        cp_abort();
    }
    return value_nil();
}

static Value builtin_set_remove_fn(Node *call, Env *env, const char *name) {
    need_args(call, name, 2);
    Value s = eval_expr(call->args[0], env);
    if (s.type != VAL_SET) {
        const char *got = value_type_name(s);
        value_free(s);
        cp_report("Error line %d: %s() requires a set as first argument, got %s\n",
                  call->line, name, got);
        cp_abort();
    }
    Value v = eval_expr(call->args[1], env);
    int removed = value_set_contains(s, v) ? value_set_remove(s, v) : 0;
    value_free(v);
    value_free(s);
    if (!removed) {
        cp_report("Error line %d: %s(): value not found in set\n", call->line, name);
        cp_abort();
    }
    return value_nil();
}

static Value builtin_set_discard_fn(Node *call, Env *env, const char *name) {
    need_args(call, name, 2);
    Value s = eval_expr(call->args[0], env);
    if (s.type != VAL_SET) {
        const char *got = value_type_name(s);
        value_free(s);
        cp_report("Error line %d: %s() requires a set as first argument, got %s\n",
                  call->line, name, got);
        cp_abort();
    }
    Value v = eval_expr(call->args[1], env);
    if (value_set_contains(s, v)) value_set_remove(s, v);
    value_free(v);
    value_free(s);
    return value_nil();
}

static Value builtin_contains_fn(Node *call, Env *env) {
    need_args(call, "contains", 2);
    Value container = eval_expr(call->args[0], env);
    Value item = eval_expr(call->args[1], env);
    int found = membership_check(call, container, item);
    value_free(item);
    value_free(container);
    return value_bool(found);
}

/* substr(s, start, count) -> potongan string (indeks mulai dari 0) */
static Value builtin_substr(Node *call, Env *env) {
    need_args(call, "substr", 3);
    Value s = eval_expr(call->args[0], env);
    Value a = eval_expr(call->args[1], env);
    Value c = eval_expr(call->args[2], env);
    if ((s.type != VAL_STRING && s.type != VAL_BYTES) ||
        a.type != VAL_NUMBER || c.type != VAL_NUMBER) {
        const char *st = value_type_name(s), *at = value_type_name(a), *ct = value_type_name(c);
        value_free(s); value_free(a); value_free(c);
        cp_report("Error line %d: substr() requires (string/bytes, number, number), got (%s, %s, %s)\n",
                  call->line, st, at, ct);
        cp_abort();
    }
    int len = s.slen;
    int start = a.ival < 0 ? 0 : (a.ival > len ? len : (int)a.ival);
    int64_t count = c.ival < 0 ? 0 : c.ival;
    if (count > len - start) count = len - start;
    Value out = s.type == VAL_BYTES
        ? value_bytes(s.sval ? s.sval + start : "", (int)count)
        : value_string(s.sval ? s.sval + start : "", (int)count);
    value_free(s); value_free(a); value_free(c);
    return out;
}

/* push(array, nilai) -> nil; menambah elemen di akhir array */
static Value builtin_push(Node *call, Env *env) {
    need_args(call, "push", 2);
    Value arr = eval_expr(call->args[0], env);
    if (arr.type == VAL_DICT) {
        Value *hook = value_dict_get(arr, "__push__", 8);
        if (hook && hook->type == VAL_FUNC) {
            Value v = eval_expr(call->args[1], env);
            Value args[1] = { v };
            Value res = eval_call_value(*hook, args, 1, call->line);
            value_free(res);
            value_free(v);
            value_free(arr);
            return value_nil();
        }
    }
    if (arr.type != VAL_ARRAY) {
        const char *got = value_type_name(arr);
        value_free(arr);
        cp_report("Error line %d: push() requires an array as first argument, got %s\n",
                  call->line, got);
        cp_abort();
    }
    Value v = eval_expr(call->args[1], env);
    value_array_push(&arr, v);   /* kepemilikan v dipindah ke array */
    value_free(arr);
    return value_nil();
}

/* keys(dictionary) -> array berisi nama-nama key */
static Value builtin_keys(Node *call, Env *env) {
    need_args(call, "keys", 1);
    Value d = eval_expr(call->args[0], env);
    if (d.type != VAL_DICT) {
        const char *got = value_type_name(d);
        value_free(d);
        cp_report("Error line %d: keys() requires a dictionary, got %s\n", call->line, got);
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
    value_free(d);
    return out;
}

/* chr(n) -> satu byte n (0..255) sebagai string. Byte NUL sah karena string
 * C+ menyimpan panjang eksplisit. */
static Value builtin_chr(Node *call, Env *env) {
    need_args(call, "chr", 1);
    Value v = eval_expr(call->args[0], env);
    if (v.type != VAL_NUMBER) {
        const char *got = value_type_name(v);
        value_free(v);
        cp_report("Error line %d: chr() requires a number byte, got %s\n", call->line, got);
        cp_abort();
    }
    int64_t c = v.ival;
    value_free(v);
    if (c < 0 || c > 255) {
        cp_report("Error line %d: chr() requires a byte between 0 and 255, got %" PRId64 "\n",
                  call->line, c);
        cp_abort();
    }
    char buf[2] = { (char)c, '\0' };
    return value_string(buf, 1);
}

/* ord(s) -> nilai byte pertama (0..255); nil kalau bukan string atau kosong */
static Value builtin_ord(Node *call, Env *env) {
    need_args(call, "ord", 1);
    Value v = eval_expr(call->args[0], env);
    Value out = value_nil();
    if ((v.type == VAL_STRING || v.type == VAL_BYTES) && v.slen > 0)
        out = value_number((unsigned char)v.sval[0]);
    value_free(v);
    return out;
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
    if (fn.type != VAL_FUNC) {
        const char *got = value_type_name(fn);
        value_free(fn);
        cp_report("Error line %d: spawn() requires a function, got %s\n",
                  call->line, got);
        cp_abort();
    }
    return spawn_function_call(fn, call->args + 1, NULL, NULL,
                               call->arg_count - 1, env, call->line);
}

/* ambil anggota `o.nama` dari nilai modul o (n = node NODE_MEMBER) */
static Value member_of(Node *n, Value o) {
    {
        Value out = value_nil();
        int found = 0;
        if (mp_native_member_get(o, n->name, n->name_len, &out, &found)) {
            if (found) return out;
            value_free(out);
        }
    }
    if (o.type == VAL_DICT) {
        Value *v = value_dict_get(o, n->name, n->name_len);
        if (v) return value_copy(*v);
        /* Proxy Manager memakai closure __getattr__ untuk ns.x. */
        Value *hook = value_dict_get(o, "__getattr__", 11);
        if (hook && hook->type == VAL_FUNC) {
            Value key = value_string(n->name, n->name_len);
            Value args[1] = { key };
            Value res = eval_call_value(*hook, args, 1, n->line);
            value_free(key);
            return res;
        }
        return value_nil();
    }
    if (o.type != VAL_MODULE) {
        cp_report("Error line %d: '.%.*s' can only be used on a module\n",
                n->line, n->name_len, n->name);
        cp_abort();
    }
    Value *v = env_get_local(o.env, n->name, n->name_len);
    if (!v) {
        cp_report("Error line %d: module has no member '%.*s'\n",
                n->line, n->name_len, n->name);
        cp_abort();
    }
    return value_copy(*v);
}

static Value index_of(Node *n, Env *env) {
    Value obj = eval_expr(n->left, env);
    Value key = eval_expr(n->right, env);
    Value out = value_nil();
    if (mp_native_index_get(obj, key, &out)) {
        value_free(obj); value_free(key);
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
            value_free(obj); value_free(key);
            cp_report("Error line %d: range is too large to index\n", n->line);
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
        if (hook && hook->type == VAL_FUNC) {
            Value args[1] = { key };
            out = eval_call_value(*hook, args, 1, n->line);
        } else if (key.type == VAL_STRING) {
            Value *v = value_dict_get(obj, key.sval, key.slen);
            if (v) out = value_copy(*v);
        } else if (key.type == VAL_BYTES) {
            Value *v = value_dict_get_bytes(obj, key.sval, key.slen);
            if (v) out = value_copy(*v);
        } else {
            const char *ot = value_type_name(obj), *kt = value_type_name(key);
            value_free(obj); value_free(key);
            cp_report("Error line %d: index requires array[number] or dictionary[string] "
                      "(also tuple/bytes/range[number], dictionary[bytes]), got %s[%s]\n",
                      n->line, ot, kt);
            cp_abort();
        }
    } else {
        const char *ot = value_type_name(obj), *kt = value_type_name(key);
        value_free(obj); value_free(key);
        cp_report("Error line %d: index requires array[number] or dictionary[string] "
                  "(also tuple/bytes/range[number], dictionary[bytes]), got %s[%s]\n",
                  n->line, ot, kt);
        cp_abort();
    }
    value_free(obj); value_free(key);
    return out;
}

static int assign_index(Node *n, Env *env) {
    Value obj = eval_expr(n->left->left, env);
    Value key;
    if (n->left->type == NODE_INDEX) key = eval_expr(n->left->right, env);
    else key = value_string(n->left->name, n->left->name_len);
    Value rhs = eval_expr(n->value, env);
    if (mp_native_index_set(obj, key, rhs)) {
        value_free(rhs);
        value_free(key);
        value_free(obj);
        return SIG_NONE;
    }
    if (obj.type == VAL_BYTES || obj.type == VAL_TUPLE || obj.type == VAL_RANGE) {
        const char *ot = value_type_name(obj);
        value_free(rhs); value_free(key); value_free(obj);
        cp_report("Error line %d: cannot assign to %s (immutable)\n", n->line, ot);
        cp_abort();
    }
    int ok = 0;
    if (obj.type == VAL_ARRAY && key.type == VAL_NUMBER) {
        int64_t i = key.ival;
        int64_t len = value_collection_length(obj);
        if (i < 0) i += len;
        ok = i >= 0 && i < len && i <= INT_MAX &&
             value_array_set(obj, (int)i, rhs);
    } else if (obj.type == VAL_DICT) {
        Value *hook = value_dict_get(obj, "__setindex__", 12);
        if (hook && hook->type == VAL_FUNC) {
            Value args[2] = { key, rhs };
            Value res = eval_call_value(*hook, args, 2, n->line);
            value_free(res);
            value_free(rhs);
            value_free(key);
            value_free(obj);
            return SIG_NONE;
        }
        if (key.type != VAL_STRING && key.type != VAL_BYTES) {
            const char *ot = value_type_name(obj), *kt = value_type_name(key);
            value_free(rhs); value_free(key); value_free(obj);
            cp_report("Error line %d: assignment requires array[number] or dictionary[string] "
                      "(also dictionary[bytes]), got %s[%s]\n", n->line, ot, kt);
            cp_abort();
        }
        if (key.type == VAL_BYTES)
            value_dict_set_bytes(&obj, key.sval, key.slen, rhs);
        else
            value_dict_set(&obj, key.sval, key.slen, rhs);
        ok = 1;
    } else {
        const char *ot = value_type_name(obj), *kt = value_type_name(key);
        value_free(rhs); value_free(key); value_free(obj);
        cp_report("Error line %d: assignment requires array[number] or dictionary[string] "
                  "(also dictionary[bytes]), got %s[%s]\n", n->line, ot, kt);
        cp_abort();
    }
    value_free(key);
    value_free(obj);
    if (!ok) {
        value_free(rhs);
        cp_report("Error line %d: array index is out of range\n", n->line);
        cp_abort();
    }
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

    {
        int found = 0;
        if (mp_native_member_set(obj, m->name, m->name_len, rhs, &found)) {
            value_free(rhs);
            cp_cleanup_pop(1);   /* rhs */
            cp_cleanup_pop(1);   /* obj */
            return SIG_NONE;
        }
        if (found) {
            cp_report("Error line %d: cannot assign '.%.*s' on this native object\n",
                      n->line, m->name_len, m->name);
            cp_abort();
        }
    }

    if (obj.type == VAL_DICT) {
        Value *hook = value_dict_get(obj, "__setattr__", 11);
        if (hook && hook->type == VAL_FUNC) {
            Value key = value_string(m->name, m->name_len);
            cp_cleanup_push(cleanup_value_free, &key);
            Value args[2] = { key, rhs };
            Value res = eval_call_value(*hook, args, 2, n->line);
            value_free(res);
            cp_cleanup_pop(1);   /* key */
            cp_cleanup_pop(1);   /* rhs */
            cp_cleanup_pop(1);   /* obj */
            return SIG_NONE;
        }
        value_dict_set(&obj, m->name, m->name_len, rhs);
        rhs = value_nil();       /* kepemilikan pindah ke dictionary */
        cp_cleanup_pop(1);
        cp_cleanup_pop(1);
        return SIG_NONE;
    }
    if (obj.type == VAL_MODULE) {
        env_define(obj.env, m->name, m->name_len, rhs);
        rhs = value_nil();
        cp_cleanup_pop(1);
        cp_cleanup_pop(1);
        return SIG_NONE;
    }

    const char *ot = value_type_name(obj);
    cp_report("Error line %d: member assignment '.%.*s' requires a dictionary or module, got %s\n",
              n->line, m->name_len, m->name, ot);
    cp_abort();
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
            int bid = builtin_id_for_name(n->name, n->name_len);
            if (bid < 0) {
                cp_report("Error line %d: variable '%.*s' is not defined (use let first)\n",
                          n->line, n->name_len, n->name);
                cp_abort();
            }
            cur = value_builtin(bid);
        }
        Value rhs = eval_expr(n->value, env);
        Value out = binary_values(n, cur, rhs);
        value_free(cur);
        value_free(rhs);
        if (!env_assign(env, n->name, n->name_len, out)) {
            value_free(out);
            cp_report("Error line %d: variable '%.*s' is not defined (use let first)\n",
                      n->line, n->name_len, n->name);
            cp_abort();
        }
        return SIG_NONE;
    }

    Value obj = eval_expr(n->left->left, env);
    Value key;
    if (n->left->type == NODE_INDEX) key = eval_expr(n->left->right, env);
    else key = value_string(n->left->name, n->left->name_len);

    if (mp_native_is_indexable(obj)) {
        Value cur = value_nil();
        if (!mp_native_index_get(obj, key, &cur))
            cur = value_nil();
        Value rhs = eval_expr(n->value, env);
        Value out = binary_values(n, cur, rhs);
        value_free(cur);
        value_free(rhs);
        if (!mp_native_index_set(obj, key, out)) {
            value_free(out);
            value_free(key);
            value_free(obj);
            cp_report("Error line %d: native index is out of range\n", n->line);
            cp_abort();
        }
        value_free(out);
        value_free(key);
        value_free(obj);
        return SIG_NONE;
    }

    if (obj.type == VAL_BYTES || obj.type == VAL_TUPLE || obj.type == VAL_RANGE) {
        const char *ot = value_type_name(obj);
        value_free(key);
        value_free(obj);
        cp_report("Error line %d: cannot assign to %s (immutable)\n", n->line, ot);
        cp_abort();
    }

    if (obj.type == VAL_DICT) {
        Value *gethook = value_dict_get(obj, "__getindex__", 12);
        Value *sethook = value_dict_get(obj, "__setindex__", 12);
        if (gethook && gethook->type == VAL_FUNC &&
            sethook && sethook->type == VAL_FUNC) {
            Value gargs[1] = { key };
            Value cur = eval_call_value(*gethook, gargs, 1, n->line);
            Value rhs = eval_expr(n->value, env);
            Value out = binary_values(n, cur, rhs);
            value_free(cur);
            value_free(rhs);
            Value sargs[2] = { key, out };
            Value res = eval_call_value(*sethook, sargs, 2, n->line);
            value_free(res);
            value_free(out);
            value_free(key);
            value_free(obj);
            return SIG_NONE;
        }
    }
    int is_array = obj.type == VAL_ARRAY && key.type == VAL_NUMBER;
    int is_dict = obj.type == VAL_DICT &&
                  (key.type == VAL_STRING || key.type == VAL_BYTES);
    if (!is_array && !is_dict) {
        const char *ot = value_type_name(obj), *kt = value_type_name(key);
        value_free(key);
        value_free(obj);
        cp_report("Error line %d: compound assignment requires array[number] or dictionary[string] "
                  "(also dictionary[bytes]), got %s[%s]\n", n->line, ot, kt);
        cp_abort();
    }

    Value cur = value_nil();
    int64_t ai = key.ival;
    if (is_array) {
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

    Value rhs = eval_expr(n->value, env);
    Value out = binary_values(n, cur, rhs);
    value_free(cur);
    value_free(rhs);

    int ok = 0;
    if (is_array)
        ok = ai >= 0 && ai <= INT_MAX &&
             value_array_set(obj, (int)ai, out);
    else {
        if (key.type == VAL_BYTES)
            value_dict_set_bytes(&obj, key.sval, key.slen, out);
        else
            value_dict_set(&obj, key.sval, key.slen, out);
        ok = 1;
    }
    value_free(key);
    value_free(obj);
    if (!ok) {
        value_free(out);
        cp_report("Error line %d: array index is out of range\n", n->line);
        cp_abort();
    }
    return SIG_NONE;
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
    switch (id) {
        case CP_BI_PRINT:  return builtin_print(call, env);
        case CP_BI_INPUT:  return builtin_input(call, env);
        case CP_BI_INT:    return builtin_int(call, env);
        case CP_BI_FLOAT:  return builtin_float(call, env);
        case CP_BI_STR:    return builtin_str(call, env);
        case CP_BI_TYPE:   return builtin_type(call, env);
        case CP_BI_LEN:    return builtin_len(call, env);
        case CP_BI_ARGC:   return builtin_argc(call, env);
        case CP_BI_ARG:    return builtin_arg(call, env);
        case CP_BI_SUBSTR: return builtin_substr(call, env);
        case CP_BI_PUSH:   return builtin_push(call, env);
        case CP_BI_KEYS:   return builtin_keys(call, env);
        case CP_BI_CHR:    return builtin_chr(call, env);
        case CP_BI_ORD:    return builtin_ord(call, env);
        case CP_BI_SPAWN:  return builtin_spawn(call, env);
        case CP_BI_EXIT:   return builtin_exit(call, env);
        case CP_BI_ERROR:  return builtin_error(call, env);
        case CP_BI_BYTES:  return builtin_bytes(call, env);
        case CP_BI_TUPLE:  return builtin_tuple(call, env);
        case CP_BI_SET:    return builtin_set(call, env);
        case CP_BI_RANGE:  return builtin_range(call, env);
        case CP_BI_ADD:
        case CP_BI_SET_ADD: return builtin_set_add_fn(call, env, "add");
        case CP_BI_REMOVE:
        case CP_BI_SET_REMOVE: return builtin_set_remove_fn(call, env, "remove");
        case CP_BI_DISCARD:
        case CP_BI_SET_DISCARD: return builtin_set_discard_fn(call, env, "discard");
        case CP_BI_CONTAINS:
        case CP_BI_SET_CONTAINS: return builtin_contains_fn(call, env);
        default:           break;
    }
    cp_report("Error line %d: unknown builtin function\n", call->line);
    cp_abort();
    return value_nil();
}

static int name_is(const char *s, int len, const char *lit) {
    return len == (int)strlen(lit) && strncmp(s, lit, (size_t)len) == 0;
}

static Value call_set_method(Node *n, Env *env, Value set) {
    if (call_has_kwargs(n)) {
        err_node_pos(n->left);
        cp_report("Error line %d: set method does not accept keyword arguments\n", n->line);
        cp_abort();
    }
    Node *m = n->left;
    int is_add = name_is(m->name, m->name_len, "add");
    int is_remove = name_is(m->name, m->name_len, "remove");
    int is_discard = name_is(m->name, m->name_len, "discard");
    int is_contains = name_is(m->name, m->name_len, "contains");
    if (!is_add && !is_remove && !is_discard && !is_contains) {
        err_node_pos(m);
        cp_report("Error line %d: set has no method '%.*s'\n",
                  m->line, m->name_len, m->name);
        cp_abort();
    }
    if (n->arg_count != 1) {
        err_node_pos(m);
        cp_report("Error line %d: set.%.*s() requires 1 argument\n",
                  n->line, m->name_len, m->name);
        cp_abort();
    }
    Value v = eval_expr(n->args[0], env);
    if (is_contains) {
        int found = value_set_contains(set, v);
        value_free(v);
        return value_bool(found);
    }
    if (is_add) {
        if (!value_hashable(v)) {
            const char *got = value_type_name(v);
            value_free(v);
            err_node_pos(m);
            cp_report("Error line %d: set.add() element must be hashable, got %s\n",
                      n->line, got);
            cp_abort();
        }
        value_set_add(&set, v); /* mengambil kepemilikan v */
        return value_nil();
    }
    if (is_remove) {
        int found = value_set_contains(set, v);
        if (found) value_set_remove(set, v);
        value_free(v);
        if (!found) {
            err_node_pos(m);
            cp_report("Error line %d: set.remove(): value not found in set\n", n->line);
            cp_abort();
        }
        return value_nil();
    }
    if (value_set_contains(set, v)) value_set_remove(set, v);
    value_free(v);
    return value_nil();
}

static Value eval_call(Node *n, Env *env) {
    Value f;
    if (n->left->type == NODE_MEMBER) {
        Value o = eval_expr(n->left->left, env);   /* objek dihitung sekali saja */
        if (o.type == VAL_SET) {
            Value r = call_set_method(n, env, o);
            value_free(o);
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
                    value_free(o);
                    cp_report("Error line %d: out of memory preparing native call\n", n->line);
                    cp_abort();
                }
                ValueArgsCleanup cleanup = { .values = args, .count = argc };
                cp_cleanup_push(cleanup_value_args, &cleanup);
                for (int i = 0; i < argc; i++) args[i] = eval_expr(n->args[i], env);
                Value r = mp_native_object_call(n->line, o, n->left->name,
                                                n->left->name_len, args, argc);
                cp_cleanup_pop(1);
                value_free(o);
                return r;
            }
            Value r = call_native(n, env, o.env->native);
            value_free(o);
            return r;
        }
        f = member_of(n->left, o);
        value_free(o);
    } else {
        f = eval_expr(n->left, env);
    }
    if (f.type == VAL_BUILTIN) {
        int id = (int)f.ival;
        value_free(f);
        return call_builtin_value(id, n, env);
    }
    if (f.type != VAL_FUNC) {
        err_node_pos(n->left);
        const char *got = value_type_name(f);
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
                int bid = builtin_id_for_name(n->name, n->name_len);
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
            if (n->op == TOK_NOT) return value_bool(!is_truthy(v));
            if (v.type != VAL_NUMBER && v.type != VAL_FLOAT) {
                cp_report("Error line %d: unary '-' requires a number, got %s\n",
                          n->line, value_type_name(v));
                cp_abort();
            }
            if (v.type == VAL_FLOAT) v.fval = -v.fval;
            /* -INT64_MIN tidak muat di int64: overflow, bukan wrap.
             * Literal -9223372036854775808 tidak melewati jalur ini
             * (dilipat parser). */
            else if (v.ival == INT64_MIN) overflow_abort(n);
            else v.ival = -v.ival;
            return v;
        }
        case NODE_BINARY: return eval_binary(n, env);
        case NODE_CALL:   return eval_call(n, env);
        case NODE_FUNC:   /* fungsi anonim / nilai fungsi */
            return value_func(n, env);
        default:
            cp_report("Eval error: unexpected node\n");
            cp_abort();
    }
}

static Value builtin_print(Node *call, Env *env) {
    for (int i = 0; i < call->arg_count; i++) {
        if (i > 0) printf(" ");
        Value v = eval_expr(call->args[i], env);
        value_print(v);
        value_free(v);
    }
    printf("\n");
    return value_nil();
}

static int is_truthy(Value c) {
    int t = 1;
    switch (c.type) {
        case VAL_NIL:    t = 0; break;
        case VAL_BOOL:
        case VAL_NUMBER: t = c.ival != 0; break;
        case VAL_FLOAT: t = c.fval != 0; break;
        case VAL_STRING:
        case VAL_BYTES: t = c.slen > 0; break;
        case VAL_ARRAY: case VAL_DICT:
        case VAL_TUPLE: case VAL_SET:
            t = value_collection_length(c) != 0; break;
        case VAL_RANGE: {
            int64_t n = 0;
            t = value_range_length(c, &n) ? n > 0 : 1;
            break;
        }
        default: break;
    }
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
    if (v->type != VAL_FUNC) {
        cp_report("Error line %d: with protocol field '%s' must be a function, got %s\n",
                  n->line, name, value_type_name(*v));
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
    if (obj.type != VAL_DICT) {
        cp_report("Error line %d: with protocol requires a dictionary with '__enter__' and '__exit__', got %s\n",
                  n->line, value_type_name(obj));
        cp_abort();
    }
    Value *enter = with_protocol_field(n, obj, "__enter__", 9);
    Value *exitp = with_protocol_field(n, obj, "__exit__", 8);

    /* Simpan salinan __exit__ agar tetap valid walau __enter__ mengubah dict. */
    Value exit_fn = value_copy(*exitp);
    cp_cleanup_push(cleanup_value_free, &exit_fn);
    Env *scope = eval_scope_new(env);
    Value entered = eval_call_value(*enter, NULL, 0, n->line);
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
    const char *got = value_type_name(items);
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
        case NODE_RETURN: {
            value_free(g_ret);
            g_ret = n->value ? eval_expr(n->value, env) : value_nil();
            return SIG_RETURN;
        }
        case NODE_IMPORT:
            module_import(n, env);
            return SIG_NONE;
        case NODE_IF: {
            int truthy = is_truthy(eval_expr(n->cond, env));
            if (truthy && n->then_branch) return eval_block(n->then_branch, env);
            if (!truthy && n->else_branch) return eval_block(n->else_branch, env);
            return SIG_NONE;
        }
        case NODE_WHILE: {
            while (is_truthy(eval_expr(n->cond, env))) {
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
            case NODE_LET: case NODE_ASSIGN: case NODE_INDEX_ASSIGN: case NODE_MEMBER_ASSIGN: case NODE_COMPOUND_ASSIGN: case NODE_FUNC: case NODE_RETURN:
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
                else if (v.type != VAL_NIL) { value_print(v); printf("\n"); }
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
static void bind_file_constant(Env *env) {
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
    bind_file_constant(env);
    for (int i = 0; i < prog->stmt_count; i++)
        exec_top(prog->stmts[i], env, 0);
}

void eval_repl(Node *prog, Env *env) {
    bind_file_constant(env);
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
