#include "vm.h"
#include "error.h"
#include "coroutine.h"
#include "eval.h"
#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Fase 1: VM bytecode stack-based dengan closure/upvalue refcount dan
 * semantik inti yang berbagi helper dengan interpreter AST. */

typedef struct VmUpvalue {
    Value *location;
    unsigned char *init_location;   /* status deklarasi slot yang ditangkap */
    unsigned char closed_initialized;
    Value closed;
    int is_closed;
    int refs;
} VmUpvalue;

typedef struct VmClosure {
    Proto *proto;
    Program *program;
    Env *globals;
    VmUpvalue **upvalues;
    int refs;
    struct VmClosure *prev;
    struct VmClosure *next;
} VmClosure;

typedef struct VmFrame {
    VmClosure *closure;
    Proto *proto;
    Value *slots;
    unsigned char *provided;
    unsigned char *initialized;
    int ip;
    int depth_entered;

    Value *stack;
    int sp;
    int stack_cap;

    VmUpvalue **open;
    int open_count;
    int open_cap;
} VmFrame;

typedef struct Vm {
    Program *program;
    Env *globals;
    VmFrame **frames;
    int frame_count;
    int frame_cap;
    /* Posisi node terakhir yang dievaluasi (meniru g_err_pos AST) agar caret
     * diagnostik yang bergantung pada evaluasi dinamis tetap sama. */
    int last_line;
    int last_col;
} Vm;

/* ---------- error ---------- */

static int vm_last_col_for(Vm *vm, int line) {
    return (vm->last_line == line && vm->last_col >= 1) ? vm->last_col : 0;
}

static void vm_error(int line, int col, const char *fmt, ...) {
    cp_error_pos_set(line, col);
    char message[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(message, sizeof message, fmt, ap);
    va_end(ap);
    cp_report("Error line %d: %s\n", line, message);
    cp_abort();
}

/* ---------- cleanup helpers ---------- */

static void vm_cleanup_value_free(void *arg) {
    Value *v = (Value *)arg;
    value_free(*v);
    *v = value_nil();
}

typedef struct {
    Value *args;
    int argc;
    const char **names;
    int *lens;
} VmCallCleanup;

static void vm_cleanup_call(void *arg) {
    VmCallCleanup *c = (VmCallCleanup *)arg;
    if (c->args) {
        for (int i = 0; i < c->argc; i++) value_free(c->args[i]);
        free(c->args);
        c->args = NULL;
    }
    free(c->names);
    free(c->lens);
    c->names = NULL;
    c->lens = NULL;
    c->argc = 0;
}

typedef struct {
    char *buf;
} VmBufCleanup;

static void vm_cleanup_buf(void *arg) {
    VmBufCleanup *b = (VmBufCleanup *)arg;
    free(b->buf);
    b->buf = NULL;
}

/* ---------- upvalue / closure lifecycle ---------- */

static VmUpvalue *upvalue_new(Value *location, unsigned char *init_location) {
    VmUpvalue *up = calloc(1, sizeof(VmUpvalue));
    if (!up) {
        cp_report("Error: out of memory in bytecode VM upvalue\n");
        cp_abort();
    }
    up->location = location;
    up->init_location = init_location;
    up->closed = value_nil();
    up->is_closed = 0;
    up->refs = 1;
    return up;
}

static void upvalue_retain(VmUpvalue *up) {
    if (up) up->refs++;
}

static void upvalue_release(VmUpvalue *up) {
    if (!up) return;
    if (--up->refs > 0) return;
    if (up->is_closed) value_free(up->closed);
    free(up);
}

static void upvalue_close(VmUpvalue *up) {
    if (!up || up->is_closed) return;
    up->closed_initialized = up->init_location ? *up->init_location : 1;
    up->closed = *up->location;
    *up->location = value_nil();
    up->location = &up->closed;
    up->init_location = &up->closed_initialized;
    up->is_closed = 1;
}

static void closure_unlink(VmClosure *cl) {
    Program *program = cl->program;
    if (!program) return;
    if (program->vm_alloc != (void *)cl && !cl->prev) return;
    if (cl->prev)
        cl->prev->next = cl->next;
    else if (program && program->vm_alloc == (void *)cl)
        program->vm_alloc = cl->next;
    if (cl->next)
        cl->next->prev = cl->prev;
    cl->prev = NULL;
    cl->next = NULL;
}

static VmClosure *closure_new(Program *program, Proto *proto, Env *globals) {
    VmClosure *cl = calloc(1, sizeof(VmClosure));
    if (!cl) {
        cp_report("Error: out of memory in bytecode VM closure\n");
        cp_abort();
    }
    cl->proto = proto;
    cl->program = program;
    cl->globals = globals;
    cl->refs = 1;
    if (proto->upvalue_count > 0) {
        cl->upvalues = calloc((size_t)proto->upvalue_count, sizeof(VmUpvalue *));
        if (!cl->upvalues) {
            free(cl);
            cp_report("Error: out of memory in bytecode VM closure\n");
            cp_abort();
        }
    }
    /* Daftarkan semua closure hidup agar siklus closure/upvalue tetap bisa
     * dibersihkan saat Program dibebaskan. */
    cl->next = (VmClosure *)program->vm_alloc;
    if (cl->next) cl->next->prev = cl;
    program->vm_alloc = cl;
    return cl;
}

static void closure_retain(VmClosure *cl) {
    if (cl) cl->refs++;
}

static void closure_release(VmClosure *cl) {
    if (!cl) return;
    if (--cl->refs > 0) return;
    closure_unlink(cl);
    if (cl->upvalues) {
        for (int i = 0; i < cl->proto->upvalue_count; i++)
            upvalue_release(cl->upvalues[i]);
        free(cl->upvalues);
    }
    free(cl);
}

void cp_vm_closure_retain(void *vmfn) {
    closure_retain((VmClosure *)vmfn);
}

void cp_vm_closure_release(void *vmfn) {
    closure_release((VmClosure *)vmfn);
}

/* ---------- frame / stack ---------- */

static void stack_push(VmFrame *f, Value v) {
    if (f->sp >= f->stack_cap) {
        int next = f->stack_cap ? f->stack_cap * 2 : 16;
        Value *next_stack = realloc(f->stack, sizeof(Value) * (size_t)next);
        if (!next_stack) {
            value_free(v);
            cp_report("Error: out of memory in bytecode VM stack\n");
            cp_abort();
        }
        f->stack = next_stack;
        f->stack_cap = next;
    }
    f->stack[f->sp++] = v;
}

static Value stack_pop(VmFrame *f) {
    if (f->sp <= 0) {
        cp_report("Error: bytecode VM stack underflow\n");
        cp_abort();
    }
    return f->stack[--f->sp];
}

static VmFrame *frame_new(Proto *proto, VmClosure *closure, int owns_depth) {
    VmFrame *f = calloc(1, sizeof(VmFrame));
    if (!f) {
        if (owns_depth) eval_depth_leave();
        cp_report("Error: out of memory in bytecode VM frame\n");
        cp_abort();
    }
    f->proto = proto;
    f->closure = closure;
    closure_retain(closure);
    f->depth_entered = owns_depth;
    int count = proto->max_slots > 0 ? proto->max_slots : 1;
    f->slots = malloc(sizeof(Value) * (size_t)count);
    if (!f->slots) {
        free(f);
        if (owns_depth) eval_depth_leave();
        cp_report("Error: out of memory in bytecode VM slots\n");
        cp_abort();
    }
    for (int i = 0; i < count; i++) f->slots[i] = value_nil();
    f->provided = calloc((size_t)count, 1);
    f->initialized = calloc((size_t)count, 1);
    if (!f->provided || !f->initialized) {
        free(f->provided);
        free(f->initialized);
        free(f->slots);
        free(f);
        if (owns_depth) eval_depth_leave();
        cp_report("Error: out of memory in bytecode VM slots\n");
        cp_abort();
    }
    return f;
}

static void vm_add_frame(Vm *vm, VmFrame *f) {
    if (vm->frame_count >= vm->frame_cap) {
        int next = vm->frame_cap ? vm->frame_cap * 2 : 16;
        VmFrame **next_frames = realloc(vm->frames,
                                        sizeof(VmFrame *) * (size_t)next);
        if (!next_frames) {
            cp_report("Error: out of memory in bytecode VM frames\n");
            cp_abort();
        }
        vm->frames = next_frames;
        vm->frame_cap = next;
    }
    vm->frames[vm->frame_count++] = f;
}

static VmUpvalue *frame_find_open(VmFrame *f, int slot) {
    for (int i = 0; i < f->open_count; i++) {
        VmUpvalue *up = f->open[i];
        if (!up->is_closed && up->location == &f->slots[slot])
            return up;
    }
    return NULL;
}

static void frame_add_open(VmFrame *f, VmUpvalue *up) {
    if (f->open_count >= f->open_cap) {
        int next = f->open_cap ? f->open_cap * 2 : 4;
        VmUpvalue **next_open = realloc(f->open,
                                        sizeof(VmUpvalue *) * (size_t)next);
        if (!next_open) {
            cp_report("Error: out of memory in bytecode VM upvalues\n");
            cp_abort();
        }
        f->open = next_open;
        f->open_cap = next;
    }
    upvalue_retain(up);          /* referensi milik daftar open frame */
    f->open[f->open_count++] = up;
}

static void frame_close_slot(VmFrame *f, int slot) {
    for (int i = 0; i < f->open_count; i++) {
        VmUpvalue *up = f->open[i];
        if (!up->is_closed && up->location == &f->slots[slot]) {
            upvalue_close(up);
            f->open[i] = f->open[--f->open_count];
            upvalue_release(up);
            return;
        }
    }
}

static void frame_close_all_upvalues(VmFrame *f) {
    for (int i = 0; i < f->open_count; i++) {
        VmUpvalue *up = f->open[i];
        if (!up->is_closed) upvalue_close(up);
        upvalue_release(up);
    }
    f->open_count = 0;
}

static void frame_free(VmFrame *f) {
    if (!f) return;
    frame_close_all_upvalues(f);
    int count = f->proto->max_slots > 0 ? f->proto->max_slots : 1;
    if (f->slots) {
        for (int i = 0; i < count; i++) value_free(f->slots[i]);
        free(f->slots);
    }
    free(f->provided);
    free(f->initialized);
    if (f->stack) {
        for (int i = 0; i < f->sp; i++) value_free(f->stack[i]);
        free(f->stack);
    }
    free(f->open);
    if (f->closure) closure_release(f->closure);
    if (f->depth_entered) eval_depth_leave();
    free(f);
}

static void vm_cleanup(void *arg) {
    Vm *vm = (Vm *)arg;
    while (vm->frame_count > 0) {
        VmFrame *f = vm->frames[--vm->frame_count];
        frame_free(f);
    }
    free(vm->frames);
    vm->frames = NULL;
    vm->frame_cap = 0;
}

/* ---------- helper konstanta ---------- */

static const Value *proto_const(Proto *proto, int index, int line, int col) {
    if (index < 0 || index >= proto->const_count)
        vm_error(line, col, "konstanta bytecode di luar batas");
    return &proto->consts[index];
}

static int token_for_vmop(VmOp op) {
    switch (op) {
        case OP_ADD: return TOK_PLUS;
        case OP_SUB: return TOK_MINUS;
        case OP_MUL: return TOK_STAR;
        case OP_DIV: return TOK_SLASH;
        case OP_MOD: return TOK_PERCENT;
        case OP_EQ: return TOK_EQEQ;
        case OP_NEQ: return TOK_NEQ;
        case OP_LT: return TOK_LT;
        case OP_LE: return TOK_LE;
        case OP_GT: return TOK_GT;
        case OP_GE: return TOK_GE;
        case OP_IN: return TOK_IN;
        default: return TOK_EOF;
    }
}

/* ---------- binding & pemanggilan ---------- */

static void vm_arity_error(Proto *p, int nargs, int line) {
    int required = p->required_params;
    int nparams = p->param_count;
    if (required == nparams) {
        cp_report("Error line %d: function expects %d argument(s), got %d\n",
                  line, nparams, nargs);
    } else {
        cp_report("Error line %d: function expects %d to %d argument(s), got %d\n",
                  line, required, nparams, nargs);
    }
    cp_abort();
}

static int vm_param_index(Proto *p, const char *name, int len) {
    for (int i = 0; i < p->param_count; i++) {
        const char *pn = p->param_names ? p->param_names[i] : NULL;
        int pl = p->param_name_lens ? p->param_name_lens[i] : 0;
        if (pn && pl == len && memcmp(pn, name, (size_t)len) == 0)
            return i;
    }
    return -1;
}

static void vm_start_closure(Vm *vm, VmClosure *cl, Value *args,
                             const char *const *names, const int *lens,
                             int nargs, int line, int col) {
    Proto *p = cl->proto;
    cp_error_pos_set(line, col);
    int has_kw = 0;
    if (names)
        for (int i = 0; i < nargs; i++)
            if (names[i]) { has_kw = 1; break; }

    if (!has_kw) {
        if (nargs < p->required_params || nargs > p->param_count)
            vm_arity_error(p, nargs, line);
    }
    if (!eval_depth_enter(line)) cp_abort();

    VmFrame *callee = frame_new(p, cl, 1);
    vm_add_frame(vm, callee);

    int nparams = p->param_count;
    if (!has_kw) {
        for (int i = 0; i < nargs; i++) {
            callee->slots[i] = value_copy(args[i]);
            callee->provided[i] = 1;
            callee->initialized[i] = 1;
        }
        return;
    }

    int npos = 0;
    while (npos < nargs && !(names && names[npos])) npos++;
    if (npos > nparams) {
        cp_report("Error line %d: function expects at most %d argument(s), got %d positional\n",
                  line, nparams, npos);
        cp_abort();
    }
    for (int i = 0; i < npos; i++) {
        callee->slots[i] = value_copy(args[i]);
        callee->provided[i] = 1;
        callee->initialized[i] = 1;
    }
    for (int i = npos; i < nargs; i++) {
        if (!(names && names[i])) {
            cp_report("Error line %d: positional argument follows keyword argument\n",
                      line);
            cp_abort();
        }
        const char *nm = names[i];
        int nl = lens ? lens[i] : (int)strlen(nm);
        int idx = vm_param_index(p, nm, nl);
        if (idx < 0) {
            cp_report("Error line %d: function got an unexpected keyword argument '%.*s'\n",
                      line, nl, nm);
            cp_abort();
        }
        if (idx < npos || callee->provided[idx]) {
            cp_report("Error line %d: function got multiple values for argument '%.*s'\n",
                      line, nl, nm);
            cp_abort();
        }
        callee->provided[idx] = 1;
        callee->initialized[idx] = 1;
        callee->slots[idx] = value_copy(args[i]);
    }
    for (int i = 0; i < p->required_params; i++) {
        if (!callee->provided[i]) {
            const char *pn = p->param_names ? p->param_names[i] : "";
            int pl = p->param_name_lens ? p->param_name_lens[i] : 0;
            cp_report("Error line %d: function missing required argument '%.*s'\n",
                      line, pl, pn);
            cp_abort();
        }
    }
}

static void vm_dispatch(Vm *vm, VmFrame *caller, Value fn, Value *args,
                        const char *const *names, const int *lens,
                        int nargs, int line, int col,
                        const char *ident_name, int ident_len,
                        int *spawned, Value *result) {
    (void)caller;
    cp_error_pos_set(line, col);
    int has_kw = 0;
    if (names)
        for (int i = 0; i < nargs; i++)
            if (names[i]) { has_kw = 1; break; }

    if (fn.type == VAL_VM_FUNC && fn.vmfn) {
        vm_start_closure(vm, (VmClosure *)fn.vmfn, args, names, lens,
                         nargs, line, col);
        *spawned = 1;
        return;
    }
    if (fn.type == VAL_BUILTIN) {
        int id = (int)fn.ival;
        if (has_kw) {
            if (ident_name)
                cp_report("Error line %d: builtin function '%.*s' does not accept keyword arguments\n",
                          line, ident_len, ident_name);
            else
                cp_report("Error line %d: builtin function does not accept keyword arguments\n",
                          line);
            cp_abort();
        }
        *result = cp_builtin_core(id, args, nargs, line);
        vm->last_line = line;
        vm->last_col = col;
        *spawned = 0;
        return;
    }
    if (fn.type == VAL_FUNC && fn.fn) {
        *result = cp_call_ast_values(fn, args, names, lens, nargs, line, col);
        cp_error_pos_get(&vm->last_line, &vm->last_col);
        *spawned = 0;
        return;
    }
    if (ident_name) {
        cp_report("Error line %d: '%.*s' is not a function (got %s)\n",
                  line, ident_len, ident_name, cp_value_type_name(fn));
    } else {
        cp_report("Error line %d: not a function, cannot be called (got %s)\n",
                  line, cp_value_type_name(fn));
    }
    cp_abort();
}

static void vm_handle_call(Vm *vm, VmFrame *f, Instr in) {
    VmOp op = (VmOp)in.op;
    int argc = in.a;
    if (argc < 0 || f->sp < argc + 1)
        vm_error(in.line, in.col, "panggilan bytecode tidak valid");
    f->sp -= argc;
    Value *args = argc > 0 ? malloc(sizeof(Value) * (size_t)argc) : NULL;
    if (argc > 0 && !args) {
        cp_report("Error: out of memory in bytecode VM call\n");
        cp_abort();
    }
    for (int i = 0; i < argc; i++) {
        args[i] = f->stack[f->sp + i];
        f->stack[f->sp + i] = value_nil();
    }
    Value callee_or_obj = f->stack[--f->sp];
    f->stack[f->sp] = value_nil();

    VmCallCleanup cleanup;
    memset(&cleanup, 0, sizeof cleanup);
    cleanup.args = args;
    cleanup.argc = argc;
    cp_cleanup_push(vm_cleanup_call, &cleanup);
    cp_cleanup_push(vm_cleanup_value_free, &callee_or_obj);

    Proto *proto = f->proto;
    int spec_idx = -1;
    int name_const = -1;
    int ident_const = -1;
    if (op == OP_CALL_METHOD) {
        name_const = in.b;
        spec_idx = in.c;
    } else if (op == OP_CALL_KW) {
        spec_idx = in.b;
        ident_const = in.c;
    } else {
        ident_const = in.b;
    }

    const char *ident_name = NULL;
    int ident_len = 0;
    if (ident_const >= 0) {
        const Value *cv = proto_const(proto, ident_const, in.line, in.col);
        if (cv->type == VAL_STRING) {
            ident_name = cv->sval ? cv->sval : "";
            ident_len = cv->slen;
        }
    }

    const char **names = NULL;
    int *lens = NULL;
    if (spec_idx >= 0) {
        if (spec_idx >= proto->call_spec_count)
            vm_error(in.line, in.col, "call spec bytecode di luar batas");
        CallSpec *spec = &proto->call_specs[spec_idx];
        if (spec->arg_count != argc)
            vm_error(in.line, in.col, "call spec bytecode tidak sesuai");
        if (argc > 0) {
            names = calloc((size_t)argc, sizeof(const char *));
            lens = calloc((size_t)argc, sizeof(int));
            if (!names || !lens) {
                free(names); free(lens);
                cp_report("Error: out of memory preparing bytecode call\n");
                cp_abort();
            }
            for (int i = 0; i < argc; i++) {
                int ci = spec->name_consts[i];
                if (ci >= 0) {
                    const Value *nv = proto_const(proto, ci, in.line, in.col);
                        names[i] = nv->sval ? nv->sval : "";
                        lens[i] = nv->slen;
                }
            }
            cleanup.names = names;
            cleanup.lens = lens;
        }
    }

    int spawned = 0;
    Value result = value_nil();
    cp_error_pos_set(in.line, in.col);
    vm->last_line = in.line;
    vm->last_col = in.col;

    if (op == OP_CALL_METHOD) {
        Value obj = callee_or_obj;
        const Value *nv = proto_const(proto, name_const, in.line, in.col);
        const char *mname = nv->sval ? nv->sval : "";
        int mlen = nv->slen;
        int has_kw = 0;
        if (names)
            for (int i = 0; i < argc; i++)
                if (names[i]) { has_kw = 1; break; }
        if (obj.type == VAL_SET) {
            result = cp_set_method_core(obj, mname, mlen, args, argc,
                                        in.line, has_kw);
            vm->last_line = in.line;
            vm->last_col = in.col;
        } else if (obj.type == VAL_MODULE && obj.env && obj.env->native &&
                   strcmp(obj.env->native, "response") != 0) {
            result = cp_call_native_value(obj, mname, mlen, args, argc,
                                          has_kw ? names : NULL,
                                          in.line, in.col);
            vm->last_line = in.line;
            vm->last_col = in.col;
        } else {
            Value fn = cp_member_get(obj, mname, mlen, in.line, in.col);
            cp_cleanup_push(vm_cleanup_value_free, &fn);
            vm_dispatch(vm, f, fn, args, names, lens, argc, in.line, in.col,
                        NULL, 0, &spawned, &result);
            cp_cleanup_pop(1);
        }
    } else {
        vm_dispatch(vm, f, callee_or_obj, args, names, lens, argc,
                    in.line, in.col, ident_name, ident_len,
                    &spawned, &result);
    }

    cp_cleanup_pop(1);   /* callee/obj */
    cp_cleanup_pop(1);   /* args + names */
    if (!spawned) stack_push(f, result);
}

/* ---------- iterasi ---------- */

static int vm_iter_next(Value iterable, int64_t idx, Value *out,
                        int line, int col) {
    switch (iterable.type) {
        case VAL_RANGE: {
            __int128 i = (__int128)iterable.rstart +
                         (__int128)idx * (__int128)iterable.rstep;
            int more = iterable.rstep > 0 ? i < iterable.rstop
                                          : i > iterable.rstop;
            if (!more) return 0;
            *out = value_number((int64_t)i);
            return 1;
        }
        case VAL_ARRAY:
        case VAL_TUPLE:
        case VAL_SET: {
            int len = value_collection_length(iterable);
            if (idx < 0 || idx >= len) return 0;
            Value *item = value_collection_at(iterable, (int)idx);
            *out = item ? value_copy(*item) : value_nil();
            return 1;
        }
        case VAL_DICT: {
            int len = value_collection_length(iterable);
            if (idx < 0 || idx >= len) return 0;
            const char *key = value_collection_key(iterable, (int)idx);
            int klen = value_collection_key_length(iterable, (int)idx);
            *out = value_collection_key_is_bytes(iterable, (int)idx)
                ? value_bytes(key ? key : "", klen)
                : value_string(key ? key : "", klen);
            return 1;
        }
        case VAL_STRING: {
            if (idx < 0 || idx >= iterable.slen) return 0;
            *out = value_string(iterable.sval ? iterable.sval + idx : "", 1);
            return 1;
        }
        case VAL_BYTES: {
            if (idx < 0 || idx >= iterable.slen) return 0;
            unsigned char c = iterable.sval ? (unsigned char)iterable.sval[idx] : 0;
            *out = value_number(c);
            return 1;
        }
        default:
            vm_error(line, col,
                     "for-in requires an array, dictionary, or string "
                     "(or bytes, tuple, set, range), got %s",
                     cp_value_type_name(iterable));
    }
    return 0;
}



static void vm_op_pop(VmFrame *f) {
    Value v = stack_pop(f);
    value_free(v);
}

static void vm_op_set_local(VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    if (in.a < 0 || in.a >= proto->max_slots)
        vm_error(in.line, in.col, "slot lokal bytecode di luar batas");
    Value v = stack_pop(f);
    value_free(f->slots[in.a]);
    f->slots[in.a] = v;
    f->initialized[in.a] = 1;
}

static void vm_op_set_upvalue(VmFrame *f, Instr in) {
    if (!f->closure || in.a < 0 ||
        in.a >= f->closure->proto->upvalue_count)
        vm_error(in.line, in.col, "upvalue bytecode di luar batas");
    VmUpvalue *up = f->closure->upvalues[in.a];
    if (!up) vm_error(in.line, in.col, "upvalue bytecode kosong");
    Value v = stack_pop(f);
    value_free(*up->location);
    *up->location = v;
    if (up->init_location) *up->init_location = 1;
}

static void vm_op_get_global(Vm *vm, VmFrame *f, Instr in, int compound) {
    Proto *proto = f->proto;
    const Value *name = proto_const(proto, in.a, in.line, in.col);
    const char *s = name->sval ? name->sval : "";
    Value *slot = env_get(vm->globals, s, name->slen);
    if (slot) {
        stack_push(f, value_copy(*slot));
        return;
    }
    int bid = cp_builtin_id_for_name(s, name->slen);
    if (bid >= 0) {
        stack_push(f, value_builtin(bid));
        return;
    }
    cp_error_pos_set(in.line, in.col);
    if (compound)
        cp_report("Error line %d: variable '%.*s' is not defined (use let first)\n",
                  in.line, name->slen, s);
    else
        cp_report("Error line %d: unknown variable '%.*s'\n",
                  in.line, name->slen, s);
    cp_abort();
}

static void vm_op_set_global(Vm *vm, VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    const Value *name = proto_const(proto, in.a, in.line, in.col);
    const char *s = name->sval ? name->sval : "";
    Value v = stack_pop(f);
    if (!env_assign(vm->globals, s, name->slen, v)) {
        value_free(v);
        cp_error_pos_set(in.line, vm_last_col_for(vm, in.line));
        cp_report("Error line %d: variable '%.*s' is not defined (use let first)\n",
                  in.line, name->slen, s);
        cp_abort();
    }
}

static void vm_op_define_global(Vm *vm, VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    const Value *name = proto_const(proto, in.a, in.line, in.col);
    const char *s = name->sval ? name->sval : "";
    Value v = stack_pop(f);
    env_define(vm->globals, s, name->slen, v);
}

static void vm_op_not(VmFrame *f) {
    Value v = stack_pop(f);
    int truth = cp_value_truthy(v);
    value_free(v);
    stack_push(f, value_bool(!truth));
}

static void vm_op_jump_if(VmFrame *f, Instr in, int jump_true) {
    Value v = stack_pop(f);
    int truth = cp_value_truthy(v);
    value_free(v);
    if ((truth && jump_true) || (!truth && !jump_true))
        f->ip = in.a;
}

static int vm_op_return(Vm *vm, VmFrame *f, Value *result_out) {
    Value ret = stack_pop(f);
    frame_free(f);
    vm->frame_count--;
    if (vm->frame_count == 0) {
        *result_out = ret;
        return 1;
    }
    VmFrame *caller = vm->frames[vm->frame_count - 1];
    stack_push(caller, ret);
    return 0;
}


static void vm_op_push_kind(VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    switch ((VmOp)in.op) {
        case OP_NIL: stack_push(f, value_nil()); break;
        case OP_TRUE: stack_push(f, value_bool(1)); break;
        case OP_FALSE: stack_push(f, value_bool(0)); break;
        case OP_CONST:
            stack_push(f, value_copy(*proto_const(proto, in.a, in.line, in.col)));
            break;
        case OP_PROVIDED:
            if (in.a < 0 || in.a >= proto->max_slots)
                vm_error(in.line, in.col, "slot parameter bytecode di luar batas");
            stack_push(f, value_bool(f->provided[in.a] ? 1 : 0));
            break;
        default: break;
    }
}

static void vm_op_push_from_slot(VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    switch ((VmOp)in.op) {
        case OP_GET_LOCAL:
            if (in.a < 0 || in.a >= proto->max_slots)
                vm_error(in.line, in.col, "slot lokal bytecode di luar batas");
            stack_push(f, value_copy(f->slots[in.a]));
            break;
        case OP_GET_UPVALUE: {
            if (!f->closure || in.a < 0 ||
                in.a >= f->closure->proto->upvalue_count)
                vm_error(in.line, in.col, "upvalue bytecode di luar batas");
            VmUpvalue *up = f->closure->upvalues[in.a];
            if (!up) vm_error(in.line, in.col, "upvalue bytecode kosong");
            stack_push(f, value_copy(*up->location));
            break;
        }
        case OP_UPVALUE_READY: {
            if (!f->closure || in.a < 0 ||
                in.a >= f->closure->proto->upvalue_count)
                vm_error(in.line, in.col, "upvalue bytecode di luar batas");
            VmUpvalue *up = f->closure->upvalues[in.a];
            if (!up) vm_error(in.line, in.col, "upvalue bytecode kosong");
            stack_push(f, value_bool(up->init_location && *up->init_location));
            break;
        }
        case OP_GET_BUILTIN:
            if (in.a < 0 || in.a >= CP_BI_COUNT)
                vm_error(in.line, in.col, "id builtin bytecode tidak valid");
            stack_push(f, value_builtin(in.a));
            break;
        case OP_DUP:
            if (f->sp <= 0)
                vm_error(in.line, in.col, "bytecode VM stack underflow");
            stack_push(f, value_copy(f->stack[f->sp - 1]));
            break;
        default: break;
    }
}

/* ---------- helper opcode (frame C kecil untuk rekursi mendalam) ---------- */

static void vm_op_binary(VmFrame *f, Instr in) {
    Value r = stack_pop(f);
    Value l = stack_pop(f);
    cp_cleanup_push(vm_cleanup_value_free, &l);
    cp_cleanup_push(vm_cleanup_value_free, &r);
    Value out = cp_binary_apply((TokenType)token_for_vmop((VmOp)in.op),
                                l, r, in.line, in.col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    stack_push(f, out);
}

static void vm_op_neg(Vm *vm, VmFrame *f, Instr in) {
    Value v = stack_pop(f);
    cp_cleanup_push(vm_cleanup_value_free, &v);
    cp_error_pos_set(in.line, vm_last_col_for(vm, in.line));
    if (v.type == VAL_FLOAT) {
        v.fval = -v.fval;
        Value out = v;
        v = value_nil();
        cp_cleanup_pop(1);
        stack_push(f, out);
    } else if (v.type == VAL_NUMBER) {
        if (v.ival == INT64_MIN) {
            cp_report("Error line %d: integer overflow\n", in.line);
            cp_abort();
        }
        v.ival = -v.ival;
        Value out = v;
        v = value_nil();
        cp_cleanup_pop(1);
        stack_push(f, out);
    } else {
        cp_report("Error line %d: unary '-' requires a number, got %s\n",
                  in.line, cp_value_type_name(v));
        cp_abort();
    }
}

static void vm_op_make_closure(Vm *vm, VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    if (in.a < 0 || in.a >= vm->program->count)
        vm_error(in.line, in.col, "proto bytecode di luar batas");
    Proto *child = vm->program->protos[in.a];
    VmClosure *cl = closure_new(vm->program, child,
                                f->closure ? f->closure->globals : vm->globals);
    Value clv = value_nil();
    clv.type = VAL_VM_FUNC;
    clv.vmfn = cl;
    cp_cleanup_push(vm_cleanup_value_free, &clv);
    for (int i = 0; i < child->upvalue_count; i++) {
        UpvalueDesc desc = child->upvalues[i];
        if (desc.is_local) {
            if (desc.index < 0 || desc.index >= proto->max_slots)
                vm_error(in.line, in.col,
                         "upvalue lokal bytecode di luar batas");
            VmUpvalue *up = frame_find_open(f, desc.index);
            if (up) {
                upvalue_retain(up);
            } else {
                up = upvalue_new(&f->slots[desc.index],
                                 &f->initialized[desc.index]);
                frame_add_open(f, up);
            }
            cl->upvalues[i] = up;
        } else {
            if (!f->closure || desc.index < 0 ||
                desc.index >= f->closure->proto->upvalue_count)
                vm_error(in.line, in.col,
                         "upvalue parent bytecode di luar batas");
            VmUpvalue *up = f->closure->upvalues[desc.index];
            if (!up)
                vm_error(in.line, in.col, "upvalue parent bytecode kosong");
            upvalue_retain(up);
            cl->upvalues[i] = up;
        }
    }
    cp_cleanup_pop(0);
    stack_push(f, clv);
}

static void vm_op_array_or_tuple(VmFrame *f, Instr in) {
    int count = in.a;
    if (count < 0 || count > f->sp)
        vm_error(in.line, in.col, "jumlah elemen array bytecode tidak valid");
    Value arr = value_collection(in.op == OP_ARRAY ? VAL_ARRAY : VAL_TUPLE);
    cp_cleanup_push(vm_cleanup_value_free, &arr);
    int start = f->sp - count;
    for (int i = 0; i < count; i++) {
        Value item = f->stack[start + i];
        f->stack[start + i] = value_nil();
        value_array_push(&arr, item);
    }
    f->sp = start;
    cp_cleanup_pop(0);
    stack_push(f, arr);
}

static void vm_op_dict(VmFrame *f, Instr in) {
    int pairs = in.a;
    int count = pairs * 2;
    if (pairs < 0 || count > f->sp)
        vm_error(in.line, in.col, "jumlah pasangan dictionary bytecode tidak valid");
    Value d = value_collection(VAL_DICT);
    cp_cleanup_push(vm_cleanup_value_free, &d);
    int start = f->sp - count;
    for (int i = 0; i < pairs; i++) {
        int ki = start + i * 2;
        int vi = ki + 1;
        Value k = f->stack[ki];
        if (k.type != VAL_STRING && k.type != VAL_BYTES) {
            cp_error_pos_set(in.line, in.col);
            cp_report("Error line %d: dictionary keys must be strings or bytes\n",
                      in.line);
            cp_abort();
        }
        Value v = f->stack[vi];
        f->stack[vi] = value_nil();
        if (k.type == VAL_BYTES)
            value_dict_set_bytes(&d, k.sval ? k.sval : "", k.slen, v);
        else
            value_dict_set(&d, k.sval ? k.sval : "", k.slen, v);
        f->stack[ki] = value_nil();
        value_free(k);
    }
    f->sp = start;
    cp_cleanup_pop(0);
    stack_push(f, d);
}

static void vm_op_dict_key(Vm *vm, VmFrame *f, Instr in) {
    if (f->sp <= 0)
        vm_error(in.line, in.col, "bytecode VM stack underflow");
    Value k = f->stack[f->sp - 1];
    if (k.type != VAL_STRING && k.type != VAL_BYTES) {
        cp_error_pos_set(in.line, vm_last_col_for(vm, in.line));
        cp_report("Error line %d: dictionary keys must be strings or bytes\n",
                  in.line);
        cp_abort();
    }
}

static void vm_op_interp(VmFrame *f, Instr in) {
    int count = in.a;
    if (count < 0 || count > f->sp)
        vm_error(in.line, in.col, "jumlah bagian interpolasi tidak valid");
    int start = f->sp - count;
    int cap = 64, len = 0;
    char *buf = malloc((size_t)cap);
    if (!buf) vm_error(in.line, in.col, "out of memory in string interpolation");
    VmBufCleanup bc = { .buf = buf };
    cp_cleanup_push(vm_cleanup_buf, &bc);
    for (int i = 0; i < count; i++) {
        Value v = f->stack[start + i];
        f->stack[start + i] = value_nil();
        cp_cleanup_push(vm_cleanup_value_free, &v);
        int tlen = 0;
        char *txt = cp_value_to_text(v, &tlen);
        cp_cleanup_pop(1);
        while (len + tlen + 1 > cap) {
            cap *= 2;
            char *nb = realloc(bc.buf, (size_t)cap);
            if (!nb) {
                free(txt);
                vm_error(in.line, in.col, "out of memory in string interpolation");
            }
            bc.buf = nb;
        }
        memcpy(bc.buf + len, txt, (size_t)tlen);
        len += tlen;
        free(txt);
    }
    bc.buf[len] = '\0';
    f->sp = start;
    Value out = value_string(bc.buf, len);
    free(bc.buf);
    bc.buf = NULL;
    cp_cleanup_pop(1);
    stack_push(f, out);
}

static void vm_op_get_index(VmFrame *f, Instr in) {
    Value key = stack_pop(f);
    Value obj = stack_pop(f);
    cp_cleanup_push(vm_cleanup_value_free, &obj);
    cp_cleanup_push(vm_cleanup_value_free, &key);
    Value out = cp_index_get(obj, key, in.line, in.col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    stack_push(f, out);
}

static void vm_op_set_index(VmFrame *f, Instr in) {
    Value rhs = stack_pop(f);
    Value key = stack_pop(f);
    Value obj = stack_pop(f);
    cp_cleanup_push(vm_cleanup_value_free, &obj);
    cp_cleanup_push(vm_cleanup_value_free, &key);
    cp_cleanup_push(vm_cleanup_value_free, &rhs);
    cp_index_set(obj, key, rhs, in.line, in.col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
}

static void vm_op_compound_get(VmFrame *f, Instr in) {
    if (f->sp < 2)
        vm_error(in.line, in.col, "bytecode VM stack underflow");
    Value obj = f->stack[f->sp - 2];
    Value key = f->stack[f->sp - 1];
    cp_error_pos_set(in.line, in.col);
    Value out = cp_compound_get(obj, key, in.line, in.col);
    stack_push(f, out);
}

static void vm_op_compound_set(VmFrame *f, Instr in) {
    if (f->sp < 3)
        vm_error(in.line, in.col, "bytecode VM stack underflow");
    Value rhs = stack_pop(f);
    Value key = stack_pop(f);
    Value obj = stack_pop(f);
    cp_cleanup_push(vm_cleanup_value_free, &obj);
    cp_cleanup_push(vm_cleanup_value_free, &key);
    cp_cleanup_push(vm_cleanup_value_free, &rhs);
    cp_error_pos_set(in.line, in.col);
    cp_compound_set(obj, key, rhs, in.line, in.col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
}

static void vm_op_compound_index(VmFrame *f, Instr in) {
    Value rhs = stack_pop(f);
    Value key = stack_pop(f);
    Value obj = stack_pop(f);
    cp_cleanup_push(vm_cleanup_value_free, &obj);
    cp_cleanup_push(vm_cleanup_value_free, &key);
    cp_cleanup_push(vm_cleanup_value_free, &rhs);
    cp_error_pos_set(in.line, in.col);
    Value cur = cp_compound_get(obj, key, in.line, in.col);
    cp_cleanup_push(vm_cleanup_value_free, &cur);
    Value out = cp_binary_apply((TokenType)in.a, cur, rhs, in.line, in.col);
    cp_cleanup_pop(1);
    cp_cleanup_push(vm_cleanup_value_free, &out);
    cp_compound_set(obj, key, out, in.line, in.col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
}

static void vm_op_get_member(VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    const Value *name = proto_const(proto, in.a, in.line, in.col);
    Value obj = stack_pop(f);
    cp_cleanup_push(vm_cleanup_value_free, &obj);
    Value out = cp_member_get(obj, name->sval ? name->sval : "",
                              name->slen, in.line, in.col);
    cp_cleanup_pop(1);
    stack_push(f, out);
}

static void vm_op_set_member(VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    const Value *name = proto_const(proto, in.a, in.line, in.col);
    Value rhs = stack_pop(f);
    Value obj = stack_pop(f);
    cp_cleanup_push(vm_cleanup_value_free, &obj);
    cp_cleanup_push(vm_cleanup_value_free, &rhs);
    cp_member_set(obj, name->sval ? name->sval : "",
                  name->slen, rhs, in.line, in.col);
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
}

static void vm_op_runtime_error(Vm *vm, Instr in) {
    int msg_line = in.b;
    if (in.a == 1) {
        /* break/continue: AST menyetel posisi node break sebelum error. */
        vm->last_line = in.line;
        vm->last_col = in.col;
    }
    cp_error_pos_set(msg_line, vm_last_col_for(vm, msg_line));
    if (in.a == 0)
        cp_report("Error line %d: return outside function\n", msg_line);
    else
        cp_report("Error line %d: break/continue outside while\n", msg_line);
    cp_abort();
}

static void vm_op_iter_init(Vm *vm, VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    if (in.a < 0 || in.a >= proto->max_slots ||
        in.b < 0 || in.b >= proto->max_slots ||
        in.c < 0 || in.c >= proto->max_slots)
        vm_error(in.line, in.col, "slot iterasi bytecode di luar batas");
    Value iter = stack_pop(f);
    cp_cleanup_push(vm_cleanup_value_free, &iter);
    Value stored = value_nil();
    cp_cleanup_push(vm_cleanup_value_free, &stored);
    int64_t count = -1;
    if (iter.type == VAL_DICT) {
        int n = value_collection_length(iter);
        stored = value_collection(VAL_ARRAY);
        for (int i = 0; i < n; i++) {
            const char *k = value_collection_key(iter, i);
            int kl = value_collection_key_length(iter, i);
            Value kv = value_collection_key_is_bytes(iter, i)
                ? value_bytes(k ? k : "", kl)
                : value_string(k ? k : "", kl);
            value_array_push(&stored, kv);
        }
        count = n;
    } else if (iter.type == VAL_SET) {
        int n = value_collection_length(iter);
        stored = value_collection(VAL_ARRAY);
        for (int i = 0; i < n; i++) {
            Value *item = value_collection_at(iter, i);
            value_array_push(&stored,
                             item ? value_copy(*item) : value_nil());
        }
        count = n;
    } else if (iter.type == VAL_ARRAY || iter.type == VAL_TUPLE) {
        count = value_collection_length(iter);
        stored = iter;
        iter = value_nil();
    } else if (iter.type == VAL_STRING || iter.type == VAL_BYTES) {
        count = iter.slen;
        stored = iter;
        iter = value_nil();
    } else if (iter.type == VAL_RANGE) {
        stored = iter;
        iter = value_nil();
        count = -1;
    } else {
        cp_error_pos_set(in.line, vm_last_col_for(vm, in.line));
        cp_report("Error line %d: for-in requires an array, dictionary, or string "
                  "(or bytes, tuple, set, range), got %s\n",
                  in.line, cp_value_type_name(iter));
        cp_abort();
    }
    value_free(f->slots[in.a]);
    value_free(f->slots[in.b]);
    value_free(f->slots[in.c]);
    f->slots[in.a] = stored;
    stored = value_nil();
    f->slots[in.b] = value_number(0);
    f->slots[in.c] = value_number(count);
    f->initialized[in.a] = 1;
    f->initialized[in.b] = 1;
    f->initialized[in.c] = 1;
    cp_cleanup_pop(1);
    cp_cleanup_pop(1);
}

static void vm_op_iter_next(VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    if (in.a < 0 || in.a >= proto->max_slots ||
        in.b < 0 || in.b >= proto->max_slots ||
        in.c < 0 || in.c >= proto->max_slots ||
        in.d < 0 || in.d >= proto->max_slots)
        vm_error(in.line, in.col, "slot iterasi bytecode di luar batas");
    Value *iter = &f->slots[in.a];
    Value *idxv = &f->slots[in.b];
    Value *countv = &f->slots[in.d];
    if (idxv->type != VAL_NUMBER)
        vm_error(in.line, in.col, "indeks iterasi bytecode rusak");
    int64_t idx = idxv->ival;
    if (countv->type == VAL_NUMBER && countv->ival >= 0 &&
        idx >= countv->ival) {
        stack_push(f, value_bool(0));
        return;
    }
    Value item = value_nil();
    if (!vm_iter_next(*iter, idx, &item, in.line, in.col)) {
        stack_push(f, value_bool(0));
        return;
    }
    frame_close_slot(f, in.c);
    value_free(f->slots[in.c]);
    f->slots[in.c] = item;
    f->initialized[in.c] = 1;
    value_free(*idxv);
    *idxv = value_number(idx + 1);
    stack_push(f, value_bool(1));
}

/* ---------- eksekusi ---------- */

/* Apakah instruksi ini mewakili node/operasi AST yang memperbarui g_err_pos
 * (posisi node terakhir yang dievaluasi). Instruksi sintetis/control-flow dan
 * node yang posisinya ditentukan anak terakhir tidak boleh menimpanya. */
static int vm_op_updates_last(VmOp op, Instr in) {
    switch (op) {
        case OP_POP:
        case OP_DUP:
        case OP_JUMP:
        case OP_JUMP_IF_FALSE:
        case OP_JUMP_IF_TRUE:
        case OP_RETURN:
        case OP_CLOSE:
        case OP_CLEAR:
        case OP_PROVIDED:
        case OP_CALL:
        case OP_CALL_KW:
        case OP_CALL_METHOD:
        case OP_SET_LOCAL:
        case OP_SET_UPVALUE:
        case OP_SET_GLOBAL:
        case OP_DEFINE_GLOBAL:
        case OP_ITER_INIT:
        case OP_ITER_NEXT:
        case OP_DICT_KEY:
        case OP_NEG:
        case OP_NOT:
        case OP_COMPOUND_GET:
        case OP_COMPOUND_SET:
        case OP_RUNTIME_ERROR:
            return 0;
        case OP_ARRAY:
        case OP_TUPLE:
        case OP_DICT:
        case OP_INTERP:
            return in.a == 0;
        default:
            return 1;
    }
}

static void vm_exec(Vm *vm, Value *result_out) {
    while (vm->frame_count > 0) {
        VmFrame *f = vm->frames[vm->frame_count - 1];
        Proto *proto = f->proto;
        if (f->ip < 0 || f->ip >= proto->code_len)
            vm_error(0, 0, "bytecode VM kehabisan instruksi");
        Instr in = proto->code[f->ip++];
        VmOp op = (VmOp)in.op;

        switch (op) {
            case OP_NIL:
            case OP_TRUE:
            case OP_FALSE:
            case OP_CONST:
            case OP_PROVIDED:
                vm_op_push_kind(f, in);
                break;
            case OP_POP:
                vm_op_pop(f);
                break;
            case OP_DUP:
            case OP_GET_LOCAL:
            case OP_GET_UPVALUE:
            case OP_UPVALUE_READY:
            case OP_GET_BUILTIN:
                vm_op_push_from_slot(f, in);
                break;
            case OP_SET_LOCAL:
                vm_op_set_local(f, in);
                break;
            case OP_SET_UPVALUE:
                vm_op_set_upvalue(f, in);
                break;
            case OP_GET_GLOBAL:
                vm_op_get_global(vm, f, in, 0);
                break;
            case OP_GET_COMPOUND_GLOBAL:
                vm_op_get_global(vm, f, in, 1);
                break;
            case OP_SET_GLOBAL:
                vm_op_set_global(vm, f, in);
                break;
            case OP_DEFINE_GLOBAL:
                vm_op_define_global(vm, f, in);
                break;
            case OP_MAKE_CLOSURE:
                vm_op_make_closure(vm, f, in);
                break;
            case OP_CLOSE:
                if (in.a < 0 || in.a >= proto->max_slots)
                    vm_error(in.line, in.col, "slot lokal bytecode di luar batas");
                frame_close_slot(f, in.a);
                break;
            case OP_CLEAR:
                if (in.a < 0 || in.a >= proto->max_slots)
                    vm_error(in.line, in.col, "slot lokal bytecode di luar batas");
                frame_close_slot(f, in.a);
                value_free(f->slots[in.a]);
                f->slots[in.a] = value_nil();
                f->initialized[in.a] = 0;
                break;
            case OP_ADD:
            case OP_SUB:
            case OP_MUL:
            case OP_DIV:
            case OP_MOD:
            case OP_EQ:
            case OP_NEQ:
            case OP_LT:
            case OP_LE:
            case OP_GT:
            case OP_GE:
            case OP_IN:
                vm_op_binary(f, in);
                break;
            case OP_NEG:
                vm_op_neg(vm, f, in);
                break;
            case OP_NOT:
                vm_op_not(f);
                break;
            case OP_JUMP:
                f->ip = in.a;
                break;
            case OP_JUMP_IF_FALSE:
                vm_op_jump_if(f, in, 0);
                break;
            case OP_JUMP_IF_TRUE:
                vm_op_jump_if(f, in, 1);
                break;
            case OP_CALL:
            case OP_CALL_KW:
            case OP_CALL_METHOD:
                vm_handle_call(vm, f, in);
                break;
            case OP_ARRAY:
            case OP_TUPLE:
                vm_op_array_or_tuple(f, in);
                break;
            case OP_DICT:
                vm_op_dict(f, in);
                break;
            case OP_DICT_KEY:
                vm_op_dict_key(vm, f, in);
                break;
            case OP_INTERP:
                vm_op_interp(f, in);
                break;
            case OP_GET_INDEX:
                vm_op_get_index(f, in);
                break;
            case OP_SET_INDEX:
                vm_op_set_index(f, in);
                break;
            case OP_COMPOUND_GET:
                vm_op_compound_get(f, in);
                break;
            case OP_COMPOUND_SET:
                vm_op_compound_set(f, in);
                break;
            case OP_COMPOUND_INDEX:
                vm_op_compound_index(f, in);
                break;
            case OP_GET_MEMBER:
                vm_op_get_member(f, in);
                break;
            case OP_SET_MEMBER:
                vm_op_set_member(f, in);
                break;
            case OP_RETURN:
                if (vm_op_return(vm, f, result_out)) return;
                break;
            case OP_ITER_INIT:
                vm_op_iter_init(vm, f, in);
                break;
            case OP_ITER_NEXT:
                vm_op_iter_next(f, in);
                break;
            case OP_RUNTIME_ERROR:
                vm_op_runtime_error(vm, in);
                break;
            default:
                vm_error(in.line, in.col, "opcode bytecode tidak dikenal (%d)",
                         (int)in.op);
        }
        if (vm_op_updates_last(op, in) && in.line > 0) {
            vm->last_line = in.line;
            vm->last_col = in.col;
        }
        if (vm->frame_count > 0)
            cp_co_checkpoint();
    }
}

static void vm_init(Vm *vm, Program *program, Env *globals) {
    memset(vm, 0, sizeof *vm);
    vm->program = program;
    vm->globals = globals;
}

Value vm_run_program(Program *program, Env *globals) {
    if (!program || program->count == 0) {
        vm_error(0, 0, "program bytecode kosong");
    }
    Vm vm;
    vm_init(&vm, program, globals);
    cp_cleanup_push(vm_cleanup, &vm);
    eval_bind_file_constant(globals);

    Proto *root_proto = program->protos[0];
    VmClosure *root_cl = closure_new(program, root_proto, globals);
    VmFrame *root = frame_new(root_proto, root_cl, 0);
    closure_release(root_cl);    /* referensi frame sudah memegang closure */
    vm_add_frame(&vm, root);

    Value result = value_nil();
    vm_exec(&vm, &result);
    cp_cleanup_pop(1);
    return result;
}

Value vm_call_function(Value fn_value, Value *args, const char *const *names,
                       const int *lens, int nargs, int line, int col) {
    if (fn_value.type != VAL_VM_FUNC || !fn_value.vmfn) {
        cp_error_pos_set(line, col);
        cp_report("Error line %d: not a function, cannot be called (got %s)\n",
                  line, cp_value_type_name(fn_value));
        cp_abort();
    }
    VmClosure *cl = (VmClosure *)fn_value.vmfn;
    Vm vm;
    vm_init(&vm, cl->program, cl->globals);
    cp_cleanup_push(vm_cleanup, &vm);
    vm_start_closure(&vm, cl, args, names, lens, nargs, line, col);
    Value result = value_nil();
    vm_exec(&vm, &result);
    cp_cleanup_pop(1);
    return result;
}

void vm_program_cleanup(Program *program) {
    if (!program || !program->vm_alloc) return;

    /* Semua closure yang tersisa di daftar adalah siklus yang tidak lagi
     * dijangkau Env/frame. Pin refcount mereka, lepas seluruh upvalue
     * (termasuk nilai closed yang menunjuk balik ke closure), lalu bebaskan
     * struct-nya langsung. Ini memutus siklus closure/upvalue seperti
     * `let f = fn() { ... f ... }` tanpa mengubah semantik referensi. */
    int count = 0, cap = 0;
    VmClosure **items = NULL;
    for (VmClosure *cl = (VmClosure *)program->vm_alloc; cl; cl = cl->next) {
        if (count >= cap) {
            int next = cap ? cap * 2 : 8;
            VmClosure **grown = realloc(items,
                                        sizeof(VmClosure *) * (size_t)next);
            if (!grown) {
                free(items);
                cp_report("Error: out of memory cleaning bytecode closures\n");
                cp_abort();
            }
            items = grown;
            cap = next;
        }
        items[count++] = cl;
    }
    program->vm_alloc = NULL;
    for (int i = 0; i < count; i++) {
        items[i]->program = NULL;
        items[i]->prev = NULL;
        items[i]->next = NULL;
        items[i]->refs++;            /* pin agar tidak bebas saat upvalue dilepas */
    }
    for (int i = 0; i < count; i++) {
        VmClosure *cl = items[i];
        if (cl->upvalues) {
            for (int k = 0; k < cl->proto->upvalue_count; k++)
                upvalue_release(cl->upvalues[k]);
            free(cl->upvalues);
            cl->upvalues = NULL;
        }
    }
    for (int i = 0; i < count; i++)
        free(items[i]);
    free(items);
}
