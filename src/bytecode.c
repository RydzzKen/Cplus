#include "bytecode.h"
#include "error.h"
#include <stdlib.h>
#include <string.h>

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
};

const char *vm_op_name(VmOp op) {
    if ((int)op < 0 || (int)op >= OP_OP_COUNT) return "?";
    return g_op_names[op] ? g_op_names[op] : "?";
}

Program *program_new(void) {
    return calloc(1, sizeof(Program));
}

void program_free(Program *program) {
    if (!program) return;
    vm_program_cleanup(program);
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
