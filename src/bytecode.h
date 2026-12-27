#ifndef CPLUS_BYTECODE_H
#define CPLUS_BYTECODE_H

#include "env.h"
#include <stdio.h>

/* Opcode v0 untuk spike Fase 0. Nama dan susunan operand sengaja kecil;
 * opcode khusus/optimasi menyusul setelah paritas semantik tercapai. */
typedef enum {
    OP_NIL,
    OP_TRUE,
    OP_FALSE,
    OP_CONST,          /* a = index constant pool */
    OP_POP,
    OP_DUP,
    OP_GET_LOCAL,      /* a = slot lokal */
    OP_SET_LOCAL,      /* a = slot lokal; pop nilai */
    OP_GET_UPVALUE,    /* a = index upvalue */
    OP_SET_UPVALUE,    /* a = index upvalue; pop nilai */
    OP_UPVALUE_READY,  /* a = index upvalue; push bool sudah dideklarasikan */
    OP_GET_GLOBAL,     /* a = index konstanta nama */
    OP_GET_COMPOUND_GLOBAL, /* a = nama; seperti GET_GLOBAL tapi pesan assign majemuk */
    OP_SET_GLOBAL,     /* a = index konstanta nama; pop nilai */
    OP_DEFINE_GLOBAL,  /* a = index konstanta nama; pop nilai */
    OP_MAKE_CLOSURE,   /* a = index proto di Program */
    OP_CLOSE,          /* a = slot lokal; tutup upvalue terbuka untuk slot itu */
    OP_CLEAR,          /* a = slot lokal; bebaskan nilainya, isi nil */
    OP_GET_BUILTIN,    /* a = CP_BI_* id */
    OP_ADD,
    OP_SUB,
    OP_MUL,
    OP_DIV,
    OP_MOD,
    OP_NEG,
    OP_NOT,
    OP_EQ,
    OP_NEQ,
    OP_LT,
    OP_LE,
    OP_GT,
    OP_GE,
    OP_IN,
    OP_JUMP,           /* a = target ip absolut */
    OP_JUMP_IF_FALSE,  /* a = target ip absolut; pop kondisi */
    OP_JUMP_IF_TRUE,   /* a = target ip absolut; pop kondisi */
    OP_CALL,           /* a = jumlah argumen; callee di bawah argumen */
    OP_CALL_KW,        /* a = argc, b = indeks CallSpec (argumen keyword) */
    OP_CALL_METHOD,    /* a = argc, b = indeks konstanta nama member,
                          c = indeks CallSpec atau -1 */
    OP_CALL_PREP,      /* a = argc, b = CallSpec (-1), c = konstanta nama ident */
    OP_MEMBER_PREP,    /* a = argc, b = konstanta nama member, c = CallSpec (-1) */
    OP_ARRAY,          /* a = jumlah elemen */
    OP_TUPLE,          /* a = jumlah elemen */
    OP_DICT,           /* a = jumlah pasangan key/value */
    OP_DICT_KEY,       /* key di puncak stack; validasi string/bytes */
    OP_INTERP,         /* a = jumlah bagian interpolasi */
    OP_GET_INDEX,      /* pop key, obj -> push nilai */
    OP_SET_INDEX,      /* pop rhs, key, obj */
    OP_COMPOUND_INDEX, /* a = op biner (TokenType); pop rhs, key, obj */
    OP_COMPOUND_GET,   /* peek obj,key; baca nilai lama sebelum RHS dievaluasi */
    OP_COMPOUND_SET,   /* pop rhs, key, obj; tulis hasil compound */
    OP_GET_MEMBER,     /* a = konstanta nama; pop obj -> push nilai */
    OP_SET_MEMBER,     /* a = konstanta nama; pop rhs, obj */
    OP_PROVIDED,       /* a = slot parameter; push bool apakah argumen diberikan */
    OP_RETURN,
    OP_ITER_INIT,      /* a = slot iterable, b = slot index, c = slot count */
    OP_ITER_NEXT,      /* a = slot iterable, b = slot index, c = slot var, d = slot count; push bool */
    OP_RUNTIME_ERROR,  /* a = jenis error (0 return, 1 break/continue), b = baris pesan */
    OP_TRY_BEGIN,      /* a = catch ip (-1), b = finally ip (-1), c = after ip, d = slot mark */
    OP_TRY_FINISH,     /* selesai normal blok try/catch */
    OP_FINALLY_END,    /* selesai blok finally; lanjutkan completion */
    OP_WITH_PREPARE,   /* a = slot exit; pop obj, validasi, simpan exit, push enter */
    OP_WITH_PUSH,      /* a = slot mark, b = slot exit, c = cleanup ip, d = after ip */
    OP_WITH_NORMAL,    /* selesai normal body with -> cleanup */
    OP_WITH_EXIT_ARG,  /* push arg __exit__ sesuai completion handler teratas */
    OP_WITH_EXIT_END,  /* selesai cleanup with; lanjutkan completion */
    OP_UNWIND_JUMP,    /* a = target ip, b = target kedalaman handler relatif frame */
    OP_BREAK_OUTSIDE,  /* a = baris pesan top-level break/continue */
    OP_FINALLY_VIOLATION, /* a = 0 return / 1 break, b = baris blok finally */
    OP_IMPORT,         /* a = spec const, b = symbol const (-1), c = alias const (-1) */
    OP_AWAIT,          /* pop task -> push awaited result */
    OP_MAKE_CLASS,     /* a = jumlah method, b = konstanta nama class;
                          stack: parent, (nama, closure metode)... */
    OP_SUPER_MEMBER,   /* a = konstanta nama; lookup parent defining class */
    OP_OP_COUNT
} VmOp;

typedef struct {
    uint8_t op;
    int32_t a;
    int32_t b;
    int32_t c;
    int32_t d;
    int line;
    int col;
} Instr;

typedef struct {
    uint8_t is_local;  /* 1: tangkap slot parent; 0: teruskan upvalue parent */
    int32_t index;
} UpvalueDesc;

typedef struct {
    int arg_count;
    int *name_consts;  /* indeks konstanta string nama keyword, -1 = posisional */
} CallSpec;

typedef struct Proto {
    Instr *code;
    int code_len;
    int code_cap;

    Value *consts;
    int const_count;
    int const_cap;

    int arity;
    int max_slots;
    int is_script;
    int is_async;

    UpvalueDesc *upvalues;
    int upvalue_count;
    int upvalue_cap;

    char *name;
    int name_len;

    /* Metadata parameter untuk binding keyword/default di VM. */
    char **param_names;
    int *param_name_lens;
    int param_count;
    int required_params;

    /* Spesifikasi argumen keyword per call site. */
    CallSpec *call_specs;
    int call_spec_count;
    int call_spec_cap;
} Proto;

typedef struct Program {
    Proto **protos;
    int count;
    int cap;
    void *vm_alloc;   /* kepala daftar closure hidup milik Program */
    char source_path[4096];
    const char *source_text;
    char *source_text_owned;
    /* Nama top-level yang dideklarasikan dengan `export` (metadata modul). */
    char **export_names;
    int *export_lens;
    int export_count;
    int export_cap;
} Program;

/* Format .cpc (Fase 4). */
#define CPC_MAGIC "CPC\0"
#define CPC_FORMAT_VERSION 3u
#define CPC_FLAG_LITTLE_ENDIAN_64 1u

Program *program_new(void);
void program_free(Program *program);
int program_add_export(Program *program, const char *name, int len);
void vm_program_cleanup(Program *program);
Proto *program_add_proto(Program *program, int *out_index, const char *name);
int proto_add_const(Proto *proto, Value value);
int proto_emit(Proto *proto, VmOp op, int32_t a, int32_t b, int32_t c,
               int32_t d, int line, int col);
int proto_add_call_spec(Proto *proto, int arg_count);
void proto_set_call_arg_name(Proto *proto, int spec_index, int arg_index,
                             int const_index);
const char *vm_op_name(VmOp op);
void program_disassemble(const Program *program, FILE *out);

uint32_t cpc_build_hash(void);
int program_save_cpc(const Program *program, const char *path);
int program_save_cpc_executable(const Program *program, const char *path, const char *exe_path);
Program *program_load_cpc(const char *path, char *err, size_t errcap);

void cpc_cache_config(int no_cache, const char *cache_dir);
int cpc_cache_enabled(void);
const char *cpc_cache_dir(void);
/* Kembalikan path cache untuk source_path (malloc'ed) atau NULL. */
char *cpc_cache_path_for(const char *source_path);
/* Coba load cache valid untuk source_path; NULL jika miss/invalid. */
Program *cpc_cache_load(const char *source_path);
/* Simpan cache untuk source_path; ignore error (read-only/corrupt-safe). */
void cpc_cache_store(const char *source_path, const Program *program);

#endif
