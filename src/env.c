#include "env.h"
#include "context.h"
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

struct Collection {
    int count, cap, refs;
    Value *items;
    char **keys;             /* NULL for array, allocated for dictionary */
    int *key_lens;           /* byte length for dictionary keys */
};

static Value base(ValueType t) {
    Value x;
    x.type = t; x.ival = 0; x.fval = 0; x.sval = NULL; x.slen = 0; x.fn = NULL; x.env = NULL; x.collection = NULL;
    return x;
}

Value value_number(int64_t v) { Value x = base(VAL_NUMBER); x.ival = v; return x; }
Value value_float(double v) { Value x = base(VAL_FLOAT); x.fval = v; return x; }
Value value_bool(int v)   { Value x = base(VAL_BOOL);   x.ival = v; return x; }
Value value_nil(void)     { return base(VAL_NIL); }

Value value_string(const char *s, int len) {
    Value x = base(VAL_STRING);
    x.sval = malloc(len + 1);
    memcpy(x.sval, s, len);
    x.sval[len] = '\0';
    x.slen = len;
    return x;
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

void value_dict_set(Value *dict, const char *key, int len, Value v) {
    struct Collection *c = dict->collection;
    for (int i = 0; i < c->count; i++) {
        if (c->key_lens[i] == len && memcmp(c->keys[i], key, (size_t)len) == 0) {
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
    }
    c->keys[c->count] = malloc((size_t)len + 1);
    memcpy(c->keys[c->count], key, (size_t)len);
    c->keys[c->count][len] = '\0';
    c->key_lens[c->count] = len;
    c->items[c->count++] = v;
}

Value *value_dict_get(Value dict, const char *key, int len) {
    if (dict.type != VAL_DICT || !dict.collection) return NULL;
    for (int i = 0; i < dict.collection->count; i++)
        if (dict.collection->key_lens[i] == len &&
            memcmp(dict.collection->keys[i], key, (size_t)len) == 0)
            return &dict.collection->items[i];
    return NULL;
}

int value_collection_length(Value v) {
    return (v.type == VAL_ARRAY || v.type == VAL_DICT) && v.collection
        ? v.collection->count : 0;
}
Value *value_collection_at(Value v, int index) {
    if (!v.collection || index < 0 || index >= v.collection->count) return NULL;
    return &v.collection->items[index];
}
const char *value_collection_key(Value v, int index) {
    if (v.type != VAL_DICT || !v.collection || index < 0 || index >= v.collection->count) return NULL;
    return v.collection->keys[index];
}
int value_collection_key_length(Value v, int index) {
    if (v.type != VAL_DICT || !v.collection || index < 0 || index >= v.collection->count) return 0;
    return v.collection->key_lens[index];
}

/* String diduplikasi; array/dictionary berbagi storage dengan reference count.
 * Function dan module memegang referensi ke Env-nya (lihat env_capture). */
Value value_copy(Value v) {
    if (v.type == VAL_STRING && v.sval)
        return value_string(v.sval, v.slen);
    if ((v.type == VAL_ARRAY || v.type == VAL_DICT) && v.collection) {
        v.collection->refs++;
        return v;
    }
    if ((v.type == VAL_FUNC || v.type == VAL_MODULE) && v.env)
        env_capture(v.env);
    return v;
}

/* Salinan dalam untuk batas konteks (mis. hasil dari thread pool di batch B6):
 * string dan collection diduplikasi rekursif. Function dan module dibagi
 * karena AST dan Env modul tidak boleh diduplikasi tanpa menyalin scope. */
Value value_clone_deep(Value v) {
    switch (v.type) {
        case VAL_STRING:
            return value_string(v.sval ? v.sval : "", v.slen);
        case VAL_ARRAY: {
            Value out = value_collection(VAL_ARRAY);
            for (int i = 0; i < value_collection_length(v); i++)
                value_array_push(&out, value_clone_deep(v.collection->items[i]));
            return out;
        }
        case VAL_DICT: {
            Value out = value_collection(VAL_DICT);
            for (int i = 0; i < value_collection_length(v); i++)
                value_dict_set(&out, v.collection->keys[i], v.collection->key_lens[i],
                               value_clone_deep(v.collection->items[i]));
            return out;
        }
        default:
            return value_copy(v);
    }
}

void value_free(Value v) {
    if (v.type == VAL_STRING && v.sval) free(v.sval);
    if ((v.type == VAL_FUNC || v.type == VAL_MODULE) && v.env)
        env_uncapture(v.env);
    if ((v.type == VAL_ARRAY || v.type == VAL_DICT) && v.collection &&
        --v.collection->refs == 0) {
        for (int i = 0; i < v.collection->count; i++) {
            value_free(v.collection->items[i]);
            if (v.collection->keys) free(v.collection->keys[i]);
        }
        free(v.collection->items);
        free(v.collection->keys);
        free(v.collection->key_lens);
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
        case VAL_STRING: if (v.sval) fwrite(v.sval, 1, (size_t)v.slen, stdout); break;
        case VAL_FUNC:   printf("<fn>"); break;
        case VAL_BUILTIN: printf("<fn>"); break;
        case VAL_TASK:   printf("<task>"); break;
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
    if (v.type == VAL_FUNC || v.type == VAL_MODULE) {
        for (Env *cur = v.env; cur; cur = cur->parent)
            if (cur == target) return 1;
        return 0;
    }
    if (v.type == VAL_ARRAY || v.type == VAL_DICT)
        return collection_refs_env(v, target, depth);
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

/* Fase 0: buang deferred-free warisan parent; pointer Env di dalamnya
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

/* ubah variabel yang SUDAH ada (cari di scope sekarang lalu ke parent).
 * return 1 kalau ketemu, 0 kalau variabel belum didefinisikan. */
int env_assign(Env *e, const char *name, int len, Value v) {
    Value *slot = env_get(e, name, len);
    if (!slot) return 0;
    value_free(*slot);
    *slot = v;
    return 1;
}
