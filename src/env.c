#include "env.h"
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

Value value_number(int v) { Value x = base(VAL_NUMBER); x.ival = v; return x; }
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
    return x;
}

Value value_module(struct Env *env) {
    Value x = base(VAL_MODULE);
    x.env = env;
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

/* String diduplikasi; array/dictionary berbagi storage dengan reference count. */
Value value_copy(Value v) {
    if (v.type == VAL_STRING && v.sval)
        return value_string(v.sval, v.slen);
    if ((v.type == VAL_ARRAY || v.type == VAL_DICT) && v.collection) {
        v.collection->refs++;
        return v;
    }
    return v;
}

void value_free(Value v) {
    if (v.type == VAL_STRING && v.sval) free(v.sval);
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
        case VAL_NUMBER: printf("%d", v.ival); break;
        case VAL_FLOAT:  printf("%.15g", v.fval); break;
        case VAL_BOOL:   printf(v.ival ? "true" : "false"); break;
        case VAL_STRING: if (v.sval) fwrite(v.sval, 1, (size_t)v.slen, stdout); break;
        case VAL_FUNC:   printf("<fn>"); break;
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
    e->cap = 8;
    e->names = malloc(sizeof(char*) * e->cap);
    e->values = malloc(sizeof(Value) * e->cap);
    e->count = 0;
    return e;
}

void env_capture(Env *e) {
    for (; e; e = e->parent) e->captured = 1;
}

void env_free(Env *e) {
    if (e->captured) return;   /* masih dipakai closure/modul */
    for (int i = 0; i < e->count; i++) {
        free(e->names[i]);
        value_free(e->values[i]);
    }
    free(e->names);
    free(e->values);
    free(e);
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
