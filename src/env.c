#include "env.h"
#include "object.h"
#include "context.h"
#include "error.h"
#include <limits.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

struct Collection {
    int count, cap, refs;
    Value *items;
    char **keys;             /* NULL for non-dictionary collections */
    int *key_lens;           /* byte length for dictionary keys */
    unsigned char *key_is_bytes; /* 1 kalau key dictionary bertipe bytes */
};

static Value base(ValueType t) {
    Value x;
    x.type = t; x.ival = 0; x.fval = 0; x.sval = NULL; x.slen = 0;
    x.fn = NULL; x.vmfn = NULL; x.env = NULL; x.collection = NULL;
    x.rstart = 0; x.rstop = 0; x.rstep = 1;
    x.klass = NULL; x.inst = NULL; x.bound = NULL; x.prop = NULL;
    return x;
}

Value value_number(int64_t v) { Value x = base(VAL_NUMBER); x.ival = v; return x; }
Value value_float(double v) { Value x = base(VAL_FLOAT); x.fval = v; return x; }
Value value_bool(int v)   { Value x = base(VAL_BOOL);   x.ival = v; return x; }
Value value_nil(void)     { return base(VAL_NIL); }

Value value_string(const char *s, int len) {
    Value x = base(VAL_STRING);
    if (len < 0) len = 0;
    x.sval = malloc((size_t)len + 1);
    if (!x.sval) { cp_report("Error: out of memory allocating string\n"); cp_abort(); }
    if (len > 0 && s) memcpy(x.sval, s, (size_t)len);
    x.sval[len] = '\0';
    x.slen = len;
    return x;
}

Value value_bytes(const char *s, int len) {
    Value x = base(VAL_BYTES);
    if (len < 0) len = 0;
    x.sval = malloc((size_t)len + 1);
    if (!x.sval) { cp_report("Error: out of memory allocating bytes\n"); cp_abort(); }
    if (len > 0 && s) memcpy(x.sval, s, (size_t)len);
    x.sval[len] = '\0';
    x.slen = len;
    return x;
}

Value value_range(int64_t start, int64_t stop, int64_t step) {
    Value x = base(VAL_RANGE);
    x.rstart = start;
    x.rstop = stop;
    x.rstep = step;
    return x;
}

char *value_bytes_repr(const char *s, int len, int *out_len) {
    static const char HEX[] = "0123456789abcdef";
    if (len < 0) len = 0;
    if (len > (INT_MAX - 4) / 4) {
        cp_report("Error: bytes value is too large to repr\n");
        cp_abort();
    }
    char *out = malloc((size_t)len * 4 + 4);
    if (!out) { cp_report("Error: out of memory allocating bytes repr\n"); cp_abort(); }
    int o = 0;
    out[o++] = 'b';
    out[o++] = '\'';
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)(s ? s[i] : 0);
        switch (c) {
        case '\\': out[o++] = '\\'; out[o++] = '\\'; break;
        case '\'': out[o++] = '\\'; out[o++] = '\''; break;
        case '\t': out[o++] = '\\'; out[o++] = 't'; break;
        case '\n': out[o++] = '\\'; out[o++] = 'n'; break;
        case '\r': out[o++] = '\\'; out[o++] = 'r'; break;
        default:
            if (c >= 0x20 && c <= 0x7e) out[o++] = (char)c;
            else {
                out[o++] = '\\'; out[o++] = 'x';
                out[o++] = HEX[c >> 4]; out[o++] = HEX[c & 15];
            }
            break;
        }
    }
    out[o++] = '\'';
    out[o] = '\0';
    if (out_len) *out_len = o;
    return out;
}

Value value_func(struct Node *fn, struct Env *closure) {
    Value x = base(VAL_FUNC);
    x.fn = fn;
    x.env = closure;
    env_capture(closure);   /* closure menahan env + parent chain-nya */
    return x;
}

Value value_builtin(int id) {
    Value x = base(VAL_BUILTIN);
    x.ival = id;
    return x;
}

Value value_task(int id) {
    Value x = base(VAL_TASK);
    x.ival = id;
    return x;
}

Value value_module(struct Env *env) {
    Value x = base(VAL_MODULE);
    x.env = env;
    env_capture(env);   /* setiap Value modul memegang referensi ke env-nya */
    return x;
}

Value value_collection(ValueType type) {
    Value x = base(type);
    x.collection = calloc(1, sizeof(struct Collection));
    x.collection->refs = 1;
    return x;
}

int value_array_set(Value array, int index, Value v) {
    if (array.type != VAL_ARRAY || !array.collection || index < 0 ||
        index >= array.collection->count) return 0;
    value_free(array.collection->items[index]);
    array.collection->items[index] = v;
    return 1;
}

void value_array_push(Value *array, Value v) {
    struct Collection *c = array->collection;
    if (c->count >= c->cap) {
        c->cap = c->cap ? c->cap * 2 : 4;
        c->items = realloc(c->items, sizeof(Value) * (size_t)c->cap);
    }
    c->items[c->count++] = v;
}

static void value_dict_set_typed(Value *dict, const char *key, int len,
                                 Value v, int is_bytes) {
    struct Collection *c = dict->collection;
    if (len < 0) len = 0;
    for (int i = 0; i < c->count; i++) {
        if ((int)c->key_is_bytes[i] == is_bytes && c->key_lens[i] == len &&
            (len == 0 || memcmp(c->keys[i], key, (size_t)len) == 0)) {
            value_free(c->items[i]);
            c->items[i] = v;
            return;
        }
    }
    if (c->count >= c->cap) {
        c->cap = c->cap ? c->cap * 2 : 4;
        c->items = realloc(c->items, sizeof(Value) * (size_t)c->cap);
        c->keys = realloc(c->keys, sizeof(char *) * (size_t)c->cap);
        c->key_lens = realloc(c->key_lens, sizeof(int) * (size_t)c->cap);
        c->key_is_bytes = realloc(c->key_is_bytes, sizeof(unsigned char) * (size_t)c->cap);
    }
    c->keys[c->count] = malloc((size_t)len + 1);
    if (len > 0 && key) memcpy(c->keys[c->count], key, (size_t)len);
    c->keys[c->count][len] = '\0';
    c->key_lens[c->count] = len;
    c->key_is_bytes[c->count] = (unsigned char)(is_bytes ? 1 : 0);
    c->items[c->count++] = v;
}

void value_dict_set(Value *dict, const char *key, int len, Value v) {
    if (!dict || dict->type != VAL_DICT || !dict->collection) { value_free(v); return; }
    value_dict_set_typed(dict, key, len, v, 0);
}

void value_dict_set_bytes(Value *dict, const char *key, int len, Value v) {
    if (!dict || dict->type != VAL_DICT || !dict->collection) { value_free(v); return; }
    value_dict_set_typed(dict, key, len, v, 1);
}

static Value *value_dict_get_typed(Value dict, const char *key, int len, int is_bytes) {
    if (dict.type != VAL_DICT || !dict.collection) return NULL;
    if (len < 0) len = 0;
    for (int i = 0; i < dict.collection->count; i++)
        if ((int)dict.collection->key_is_bytes[i] == is_bytes &&
            dict.collection->key_lens[i] == len &&
            (len == 0 || memcmp(dict.collection->keys[i], key, (size_t)len) == 0))
            return &dict.collection->items[i];
    return NULL;
}

Value *value_dict_get(Value dict, const char *key, int len) {
    return value_dict_get_typed(dict, key, len, 0);
}

Value *value_dict_get_bytes(Value dict, const char *key, int len) {
    return value_dict_get_typed(dict, key, len, 1);
}

int value_collection_length(Value v) {
    return (v.type == VAL_ARRAY || v.type == VAL_DICT ||
            v.type == VAL_TUPLE || v.type == VAL_SET) && v.collection
        ? v.collection->count : 0;
}
Value *value_collection_at(Value v, int index) {
    if (!v.collection || index < 0 || index >= v.collection->count) return NULL;
    return &v.collection->items[index];
}

int value_collection_remove_at(Value v, int index) {
    if ((v.type != VAL_ARRAY && v.type != VAL_TUPLE &&
         v.type != VAL_SET) || !v.collection) return 0;
    struct Collection *c = v.collection;
    if (index < 0 || index >= c->count) return 0;
    value_free(c->items[index]);
    if (index + 1 < c->count)
        memmove(&c->items[index], &c->items[index + 1],
                sizeof(Value) * (size_t)(c->count - index - 1));
    c->count--;
    return 1;
}
const char *value_collection_key(Value v, int index) {
    if (v.type != VAL_DICT || !v.collection || index < 0 || index >= v.collection->count) return NULL;
    return v.collection->keys[index];
}
int value_collection_key_length(Value v, int index) {
    if (v.type != VAL_DICT || !v.collection || index < 0 || index >= v.collection->count) return 0;
    return v.collection->key_lens[index];
}
int value_collection_key_is_bytes(Value v, int index) {
    if (v.type != VAL_DICT || !v.collection || index < 0 || index >= v.collection->count) return 0;
    return v.collection->key_is_bytes ? v.collection->key_is_bytes[index] : 0;
}

int value_hashable(Value v) {
    switch (v.type) {
        case VAL_NIL:
        case VAL_BOOL:
        case VAL_NUMBER:
        case VAL_FLOAT:
        case VAL_STRING:
        case VAL_BYTES:
        case VAL_RANGE:
            return 1;
        case VAL_TUPLE:
            if (!v.collection) return 1;
            for (int i = 0; i < v.collection->count; i++)
                if (!value_hashable(v.collection->items[i])) return 0;
            return 1;
        default:
            return 0;
    }
}

int value_equals(Value a, Value b) {
    if (a.type == VAL_NUMBER && b.type == VAL_NUMBER)
        return a.ival == b.ival;
    if ((a.type == VAL_NUMBER || a.type == VAL_FLOAT) &&
        (b.type == VAL_NUMBER || b.type == VAL_FLOAT)) {
        double x = a.type == VAL_FLOAT ? a.fval : (double)a.ival;
        double y = b.type == VAL_FLOAT ? b.fval : (double)b.ival;
        return x == y;
    }
    if (a.type != b.type) return 0;
    switch (a.type) {
        case VAL_NIL:    return 1;
        case VAL_NUMBER:
        case VAL_BOOL:   return a.ival == b.ival;
        case VAL_FLOAT:  return a.fval == b.fval;
        case VAL_STRING:
        case VAL_BYTES:
            if (a.slen != b.slen) return 0;
            if (a.slen == 0) return 1;
            return a.sval && b.sval &&
                   memcmp(a.sval, b.sval, (size_t)a.slen) == 0;
        case VAL_FUNC:   return a.fn == b.fn && a.env == b.env;
        case VAL_VM_FUNC: return a.vmfn == b.vmfn;
        case VAL_BUILTIN: return a.ival == b.ival;
        case VAL_TASK:   return a.ival == b.ival;
        case VAL_MODULE: return a.env == b.env;
        case VAL_CLASS: return a.klass == b.klass;
        case VAL_INSTANCE: return a.inst == b.inst;
        case VAL_BOUND_METHOD: return a.bound == b.bound;
        case VAL_PROPERTY: return a.prop == b.prop;
        case VAL_ARRAY: case VAL_DICT: return a.collection == b.collection;
        case VAL_RANGE:
            return a.rstart == b.rstart && a.rstop == b.rstop && a.rstep == b.rstep;
        case VAL_TUPLE: {
            int n = value_collection_length(a);
            if (n != value_collection_length(b)) return 0;
            for (int i = 0; i < n; i++)
                if (!value_equals(a.collection->items[i], b.collection->items[i]))
                    return 0;
            return 1;
        }
        case VAL_SET: {
            int n = value_collection_length(a);
            if (n != value_collection_length(b)) return 0;
            for (int i = 0; i < n; i++) {
                int found = 0;
                for (int j = 0; j < n; j++)
                    if (value_equals(a.collection->items[i], b.collection->items[j])) {
                        found = 1; break;
                    }
                if (!found) return 0;
            }
            return 1;
        }
        default: return 0;
    }
}

int value_set_contains(Value set, Value v) {
    if (set.type != VAL_SET || !set.collection) return 0;
    for (int i = 0; i < set.collection->count; i++)
        if (value_equals(set.collection->items[i], v)) return 1;
    return 0;
}

/* Selalu mengambil kepemilikan v (dibebaskan kalau duplikat/tidak valid).
 * Return: 1 ditambahkan, 0 duplikat, -1 bukan set atau elemen tidak hashable. */
int value_set_add(Value *set, Value v) {
    if (!set || set->type != VAL_SET || !set->collection) { value_free(v); return -1; }
    if (!value_hashable(v)) { value_free(v); return -1; }
    for (int i = 0; i < set->collection->count; i++)
        if (value_equals(set->collection->items[i], v)) { value_free(v); return 0; }
    value_array_push(set, v);
    return 1;
}

int value_set_remove(Value set, Value v) {
    if (set.type != VAL_SET || !set.collection) return 0;
    struct Collection *c = set.collection;
    for (int i = 0; i < c->count; i++) {
        if (value_equals(c->items[i], v)) {
            value_free(c->items[i]);
            if (i + 1 < c->count)
                memmove(&c->items[i], &c->items[i + 1],
                        sizeof(Value) * (size_t)(c->count - i - 1));
            c->count--;
            return 1;
        }
    }
    return 0;
}

int value_range_length(Value v, int64_t *out) {
    if (v.type != VAL_RANGE || v.rstep == 0) return 0;
    __int128 start = v.rstart, stop = v.rstop, step = v.rstep;
    __int128 len = 0;
    if (step > 0) {
        if (start < stop) len = (stop - start - 1) / step + 1;
    } else {
        if (start > stop) len = (start - stop - 1) / (-step) + 1;
    }
    if (len < 0 || len > INT64_MAX) return 0;
    if (out) *out = (int64_t)len;
    return 1;
}

/* String diduplikasi; array/dictionary berbagi storage dengan reference count.
 * Function dan module memegang referensi ke Env-nya (lihat env_capture). */
void cp_vm_closure_retain(void *vmfn);
void cp_vm_closure_release(void *vmfn);

Value value_copy(Value v) {
    if (v.type == VAL_STRING)
        return value_string(v.sval ? v.sval : "", v.slen);
    if (v.type == VAL_BYTES)
        return value_bytes(v.sval ? v.sval : "", v.slen);
    if ((v.type == VAL_ARRAY || v.type == VAL_DICT ||
         v.type == VAL_TUPLE || v.type == VAL_SET) && v.collection) {
        v.collection->refs++;
        return v;
    }
    if ((v.type == VAL_FUNC || v.type == VAL_MODULE) && v.env)
        env_capture(v.env);
    if (v.type == VAL_VM_FUNC && v.vmfn)
        cp_vm_closure_retain(v.vmfn);
    if (v.type == VAL_CLASS) cp_class_retain(v.klass);
    if (v.type == VAL_INSTANCE) cp_instance_retain(v.inst);
    if (v.type == VAL_BOUND_METHOD) cp_bound_method_retain(v.bound);
    if (v.type == VAL_PROPERTY) cp_property_retain(v.prop);
    return v;
}

/* Salinan dalam untuk batas konteks (mis. hasil dari thread pool di batch B6):
 * string dan collection diduplikasi rekursif. Function dan module dibagi
 * karena AST dan Env modul tidak boleh diduplikasi tanpa menyalin scope. */
Value value_clone_deep(Value v) {
    switch (v.type) {
        case VAL_STRING:
            return value_string(v.sval ? v.sval : "", v.slen);
        case VAL_BYTES:
            return value_bytes(v.sval ? v.sval : "", v.slen);
        case VAL_TUPLE: {
            Value out = value_collection(VAL_TUPLE);
            for (int i = 0; i < value_collection_length(v); i++)
                value_array_push(&out, value_clone_deep(v.collection->items[i]));
            return out;
        }
        case VAL_SET: {
            Value out = value_collection(VAL_SET);
            for (int i = 0; i < value_collection_length(v); i++)
                value_array_push(&out, value_clone_deep(v.collection->items[i]));
            return out;
        }
        case VAL_ARRAY: {
            Value out = value_collection(VAL_ARRAY);
            for (int i = 0; i < value_collection_length(v); i++)
                value_array_push(&out, value_clone_deep(v.collection->items[i]));
            return out;
        }
        case VAL_DICT: {
            Value out = value_collection(VAL_DICT);
            for (int i = 0; i < value_collection_length(v); i++) {
                Value child = value_clone_deep(v.collection->items[i]);
                if (value_collection_key_is_bytes(v, i))
                    value_dict_set_bytes(&out, v.collection->keys[i],
                                         v.collection->key_lens[i], child);
                else
                    value_dict_set(&out, v.collection->keys[i],
                                   v.collection->key_lens[i], child);
            }
            return out;
        }
        default:
            return value_copy(v);
    }
}

void value_free(Value v) {
    if ((v.type == VAL_STRING || v.type == VAL_BYTES) && v.sval) free(v.sval);
    if ((v.type == VAL_FUNC || v.type == VAL_MODULE) && v.env)
        env_uncapture(v.env);
    if (v.type == VAL_VM_FUNC && v.vmfn)
        cp_vm_closure_release(v.vmfn);
    if (v.type == VAL_CLASS) cp_class_release(v.klass);
    if (v.type == VAL_INSTANCE) cp_instance_release(v.inst);
    if (v.type == VAL_BOUND_METHOD) cp_bound_method_release(v.bound);
    if (v.type == VAL_PROPERTY) cp_property_release(v.prop);
    if ((v.type == VAL_ARRAY || v.type == VAL_DICT ||
         v.type == VAL_TUPLE || v.type == VAL_SET) && v.collection &&
        --v.collection->refs == 0) {
        for (int i = 0; i < v.collection->count; i++) {
            value_free(v.collection->items[i]);
            if (v.collection->keys) free(v.collection->keys[i]);
        }
        free(v.collection->items);
        free(v.collection->keys);
        free(v.collection->key_lens);
        free(v.collection->key_is_bytes);
        free(v.collection);
    }
}

const char *value_response_text(Value v) {
    if (v.type != VAL_MODULE || !v.env || !v.env->native || strcmp(v.env->native, "response") != 0)
        return NULL;
    Value *t = env_get_local(v.env, "text", 4);
    return (t && t->type == VAL_STRING) ? t->sval : "";
}

int value_response_text_length(Value v) {
    if (!value_response_text(v)) return 0;
    Value *t = env_get_local(v.env, "text", 4);
    return t && t->type == VAL_STRING ? t->slen : 0;
}

void value_print(Value v) {
    switch (v.type) {
        case VAL_NIL:    printf("nil"); break;
        case VAL_NUMBER: printf("%" PRId64, v.ival); break;
        case VAL_FLOAT:  printf("%.15g", v.fval); break;
        case VAL_BOOL:   printf(v.ival ? "true" : "false"); break;
        case VAL_STRING:
        case VAL_BYTES:  if (v.sval) fwrite(v.sval, 1, (size_t)v.slen, stdout); break;
        case VAL_FUNC:   printf("<fn>"); break;
        case VAL_VM_FUNC: printf("<fn>"); break;
        case VAL_BUILTIN: printf("<fn>"); break;
        case VAL_TASK:   printf("<task>"); break;
        case VAL_CLASS:
            if (v.klass) printf("<class %s>", v.klass->name ? v.klass->name : "?");
            else printf("<class>");
            break;
        case VAL_INSTANCE:
            if (v.inst && v.inst->klass) printf("<instance %s>", v.inst->klass->name ? v.inst->klass->name : "?");
            else printf("<instance>");
            break;
        case VAL_BOUND_METHOD:
            if (v.bound && v.bound->owner)
                printf("<bound method %s.%.*s>", v.bound->owner->name ? v.bound->owner->name : "?",
                       v.bound->name_len, v.bound->name ? v.bound->name : "");
            else printf("<bound method>");
            break;
        case VAL_PROPERTY:
            printf("<property>");
            break;
        case VAL_MODULE: {
            const char *rt = value_response_text(v);
            if (rt) fwrite(rt, 1, (size_t)value_response_text_length(v), stdout);
            else printf("<module>");
            break;
        }
        case VAL_ARRAY:
            printf("[");
            for (int i = 0; v.collection && i < v.collection->count; i++) {
                if (i) printf(", ");
                value_print(v.collection->items[i]);
            }
            printf("]");
            break;
        case VAL_DICT:
            printf("{");
            for (int i = 0; v.collection && i < v.collection->count; i++) {
                if (i) printf(", ");
                fwrite(v.collection->keys[i], 1,
                       (size_t)v.collection->key_lens[i], stdout);
                printf(": ");
                value_print(v.collection->items[i]);
            }
            printf("}");
            break;
        case VAL_TUPLE:
            printf("(");
            for (int i = 0; v.collection && i < v.collection->count; i++) {
                if (i) printf(", ");
                value_print(v.collection->items[i]);
            }
            if (v.collection && v.collection->count == 1) printf(",");
            printf(")");
            break;
        case VAL_SET:
            if (!v.collection || v.collection->count == 0) {
                printf("set()");
                break;
            }
            printf("{");
            for (int i = 0; i < v.collection->count; i++) {
                if (i) printf(", ");
                value_print(v.collection->items[i]);
            }
            printf("}");
            break;
        case VAL_RANGE:
            if (v.rstep == 1) printf("range(%" PRId64 ", %" PRId64 ")", v.rstart, v.rstop);
            else printf("range(%" PRId64 ", %" PRId64 ", %" PRId64 ")",
                        v.rstart, v.rstop, v.rstep);
            break;
    }
}

Env *env_new(Env *parent) {
    Env *e = calloc(1, sizeof(Env));
    e->parent = parent;
    e->refs = 1;          /* dimiliki oleh scope yang membuatnya */
    e->cap = 8;
    e->names = malloc(sizeof(char*) * e->cap);
    e->values = malloc(sizeof(Value) * e->cap);
    e->count = 0;
    return e;
}

void env_capture(Env *e) {
    for (; e; e = e->parent)
        if (e->refs > 0) e->refs++;
}

/* Env yang refs-nya mencapai 0 ditunda pembebasannya sampai rantai pelepas
 * terluar selesai: value_free() di dalamnya bisa melepas Env lain, dan
 * pointer parent yang sedang diiterasi harus tetap valid. */
static CP_TLS Env **g_grave = NULL;
static CP_TLS int g_grave_n = 0, g_grave_cap = 0;
static CP_TLS int g_release_depth = 0;

static void env_grave_put(Env *e) {
    if (g_grave_n >= g_grave_cap) {
        g_grave_cap = g_grave_cap ? g_grave_cap * 2 : 8;
        g_grave = realloc(g_grave, sizeof(Env*) * (size_t)g_grave_cap);
    }
    g_grave[g_grave_n++] = e;
}

static void env_destroy(Env *e) {
    for (int i = 0; i < e->count; i++) {
        free(e->names[i]);
        value_free(e->values[i]);
    }
    free(e->names);
    free(e->values);
    for (int i = 0; i < e->export_count; i++)
        free(e->export_names[i]);
    free(e->export_names);
    free(e->export_lens);
    free(e);
}

static void env_grave_flush(void) {
    while (g_grave_n > 0) {
        Env *e = g_grave[--g_grave_n];
        env_destroy(e);
    }
}

void env_thread_cleanup(void) {
    if (g_release_depth == 0 && g_grave_n > 0) env_grave_flush();
    if (g_release_depth == 0 && g_grave_n == 0) {
        free(g_grave);
        g_grave = NULL;
        g_grave_cap = 0;
    }
}

static void env_unref_one(Env *e) {
    if (e->refs > 0 && --e->refs == 0) {
        e->refs = -1;                /* sudah mati: jangan diturunkan lagi */
        env_grave_put(e);
    }
}

/* Hitung berapa referensi ke `target` yang berasal dari nilai yang dimiliki
 * oleh env itu sendiri (langsung, atau lewat collection yang refs-nya 1).
 * Dipakai untuk memutus siklus `let f = fn() {...}`: closure di dalam scope
 * yang sama menahan scope, sehingga refcount tidak pernah nol. */
static int value_refs_env(Value v, Env *target, int depth);

static int collection_refs_env(Value v, Env *target, int depth) {
    if (!v.collection || v.collection->refs != 1) return 0;  /* dibagi: bukan milik env ini */
    if (depth > 16) return 0;                                /* jaga koleksi siklik */
    int n = 0;
    for (int i = 0; i < v.collection->count; i++)
        n += value_refs_env(v.collection->items[i], target, depth + 1);
    return n;
}

static int value_refs_env(Value v, Env *target, int depth) {
    if (depth > 16) return 0;
    if (v.type == VAL_FUNC || v.type == VAL_MODULE) {
        for (Env *cur = v.env; cur; cur = cur->parent)
            if (cur == target) return 1;
        return 0;
    }
    if (v.type == VAL_ARRAY || v.type == VAL_DICT ||
        v.type == VAL_TUPLE || v.type == VAL_SET)
        return collection_refs_env(v, target, depth);
    /* Object buatan user hanya bisa menahan Env lewat method (closure) dan
     * field. Batasi ke object yang refs-nya 1 seperti collection agar object
     * yang juga dipegang scope lain tidak ikut dihitung sebagai milik env. */
    if (v.type == VAL_CLASS && v.klass && v.klass->refs == 1) {
        int n = 0;
        for (int i = 0; i < v.klass->method_count; i++)
            n += value_refs_env(v.klass->methods[i].fn, target, depth + 1);
        for (int i = 0; i < v.klass->attr_count; i++)
            n += value_refs_env(v.klass->attrs[i].value, target, depth + 1);
        return n;
    }
    if (v.type == VAL_INSTANCE && v.inst && v.inst->refs == 1) {
        int n = 0;
        for (int i = 0; i < v.inst->field_count; i++)
            n += value_refs_env(v.inst->fields[i].value, target, depth + 1);
        return n;
    }
    if (v.type == VAL_BOUND_METHOD && v.bound && v.bound->refs == 1) {
        return value_refs_env(v.bound->fn, target, depth + 1) +
               value_refs_env(v.bound->self, target, depth + 1);
    }
    if (v.type == VAL_PROPERTY && v.prop && v.prop->refs == 1) {
        return value_refs_env(v.prop->getter, target, depth + 1) +
               value_refs_env(v.prop->setter, target, depth + 1);
    }
    return 0;
}

static int env_self_refs(Env *e) {
    int n = 0;
    for (int i = 0; i < e->count; i++)
        n += value_refs_env(e->values[i], e, 0);
    return n;
}

/* Lepas satu referensi milik pemanggil (scope yang membuat env ini).
 * Tidak menyentuh parent: env hanya menahan dirinya sendiri.
 * Kalau setelah dilepas sisa referensi ternyata semuanya berasal dari nilai
 * di dalam scope itu sendiri, siklus diputus dan env dibebaskan. */
void env_release(Env *e) {
    if (!e) return;
    g_release_depth++;
    env_unref_one(e);
    if (e->refs > 0 && env_self_refs(e) == e->refs) {
        e->refs = -1;
        env_grave_put(e);
    }
    if (--g_release_depth == 0) env_grave_flush();
}

/* Lepas referensi yang ditambahkan env_capture(): satu per env di rantai,
 * dipakai saat Value function/module dibebaskan. */
void env_uncapture(Env *e) {
    if (!e) return;
    g_release_depth++;
    for (Env *cur = e; cur; cur = cur->parent) env_unref_one(cur);
    if (--g_release_depth == 0) env_grave_flush();
}

/* Bebaskan env akar di akhir program. Env akar membentuk siklus dengan
 * closure-nya sendiri (env menyimpan fungsi, fungsi menahan env), jadi
 * refcount tidak akan pernah mencapai nol. Tandai mati lebih dulu agar
 * env_uncapture() dari nilai-nilai di dalamnya tidak menyentuh refcount,
 * lalu bebaskan seluruh binding dan struct-nya. Hanya untuk env tanpa
 * parent dan hanya saat program selesai. */
void env_force_free(Env *e) {
    if (!e) return;
    e->refs = -1;
    env_destroy(e);
}

/* Fork-safety: buang deferred-free warisan parent; pointer Env di dalamnya
 * sengaja tidak disentuh/di-free di child (child berumur pendek). */
void env_after_fork_child(void) {
    g_release_depth = 0;
    g_grave_n = 0;
    g_grave_cap = 0;
    free(g_grave);
    g_grave = NULL;
}

void env_define(Env *e, const char *name, int len, Value v) {
    /* let ulang di scope yang sama: timpa nilai lama, jangan tambah entri ganda */
    Value *existing = env_get_local(e, name, len);
    if (existing) {
        value_free(*existing);
        *existing = v;
        return;
    }
    if (e->count >= e->cap) {
        e->cap *= 2;
        e->names = realloc(e->names, sizeof(char*) * e->cap);
        e->values = realloc(e->values, sizeof(Value) * e->cap);
    }
    char *n = malloc(len + 1);
    memcpy(n, name, len);
    n[len] = '\0';
    e->names[e->count] = n;
    e->values[e->count] = v;
    e->count++;
}

Value *env_get_local(Env *e, const char *name, int len) {
    for (int i = 0; i < e->count; i++) {
        if ((int)strlen(e->names[i]) == len && strncmp(e->names[i], name, len) == 0)
            return &e->values[i];
    }
    return NULL;
}

Value *env_get(Env *e, const char *name, int len) {
    for (Env *cur = e; cur; cur = cur->parent) {
        Value *v = env_get_local(cur, name, len);
        if (v) return v;
    }
    return NULL;
}

void env_mark_export(Env *e, const char *name, int len) {
    if (!e || !name || len <= 0) return;
    for (int i = 0; i < e->export_count; i++) {
        if (e->export_lens[i] == len &&
            memcmp(e->export_names[i], name, (size_t)len) == 0)
            return;
    }
    if (e->export_count >= e->export_cap) {
        int next = e->export_cap ? e->export_cap * 2 : 8;
        char **next_names = realloc(e->export_names,
                                    sizeof(char *) * (size_t)next);
        int *next_lens = realloc(e->export_lens,
                                 sizeof(int) * (size_t)next);
        if (!next_names || !next_lens) {
            cp_report("Error: out of memory storing module exports\n");
            cp_abort();
        }
        e->export_names = next_names;
        e->export_lens = next_lens;
        e->export_cap = next;
    }
    char *copy = malloc((size_t)len + 1);
    if (!copy) {
        cp_report("Error: out of memory storing module exports\n");
        cp_abort();
    }
    memcpy(copy, name, (size_t)len);
    copy[len] = '\0';
    e->export_names[e->export_count] = copy;
    e->export_lens[e->export_count] = len;
    e->export_count++;
}

/* Modul tanpa deklarasi export mempertahankan perilaku lama: semua nama
 * top-level terlihat. Modul strict hanya mengizinkan nama yang diekspor. */
int env_is_exported(const Env *e, const char *name, int len) {
    if (!e || e->export_count == 0) return 1;
    for (int i = 0; i < e->export_count; i++) {
        if (e->export_lens[i] == len &&
            memcmp(e->export_names[i], name, (size_t)len) == 0)
            return 1;
    }
    return 0;
}

/* ubah variabel yang SUDAH ada (cari di scope sekarang lalu ke parent).
 * return 1 kalau ketemu, 0 kalau variabel belum didefinisikan. */
int env_assign(Env *e, const char *name, int len, Value v) {
    Value *slot = env_get(e, name, len);
    if (!slot) return 0;
    value_free(*slot);
    *slot = v;
    return 1;
}
