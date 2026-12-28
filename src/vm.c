#include "vm.h"
#include "compiler.h"
#include "error.h"
#include "coroutine.h"
#include "eval.h"
#include "object.h"
#include "module.h"
#include <inttypes.h>
#include <limits.h>
#include <setjmp.h>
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
    Env *env;            /* scope dinamis (import) */
    int env_owned;
    Value *slots;
    unsigned char *provided;
    unsigned char *initialized;
    int ip;
    int depth_entered;
    int handler_base;
    /* Konteks method sementara untuk super.member. */
    ClassObj *method_owner;
    Value method_self;

    Value *stack;
    int sp;
    int stack_cap;

    VmUpvalue **open;
    int open_count;
    int open_cap;
} VmFrame;

typedef enum {
    COMP_NONE = 0,
    COMP_NORMAL,
    COMP_ERROR,
    COMP_EXIT,
    COMP_RETURN,
    COMP_BREAK
} VmCompKind;

typedef enum {
    VH_TRY = 0,
    VH_TRY_CATCH,
    VH_TRY_FINALLY,
    VH_WITH_BODY,
    VH_WITH_EXIT
} VmHandlerState;

typedef struct {
    VmHandlerState state;
    VmFrame *frame;
    int sp;
    int slot_mark;
    int eval_depth;
    int catch_ip;
    int finally_ip;
    int after_ip;
    int cleanup_ip;
    int exit_slot;
    VmCompKind comp;
    Value comp_value;
    char *comp_msg;
    int comp_target_ip;
    int comp_target_depth;
    int comp_msg_line;
    int comp_invalid;
    int comp_err_line;
    int comp_err_col;
} VmHandler;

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
    jmp_buf jmp;
    VmHandler *handlers;
    int handler_count;
    int handler_cap;
    /* Indeks handler error-catching yang terdaftar di tumpukan cp_try. */
    int *try_marks;
    int try_mark_count;
    int try_mark_cap;
    /* Rethrow ditunda sampai setjmp kembali terpasang di vm_exec. */
    char *rethrow_msg;
    int rethrow_mode;   /* 0 tidak ada, 1 error, 2 exit */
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

static Value vm_make_bound_method(Value fn, Value self, ClassObj *owner,
                                  int is_unbound, const char *name,
                                  int name_len) {
    BoundMethod *bm = cp_bound_method_new(fn, self, owner, is_unbound,
                                          name, name_len);
    Value out = value_bound_method(bm);
    cp_bound_method_release(bm);
    return out;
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
    f->method_self = value_nil();
    closure_retain(closure);
    f->depth_entered = owns_depth;
    if (proto->is_script) {
        f->env = closure->globals;
        f->env_owned = 0;
    } else {
        f->env = env_new(closure->globals);
        f->env_owned = 1;
    }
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
    f->handler_base = vm->handler_count;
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
    if (f->env_owned && f->env) env_release(f->env);
    if (f->closure) closure_release(f->closure);
    if (f->method_owner) cp_class_release(f->method_owner);
    value_free(f->method_self);
    if (f->depth_entered) eval_depth_leave();
    free(f);
}

/* ---------- handler / exception runtime ---------- */

static void vm_handler_clear(VmHandler *h) {
    if (!h) return;
    value_free(h->comp_value);
    h->comp_value = value_nil();
    free(h->comp_msg);
    h->comp_msg = NULL;
}

static void vm_handlers_truncate(Vm *vm, int new_count) {
    if (new_count < 0) new_count = 0;
    while (vm->handler_count > new_count) {
        VmHandler *h = &vm->handlers[--vm->handler_count];
        vm_handler_clear(h);
    }
}

static void vm_cleanup(void *arg) {
    Vm *vm = (Vm *)arg;
    while (vm->handler_count > 0)
        vm_handler_clear(&vm->handlers[--vm->handler_count]);
    free(vm->handlers);
    vm->handlers = NULL;
    vm->handler_count = 0;
    vm->handler_cap = 0;
    free(vm->try_marks);
    vm->try_marks = NULL;
    vm->try_mark_count = 0;
    vm->try_mark_cap = 0;
    free(vm->rethrow_msg);
    vm->rethrow_msg = NULL;
    vm->rethrow_mode = 0;
    while (vm->frame_count > 0) {
        VmFrame *f = vm->frames[--vm->frame_count];
        frame_free(f);
    }
    free(vm->frames);
    vm->frames = NULL;
    vm->frame_cap = 0;
}

static int vm_handler_push(Vm *vm, VmHandler proto) {
    if (vm->handler_count >= vm->handler_cap) {
        int next = vm->handler_cap ? vm->handler_cap * 2 : 8;
        VmHandler *grown = realloc(vm->handlers,
                                   sizeof(VmHandler) * (size_t)next);
        if (!grown) {
            cp_report("Error: out of memory in bytecode VM handlers\n");
            cp_abort();
        }
        vm->handlers = grown;
        vm->handler_cap = next;
    }
    int index = vm->handler_count++;
    vm->handlers[index] = proto;
    return index;
}

static void vm_try_register(Vm *vm, int handler_index) {
    if (vm->try_mark_count >= vm->try_mark_cap) {
        int next = vm->try_mark_cap ? vm->try_mark_cap * 2 : 8;
        int *grown = realloc(vm->try_marks,
                             sizeof(int) * (size_t)next);
        if (!grown) {
            cp_report("Error: out of memory in bytecode VM try stack\n");
            cp_abort();
        }
        vm->try_marks = grown;
        vm->try_mark_cap = next;
    }
    cp_try_push(&vm->jmp);
    vm->try_marks[vm->try_mark_count++] = handler_index;
}

static void vm_try_unregister(Vm *vm, int handler_index) {
    if (vm->try_mark_count <= 0) return;
    if (vm->try_marks[vm->try_mark_count - 1] == handler_index) {
        vm->try_mark_count--;
        cp_try_pop();
        return;
    }
    /* Defensif: cari dari atas bila ada marker lain yang tidak seharusnya. */
    for (int i = vm->try_mark_count - 1; i >= 0; i--) {
        if (vm->try_marks[i] == handler_index) {
            for (int k = i; k + 1 < vm->try_mark_count; k++)
                vm->try_marks[k] = vm->try_marks[k + 1];
            vm->try_mark_count--;
            cp_try_pop();
            return;
        }
    }
}

static void vm_restore_handler_frame(Vm *vm, VmHandler *h) {
    VmFrame *target = h->frame;
    while (vm->frame_count > 0 && vm->frames[vm->frame_count - 1] != target) {
        VmFrame *f = vm->frames[--vm->frame_count];
        frame_free(f);
    }
    if (vm->frame_count <= 0) return;
    VmFrame *f = target;
    while (f->sp > h->sp) {
        Value v = stack_pop(f);
        value_free(v);
    }
    int count = f->proto->max_slots > 0 ? f->proto->max_slots : 1;
    int start = h->slot_mark;
    if (start < 0) start = 0;
    for (int s = start; s < count; s++) {
        frame_close_slot(f, s);
        value_free(f->slots[s]);
        f->slots[s] = value_nil();
        f->initialized[s] = 0;
    }
    eval_depth_set(h->eval_depth);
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

static int vm_names_has_kw(const char *const *names, int nargs) {
    if (!names) return 0;
    for (int i = 0; i < nargs; i++)
        if (names[i]) return 1;
    return 0;
}

static void vm_build_call_names(Proto *proto, int spec_idx, int argc,
                                int line, int col,
                                const char ***out_names, int **out_lens) {
    *out_names = NULL;
    *out_lens = NULL;
    if (spec_idx < 0) return;
    if (spec_idx >= proto->call_spec_count)
        vm_error(line, col, "call spec bytecode di luar batas");
    CallSpec *spec = &proto->call_specs[spec_idx];
    if (spec->arg_count != argc)
        vm_error(line, col, "call spec bytecode tidak sesuai");
    if (argc <= 0) return;
    const char **names = calloc((size_t)argc, sizeof(const char *));
    int *lens = calloc((size_t)argc, sizeof(int));
    if (!names || !lens) {
        free(names);
        free(lens);
        cp_report("Error: out of memory preparing bytecode call\n");
        cp_abort();
    }
    for (int i = 0; i < argc; i++) {
        int ci = spec->name_consts[i];
        if (ci >= 0) {
            const Value *nv = proto_const(proto, ci, line, col);
            names[i] = nv->sval ? nv->sval : "";
            lens[i] = nv->slen;
        }
    }
    *out_names = names;
    *out_lens = lens;
}

/* Validasi arity/kwargs closure sebelum argumen dievaluasi (paritas AST). */
static void vm_validate_closure_call(Proto *p, const char *const *names,
                                     const int *lens, int nargs,
                                     int line, int col) {
    cp_error_pos_set(line, col);
    int has_kw = vm_names_has_kw(names, nargs);
    if (!has_kw) {
        if (nargs < p->required_params || nargs > p->param_count)
            vm_arity_error(p, nargs, line);
        return;
    }
    int nparams = p->param_count;
    int npos = 0;
    while (npos < nargs && !(names && names[npos])) npos++;
    if (npos > nparams) {
        cp_report("Error line %d: function expects at most %d argument(s), got %d positional\n",
                  line, nparams, npos);
        cp_abort();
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
        int dup = idx < npos;
        for (int j = npos; j < i && !dup; j++) {
            if (!(names && names[j])) continue;
            const char *jm = names[j];
            int jl = lens ? lens[j] : (int)strlen(jm);
            if (vm_param_index(p, jm, jl) == idx) dup = 1;
        }
        if (dup) {
            cp_report("Error line %d: function got multiple values for argument '%.*s'\n",
                      line, nl, nm);
            cp_abort();
        }
    }
    for (int i = 0; i < p->required_params; i++) {
        int provided = i < npos;
        for (int j = npos; j < nargs && !provided; j++) {
            if (!(names && names[j])) continue;
            const char *nm = names[j];
            int nl = lens ? lens[j] : (int)strlen(nm);
            if (vm_param_index(p, nm, nl) == i) provided = 1;
        }
        if (!provided) {
            const char *pn = p->param_names ? p->param_names[i] : "";
            int pl = p->param_name_lens ? p->param_name_lens[i] : 0;
            cp_report("Error line %d: function missing required argument '%.*s'\n",
                      line, pl, pn);
            cp_abort();
        }
    }
}

static void vm_precheck_bound(Value bm_value, const char *const *names,
                              const int *lens, int nargs,
                              int line, int col) {
    cp_error_pos_set(line, col);
    if (!bm_value.bound) {
        cp_report("Error line %d: invalid bound method\n", line);
        cp_abort();
    }
    BoundMethod *bm = bm_value.bound;
    int prepend = bm->is_unbound ? 0 : 1;
    int total = nargs + prepend;
    const char **eff_names = NULL;
    int *eff_lens = NULL;
    if (prepend && names && vm_names_has_kw(names, nargs)) {
        eff_names = calloc((size_t)total, sizeof(const char *));
        eff_lens = calloc((size_t)total, sizeof(int));
        if (!eff_names || !eff_lens) {
            free(eff_names); free(eff_lens);
            cp_report("Error line %d: out of memory validating method call\n", line);
            cp_abort();
        }
        eff_names[0] = NULL;
        eff_lens[0] = 0;
        for (int i = 0; i < nargs; i++) {
            eff_names[i + 1] = names[i];
            eff_lens[i + 1] = lens ? lens[i] : (names[i] ? (int)strlen(names[i]) : 0);
        }
    } else if (!prepend && names && vm_names_has_kw(names, nargs)) {
        eff_names = (const char **)names;
        eff_lens = (int *)lens;
    }
    Value target = bm->fn;
    if (target.type == VAL_VM_FUNC && target.vmfn) {
        VmClosure *cl = (VmClosure *)target.vmfn;
        vm_validate_closure_call(cl->proto, eff_names, eff_lens, total, line, col);
    } else if (target.type == VAL_FUNC && target.fn) {
        cp_ast_validate_call(target, eff_names, eff_lens, total, line, col);
    } else {
        free(eff_names); free(eff_lens);
        cp_report("Error line %d: method target is not callable (got %s)\n",
                  line, cp_value_type_name(target));
        cp_abort();
    }
    if (prepend && eff_names) { free(eff_names); free(eff_lens); }
}

static void vm_precheck_callable(Value fn, const char *const *names,
                                 const int *lens, int nargs,
                                 int line, int col,
                                 const char *ident_name, int ident_len,
                                 int has_kw) {
    cp_error_pos_set(line, col);
    if (fn.type == VAL_VM_FUNC && fn.vmfn) {
        VmClosure *cl = (VmClosure *)fn.vmfn;
        vm_validate_closure_call(cl->proto, names, lens, nargs, line, col);
        return;
    }
    if (fn.type == VAL_BOUND_METHOD) {
        vm_precheck_bound(fn, names, lens, nargs, line, col);
        return;
    }
    if (fn.type == VAL_CLASS) {
        /* Validasi argumen konstruktor dilakukan saat class dipanggil
         * (setelah argumen dievaluasi), sama seperti AST. */
        return;
    }
    if (fn.type == VAL_BUILTIN) {
        if (has_kw) {
            if (ident_name)
                cp_report("Error line %d: builtin function '%.*s' does not accept keyword arguments\n",
                          line, ident_len, ident_name);
            else
                cp_report("Error line %d: builtin function does not accept keyword arguments\n",
                          line);
            cp_abort();
        }
        return;
    }
    if (fn.type == VAL_FUNC && fn.fn) {
        cp_ast_validate_call(fn, names, lens, nargs, line, col);
        return;
    }
    if (ident_name)
        cp_report("Error line %d: '%.*s' is not a function (got %s)\n",
                  line, ident_len, ident_name, cp_value_type_name(fn));
    else
        cp_report("Error line %d: not a function, cannot be called (got %s)\n",
                  line, cp_value_type_name(fn));
    cp_abort();
}

static void vm_frame_set_method_owner(VmFrame *callee, ClassObj *owner) {
    if (!owner) return;
    callee->method_owner = owner;
    cp_class_retain(owner);
    if (callee->proto && callee->proto->param_count > 0 && callee->slots)
        callee->method_self = value_copy(callee->slots[0]);
}

static void vm_start_closure_owner(Vm *vm, VmClosure *cl, Value *args,
                                   const char *const *names, const int *lens,
                                   int nargs, int line, int col,
                                   ClassObj *method_owner) {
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
        vm_frame_set_method_owner(callee, method_owner);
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
    vm_frame_set_method_owner(callee, method_owner);
}

static int vm_fn_is_async(Value fn) {
    if (fn.type == VAL_VM_FUNC && fn.vmfn)
        return ((VmClosure *)fn.vmfn)->proto->is_async;
    if (fn.type == VAL_FUNC && fn.fn)
        return fn.fn->is_async ? 1 : 0;
    if (fn.type == VAL_BOUND_METHOD && fn.bound)
        return vm_fn_is_async(fn.bound->fn);
    return 0;
}

static Value vm_spawn_task(Value fn, Value *args, const char *const *names,
                           const int *lens, int nargs, int line) {
    if (fn.type == VAL_BUILTIN) {
        cp_error_pos_set(line, 0);
        cp_report("Error line %d: spawn() cannot spawn a builtin function\n", line);
        cp_abort();
    }
    if (fn.type != VAL_FUNC && fn.type != VAL_VM_FUNC &&
        fn.type != VAL_BOUND_METHOD) {
        cp_error_pos_set(line, 0);
        cp_report("Error line %d: spawn() requires a function, got %s\n",
                  line, cp_value_type_name(fn));
        cp_abort();
    }

    Value *copy = nargs > 0 ? malloc(sizeof(Value) * (size_t)nargs) : NULL;
    const char **names_copy = NULL;
    int *lens_copy = NULL;
    if (nargs > 0 && !copy) {
        cp_error_pos_set(line, 0); cp_report("Error line %d: out of memory\n", line); cp_abort();
    }
    if (names) {
        names_copy = malloc(sizeof(char *) * (size_t)nargs);
        lens_copy = malloc(sizeof(int) * (size_t)nargs);
        if ((!names_copy || !lens_copy) && nargs > 0) {
            free(copy); free(names_copy); free(lens_copy);
            cp_error_pos_set(line, 0); cp_report("Error line %d: out of memory\n", line); cp_abort();
        }
        for (int i = 0; i < nargs; i++) {
            names_copy[i] = names[i];
            lens_copy[i] = lens ? lens[i] : (names[i] ? (int)strlen(names[i]) : 0);
        }
    }
    for (int i = 0; i < nargs; i++) copy[i] = value_copy(args[i]);

    Value fn_copy = value_copy(fn);
    int id = cp_co_spawn_ex(fn_copy, copy, nargs, names_copy, lens_copy);
    if (id < 0) {
        free(names_copy); free(lens_copy);
        cp_error_pos_set(line, 0);
        cp_report("Error line %d: could not create async task\n", line);
        cp_abort();
    }
    return value_task(id);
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

    if (fn.type == VAL_BUILTIN) {
        int id = (int)fn.ival;
        if (id == CP_BI_SPAWN) {
            if (has_kw) {
                cp_report("Error line %d: spawn() does not accept keyword arguments\n", line);
                cp_abort();
            }
            if (nargs < 1) {
                cp_report("Error line %d: spawn() requires a function\n", line);
                cp_abort();
            }
            *result = vm_spawn_task(args[0], nargs > 1 ? args + 1 : NULL,
                                    NULL, NULL, nargs - 1, line);
            vm->last_line = line;
            vm->last_col = col;
            *spawned = 0;
            return;
        }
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

    if (fn.type == VAL_CLASS) {
        *result = cp_construct_class(fn, args, names, lens, nargs,
                                     line, col);
        vm->last_line = line;
        vm->last_col = col;
        *spawned = 0;
        return;
    }

    if (vm_fn_is_async(fn)) {
        *result = vm_spawn_task(fn, args, names, lens, nargs, line);
        vm->last_line = line;
        vm->last_col = col;
        *spawned = 0;
        return;
    }

    if (fn.type == VAL_BOUND_METHOD) {
        *result = cp_invoke_bound_method(fn, args, names, lens, nargs,
                                         line, col);
        cp_error_pos_get(&vm->last_line, &vm->last_col);
        *spawned = 0;
        return;
    }

    if (fn.type == VAL_VM_FUNC && fn.vmfn) {
        vm_start_closure_owner(vm, (VmClosure *)fn.vmfn, args, names, lens,
                               nargs, line, col, NULL);
        *spawned = 1;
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

static void vm_op_call_prep(VmFrame *f, Instr in) {
    if (in.a < 0 || f->sp <= 0)
        vm_error(in.line, in.col, "panggilan bytecode tidak valid");
    Proto *proto = f->proto;
    const char *ident_name = NULL;
    int ident_len = 0;
    if (in.c >= 0) {
        const Value *cv = proto_const(proto, in.c, in.line, in.col);
        if (cv->type == VAL_STRING) {
            ident_name = cv->sval ? cv->sval : "";
            ident_len = cv->slen;
        }
    }
    const char **names = NULL;
    int *lens = NULL;
    vm_build_call_names(proto, in.b, in.a, in.line, in.col, &names, &lens);
    VmCallCleanup tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.names = names;
    tmp.lens = lens;
    cp_cleanup_push(vm_cleanup_call, &tmp);
    Value fn = f->stack[f->sp - 1];   /* pinjam; tetap di stack */
    int has_kw = vm_names_has_kw(names, in.a);
    vm_precheck_callable(fn, names, lens, in.a, in.line, in.col,
                         ident_name, ident_len, has_kw);
    cp_cleanup_pop(1);
}

static void vm_op_member_prep(VmFrame *f, Instr in) {
    if (in.a < 0 || f->sp <= 0)
        vm_error(in.line, in.col, "panggilan bytecode tidak valid");
    Proto *proto = f->proto;
    const Value *nv = proto_const(proto, in.b, in.line, in.col);
    const char *mname = nv->sval ? nv->sval : "";
    int mlen = nv->slen;
    const char **names = NULL;
    int *lens = NULL;
    vm_build_call_names(proto, in.c, in.a, in.line, in.col, &names, &lens);
    VmCallCleanup tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.names = names;
    tmp.lens = lens;
    cp_cleanup_push(vm_cleanup_call, &tmp);

    int has_kw = vm_names_has_kw(names, in.a);
    Value obj = f->stack[f->sp - 1];   /* pinjam */
    cp_error_pos_set(in.line, in.col);
    if (obj.type == VAL_SET) {
        cp_set_method_validate(mname, mlen, in.a, in.line, has_kw);
        Value taken = stack_pop(f);
        cp_cleanup_push(vm_cleanup_value_free, &taken);
        stack_push(f, value_bool(0));
        Value moved = taken;
        taken = value_nil();
        stack_push(f, moved);
        cp_cleanup_pop(0);
        cp_cleanup_pop(1);
        return;
    }
    if (obj.type == VAL_MODULE && obj.env && obj.env->native &&
        strcmp(obj.env->native, "response") != 0) {
        if (has_kw) {
            if (strncmp(obj.env->native, "mp_", 3) == 0)
                cp_report("Error line %d: native object method does not accept keyword arguments\n",
                          in.line);
            else
                cp_report("Error line %d: native function '%.*s.%.*s' does not accept keyword arguments\n",
                          in.line, (int)strlen(obj.env->native),
                          obj.env->native, mlen, mname);
            cp_abort();
        }
        Value taken = stack_pop(f);
        cp_cleanup_push(vm_cleanup_value_free, &taken);
        stack_push(f, value_bool(0));
        Value moved = taken;
        taken = value_nil();
        stack_push(f, moved);
        cp_cleanup_pop(0);
        cp_cleanup_pop(1);
        return;
    }
    Value fn = cp_member_get(obj, mname, mlen, in.line, in.col);
    cp_cleanup_push(vm_cleanup_value_free, &fn);
    cp_error_pos_set(in.line, in.col);
    vm_precheck_callable(fn, names, lens, in.a, in.line, in.col,
                         NULL, 0, has_kw);
    Value old = stack_pop(f);
    value_free(old);
    stack_push(f, value_bool(1));
    Value moved = fn;
    fn = value_nil();
    stack_push(f, moved);
    cp_cleanup_pop(0);
    cp_cleanup_pop(1);
}

static void vm_handle_call(Vm *vm, VmFrame *f, Instr in) {
    VmOp op = (VmOp)in.op;
    int argc = in.a;
    int needed = argc + (op == OP_CALL_METHOD ? 2 : 1);
    if (argc < 0 || f->sp < needed)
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
    Value meth_flag = value_nil();
    if (op == OP_CALL_METHOD) {
        if (f->sp <= 0)
            vm_error(in.line, in.col, "panggilan bytecode tidak valid");
        meth_flag = f->stack[--f->sp];
        f->stack[f->sp] = value_nil();
    }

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
    int prev_last_line = vm->last_line;
    int prev_last_col = vm->last_col;
    cp_error_pos_set(in.line, in.col);
    vm->last_line = in.line;
    vm->last_col = in.col;

    if (op == OP_CALL_METHOD) {
        Value obj = callee_or_obj;
        int resolved = meth_flag.type == VAL_BOOL && meth_flag.ival != 0;
        if (!resolved) {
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
                if (strncmp(obj.env->native, "mp_", 3) == 0) {
                    /* AST tidak menimpa posisi error sebelum panggilan objek
                     * native; pertahankan posisi node terakhir yang dievaluasi. */
                    vm->last_line = prev_last_line;
                    vm->last_col = prev_last_col;
                    cp_error_pos_set(prev_last_line, prev_last_col);
                }
                result = cp_call_native_value(obj, mname, mlen, args, argc,
                                              has_kw ? names : NULL,
                                              in.line, in.col);
                if (strncmp(obj.env->native, "mp_", 3) != 0) {
                    vm->last_line = in.line;
                    vm->last_col = in.col;
                }
            } else {
                vm_error(in.line, in.col,
                         "panggilan method bytecode tidak valid");
            }
        } else {
            vm_dispatch(vm, f, obj, args, names, lens, argc, in.line, in.col,
                        NULL, 0, &spawned, &result);
        }
    } else {
        vm_dispatch(vm, f, callee_or_obj, args, names, lens, argc,
                    in.line, in.col, ident_name, ident_len,
                    &spawned, &result);
    }

    value_free(meth_flag);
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

static Env *vm_frame_env(Vm *vm, VmFrame *f) {
    return f->env ? f->env : vm->globals;
}

static void vm_op_get_global(Vm *vm, VmFrame *f, Instr in, int compound) {
    Proto *proto = f->proto;
    const Value *name = proto_const(proto, in.a, in.line, in.col);
    const char *s = name->sval ? name->sval : "";
    Value *slot = env_get(vm_frame_env(vm, f), s, name->slen);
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
    Env *env = vm_frame_env(vm, f);
    if (!env_assign(env, s, name->slen, v)) {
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
    env_define(vm_frame_env(vm, f), s, name->slen, v);
}

static void vm_op_not(VmFrame *f, Instr in) {
    Value v = stack_pop(f);
    int truth = cp_value_truthy_ex(v, in.line, in.col);
    value_free(v);
    stack_push(f, value_bool(!truth));
}

static void vm_restore_signal_slots(VmFrame *f, VmHandler *h) {
    while (f->sp > h->sp) {
        Value v = stack_pop(f);
        value_free(v);
    }
    int count = f->proto->max_slots > 0 ? f->proto->max_slots : 1;
    int start = h->slot_mark;
    if (start < 0) start = 0;
    for (int s = start; s < count; s++) {
        frame_close_slot(f, s);
        value_free(f->slots[s]);
        f->slots[s] = value_nil();
        f->initialized[s] = 0;
    }
}

static char *vm_strdup(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s) + 1;
    char *out = malloc(n);
    if (!out) {
        cp_report("Error: out of memory in bytecode VM\n");
        cp_abort();
    }
    memcpy(out, s, n);
    return out;
}

static void vm_rethrow_message(Vm *vm, char *msg) {
    if (!msg) msg = vm_strdup("");
    if (strcmp(msg, "KeyboardInterrupt") == 0) cp_sigint_mark_exit();
    cp_error_pos_set(vm->last_line, vm->last_col);
    cp_report("%s", msg);
    free(msg);
    cp_abort();
}

static int vm_propagate_completion(Vm *vm, VmFrame *f, VmCompKind kind,
                                   Value value, int target_ip,
                                   int target_depth, int msg_line,
                                   int invalid, Value *result_out) {
    int base = f->handler_base;
    int target_h = kind == COMP_RETURN ? base : base + target_depth;
    if (target_h < base) target_h = base;
    while (vm->handler_count > target_h) {
        int idx = vm->handler_count - 1;
        VmHandler *h = &vm->handlers[idx];
        if (h->frame != f) break;
        if (h->state == VH_TRY || h->state == VH_TRY_CATCH) {
            vm_try_unregister(vm, idx);
            if (h->finally_ip >= 0) {
                vm_restore_signal_slots(f, h);
                vm_handler_clear(h);
                h->state = VH_TRY_FINALLY;
                h->comp = kind;
                h->comp_value = value;
                value = value_nil();
                h->comp_target_ip = target_ip;
                h->comp_target_depth = target_depth;
                h->comp_msg_line = msg_line;
                h->comp_invalid = invalid;
                f->ip = h->finally_ip;
                return 0;
            }
            vm_restore_signal_slots(f, h);
            vm_handler_clear(h);
            vm->handler_count--;
            continue;
        }
        if (h->state == VH_WITH_BODY) {
            vm_try_unregister(vm, idx);
            vm_restore_signal_slots(f, h);
            vm_handler_clear(h);
            h->state = VH_WITH_EXIT;
            h->comp = kind;
            h->comp_value = value;
            value = value_nil();
            h->comp_target_ip = target_ip;
            h->comp_target_depth = target_depth;
            h->comp_msg_line = msg_line;
            h->comp_invalid = invalid;
            f->ip = h->cleanup_ip;
            return 0;
        }
        /* Handler cleanup yang sedang berjalan tidak seharusnya dilintasi
         * sinyal; lepaskan secara defensif. */
        vm_handler_clear(h);
        vm->handler_count--;
    }

    if (kind == COMP_RETURN) {
        if (msg_line) {
            value_free(value);
            cp_error_pos_set(msg_line, vm_last_col_for(vm, msg_line));
            cp_report("Error line %d: return outside function\n", msg_line);
            cp_abort();
        }
        frame_free(f);
        vm->frame_count--;
        if (vm->frame_count == 0) {
            *result_out = value;
            return 1;
        }
        VmFrame *caller = vm->frames[vm->frame_count - 1];
        stack_push(caller, value);
        return 0;
    }

    value_free(value);
    if (invalid) {
        cp_error_pos_set(msg_line, vm_last_col_for(vm, msg_line));
        cp_report("Error line %d: break/continue outside while\n", msg_line);
        cp_abort();
    }
    f->ip = target_ip;
    return 0;
}

static int vm_op_return(Vm *vm, VmFrame *f, Instr in, Value *result_out) {
    Value ret = stack_pop(f);
    if (vm->handler_count > f->handler_base) {
        return vm_propagate_completion(vm, f, COMP_RETURN, ret, 0, 0,
                                       in.a, 0, result_out);
    }
    if (in.a) {
        value_free(ret);
        cp_error_pos_set(in.a, vm_last_col_for(vm, in.a));
        cp_report("Error line %d: return outside function\n", in.a);
        cp_abort();
    }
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

static void vm_defer_error(Vm *vm, const char *msg, int line, int col) {
    free(vm->rethrow_msg);
    vm->rethrow_msg = vm_strdup(msg);
    vm->rethrow_mode = 1;
    cp_error_pos_set(line, col);
}

static void vm_defer_exit(Vm *vm) {
    vm->rethrow_mode = 2;
}

/* Proses longjmp dari cp_abort ke handler VM teratas yang terdaftar. */
static void vm_process_exception(Vm *vm) {
    int err_line = 0, err_col = 0;
    cp_error_pos_get(&err_line, &err_col);
    if (vm->try_mark_count <= 0) {
        cp_report("Error: bytecode VM exception tanpa handler\n");
        cp_abort();
    }
    int target = vm->try_marks[--vm->try_mark_count];
    if (target < 0 || target >= vm->handler_count) {
        cp_report("Error: handler exception bytecode tidak valid\n");
        cp_abort();
    }
    vm_handlers_truncate(vm, target + 1);
    VmHandler *h = &vm->handlers[target];
    VmFrame *f = h->frame;
    vm_restore_handler_frame(vm, h);
    h = &vm->handlers[target];
    int exiting = cp_exit_pending();

    if (h->state == VH_TRY) {
        if (exiting) {
            if (h->finally_ip >= 0) {
                vm_handler_clear(h);
                h->state = VH_TRY_FINALLY;
                h->comp = COMP_EXIT;
                h->comp_err_line = err_line;
                h->comp_err_col = err_col;
                f->ip = h->finally_ip;
            } else {
                vm_handler_clear(h);
                if (vm->handler_count == target + 1) vm->handler_count--;
                vm_defer_exit(vm);
            }
            return;
        }
        char pending[1024];
        snprintf(pending, sizeof pending, "%s", cp_last_error());
        if (h->catch_ip >= 0) {
            int cip = h->catch_ip;
            int has_finally = h->finally_ip >= 0;
            vm_handler_clear(h);
            if (has_finally) {
                h->state = VH_TRY_CATCH;
                h->comp = COMP_NONE;
                vm_try_register(vm, target);
            } else if (vm->handler_count == target + 1) {
                vm->handler_count--;
            }
            stack_push(f, value_string(pending, (int)strlen(pending)));
            f->ip = cip;
            return;
        }
        if (h->finally_ip >= 0) {
            vm_handler_clear(h);
            h->state = VH_TRY_FINALLY;
            h->comp = COMP_ERROR;
            h->comp_msg = vm_strdup(pending);
            h->comp_err_line = err_line;
            h->comp_err_col = err_col;
            vm->last_line = err_line;
            vm->last_col = err_col;
            f->ip = h->finally_ip;
            return;
        }
        vm_handler_clear(h);
        if (vm->handler_count == target + 1) vm->handler_count--;
        vm_defer_error(vm, pending, err_line, err_col);
        return;
    }

    if (h->state == VH_TRY_CATCH) {
        if (exiting) {
            vm_handler_clear(h);
            h->state = VH_TRY_FINALLY;
            h->comp = COMP_EXIT;
            h->comp_err_line = err_line;
            h->comp_err_col = err_col;
            f->ip = h->finally_ip;
            return;
        }
        char pending[1024];
        snprintf(pending, sizeof pending, "%s", cp_last_error());
        vm_handler_clear(h);
        h->state = VH_TRY_FINALLY;
        h->comp = COMP_ERROR;
        h->comp_msg = vm_strdup(pending);
        h->comp_err_line = err_line;
        h->comp_err_col = err_col;
        vm->last_line = err_line;
        vm->last_col = err_col;
        f->ip = h->finally_ip;
        return;
    }

    if (h->state == VH_WITH_BODY) {
        vm_handler_clear(h);
        if (exiting) {
            h->comp = COMP_EXIT;
        } else {
            char pending[1024];
            snprintf(pending, sizeof pending, "%s", cp_last_error());
            h->comp = COMP_ERROR;
            h->comp_msg = vm_strdup(pending);
        }
        h->comp_err_line = err_line;
        h->comp_err_col = err_col;
        vm->last_line = err_line;
        vm->last_col = err_col;
        h->state = VH_WITH_EXIT;
        f->ip = h->cleanup_ip;
        return;
    }

    vm_handler_clear(h);
    if (vm->handler_count == target + 1) vm->handler_count--;
    if (exiting) {
        vm_defer_exit(vm);
        return;
    }
    char pending[1024];
    snprintf(pending, sizeof pending, "%s", cp_last_error());
    vm_defer_error(vm, pending, err_line, err_col);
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

static int vm_checked_add(int64_t a, int64_t b, int64_t *out) {
    __int128 r = (__int128)a + (__int128)b;
    if (r > INT64_MAX || r < INT64_MIN) return 0;
    *out = (int64_t)r;
    return 1;
}
static int vm_checked_sub(int64_t a, int64_t b, int64_t *out) {
    __int128 r = (__int128)a - (__int128)b;
    if (r > INT64_MAX || r < INT64_MIN) return 0;
    *out = (int64_t)r;
    return 1;
}
static int vm_checked_mul(int64_t a, int64_t b, int64_t *out) {
    __int128 r = (__int128)a * (__int128)b;
    if (r > INT64_MAX || r < INT64_MIN) return 0;
    *out = (int64_t)r;
    return 1;
}
static void vm_overflow_abort_line(int line) {
    cp_report("Error line %d: integer overflow\n", line);
    cp_abort();
}

static void vm_op_binary(VmFrame *f, Instr in) {
    Value r = stack_pop(f);
    Value l = stack_pop(f);

    /* fast path angka/bool umum: hindari overhead cleanup+dispatch umum */
    if ((l.type == VAL_NUMBER || l.type == VAL_FLOAT) &&
        (r.type == VAL_NUMBER || r.type == VAL_FLOAT)) {
        int both_int = (l.type == VAL_NUMBER && r.type == VAL_NUMBER);
        double lv = l.type == VAL_FLOAT ? l.fval : (double)l.ival;
        double rv = r.type == VAL_FLOAT ? r.fval : (double)r.ival;
        switch ((VmOp)in.op) {
            case OP_ADD:
                if (both_int) {
                    int64_t v;
                    if (!vm_checked_add(l.ival, r.ival, &v)) { cp_error_pos_set(in.line, in.col); vm_overflow_abort_line(in.line); }
                    stack_push(f, value_number(v));
                } else stack_push(f, value_float(lv + rv));
                return;
            case OP_SUB:
                if (both_int) {
                    int64_t v;
                    if (!vm_checked_sub(l.ival, r.ival, &v)) { cp_error_pos_set(in.line, in.col); vm_overflow_abort_line(in.line); }
                    stack_push(f, value_number(v));
                } else stack_push(f, value_float(lv - rv));
                return;
            case OP_MUL:
                if (both_int) {
                    int64_t v;
                    if (!vm_checked_mul(l.ival, r.ival, &v)) { cp_error_pos_set(in.line, in.col); vm_overflow_abort_line(in.line); }
                    stack_push(f, value_number(v));
                } else stack_push(f, value_float(lv * rv));
                return;
            case OP_DIV:
                if (rv == 0.0) { cp_error_pos_set(in.line, in.col); cp_report("Error line %d: division by zero\n", in.line); cp_abort(); }
                if (both_int) {
                    if (l.ival == INT64_MIN && r.ival == -1) { cp_error_pos_set(in.line, in.col); vm_overflow_abort_line(in.line); }
                    stack_push(f, value_number(l.ival / r.ival));
                } else stack_push(f, value_float(lv / rv));
                return;
            case OP_MOD:
                if (both_int) {
                    if (r.ival == 0) { cp_error_pos_set(in.line, in.col); cp_report("Error line %d: modulo by zero\n", in.line); cp_abort(); }
                    if (l.ival == INT64_MIN && r.ival == -1) { cp_error_pos_set(in.line, in.col); vm_overflow_abort_line(in.line); }
                    stack_push(f, value_number(l.ival % r.ival));
                    return;
                }
                break; /* float mod: jatuh ke jalur umum */
            case OP_LT:
                stack_push(f, value_bool(both_int ? (l.ival < r.ival) : (lv < rv)));
                return;
            case OP_LE:
                stack_push(f, value_bool(both_int ? (l.ival <= r.ival) : (lv <= rv)));
                return;
            case OP_GT:
                stack_push(f, value_bool(both_int ? (l.ival > r.ival) : (lv > rv)));
                return;
            case OP_GE:
                stack_push(f, value_bool(both_int ? (l.ival >= r.ival) : (lv >= rv)));
                return;
            case OP_EQ:
                stack_push(f, value_bool(both_int ? (l.ival == r.ival) : (lv == rv)));
                return;
            case OP_NEQ:
                stack_push(f, value_bool(both_int ? (l.ival != r.ival) : (lv != rv)));
                return;
            default:
                break;
        }
    }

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
    Program *prog = (f->closure && f->closure->program) ? f->closure->program : vm->program;
    if (in.a < 0 || in.a >= prog->count)
        vm_error(in.line, in.col, "proto bytecode di luar batas");
    Proto *child = prog->protos[in.a];
    VmClosure *cl = closure_new(prog, child,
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

static void vm_op_make_class(Vm *vm, VmFrame *f, Instr in) {
    (void)vm;
    Proto *proto = f->proto;
    int count = in.a;
    if (count < 0 || count > 100000)
        vm_error(in.line, in.col, "jumlah anggota class bytecode tidak valid");
    int total = 1 + 3 * count;
    if (f->sp < total)
        vm_error(in.line, in.col, "bytecode VM stack underflow");
    Value *items = calloc((size_t)total, sizeof(Value));
    if (!items) {
        cp_report("Error: out of memory in bytecode VM class\n");
        cp_abort();
    }
    for (int k = 0; k < total; k++) items[k] = stack_pop(f);
    VmCallCleanup cleanup;
    memset(&cleanup, 0, sizeof cleanup);
    cleanup.args = items;
    cleanup.argc = total;
    cp_cleanup_push(vm_cleanup_call, &cleanup);

    const Value *namev = proto_const(proto, in.b, in.line, in.col);
    if (namev->type != VAL_STRING) {
        cp_report("Error line %d: nama class bytecode tidak valid\n", in.line);
        cp_abort();
    }
    Value parent_val = items[total - 1];
    ClassObj *parent = NULL;
    if (parent_val.type == VAL_CLASS && parent_val.klass) {
        parent = parent_val.klass;
    } else if (parent_val.type != VAL_NIL) {
        cp_error_pos_set(in.line, in.col);
        cp_report("Error line %d: class '%.*s' can only extend another class, got %s\n",
                  in.line, namev->slen, namev->sval ? namev->sval : "",
                  cp_value_type_name(parent_val));
        cp_abort();
    }
    for (int i = 0; i < count; i++) {
        Value *mv = &items[total - 1 - (1 + 3 * i)];
        Value *kv = &items[total - 1 - (2 + 3 * i)];
        Value *fv = &items[total - 1 - (3 + 3 * i)];
        if (mv->type != VAL_STRING && mv->type != VAL_BYTES) {
            cp_error_pos_set(in.line, in.col);
            cp_report("Error line %d: nama anggota class bytecode tidak valid\n",
                      in.line);
            cp_abort();
        }
        if (kv->type != VAL_NUMBER || kv->ival < 0 || kv->ival > 3) {
            cp_error_pos_set(in.line, in.col);
            cp_report("Error line %d: jenis anggota class bytecode tidak valid\n",
                      in.line);
            cp_abort();
        }
        if (kv->ival <= 1 &&
            fv->type != VAL_FUNC && fv->type != VAL_VM_FUNC) {
            cp_error_pos_set(in.line, in.col);
            cp_report("Error line %d: method class bytecode bukan fungsi\n",
                      in.line);
            cp_abort();
        }
    }
    ClassObj *klass = cp_class_new(namev->sval ? namev->sval : "",
                                   namev->slen, parent);
    for (int i = 0; i < count; i++) {
        Value *mv = &items[total - 1 - (1 + 3 * i)];
        Value *kv = &items[total - 1 - (2 + 3 * i)];
        Value *fv = &items[total - 1 - (3 + 3 * i)];
        if (kv->ival <= 1) {
            cp_class_add_method(klass, mv->sval ? mv->sval : "", mv->slen,
                                *fv, kv->ival == 1);
        } else {
            int is_field = kv->ival == 2 && fv->type != VAL_PROPERTY;
            cp_class_add_attr(klass, mv->sval ? mv->sval : "", mv->slen,
                              *fv, is_field);
        }
        *fv = value_nil();
    }
    Value cls_value = value_class(klass);
    cp_class_release(klass);
    cp_cleanup_pop(1);
    stack_push(f, cls_value);
}
static void vm_op_super_member(VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    const Value *name = proto_const(proto, in.a, in.line, in.col);
    if (!f->method_owner) {
        cp_error_pos_set(in.line, in.col);
        cp_report("Error line %d: super can only be used inside a class method\n",
                  in.line);
        cp_abort();
    }
    Value out = cp_super_member(f->method_owner, f->method_self,
                                name->sval ? name->sval : "", name->slen,
                                in.line, in.col);
    stack_push(f, out);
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
        char *txt = cp_value_to_text_ex(v, in.line, in.col, &tlen);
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
    if (in.d == 1 && (obj.type == VAL_INSTANCE || obj.type == VAL_CLASS) &&
        (key.type == VAL_STRING || key.type == VAL_BYTES)) {
        Value out = cp_member_get(obj, key.sval ? key.sval : "", key.slen,
                                  in.line, in.col);
        stack_push(f, out);
        return;
    }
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
    if (in.d == 1 && (obj.type == VAL_INSTANCE || obj.type == VAL_CLASS) &&
        (key.type == VAL_STRING || key.type == VAL_BYTES)) {
        cp_member_set(obj, key.sval ? key.sval : "", key.slen, rhs,
                      in.line, in.col);
    } else {
        cp_compound_set(obj, key, rhs, in.line, in.col);
    }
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
    if (iter.type == VAL_INSTANCE) {
        Value hooked = value_nil();
        if (cp_value_iter_hook(iter, &hooked, in.line, in.col)) {
            value_free(iter);
            iter = hooked;
        }
    }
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

/* ---------- opcode try/with/unwind ---------- */

static void vm_op_try_begin(Vm *vm, VmFrame *f, Instr in) {
    VmHandler h;
    memset(&h, 0, sizeof h);
    h.state = VH_TRY;
    h.frame = f;
    h.sp = f->sp;
    h.slot_mark = in.d;
    h.eval_depth = eval_depth_get();
    h.catch_ip = in.a;
    h.finally_ip = in.b;
    h.after_ip = in.c;
    h.exit_slot = -1;
    h.comp = COMP_NONE;
    h.comp_value = value_nil();
    int idx = vm_handler_push(vm, h);
    vm_try_register(vm, idx);
}

static void vm_op_try_finish(Vm *vm, VmFrame *f, Instr in) {
    (void)in;
    if (vm->handler_count <= 0)
        vm_error(f->proto->code[0].line, f->proto->code[0].col,
                 "bytecode VM handler kosong");
    int idx = vm->handler_count - 1;
    VmHandler *h = &vm->handlers[idx];
    if (h->state != VH_TRY && h->state != VH_TRY_CATCH)
        vm_error(in.line, in.col, "status handler try bytecode tidak valid");
    vm_try_unregister(vm, idx);
    if (h->finally_ip >= 0) {
        vm_handler_clear(h);
        h->state = VH_TRY_FINALLY;
        h->comp = COMP_NORMAL;
        f->ip = h->finally_ip;
        return;
    }
    int after_ip = h->after_ip;
    vm_handler_clear(h);
    vm->handler_count--;
    f->ip = after_ip;
}

static int vm_op_finally_end(Vm *vm, VmFrame *f, Instr in, Value *result_out) {
    if (vm->handler_count <= 0)
        vm_error(in.line, in.col, "bytecode VM handler kosong");
    VmHandler saved = vm->handlers[--vm->handler_count];
    if (saved.state != VH_TRY_FINALLY) {
        vm_handler_clear(&saved);
        vm_error(in.line, in.col, "status handler finally bytecode tidak valid");
    }
    switch (saved.comp) {
        case COMP_NORMAL:
            vm_handler_clear(&saved);
            f->ip = saved.after_ip;
            return 0;
        case COMP_ERROR: {
            char *msg = saved.comp_msg;
            saved.comp_msg = NULL;
            vm_handler_clear(&saved);
            vm_rethrow_message(vm, msg);
            return 0;
        }
        case COMP_EXIT:
            vm_handler_clear(&saved);
            cp_abort();
            return 0;
        case COMP_RETURN:
            return vm_propagate_completion(vm, f, COMP_RETURN,
                                           saved.comp_value, 0, 0,
                                           saved.comp_msg_line,
                                           saved.comp_invalid, result_out);
        case COMP_BREAK:
            return vm_propagate_completion(vm, f, COMP_BREAK,
                                           saved.comp_value,
                                           saved.comp_target_ip,
                                           saved.comp_target_depth,
                                           saved.comp_msg_line,
                                           saved.comp_invalid, result_out);
        default:
            vm_handler_clear(&saved);
            vm_error(in.line, in.col, "completion finally bytecode tidak valid");
    }
    return 0;
}

static Value *vm_with_field(Value obj, const char *name, int len,
                            int line, int col) {
    cp_error_pos_set(line, col);
    Value *v = value_dict_get(obj, name, len);
    if (!v) {
        cp_report("Error line %d: with protocol requires '%s' in context manager\n",
                  line, name);
        cp_abort();
    }
    if (v->type != VAL_FUNC && v->type != VAL_VM_FUNC) {
        cp_report("Error line %d: with protocol field '%s' must be a function, got %s\n",
                  line, name, cp_value_type_name(*v));
        cp_abort();
    }
    return v;
}

static void vm_op_with_prepare(Vm *vm, VmFrame *f, Instr in) {
    (void)vm;
    if (in.a < 0 || in.a >= f->proto->max_slots)
        vm_error(in.line, in.col, "slot exit with bytecode di luar batas");
    if (f->sp <= 0)
        vm_error(in.line, in.col, "bytecode VM stack underflow");
    Value obj = stack_pop(f);
    cp_cleanup_push(vm_cleanup_value_free, &obj);
    cp_error_pos_set(in.line, in.col);
    if (obj.type == VAL_INSTANCE) {
        ClassObj *towner = NULL;
        MethodEntry *em = obj.inst && obj.inst->klass
            ? cp_class_find_method(obj.inst->klass, "__enter__", 9, &towner)
            : NULL;
        if (!em) {
            const char *cls = (obj.inst && obj.inst->klass && obj.inst->klass->name)
                ? obj.inst->klass->name : "?";
            cp_report("Error line %d: instance of \"%s\" has no __enter__ method\n",
                      in.line, cls);
            cp_abort();
        }
        ClassObj *xowner = NULL;
        MethodEntry *xm = cp_class_find_method(obj.inst->klass, "__exit__", 8,
                                               &xowner);
        if (!xm) {
            const char *cls = (obj.inst && obj.inst->klass && obj.inst->klass->name)
                ? obj.inst->klass->name : "?";
            cp_report("Error line %d: instance of \"%s\" has no __exit__ method\n",
                      in.line, cls);
            cp_abort();
        }
        Value enter_v = vm_make_bound_method(em->fn, obj, towner, 0,
                                             "__enter__", 9);
        cp_cleanup_push(vm_cleanup_value_free, &enter_v);
        Value exit_v = vm_make_bound_method(xm->fn, obj, xowner, 0,
                                            "__exit__", 8);
        cp_cleanup_push(vm_cleanup_value_free, &exit_v);
        value_free(f->slots[in.a]);
        f->slots[in.a] = exit_v;
        exit_v = value_nil();
        f->initialized[in.a] = 1;
        Value entered = enter_v;
        enter_v = value_nil();
        cp_cleanup_pop(1);   /* exit_v nil */
        cp_cleanup_pop(1);   /* enter_v nil */
        cp_cleanup_pop(1);   /* obj */
        stack_push(f, entered);
        return;
    }
    if (obj.type != VAL_DICT) {
        cp_report("Error line %d: with protocol requires a dictionary with "
                  "'__enter__' and '__exit__', got %s\n",
                  in.line, cp_value_type_name(obj));
        cp_abort();
    }
    Value *enter = vm_with_field(obj, "__enter__", 9, in.line, in.col);
    Value *exitp = vm_with_field(obj, "__exit__", 8, in.line, in.col);
    Value exit_copy = value_copy(*exitp);
    Value enter_copy = value_copy(*enter);
    value_free(f->slots[in.a]);
    f->slots[in.a] = exit_copy;
    f->initialized[in.a] = 1;
    cp_cleanup_pop(1);
    stack_push(f, enter_copy);
}

static void vm_op_with_push(Vm *vm, VmFrame *f, Instr in) {
    VmHandler h;
    memset(&h, 0, sizeof h);
    h.state = VH_WITH_BODY;
    h.frame = f;
    h.sp = f->sp;
    h.slot_mark = in.a;
    h.eval_depth = eval_depth_get();
    h.cleanup_ip = in.c;
    h.after_ip = in.d;
    h.exit_slot = in.b;
    h.comp = COMP_NONE;
    h.comp_value = value_nil();
    int idx = vm_handler_push(vm, h);
    vm_try_register(vm, idx);
}

static void vm_op_with_normal(Vm *vm, VmFrame *f, Instr in) {
    if (vm->handler_count <= 0)
        vm_error(in.line, in.col, "bytecode VM handler kosong");
    int idx = vm->handler_count - 1;
    VmHandler *h = &vm->handlers[idx];
    if (h->state != VH_WITH_BODY)
        vm_error(in.line, in.col, "status handler with bytecode tidak valid");
    vm_try_unregister(vm, idx);
    vm_handler_clear(h);
    h->state = VH_WITH_EXIT;
    h->comp = COMP_NORMAL;
    f->ip = h->cleanup_ip;
}

static void vm_op_with_exit_arg(Vm *vm, VmFrame *f, Instr in) {
    if (vm->handler_count <= 0)
        vm_error(in.line, in.col, "bytecode VM handler kosong");
    VmHandler *h = &vm->handlers[vm->handler_count - 1];
    if (h->state != VH_WITH_EXIT)
        vm_error(in.line, in.col, "status handler with bytecode tidak valid");
    switch (h->comp) {
        case COMP_ERROR: {
            const char *msg = h->comp_msg ? h->comp_msg : "";
            stack_push(f, value_string(msg, (int)strlen(msg)));
            break;
        }
        case COMP_EXIT:
            stack_push(f, value_string("exit", 4));
            break;
        default:
            stack_push(f, value_nil());
            break;
    }
}

static int vm_op_with_exit_end(Vm *vm, VmFrame *f, Instr in,
                               Value *result_out) {
    if (vm->handler_count <= 0)
        vm_error(in.line, in.col, "bytecode VM handler kosong");
    VmHandler saved = vm->handlers[--vm->handler_count];
    if (saved.state != VH_WITH_EXIT) {
        vm_handler_clear(&saved);
        vm_error(in.line, in.col, "status handler with exit bytecode tidak valid");
    }
    switch (saved.comp) {
        case COMP_NORMAL:
            vm_handler_clear(&saved);
            f->ip = saved.after_ip;
            return 0;
        case COMP_ERROR: {
            char *msg = saved.comp_msg;
            saved.comp_msg = NULL;
            vm_handler_clear(&saved);
            vm_rethrow_message(vm, msg);
            return 0;
        }
        case COMP_EXIT:
            vm_handler_clear(&saved);
            cp_abort();
            return 0;
        case COMP_RETURN:
            return vm_propagate_completion(vm, f, COMP_RETURN,
                                           saved.comp_value, 0, 0,
                                           saved.comp_msg_line,
                                           saved.comp_invalid, result_out);
        case COMP_BREAK:
            return vm_propagate_completion(vm, f, COMP_BREAK,
                                           saved.comp_value,
                                           saved.comp_target_ip,
                                           saved.comp_target_depth,
                                           saved.comp_msg_line,
                                           saved.comp_invalid, result_out);
        default:
            vm_handler_clear(&saved);
            vm_error(in.line, in.col, "completion with bytecode tidak valid");
    }
    return 0;
}

static int vm_op_unwind_jump(Vm *vm, VmFrame *f, Instr in,
                             Value *result_out) {
    return vm_propagate_completion(vm, f, COMP_BREAK, value_nil(),
                                   in.a, in.b, 0, 0, result_out);
}

static int vm_op_break_outside(Vm *vm, VmFrame *f, Instr in,
                               Value *result_out) {
    vm->last_line = in.line;
    vm->last_col = in.col;
    return vm_propagate_completion(vm, f, COMP_BREAK, value_nil(),
                                   -1, 0, in.a, 1, result_out);
}

static void vm_op_finally_violation(Vm *vm, VmFrame *f, Instr in) {
    if (in.a == 0) {
        if (f->sp > 0) {
            Value v = stack_pop(f);
            value_free(v);
        }
        cp_error_pos_set(in.b, vm_last_col_for(vm, in.b));
        cp_report("Error line %d: return inside finally is not allowed\n", in.b);
        cp_abort();
    }
    vm->last_line = in.line;
    vm->last_col = in.col;
    cp_error_pos_set(in.b, vm_last_col_for(vm, in.b));
    cp_report("Error line %d: break/continue inside finally is not allowed\n",
              in.b);
    cp_abort();
}

static void vm_activate_frame_source(VmFrame *f) {
    Program *p = (f && f->closure) ? f->closure->program : NULL;
    if (!p || !p->source_text || !p->source_path[0]) return;
    CPErrorSource cur;
    cp_error_source_get(&cur);
    if (cur.text != p->source_text || strcmp(cur.path, p->source_path) != 0)
        cp_error_source_set(p->source_path, p->source_text);
}

static void vm_op_await(Vm *vm, VmFrame *f, Instr in) {
    (void)vm;
    Value v = stack_pop(f);
    if (v.type != VAL_TASK) {
        stack_push(f, v);
        return;
    }
    int64_t id64 = v.ival;
    value_free(v);
    if (id64 < INT_MIN || id64 > INT_MAX) {
        cp_error_pos_set(in.line, in.col);
        cp_report("Error line %d: await failed: invalid task\n", in.line);
        cp_abort();
    }
    int id = (int)id64;
    Value result = value_nil();
    char error[1024];
    int status = cp_co_await_checked(id, &result, error, sizeof(error));
    /* await dapat men-park coroutine; source global mungkin berubah. */
    vm_activate_frame_source(f);
    if (status == CP_CO_AWAIT_DONE) {
        stack_push(f, result);
        return;
    }
    cp_error_pos_set(in.line, in.col);
    if (status == CP_CO_AWAIT_FAILED)
        cp_report("Error line %d: awaited task failed: %s\n", in.line, error);
    else
        cp_report("Error line %d: await failed: %s\n", in.line,
                  error[0] ? error : "invalid task");
    cp_abort();
}

static void vm_op_import(Vm *vm, VmFrame *f, Instr in) {
    Proto *proto = f->proto;
    const Value *specv = proto_const(proto, in.a, in.line, in.col);
    const char *spec = (specv->type == VAL_STRING && specv->sval) ? specv->sval : "";
    int spec_len = specv->slen;
    const char *sym = NULL;
    int sym_len = 0;
    const char *alias = NULL;
    int alias_len = 0;
    if (in.b >= 0) {
        const Value *sv = proto_const(proto, in.b, in.line, in.col);
        sym = sv->sval ? sv->sval : "";
        sym_len = sv->slen;
    }
    if (in.c >= 0) {
        const Value *av = proto_const(proto, in.c, in.line, in.col);
        alias = av->sval ? av->sval : "";
        alias_len = av->slen;
    }
    vm->last_line = in.line;
    vm->last_col = in.col;
    cp_error_pos_set(in.line, in.col);
    module_import_spec(spec, spec_len, sym, sym_len, alias, alias_len,
                       vm_frame_env(vm, f), in.line);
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
        case OP_CALL_PREP:
        case OP_MEMBER_PREP:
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
        case OP_IMPORT:
        case OP_AWAIT:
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

static void vm_exec_run(Vm *vm, Value *result_out) {
    VmFrame *active = NULL;
    while (vm->frame_count > 0) {
        VmFrame *f = vm->frames[vm->frame_count - 1];
        if (f != active) {
            vm_activate_frame_source(f);
            active = f;
        }
        Proto *proto = f->proto;
        if (f->ip < 0 || f->ip >= proto->code_len)
            vm_error(0, 0, "bytecode VM kehabisan instruksi");
        Instr in = proto->code[f->ip++];
        VmOp op = (VmOp)in.op;

        switch (op) {
            case OP_NIL:
                stack_push(f, value_nil());
                break;
            case OP_TRUE:
                stack_push(f, value_bool(1));
                break;
            case OP_FALSE:
                stack_push(f, value_bool(0));
                break;
            case OP_CONST:
                stack_push(f, value_copy(*proto_const(proto, in.a, in.line, in.col)));
                break;
            case OP_PROVIDED:
                if (in.a < 0 || in.a >= proto->max_slots)
                    vm_error(in.line, in.col, "slot parameter bytecode di luar batas");
                stack_push(f, value_bool(f->provided[in.a] ? 1 : 0));
                break;
            case OP_POP: {
                Value v = stack_pop(f);
                value_free(v);
                break;
            }
            case OP_GET_LOCAL:
                if (in.a < 0 || in.a >= proto->max_slots)
                    vm_error(in.line, in.col, "slot lokal bytecode di luar batas");
                stack_push(f, value_copy(f->slots[in.a]));
                break;
            case OP_SET_LOCAL:
                if (in.a < 0 || in.a >= proto->max_slots)
                    vm_error(in.line, in.col, "slot lokal bytecode di luar batas");
                {
                    Value v = stack_pop(f);
                    value_free(f->slots[in.a]);
                    f->slots[in.a] = v;
                    f->initialized[in.a] = 1;
                }
                break;
            case OP_DUP:
            case OP_GET_UPVALUE:
            case OP_UPVALUE_READY:
            case OP_GET_BUILTIN:
                vm_op_push_from_slot(f, in);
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
                vm_op_not(f, in);
                break;
            case OP_JUMP:
                f->ip = in.a;
                break;
            case OP_JUMP_IF_FALSE: {
                Value v = stack_pop(f);
                int truth = cp_value_truthy_ex(v, in.line, in.col);
                value_free(v);
                if (!truth) f->ip = in.a;
                break;
            }
            case OP_JUMP_IF_TRUE: {
                Value v = stack_pop(f);
                int truth = cp_value_truthy_ex(v, in.line, in.col);
                value_free(v);
                if (truth) f->ip = in.a;
                break;
            }
            case OP_CALL_PREP:
                vm_op_call_prep(f, in);
                break;
            case OP_MEMBER_PREP:
                vm_op_member_prep(f, in);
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
                if (vm_op_return(vm, f, in, result_out)) return;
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
            case OP_IMPORT:
                vm_op_import(vm, f, in);
                break;
            case OP_AWAIT:
                vm_op_await(vm, f, in);
                break;
            case OP_MAKE_CLASS:
                vm_op_make_class(vm, f, in);
                break;
            case OP_SUPER_MEMBER:
                vm_op_super_member(f, in);
                break;
            case OP_TRY_BEGIN:
                vm_op_try_begin(vm, f, in);
                break;
            case OP_TRY_FINISH:
                vm_op_try_finish(vm, f, in);
                break;
            case OP_FINALLY_END:
                if (vm_op_finally_end(vm, f, in, result_out)) return;
                break;
            case OP_WITH_PREPARE:
                vm_op_with_prepare(vm, f, in);
                break;
            case OP_WITH_PUSH:
                vm_op_with_push(vm, f, in);
                break;
            case OP_WITH_NORMAL:
                vm_op_with_normal(vm, f, in);
                break;
            case OP_WITH_EXIT_ARG:
                vm_op_with_exit_arg(vm, f, in);
                break;
            case OP_WITH_EXIT_END:
                if (vm_op_with_exit_end(vm, f, in, result_out)) return;
                break;
            case OP_UNWIND_JUMP:
                if (vm_op_unwind_jump(vm, f, in, result_out)) return;
                break;
            case OP_BREAK_OUTSIDE:
                if (vm_op_break_outside(vm, f, in, result_out)) return;
                break;
            case OP_FINALLY_VIOLATION:
                vm_op_finally_violation(vm, f, in);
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

static void vm_deliver_rethrow(Vm *vm) {
    int mode = vm->rethrow_mode;
    vm->rethrow_mode = 0;
    if (mode == 2) cp_abort();
    char *msg = vm->rethrow_msg;
    vm->rethrow_msg = NULL;
    if (msg && strcmp(msg, "KeyboardInterrupt") == 0)
        cp_sigint_mark_exit();
    cp_report("%s", msg ? msg : "");
    free(msg);
    cp_abort();
}

static void vm_exec(Vm *vm, Value *result_out) {
    Value *volatile out = result_out;
    for (;;) {
        if (setjmp(vm->jmp) == 0) {
            if (vm->rethrow_mode) vm_deliver_rethrow(vm);
            vm_exec_run(vm, out);
            return;
        }
        vm_process_exception(vm);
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

void vm_run_parsed(Node *prog, Env *globals) {
    Program *bc = compile_program(prog);
    CPErrorSource src;
    cp_error_source_get(&src);
    snprintf(bc->source_path, sizeof bc->source_path, "%s", src.path);
    bc->source_text = src.text;
    if (getenv("CPLUS_DISASM")) {
        const char *want = getenv("CPLUS_DISASM");
        if (!want[0] || strstr(src.path, want))
            program_disassemble(bc, stderr);
    }
    Value r = vm_run_program(bc, globals);
    value_free(r);
    /* Jangan free: modul dapat menyimpan VAL_VM_FUNC closure yang menunjuk
     * ke proto/program ini. Program dibebaskan saat shutdown/env cleanup
     * nanti (model sama dengan AST yang tidak membebaskan node modul). */
}

int vm_value_func_name(Value v, const char **name, int *len) {
    if (name) *name = NULL;
    if (len) *len = 0;
    if (v.type != VAL_VM_FUNC || !v.vmfn) return 0;
    VmClosure *cl = (VmClosure *)v.vmfn;
    if (!cl->proto || !cl->proto->name || cl->proto->name_len <= 0) return 0;
    if (name) *name = cl->proto->name;
    if (len) *len = cl->proto->name_len;
    return 1;
}

int vm_value_func_is_async(Value v) {
    if (v.type != VAL_VM_FUNC || !v.vmfn) return 0;
    VmClosure *cl = (VmClosure *)v.vmfn;
    return cl->proto && cl->proto->is_async;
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
    vm_start_closure_owner(&vm, cl, args, names, lens, nargs, line, col, NULL);
    Value result = value_nil();
    vm_exec(&vm, &result);
    cp_cleanup_pop(1);
    return result;
}

Value vm_call_bound_method(Value bm_value, Value *args,
                           const char *const *names, const int *lens,
                           int nargs, int line, int col) {
    cp_error_pos_set(line, col);
    if (bm_value.type != VAL_BOUND_METHOD || !bm_value.bound) {
        cp_report("Error line %d: not a method (got %s)\n",
                  line, cp_value_type_name(bm_value));
        cp_abort();
    }
    BoundMethod *bm = bm_value.bound;
    if (bm->fn.type != VAL_VM_FUNC || !bm->fn.vmfn) {
        cp_report("Error line %d: method target is not a bytecode function (got %s)\n",
                  line, cp_value_type_name(bm->fn));
        cp_abort();
    }
    int prepend = bm->is_unbound ? 0 : 1;
    int total = nargs + prepend;
    Value *eff = calloc((size_t)(total ? total : 1), sizeof(Value));
    if (!eff) {
        cp_report("Error line %d: out of memory preparing method call\n", line);
        cp_abort();
    }
    const char **eff_names = NULL;
    int *eff_lens = NULL;
    int has_kw = names && vm_names_has_kw(names, nargs);
    if (prepend) eff[0] = value_copy(bm->self);
    for (int i = 0; i < nargs; i++)
        eff[i + prepend] = value_copy(args[i]);
    if (has_kw) {
        eff_names = calloc((size_t)(total ? total : 1), sizeof(const char *));
        eff_lens = calloc((size_t)(total ? total : 1), sizeof(int));
        if (!eff_names || !eff_lens) {
            for (int i = 0; i < total; i++) value_free(eff[i]);
            free(eff); free(eff_names); free(eff_lens);
            cp_report("Error line %d: out of memory preparing method call\n", line);
            cp_abort();
        }
        for (int i = 0; i < nargs; i++) {
            eff_names[i + prepend] = names[i];
            eff_lens[i + prepend] = lens ? lens[i]
                : (names[i] ? (int)strlen(names[i]) : 0);
        }
    }
    VmCallCleanup tmp;
    memset(&tmp, 0, sizeof tmp);
    tmp.args = eff;
    tmp.argc = total;
    tmp.names = eff_names;
    tmp.lens = eff_lens;
    cp_cleanup_push(vm_cleanup_call, &tmp);

    VmClosure *cl = (VmClosure *)bm->fn.vmfn;
    Vm vm;
    vm_init(&vm, cl->program, cl->globals);
    cp_cleanup_push(vm_cleanup, &vm);
    vm_start_closure_owner(&vm, cl, eff, eff_names, eff_lens, total,
                           line, col, bm->owner);
    Value result = value_nil();
    vm_exec(&vm, &result);
    cp_cleanup_pop(1);   /* vm */
    cp_cleanup_pop(1);   /* eff + names */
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
