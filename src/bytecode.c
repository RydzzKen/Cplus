#include "bytecode.h"
#include "error.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>
#include <sys/stat.h>

#ifndef CPLUS_VERSION
#define CPLUS_VERSION "0"
#endif

static const char *const g_op_names[OP_OP_COUNT] = {
    [OP_NIL] = "NIL",
    [OP_TRUE] = "TRUE",
    [OP_FALSE] = "FALSE",
    [OP_CONST] = "CONST",
    [OP_POP] = "POP",
    [OP_DUP] = "DUP",
    [OP_GET_LOCAL] = "GET_LOCAL",
    [OP_SET_LOCAL] = "SET_LOCAL",
    [OP_GET_UPVALUE] = "GET_UPVALUE",
    [OP_SET_UPVALUE] = "SET_UPVALUE",
    [OP_UPVALUE_READY] = "UPVALUE_READY",
    [OP_GET_GLOBAL] = "GET_GLOBAL",
    [OP_GET_COMPOUND_GLOBAL] = "GET_COMPOUND_GLOBAL",
    [OP_SET_GLOBAL] = "SET_GLOBAL",
    [OP_DEFINE_GLOBAL] = "DEFINE_GLOBAL",
    [OP_MAKE_CLOSURE] = "MAKE_CLOSURE",
    [OP_CLOSE] = "CLOSE",
    [OP_CLEAR] = "CLEAR",
    [OP_GET_BUILTIN] = "GET_BUILTIN",
    [OP_ADD] = "ADD",
    [OP_SUB] = "SUB",
    [OP_MUL] = "MUL",
    [OP_DIV] = "DIV",
    [OP_MOD] = "MOD",
    [OP_NEG] = "NEG",
    [OP_NOT] = "NOT",
    [OP_EQ] = "EQ",
    [OP_NEQ] = "NEQ",
    [OP_LT] = "LT",
    [OP_LE] = "LE",
    [OP_GT] = "GT",
    [OP_GE] = "GE",
    [OP_IN] = "IN",
    [OP_JUMP] = "JUMP",
    [OP_JUMP_IF_FALSE] = "JUMP_IF_FALSE",
    [OP_JUMP_IF_TRUE] = "JUMP_IF_TRUE",
    [OP_CALL] = "CALL",
    [OP_CALL_KW] = "CALL_KW",
    [OP_CALL_METHOD] = "CALL_METHOD",
    [OP_CALL_PREP] = "CALL_PREP",
    [OP_MEMBER_PREP] = "MEMBER_PREP",
    [OP_ARRAY] = "ARRAY",
    [OP_TUPLE] = "TUPLE",
    [OP_DICT] = "DICT",
    [OP_DICT_KEY] = "DICT_KEY",
    [OP_INTERP] = "INTERP",
    [OP_GET_INDEX] = "GET_INDEX",
    [OP_SET_INDEX] = "SET_INDEX",
    [OP_COMPOUND_INDEX] = "COMPOUND_INDEX",
    [OP_COMPOUND_GET] = "COMPOUND_GET",
    [OP_COMPOUND_SET] = "COMPOUND_SET",
    [OP_GET_MEMBER] = "GET_MEMBER",
    [OP_SET_MEMBER] = "SET_MEMBER",
    [OP_PROVIDED] = "PROVIDED",
    [OP_RETURN] = "RETURN",
    [OP_ITER_INIT] = "ITER_INIT",
    [OP_ITER_NEXT] = "ITER_NEXT",
    [OP_RUNTIME_ERROR] = "RUNTIME_ERROR",
    [OP_TRY_BEGIN] = "TRY_BEGIN",
    [OP_TRY_FINISH] = "TRY_FINISH",
    [OP_FINALLY_END] = "FINALLY_END",
    [OP_WITH_PREPARE] = "WITH_PREPARE",
    [OP_WITH_PUSH] = "WITH_PUSH",
    [OP_WITH_NORMAL] = "WITH_NORMAL",
    [OP_WITH_EXIT_ARG] = "WITH_EXIT_ARG",
    [OP_WITH_EXIT_END] = "WITH_EXIT_END",
    [OP_UNWIND_JUMP] = "UNWIND_JUMP",
    [OP_BREAK_OUTSIDE] = "BREAK_OUTSIDE",
    [OP_FINALLY_VIOLATION] = "FINALLY_VIOLATION",
    [OP_IMPORT] = "IMPORT",
    [OP_AWAIT] = "AWAIT",
    [OP_MAKE_CLASS] = "MAKE_CLASS",
    [OP_SUPER_MEMBER] = "SUPER_MEMBER",
};

const char *vm_op_name(VmOp op) {
    if ((int)op < 0 || (int)op >= OP_OP_COUNT) return "?";
    return g_op_names[op] ? g_op_names[op] : "?";
}

Program *program_new(void) {
    return calloc(1, sizeof(Program));
}

int program_add_export(Program *program, const char *name, int len) {
    if (!program || !name || len <= 0) return 0;
    for (int i = 0; i < program->export_count; i++) {
        if (program->export_lens[i] == len &&
            memcmp(program->export_names[i], name, (size_t)len) == 0)
            return 0;
    }
    if (program->export_count >= program->export_cap) {
        int next = program->export_cap ? program->export_cap * 2 : 8;
        char **next_names = realloc(program->export_names,
                                    sizeof(char *) * (size_t)next);
        int *next_lens = realloc(program->export_lens,
                                 sizeof(int) * (size_t)next);
        if (!next_names || !next_lens) {
            cp_report("Error: out of memory compiling module exports\n");
            cp_abort();
        }
        program->export_names = next_names;
        program->export_lens = next_lens;
        program->export_cap = next;
    }
    char *copy = malloc((size_t)len + 1);
    if (!copy) {
        cp_report("Error: out of memory compiling module exports\n");
        cp_abort();
    }
    memcpy(copy, name, (size_t)len);
    copy[len] = '\0';
    program->export_names[program->export_count] = copy;
    program->export_lens[program->export_count] = len;
    program->export_count++;
    return 1;
}

void program_free(Program *program) {
    if (!program) return;
    vm_program_cleanup(program);
    free(program->source_text_owned);
    for (int i = 0; i < program->export_count; i++)
        free(program->export_names[i]);
    free(program->export_names);
    free(program->export_lens);
    for (int i = 0; i < program->count; i++) {
        Proto *p = program->protos[i];
        if (!p) continue;
        free(p->code);
        for (int k = 0; k < p->const_count; k++) value_free(p->consts[k]);
        free(p->consts);
        free(p->upvalues);
        free(p->name);
        for (int k = 0; k < p->param_count; k++)
            free(p->param_names ? p->param_names[k] : NULL);
        free(p->param_names);
        free(p->param_name_lens);
        for (int k = 0; k < p->call_spec_count; k++)
            free(p->call_specs[k].name_consts);
        free(p->call_specs);
        free(p);
    }
    free(program->protos);
    free(program);
}

Proto *program_add_proto(Program *program, int *out_index, const char *name) {
    if (program->count >= program->cap) {
        int next = program->cap ? program->cap * 2 : 8;
        Proto **next_protos = realloc(program->protos, sizeof(Proto *) * (size_t)next);
        if (!next_protos) {
            cp_report("Error: out of memory compiling bytecode\n");
            cp_abort();
        }
        program->protos = next_protos;
        program->cap = next;
    }
    Proto *p = calloc(1, sizeof(Proto));
    if (!p) {
        cp_report("Error: out of memory compiling bytecode\n");
        cp_abort();
    }
    if (name) {
        p->name_len = (int)strlen(name);
        p->name = malloc((size_t)p->name_len + 1);
        if (!p->name) {
            cp_report("Error: out of memory compiling bytecode\n");
            cp_abort();
        }
        memcpy(p->name, name, (size_t)p->name_len + 1);
    }
    if (out_index) *out_index = program->count;
    program->protos[program->count++] = p;
    return p;
}

int proto_add_const(Proto *proto, Value value) {
    if (proto->const_count >= proto->const_cap) {
        int next = proto->const_cap ? proto->const_cap * 2 : 8;
        Value *next_consts = realloc(proto->consts, sizeof(Value) * (size_t)next);
        if (!next_consts) {
            value_free(value);
            cp_report("Error: out of memory compiling bytecode\n");
            cp_abort();
        }
        proto->consts = next_consts;
        proto->const_cap = next;
    }
    int index = proto->const_count;
    proto->consts[proto->const_count++] = value;
    return index;
}

int proto_emit(Proto *proto, VmOp op, int32_t a, int32_t b, int32_t c,
               int32_t d, int line, int col) {
    if (proto->code_len >= proto->code_cap) {
        int next = proto->code_cap ? proto->code_cap * 2 : 16;
        Instr *next_code = realloc(proto->code, sizeof(Instr) * (size_t)next);
        if (!next_code) {
            cp_report("Error: out of memory compiling bytecode\n");
            cp_abort();
        }
        proto->code = next_code;
        proto->code_cap = next;
    }
    int index = proto->code_len++;
    proto->code[index] = (Instr){ .op = (uint8_t)op, .a = a, .b = b,
                                   .c = c, .d = d, .line = line, .col = col };
    return index;
}

int proto_add_call_spec(Proto *proto, int arg_count) {
    if (proto->call_spec_count >= proto->call_spec_cap) {
        int next = proto->call_spec_cap ? proto->call_spec_cap * 2 : 4;
        CallSpec *next_specs = realloc(proto->call_specs,
                                      sizeof(CallSpec) * (size_t)next);
        if (!next_specs) {
            cp_report("Error: out of memory compiling bytecode\n");
            cp_abort();
        }
        proto->call_specs = next_specs;
        proto->call_spec_cap = next;
    }
    int index = proto->call_spec_count++;
    CallSpec *spec = &proto->call_specs[index];
    spec->arg_count = arg_count;
    spec->name_consts = calloc((size_t)(arg_count ? arg_count : 1), sizeof(int));
    if (!spec->name_consts) {
        cp_report("Error: out of memory compiling bytecode\n");
        cp_abort();
    }
    for (int i = 0; i < arg_count; i++) spec->name_consts[i] = -1;
    return index;
}

void proto_set_call_arg_name(Proto *proto, int spec_index, int arg_index,
                             int const_index) {
    if (spec_index < 0 || spec_index >= proto->call_spec_count) return;
    CallSpec *spec = &proto->call_specs[spec_index];
    if (arg_index < 0 || arg_index >= spec->arg_count) return;
    spec->name_consts[arg_index] = const_index;
}

void program_disassemble(const Program *program, FILE *out) {
    if (!program) return;
    for (int pi = 0; pi < program->count; pi++) {
        const Proto *p = program->protos[pi];
        fprintf(out, "== proto %d %s (arity=%d req=%d slots=%d upvalues=%d) ==\n",
                pi, p->name ? p->name : "<script>", p->arity,
                p->required_params, p->max_slots, p->upvalue_count);
        for (int i = 0; i < p->upvalue_count; i++)
            fprintf(out, "  upvalue %d: %s %d\n", i,
                    p->upvalues[i].is_local ? "local" : "parent",
                    p->upvalues[i].index);
        for (int ip = 0; ip < p->code_len; ip++) {
            const Instr *in = &p->code[ip];
            fprintf(out, "  %04d %-18s %4d %4d %4d %4d  ; line %d:%d\n",
                    ip, vm_op_name((VmOp)in->op), in->a, in->b, in->c, in->d,
                    in->line, in->col);
        }
    }
}

/* ------------------------------- .cpc (Fase 4) ----------------------------- */

typedef struct {
    unsigned char *buf;
    size_t len;
    size_t cap;
    int oom;
} WBuf;

static void wb_reserve(WBuf *w, size_t n) {
    if (w->oom) return;
    size_t need = w->len + n;
    if (need <= w->cap) return;
    size_t cap = w->cap ? w->cap * 2 : 256;
    while (cap < need) cap *= 2;
    unsigned char *nb = realloc(w->buf, cap);
    if (!nb) { w->oom = 1; return; }
    w->buf = nb;
    w->cap = cap;
}

static void wb_u8(WBuf *w, uint8_t v) { wb_reserve(w, 1); if (!w->oom) w->buf[w->len++] = v; }
static void wb_u32(WBuf *w, uint32_t v) {
    wb_reserve(w, 4); if (w->oom) return;
    w->buf[w->len++] = (unsigned char)(v & 0xff);
    w->buf[w->len++] = (unsigned char)((v >> 8) & 0xff);
    w->buf[w->len++] = (unsigned char)((v >> 16) & 0xff);
    w->buf[w->len++] = (unsigned char)((v >> 24) & 0xff);
}
static void wb_i32(WBuf *w, int32_t v) { wb_u32(w, (uint32_t)v); }
static void wb_u64(WBuf *w, uint64_t v) {
    for (int i = 0; i < 8; i++) wb_u8(w, (uint8_t)((v >> (8 * i)) & 0xff));
}
static void wb_i64(WBuf *w, int64_t v) { wb_u64(w, (uint64_t)v); }
static void wb_bytes(WBuf *w, const void *p, size_t n) {
    if (n == 0) return;
    wb_reserve(w, n); if (w->oom) return;
    memcpy(w->buf + w->len, p, n); w->len += n;
}
static void wb_str(WBuf *w, const char *s, int n) {
    if (n < 0) n = s ? (int)strlen(s) : 0;
    wb_u32(w, (uint32_t)n);
    if (n > 0) wb_bytes(w, s, (size_t)n);
}

typedef struct {
    const unsigned char *buf;
    size_t len;
    size_t pos;
    int err;
} RBuf;

static int rb_need(RBuf *r, size_t n) {
    if (r->err) return 0;
    if (r->pos + n > r->len) { r->err = 1; return 0; }
    return 1;
}
static uint8_t rb_u8(RBuf *r) {
    if (!rb_need(r, 1)) return 0;
    return r->buf[r->pos++];
}
static uint32_t rb_u32(RBuf *r) {
    if (!rb_need(r, 4)) return 0;
    uint32_t v = (uint32_t)r->buf[r->pos] |
                 ((uint32_t)r->buf[r->pos + 1] << 8) |
                 ((uint32_t)r->buf[r->pos + 2] << 16) |
                 ((uint32_t)r->buf[r->pos + 3] << 24);
    r->pos += 4;
    return v;
}
static int32_t rb_i32(RBuf *r) { return (int32_t)rb_u32(r); }
static uint64_t rb_u64(RBuf *r) {
    if (!rb_need(r, 8)) return 0;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= ((uint64_t)r->buf[r->pos + i]) << (8 * i);
    r->pos += 8;
    return v;
}
static int64_t rb_i64(RBuf *r) { return (int64_t)rb_u64(r); }
static const unsigned char *rb_bytes(RBuf *r, size_t n) {
    if (!rb_need(r, n)) return NULL;
    const unsigned char *p = r->buf + r->pos;
    r->pos += n;
    return p;
}

static uint32_t fnv1a32(const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

uint32_t cpc_build_hash(void) {
    const char *v = CPLUS_VERSION;
    uint32_t h = fnv1a32(v, strlen(v));
    /* campur opsi build yang memengaruhi runtime/bytecode behavior */
    const char *cfg =
#ifdef HAVE_CURL
        "|curl"
#else
        "|nocurl"
#endif
#ifdef HAVE_OPENSSL
        "|ssl"
#else
        "|nossl"
#endif
#ifdef HAVE_ZLIB
        "|zlib"
#else
        "|nozlib"
#endif
        "|cpc3";
    uint32_t h2 = fnv1a32(cfg, strlen(cfg));
    return h ^ (h2 * 0x9e3779b1u);
}

enum {
    CPC_CONST_NIL = 0,
    CPC_CONST_BOOL = 1,
    CPC_CONST_NUMBER = 2,
    CPC_CONST_FLOAT = 3,
    CPC_CONST_STRING = 4,
    CPC_CONST_BYTES = 5,
};

static void wb_const(WBuf *w, const Value *v) {
    switch (v->type) {
        case VAL_NIL:    wb_u8(w, CPC_CONST_NIL); break;
        case VAL_BOOL:   wb_u8(w, CPC_CONST_BOOL); wb_u8(w, v->ival ? 1 : 0); break;
        case VAL_NUMBER: wb_u8(w, CPC_CONST_NUMBER); wb_i64(w, v->ival); break;
        case VAL_FLOAT:  {
            wb_u8(w, CPC_CONST_FLOAT);
            uint64_t bits = 0;
            memcpy(&bits, &v->fval, sizeof(bits));
            wb_u64(w, bits);
            break;
        }
        case VAL_STRING:
            wb_u8(w, CPC_CONST_STRING);
            wb_u32(w, (uint32_t)(v->slen < 0 ? 0 : v->slen));
            if (v->slen > 0) wb_bytes(w, v->sval, (size_t)v->slen);
            break;
        case VAL_BYTES:
            wb_u8(w, CPC_CONST_BYTES);
            wb_u32(w, (uint32_t)(v->slen < 0 ? 0 : v->slen));
            if (v->slen > 0) wb_bytes(w, v->sval, (size_t)v->slen);
            break;
        default:
            /* Konstanta lain tidak didukung di .cpc; simpan nil. */
            wb_u8(w, CPC_CONST_NIL);
            break;
    }
}

static int rb_const(RBuf *r, Value *out) {
    uint8_t t = rb_u8(r);
    if (r->err) return 0;
    switch (t) {
        case CPC_CONST_NIL: *out = value_nil(); return 1;
        case CPC_CONST_BOOL: *out = value_bool(rb_u8(r) ? 1 : 0); return !r->err;
        case CPC_CONST_NUMBER: *out = value_number(rb_i64(r)); return !r->err;
        case CPC_CONST_FLOAT: {
            uint64_t bits = rb_u64(r);
            double d = 0;
            memcpy(&d, &bits, sizeof(d));
            *out = value_float(d);
            return !r->err;
        }
        case CPC_CONST_STRING: {
            uint32_t n = rb_u32(r);
            const unsigned char *p = n ? rb_bytes(r, n) : (const unsigned char *)"";
            if (r->err) return 0;
            *out = value_string((const char *)p, (int)n);
            return 1;
        }
        case CPC_CONST_BYTES: {
            uint32_t n = rb_u32(r);
            const unsigned char *p = n ? rb_bytes(r, n) : (const unsigned char *)"";
            if (r->err) return 0;
            *out = value_bytes((const char *)p, (int)n);
            return 1;
        }
        default:
            r->err = 1;
            return 0;
    }
}


static void set_err(char *err, size_t errcap, const char *msg) {
    if (err && errcap) {
        snprintf(err, errcap, "%s", msg);
    }
}

static int write_all_file(FILE *f, const void *buf, size_t n) {
    return fwrite(buf, 1, n, f) == n;
}

static int program_encode_cpc(const Program *program, WBuf *w) {
    memset(w, 0, sizeof(*w));
    /* header */
    wb_bytes(w, CPC_MAGIC, 4);
    wb_u32(w, CPC_FORMAT_VERSION);
    wb_u32(w, CPC_FLAG_LITTLE_ENDIAN_64);
    wb_u32(w, cpc_build_hash());
    wb_u32(w, (uint32_t)(program->count < 0 ? 0 : program->count));
    wb_str(w, program->source_path, (int)strlen(program->source_path));
    int slen = 0;
    if (program->source_text) slen = (int)strlen(program->source_text);
    wb_u32(w, (uint32_t)slen);
    if (slen > 0) wb_bytes(w, program->source_text, (size_t)slen);

    wb_u32(w, (uint32_t)(program->export_count < 0 ? 0 : program->export_count));
    for (int i = 0; i < program->export_count && !w->oom; i++) {
        wb_str(w, program->export_names[i], program->export_lens[i]);
    }

    for (int i = 0; i < program->count && !w->oom; i++) {
        Proto *pr = program->protos[i];
        wb_str(w, pr->name ? pr->name : "", pr->name ? pr->name_len : 0);
        wb_i32(w, pr->arity);
        wb_i32(w, pr->max_slots);
        wb_i32(w, pr->is_script);
        wb_i32(w, pr->is_async);
        wb_i32(w, pr->param_count);
        wb_i32(w, pr->required_params);

        /* params */
        wb_u32(w, (uint32_t)(pr->param_count < 0 ? 0 : pr->param_count));
        for (int k = 0; k < pr->param_count; k++) {
            const char *pn = (pr->param_names && pr->param_names[k]) ? pr->param_names[k] : "";
            int pl = (pr->param_name_lens) ? pr->param_name_lens[k] : (int)strlen(pn);
            wb_str(w, pn, pl);
        }

        /* consts */
        wb_u32(w, (uint32_t)(pr->const_count < 0 ? 0 : pr->const_count));
        for (int k = 0; k < pr->const_count; k++) wb_const(w, &pr->consts[k]);

        /* code */
        wb_u32(w, (uint32_t)(pr->code_len < 0 ? 0 : pr->code_len));
        for (int k = 0; k < pr->code_len; k++) {
            Instr *in = &pr->code[k];
            wb_u8(w, (uint8_t)in->op);
            wb_i32(w, in->a);
            wb_i32(w, in->b);
            wb_i32(w, in->c);
            wb_i32(w, in->d);
            wb_i32(w, in->line);
            wb_i32(w, in->col);
        }

        /* upvalues */
        wb_u32(w, (uint32_t)(pr->upvalue_count < 0 ? 0 : pr->upvalue_count));
        for (int k = 0; k < pr->upvalue_count; k++) {
            wb_u8(w, pr->upvalues[k].is_local);
            wb_i32(w, pr->upvalues[k].index);
        }

        /* call specs */
        wb_u32(w, (uint32_t)(pr->call_spec_count < 0 ? 0 : pr->call_spec_count));
        for (int k = 0; k < pr->call_spec_count; k++) {
            CallSpec *cs = &pr->call_specs[k];
            wb_i32(w, cs->arg_count);
            wb_u32(w, (uint32_t)(cs->arg_count < 0 ? 0 : cs->arg_count));
            for (int a = 0; a < cs->arg_count; a++) {
                wb_i32(w, cs->name_consts ? cs->name_consts[a] : -1);
            }
        }
    }
    if (w->oom) { free(w->buf); w->buf = NULL; w->len = 0; w->cap = 0; return -1; }
    return 0;
}

static int save_bytes_atomic(const char *path, const unsigned char *buf, size_t len, int make_exec) {
    char tmp[4096];
    snprintf(tmp, sizeof tmp, "%s.tmp.%ld", path, (long)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    int ok = write_all_file(f, buf, len);
    if (ok) ok = fflush(f) == 0;
    if (ok) ok = fsync(fileno(f)) == 0;
    if (fclose(f) != 0) ok = 0;
    if (ok) {
        if (make_exec) chmod(tmp, 0755);
        if (rename(tmp, path) != 0) ok = 0;
    }
    if (!ok) unlink(tmp);
    return ok ? 0 : -1;
}

int program_save_cpc(const Program *program, const char *path) {
    if (!program || !path) return -1;
    WBuf w;
    if (program_encode_cpc(program, &w) != 0) return -1;
    int rc = save_bytes_atomic(path, w.buf, w.len, 0);
    free(w.buf);
    return rc;
}

int program_save_cpc_executable(const Program *program, const char *path, const char *exe_path) {
    if (!program || !path || !exe_path || !exe_path[0]) return -1;
    WBuf w;
    if (program_encode_cpc(program, &w) != 0) return -1;
    size_t shebang_len = strlen(exe_path) + 4; /* #! + path + \n */
    unsigned char *buf = malloc(shebang_len + w.len);
    if (!buf) { free(w.buf); return -1; }
    int n = snprintf((char *)buf, shebang_len + 1, "#!%s\n", exe_path);
    if (n < 0) { free(buf); free(w.buf); return -1; }
    size_t prefix = (size_t)n;
    memcpy(buf + prefix, w.buf, w.len);
    int rc = save_bytes_atomic(path, buf, prefix + w.len, 1);
    free(buf);
    free(w.buf);
    return rc;
}

static char *read_file_bytes(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    if (sz > 0 && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf); fclose(f); return NULL;
    }
    fclose(f);
    *out_len = (size_t)sz;
    return buf;
}

Program *program_load_cpc(const char *path, char *err, size_t errcap) {
    size_t len = 0;
    char *data = read_file_bytes(path, &len);
    if (!data) { set_err(err, errcap, "cannot read .cpc file"); return NULL; }
    size_t off = 0;
    /* dukung shebang untuk ./main.cpc */
    if (len > 2 && data[0] == '#' && data[1] == '!') {
        while (off < len && data[off] != '\n') off++;
        if (off < len) off++;
    }
    RBuf r = { (const unsigned char *)data + off, len - off, 0, 0 };

    const unsigned char *magic = rb_bytes(&r, 4);
    if (!magic || memcmp(magic, CPC_MAGIC, 4) != 0) {
        free(data); set_err(err, errcap, "bad .cpc magic"); return NULL;
    }
    uint32_t ver = rb_u32(&r);
    uint32_t flags = rb_u32(&r);
    uint32_t bhash = rb_u32(&r);
    uint32_t proto_count = rb_u32(&r);
    (void)flags;
    if (r.err) { free(data); set_err(err, errcap, "corrupt .cpc header"); return NULL; }
    if (ver != CPC_FORMAT_VERSION) { free(data); set_err(err, errcap, "unsupported .cpc version"); return NULL; }
    if ((flags & CPC_FLAG_LITTLE_ENDIAN_64) == 0) { free(data); set_err(err, errcap, "unsupported .cpc arch/endianness"); return NULL; }
    if (bhash != cpc_build_hash()) { free(data); set_err(err, errcap, "incompatible .cpc build"); return NULL; }
    if (proto_count > 1000000) { free(data); set_err(err, errcap, "corrupt .cpc proto count"); return NULL; }

    Program *prog = program_new();
    if (!prog) { free(data); set_err(err, errcap, "out of memory"); return NULL; }

    uint32_t path_len = rb_u32(&r);
    const unsigned char *path_bytes = path_len ? rb_bytes(&r, path_len) : (const unsigned char *)"";
    if (r.err || path_len >= sizeof prog->source_path) {
        program_free(prog); free(data); set_err(err, errcap, "corrupt .cpc source path"); return NULL;
    }
    memcpy(prog->source_path, path_bytes, path_len);
    prog->source_path[path_len] = '\0';

    uint32_t src_len = rb_u32(&r);
    const unsigned char *src_bytes = src_len ? rb_bytes(&r, src_len) : NULL;
    if (r.err) { program_free(prog); free(data); set_err(err, errcap, "corrupt .cpc source"); return NULL; }
    if (src_len > 0) {
        char *src = malloc((size_t)src_len + 1);
        if (!src) { program_free(prog); free(data); set_err(err, errcap, "out of memory"); return NULL; }
        memcpy(src, src_bytes, src_len);
        src[src_len] = '\0';
        prog->source_text_owned = src;
        prog->source_text = src;
    }

    uint32_t export_count = rb_u32(&r);
    if (r.err || export_count > 100000) {
        program_free(prog); free(data); set_err(err, errcap, "corrupt .cpc exports"); return NULL;
    }
    for (uint32_t k = 0; k < export_count; k++) {
        uint32_t nl = rb_u32(&r);
        if (r.err || nl > 1000000) {
            program_free(prog); free(data); set_err(err, errcap, "corrupt .cpc exports"); return NULL;
        }
        const unsigned char *nb = nl ? rb_bytes(&r, nl) : (const unsigned char *)"";
        if (r.err) {
            program_free(prog); free(data); set_err(err, errcap, "corrupt .cpc exports"); return NULL;
        }
        program_add_export(prog, (const char *)nb, (int)nl);
    }

    for (uint32_t pi = 0; pi < proto_count; pi++) {
        uint32_t name_len = rb_u32(&r);
        const unsigned char *name_bytes = name_len ? rb_bytes(&r, name_len) : (const unsigned char *)"";
        if (r.err) break;
        char *name = malloc((size_t)name_len + 1);
        if (!name) { r.err = 1; break; }
        if (name_len) memcpy(name, name_bytes, name_len);
        name[name_len] = '\0';
        int pidx = -1;
        Proto *pr = program_add_proto(prog, &pidx, name);
        free(name);
        if (!pr) { r.err = 1; break; }
        pr->arity = rb_i32(&r);
        pr->max_slots = rb_i32(&r);
        pr->is_script = rb_i32(&r);
        pr->is_async = rb_i32(&r);
        pr->param_count = rb_i32(&r);
        pr->required_params = rb_i32(&r);

        uint32_t pcount = rb_u32(&r);
        if (r.err || (int)pcount != pr->param_count || pcount > 100000) { r.err = 1; break; }
        if (pcount > 0) {
            pr->param_names = calloc(pcount, sizeof(char *));
            pr->param_name_lens = calloc(pcount, sizeof(int));
            if (!pr->param_names || !pr->param_name_lens) { r.err = 1; break; }
            for (uint32_t k = 0; k < pcount; k++) {
                uint32_t nl = rb_u32(&r);
                const unsigned char *nb = nl ? rb_bytes(&r, nl) : (const unsigned char *)"";
                if (r.err) break;
                pr->param_names[k] = malloc((size_t)nl + 1);
                if (!pr->param_names[k]) { r.err = 1; break; }
                if (nl) memcpy(pr->param_names[k], nb, nl);
                pr->param_names[k][nl] = '\0';
                pr->param_name_lens[k] = (int)nl;
            }
        }

        uint32_t const_count = rb_u32(&r);
        if (r.err || const_count > 10000000) { r.err = 1; break; }
        for (uint32_t k = 0; k < const_count; k++) {
            Value v = value_nil();
            if (!rb_const(&r, &v)) { r.err = 1; break; }
            proto_add_const(pr, v);
        }

        uint32_t code_len = rb_u32(&r);
        if (r.err || code_len > 10000000) { r.err = 1; break; }
        for (uint32_t k = 0; k < code_len; k++) {
            Instr in;
            in.op = rb_u8(&r);
            in.a = rb_i32(&r);
            in.b = rb_i32(&r);
            in.c = rb_i32(&r);
            in.d = rb_i32(&r);
            in.line = rb_i32(&r);
            in.col = rb_i32(&r);
            if (r.err) break;
            proto_emit(pr, (VmOp)in.op, in.a, in.b, in.c, in.d, in.line, in.col);
            /* proto_emit sets line/col but we passed them; ensure exact */
            pr->code[pr->code_len - 1] = in;
        }

        uint32_t uv_count = rb_u32(&r);
        if (r.err || uv_count > 1000000) { r.err = 1; break; }
        for (uint32_t k = 0; k < uv_count; k++) {
            uint8_t is_local = rb_u8(&r);
            int32_t idx = rb_i32(&r);
            if (r.err) break;
            if (pr->upvalue_count >= pr->upvalue_cap) {
                int next = pr->upvalue_cap ? pr->upvalue_cap * 2 : 4;
                UpvalueDesc *next_uv = realloc(pr->upvalues, sizeof(UpvalueDesc) * (size_t)next);
                if (!next_uv) { r.err = 1; break; }
                pr->upvalues = next_uv;
                pr->upvalue_cap = next;
            }
            pr->upvalues[pr->upvalue_count].is_local = is_local;
            pr->upvalues[pr->upvalue_count].index = idx;
            pr->upvalue_count++;
        }

        uint32_t cs_count = rb_u32(&r);
        if (r.err || cs_count > 1000000) { r.err = 1; break; }
        for (uint32_t k = 0; k < cs_count; k++) {
            int32_t arg_count = rb_i32(&r);
            uint32_t ncount = rb_u32(&r);
            if (r.err || ncount != (uint32_t)arg_count || ncount > 100000) { r.err = 1; break; }
            int csi = proto_add_call_spec(pr, arg_count);
            if (csi < 0) { r.err = 1; break; }
            for (uint32_t a = 0; a < ncount; a++) {
                int32_t nc = rb_i32(&r);
                if (r.err) break;
                pr->call_specs[csi].name_consts[a] = nc;
            }
        }
    }

    if (r.err || r.pos != r.len) {
        if (!r.err) set_err(err, errcap, "trailing bytes in .cpc");
        else set_err(err, errcap, "corrupt .cpc payload");
        program_free(prog);
        free(data);
        return NULL;
    }
    free(data);
    return prog;
}


/* ------------------------------- cache .cpc ------------------------------- */

#include <dirent.h>
#include <limits.h>
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static int g_cpc_no_cache = 0;
static char g_cpc_cache_dir[PATH_MAX] = {0};

void cpc_cache_config(int no_cache, const char *cache_dir) {
    g_cpc_no_cache = no_cache ? 1 : 0;
    g_cpc_cache_dir[0] = '\0';
    if (cache_dir && cache_dir[0]) snprintf(g_cpc_cache_dir, sizeof g_cpc_cache_dir, "%s", cache_dir);
}

int cpc_cache_enabled(void) { return !g_cpc_no_cache; }
const char *cpc_cache_dir(void) { return g_cpc_cache_dir[0] ? g_cpc_cache_dir : NULL; }

static int path_exists_dir(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int mkdir_p(const char *path) {
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s", path);
    size_t n = strlen(tmp);
    if (n == 0) return -1;
    if (tmp[n-1] == '/') tmp[n-1] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (!path_exists_dir(tmp) && mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (!path_exists_dir(tmp) && mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

static void join_path(char *out, size_t cap, const char *a, const char *b) {
    size_t na = strlen(a);
    if (na > 0 && a[na-1] == '/') snprintf(out, cap, "%s%s", a, b);
    else snprintf(out, cap, "%s/%s", a, b);
}

static void dirname_of(const char *path, char *out, size_t cap) {
    snprintf(out, cap, "%s", path);
    char *sl = strrchr(out, '/');
    if (sl) { if (sl == out) sl[1] = '\0'; else *sl = '\0'; }
    else snprintf(out, cap, ".");
}

static int find_cache_root(const char *source_path, char *out, size_t cap) {
    char cur[PATH_MAX];
    dirname_of(source_path, cur, sizeof cur);
    char prev[PATH_MAX] = "";
    while (cur[0] && strcmp(cur, prev) != 0) {
        char gitp[PATH_MAX]; join_path(gitp, sizeof gitp, cur, ".git");
        char cplusp[PATH_MAX]; join_path(cplusp, sizeof cplusp, cur, ".cplus");
        struct stat st;
        if (stat(gitp, &st) == 0 || stat(cplusp, &st) == 0) {
            snprintf(out, cap, "%s", cur); return 1;
        }
        snprintf(prev, sizeof prev, "%s", cur);
        char next[PATH_MAX];
        dirname_of(cur, next, sizeof next);
        snprintf(cur, sizeof cur, "%s", next);
    }
    dirname_of(source_path, out, cap);
    return 0;
}

static uint64_t fnv1a64(const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < len; i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

static void sanitize_name(const char *in, char *out, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < cap; i++) {
        unsigned char c = (unsigned char)in[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-') out[j++] = (char)c;
        else out[j++] = '_';
    }
    if (j == 0) out[j++] = '_';
    out[j] = '\0';
}

static int cplus_realpath(const char *path, char out[PATH_MAX]) {
    extern char *realpath(const char *path, char *resolved_path);
    char *r = realpath(path, out);
    return r != NULL;
}

char *cpc_cache_path_for(const char *source_path) {
    char abs_src[PATH_MAX];
    if (!cplus_realpath(source_path, abs_src)) {
        if (source_path[0] == '/') {
            snprintf(abs_src, sizeof abs_src, "%s", source_path);
        } else {
            char cwd[PATH_MAX];
            if (getcwd(cwd, sizeof cwd)) {
                snprintf(abs_src, sizeof abs_src, "%.*s/%.*s", 2047, cwd, 1800, source_path);
            } else {
                snprintf(abs_src, sizeof abs_src, "%.*s", (int)sizeof(abs_src)-1, source_path);
            }
        }
    }

    char root[PATH_MAX];
    if (g_cpc_cache_dir[0]) snprintf(root, sizeof root, "%s", g_cpc_cache_dir);
    else {
        char base[PATH_MAX];
        find_cache_root(abs_src, base, sizeof base);
        join_path(root, sizeof root, base, ".cpcache/bytecode");
    }

    const char *base_name = strrchr(abs_src, '/');
    base_name = base_name ? base_name + 1 : abs_src;
    char clean[128];
    sanitize_name(base_name, clean, sizeof clean);
    uint64_t h = fnv1a64(abs_src, strlen(abs_src));
    char name[256];
    snprintf(name, sizeof name, "%s.%016llx.cpc", clean, (unsigned long long)h);

    char full[PATH_MAX];
    join_path(full, sizeof full, root, name);
    size_t n = strlen(full);
    char *out = malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, full, n + 1);
    return out;
}

static int get_mtime_ns_size(const char *path, int64_t *mtime_ns, int64_t *size) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    *size = (int64_t)st.st_size;
    /* detik cukup; size+build+version juga divalidasi */
    *mtime_ns = (int64_t)st.st_mtime * 1000000000ll;
    return 0;
}

static char *meta_path_for(const char *cache_path) {
    size_t n = strlen(cache_path);
    char *p = malloc(n + 6);
    if (!p) return NULL;
    memcpy(p, cache_path, n + 1);
    strcat(p, ".meta");
    return p;
}

Program *cpc_cache_load(const char *source_path) {
    if (g_cpc_no_cache) return NULL;
    char *cache_path = cpc_cache_path_for(source_path);
    if (!cache_path) return NULL;
    char *mp = meta_path_for(cache_path);
    if (!mp) { free(cache_path); return NULL; }

    /* baca meta sederhana: mtime_ns size build_hash format_version */
    FILE *f = fopen(mp, "rb");
    if (!f) { free(mp); free(cache_path); return NULL; }
    long long mtime_ns = 0, size = 0;
    unsigned int ver = 0, bh = 0;
    int ok = fscanf(f, "%lld %lld %u %u", &mtime_ns, &size, &ver, &bh) == 4;
    fclose(f);
    if (!ok) { free(mp); free(cache_path); return NULL; }

    int64_t cur_m = 0, cur_s = 0;
    if (get_mtime_ns_size(source_path, &cur_m, &cur_s) != 0) { free(mp); free(cache_path); return NULL; }
    if (cur_m != (int64_t)mtime_ns || cur_s != (int64_t)size ||
        ver != CPC_FORMAT_VERSION || bh != cpc_build_hash()) {
        free(mp); free(cache_path); return NULL;
    }

    char err[128] = {0};
    Program *prog = program_load_cpc(cache_path, err, sizeof err);
    free(mp); free(cache_path);
    return prog; /* NULL kalau corrupt/mismatch -> fallback */
}

void cpc_cache_store(const char *source_path, const Program *program) {
    if (g_cpc_no_cache || !source_path || !program) return;
    char *cache_path = cpc_cache_path_for(source_path);
    if (!cache_path) return;
    char *mp = meta_path_for(cache_path);
    if (!mp) { free(cache_path); return; }

    /* pastikan dir ada */
    char dir[PATH_MAX]; dirname_of(cache_path, dir, sizeof dir);
    if (mkdir_p(dir) != 0) { free(mp); free(cache_path); return; }

    if (program_save_cpc(program, cache_path) != 0) { free(mp); free(cache_path); return; }

    int64_t mtime_ns = 0, size = 0;
    if (get_mtime_ns_size(source_path, &mtime_ns, &size) != 0) { free(mp); free(cache_path); return; }
    char tmp[PATH_MAX]; snprintf(tmp, sizeof tmp, "%s.tmp.%ld", mp, (long)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) { free(mp); free(cache_path); return; }
    fprintf(f, "%lld %lld %u %u\n", (long long)mtime_ns, (long long)size,
            (unsigned)CPC_FORMAT_VERSION, (unsigned)cpc_build_hash());
    fclose(f);
    rename(tmp, mp); /* ignore error */
    free(mp); free(cache_path);
}
