#ifndef CPLUS_ENV_H
#define CPLUS_ENV_H

#include <stddef.h>
#include <stdint.h>

/* Nilai runtime C+ */
typedef enum {
    VAL_NIL,
    VAL_NUMBER,
    VAL_FLOAT,
    VAL_STRING,
    VAL_BYTES,
    VAL_BOOL,
    VAL_FUNC,
    VAL_TASK,
    VAL_MODULE,
    VAL_ARRAY,
    VAL_DICT,
    VAL_TUPLE,
    VAL_SET,
    VAL_RANGE,
    VAL_BUILTIN,
    VAL_VM_FUNC,
    VAL_CLASS,
    VAL_INSTANCE,
    VAL_BOUND_METHOD,
    VAL_PROPERTY
} ValueType;

/* Id fungsi bawaan global yang bisa dipakai sebagai nilai (mis. `let f = len`).
 * Urutan harus sama dengan tabel nama di eval.c (builtin_id_for_name). */
enum {
    CP_BI_PRINT = 0,
    CP_BI_INPUT,
    CP_BI_INT,
    CP_BI_FLOAT,
    CP_BI_STR,
    CP_BI_TYPE,
    CP_BI_LEN,
    CP_BI_ARGC,
    CP_BI_ARG,
    CP_BI_SUBSTR,
    CP_BI_PUSH,
    CP_BI_KEYS,
    CP_BI_CHR,
    CP_BI_ORD,
    CP_BI_SPAWN,
    CP_BI_EXIT,
    CP_BI_ERROR,
    CP_BI_BYTES,
    CP_BI_TUPLE,
    CP_BI_SET,
    CP_BI_RANGE,
    CP_BI_ADD,
    CP_BI_REMOVE,
    CP_BI_DISCARD,
    CP_BI_CONTAINS,
    CP_BI_SET_ADD,
    CP_BI_SET_REMOVE,
    CP_BI_SET_DISCARD,
    CP_BI_SET_CONTAINS,
    CP_BI_RAW_SETATTR,
    CP_BI_PROPERTY,
    CP_BI_ISINSTANCE,
    CP_BI_CLASSOF,
    CP_BI_COUNT
};

struct Node;
struct Env;
struct Collection;
struct ClassObj;
struct Instance;
struct BoundMethod;
struct PropertyObj;

typedef struct {
    ValueType type;
    int64_t ival;       /* number (64-bit) / bool */
    double fval;         /* float */
    char *sval;          /* string/bytes (owned; NUL-terminated, may contain NUL) */
    int   slen;          /* panjang string/bytes dalam byte */
    struct Node *fn;     /* VAL_FUNC: node fungsi (AST) */
    void *vmfn;          /* VAL_VM_FUNC: closure bytecode (dimiliki VM) */
    struct Env  *env;    /* VAL_FUNC: closure, VAL_MODULE: isi modul */
    struct Collection *collection;
    int64_t rstart;      /* VAL_RANGE: start (inklusif) */
    int64_t rstop;       /* VAL_RANGE: stop (eksklusif) */
    int64_t rstep;       /* VAL_RANGE: step (tidak pernah 0) */
    struct ClassObj *klass;       /* VAL_CLASS */
    struct Instance *inst;        /* VAL_INSTANCE */
    struct BoundMethod *bound;    /* VAL_BOUND_METHOD */
    struct PropertyObj *prop;     /* VAL_PROPERTY */
} Value;

Value value_number(int64_t v);
Value value_float(double v);
Value value_bool(int v);
Value value_string(const char *s, int len);
Value value_bytes(const char *s, int len);
Value value_range(int64_t start, int64_t stop, int64_t step);
char *value_bytes_repr(const char *s, int len, int *out_len);
Value value_nil(void);
Value value_func(struct Node *fn, struct Env *closure);
Value value_builtin(int id);   /* VAL_BUILTIN; ival menyimpan id CP_BI_* */
Value value_task(int id);
Value value_module(struct Env *env);
Value value_collection(ValueType type);
void value_array_push(Value *array, Value v);
int value_array_set(Value array, int index, Value v);
void value_dict_set(Value *dict, const char *key, int len, Value v);
void value_dict_set_bytes(Value *dict, const char *key, int len, Value v);
Value *value_dict_get(Value dict, const char *key, int len);
Value *value_dict_get_bytes(Value dict, const char *key, int len);
int value_collection_length(Value v);
Value *value_collection_at(Value v, int index);
int value_collection_remove_at(Value v, int index);
const char *value_collection_key(Value v, int index);
int value_collection_key_length(Value v, int index);
int value_collection_key_is_bytes(Value v, int index);
int value_set_add(Value *set, Value v);
int value_set_contains(Value set, Value v);
int value_set_remove(Value set, Value v);
int value_hashable(Value v);
int value_equals(Value a, Value b);
int value_range_length(Value v, int64_t *out);
Value value_copy(Value v);
Value value_clone_deep(Value v);   /* salinan dalam: string/array/dict/tuple/set mandiri */
void  value_free(Value v);
void  value_print(Value v);

/* Objek respons http (modul bawaan "response"): teks isinya, atau NULL kalau bukan respons */
const char *value_response_text(Value v);
int value_response_text_length(Value v);

/* Environment: map nama -> Value, dengan parent (scope) */
typedef struct Env Env;
struct Env {
    Env   *parent;
    char **names;
    Value *values;
    int    count;
    int    cap;
    int    refs;        /* pemilik: scope + setiap closure/modul yang memegangnya */
    const char *native; /* nama modul bawaan (mis. "http"), NULL untuk env biasa */
    /* Nama yang diekspor modul. export_count > 0 berarti modul strict:
     * hanya nama di daftar ini yang boleh diakses dari luar. */
    char **export_names;
    int   *export_lens;
    int    export_count;
    int    export_cap;
};

Env  *env_new(Env *parent);
void  env_release(Env *e);   /* lepas satu referensi milik pemanggil */
void  env_uncapture(Env *e); /* lepas referensi dari env_capture() (closure/modul) */
void  env_force_free(Env *e);/* bebas paksa env akar (putus siklus env<->closure) */
void  env_capture(Env *e);   /* tambah satu referensi ke env + seluruh parent */
void  env_thread_cleanup(void); /* bebaskan buffer TLS deferred-free saat thread selesai */
void  env_after_fork_child(void); /* Fork-safety: reset deferred-free TLS di child */
void  env_define(Env *e, const char *name, int len, Value v);
Value *env_get(Env *e, const char *name, int len);
Value *env_get_local(Env *e, const char *name, int len);  /* hanya scope ini */
int    env_assign(Env *e, const char *name, int len, Value v);
void   env_mark_export(Env *e, const char *name, int len);
int    env_is_exported(const Env *e, const char *name, int len);

#endif
