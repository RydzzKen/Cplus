#include "env.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static Value base(ValueType t) {
    Value x;
    x.type = t; x.ival = 0; x.sval = NULL; x.fn = NULL; x.env = NULL;
    return x;
}

Value value_number(int v) { Value x = base(VAL_NUMBER); x.ival = v; return x; }
Value value_bool(int v)   { Value x = base(VAL_BOOL);   x.ival = v; return x; }
Value value_nil(void)     { return base(VAL_NIL); }

Value value_string(const char *s, int len) {
    Value x = base(VAL_STRING);
    x.sval = malloc(len + 1);
    memcpy(x.sval, s, len);
    x.sval[len] = '\0';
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

/* salin nilai (string di-duplikasi supaya ownership tidak bentrok) */
Value value_copy(Value v) {
    if (v.type == VAL_STRING && v.sval)
        return value_string(v.sval, (int)strlen(v.sval));
    return v;
}

void value_free(Value v) {
    if (v.type == VAL_STRING && v.sval) free(v.sval);
}

const char *value_response_text(Value v) {
    if (v.type != VAL_MODULE || !v.env || !v.env->native || strcmp(v.env->native, "response") != 0)
        return NULL;
    Value *t = env_get_local(v.env, "text", 4);
    return (t && t->type == VAL_STRING) ? t->sval : "";
}

void value_print(Value v) {
    switch (v.type) {
        case VAL_NIL:    printf("nil"); break;
        case VAL_NUMBER: printf("%d", v.ival); break;
        case VAL_BOOL:   printf(v.ival ? "true" : "false"); break;
        case VAL_STRING: printf("%s", v.sval); break;
        case VAL_FUNC:   printf("<fn>"); break;
        case VAL_MODULE: { const char *rt = value_response_text(v); printf("%s", rt ? rt : "<module>"); break; }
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
