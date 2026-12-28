#include "compiler.h"
#include "error.h"
#include "token.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name;
    int name_len;
    int slot;
    int depth;
    int is_captured;
    int active;
} Local;

typedef struct FinallyCtx {
    int line;
    struct FinallyCtx *parent;
} FinallyCtx;

typedef struct LoopCtx {
    int local_mark;
    int handler_depth;
    int finally_depth;
    int *break_patches;
    int break_count;
    int break_cap;
    int *continue_patches;
    int continue_count;
    int continue_cap;
    struct LoopCtx *parent;
} LoopCtx;

typedef struct FnCompiler {
    struct FnCompiler *enclosing;
    Program *program;
    Proto *proto;
    int is_script;
    int scope_depth;
    Local *locals;
    int local_count;
    int local_cap;
    int next_slot;
    LoopCtx *loop;
    int handler_depth;
    int finally_depth;
    FinallyCtx *finally_ctx;
    /* Baris statement level-teratas yang sedang dikompilasi (script/body
     * fungsi); dipakai pesan error runtime break/continue/return. */
    int top_stmt_line;
} FnCompiler;

static void compile_expr(FnCompiler *fc, Node *n);
static void compile_stmt(FnCompiler *fc, Node *n);
static void compile_function(FnCompiler *fc, Node *n);

static void unsupported(Node *n, const char *what) {
    if (n) cp_error_pos_set(n->line, n->col);
    cp_report("Error line %d: bytecode VM belum mendukung %s\n",
              n ? n->line : 0, what);
    cp_abort();
}

static int emit_at(FnCompiler *fc, VmOp op, int32_t a, int32_t b, int32_t c,
                   int32_t d, int line, int col) {
    return proto_emit(fc->proto, op, a, b, c, d, line, col);
}

static int emit(FnCompiler *fc, VmOp op, int32_t a, int32_t b, int32_t c,
                int32_t d, Node *n) {
    return proto_emit(fc->proto, op, a, b, c, d,
                      n ? n->line : 0, n ? n->col : 0);
}

static void patch_jump(FnCompiler *fc, int at, int target) {
    fc->proto->code[at].a = target;
}

static int add_name_const(FnCompiler *fc, const char *name, int len) {
    return proto_add_const(fc->proto, value_string(name, len));
}

static int is_global_scope(FnCompiler *fc) {
    return fc->is_script && fc->scope_depth == 0;
}

static int resolve_local_ex(FnCompiler *fc, const char *name, int len,
                            int include_pending) {
    for (int i = fc->local_count - 1; i >= 0; i--) {
        Local *l = &fc->locals[i];
        if (l->name_len == len && memcmp(l->name, name, (size_t)len) == 0) {
            if (l->active || include_pending) return i;
        }
    }
    return -1;
}

static int resolve_local(FnCompiler *fc, const char *name, int len) {
    return resolve_local_ex(fc, name, len, 0);
}

static int add_upvalue(FnCompiler *fc, uint8_t is_local, int index) {
    Proto *p = fc->proto;
    for (int i = 0; i < p->upvalue_count; i++) {
        if (p->upvalues[i].is_local == is_local &&
            p->upvalues[i].index == index)
            return i;
    }
    if (p->upvalue_count >= p->upvalue_cap) {
        int next = p->upvalue_cap ? p->upvalue_cap * 2 : 4;
        UpvalueDesc *next_up = realloc(p->upvalues,
                                       sizeof(UpvalueDesc) * (size_t)next);
        if (!next_up) {
            cp_report("Error: out of memory compiling bytecode\n");
            cp_abort();
        }
        p->upvalues = next_up;
        p->upvalue_cap = next;
    }
    int index_out = p->upvalue_count++;
    p->upvalues[index_out] = (UpvalueDesc){
        .is_local = is_local, .index = index
    };
    return index_out;
}

static int resolve_upvalue(FnCompiler *fc, const char *name, int len) {
    if (!fc->enclosing) return -1;
    int local = resolve_local_ex(fc->enclosing, name, len, 1);
    if (local >= 0) {
        fc->enclosing->locals[local].is_captured = 1;
        return add_upvalue(fc, 1, fc->enclosing->locals[local].slot);
    }
    int up = resolve_upvalue(fc->enclosing, name, len);
    if (up >= 0) return add_upvalue(fc, 0, up);
    return -1;
}

/* Jalur upvalue ke binding tertentu (bukan sekadar nama terdekat). Dipakai
 * rantai fallback untuk binding yang belum dieksekusi (`let` sesudah closure
 * dibuat), supaya lookup dinamis AST tetap sama. */
static int capture_binding(FnCompiler *fc, FnCompiler *owner, int local_index) {
    if (!fc || !owner || fc == owner) return -1;
    if (fc->enclosing == owner) {
        Local *l = &owner->locals[local_index];
        l->is_captured = 1;
        return add_upvalue(fc, 1, l->slot);
    }
    int parent = capture_binding(fc->enclosing, owner, local_index);
    if (parent < 0) return -1;
    return add_upvalue(fc, 0, parent);
}

typedef struct {
    int upvalue;
} BindingCandidate;

#define MAX_BINDING_CANDIDATES 128

/* Kumpulkan binding nama dari scope enclosing, dari yang terdalam. Kalau ada
 * binding yang masih pending (deklarasi belum dieksekusi), panggil situs harus
 * memakai rantai cek upvalue + fallback global agar sama dengan Env dinamis
 * AST. Binding pending di scope saat ini sengaja tidak ikut: pembacaan
 * langsung sebelum `let` memang harus jatuh ke scope luar. */
static int binding_candidates(FnCompiler *fc, const char *name, int len,
                              BindingCandidate *out, int cap) {
    int count = 0, pending = 0;
    for (FnCompiler *cur = fc->enclosing; cur; cur = cur->enclosing) {
        for (int i = cur->local_count - 1; i >= 0; i--) {
            Local *l = &cur->locals[i];
            if (l->name_len != len ||
                memcmp(l->name, name, (size_t)len) != 0)
                continue;
            int up = capture_binding(fc, cur, i);
            if (up < 0) continue;
            if (count < cap) out[count++].upvalue = up;
            if (!l->active) pending = 1;
        }
    }
    return pending ? count : 0;
}

/* Perkiraan posisi node terakhir yang dievaluasi AST; dipakai agar caret
 * error lanjutan (assignment/iterasi/unary/return) sejajar dengan AST. */
static void final_pos(Node *n, int *out_line, int *out_col) {
    if (!n) { *out_line = 0; *out_col = 0; return; }
    switch (n->type) {
        case NODE_UNARY:
            final_pos(n->operand, out_line, out_col);
            return;
        case NODE_BINARY:
            if (n->op == TOK_AND || n->op == TOK_OR)
                final_pos(n->right, out_line, out_col);
            else {
                *out_line = n->line;
                *out_col = n->col;
            }
            return;
        case NODE_ARRAY:
        case NODE_TUPLE:
        case NODE_DICT:
        case NODE_INTERP:
            if (n->arg_count > 0)
                final_pos(n->args[n->arg_count - 1], out_line, out_col);
            else {
                *out_line = n->line;
                *out_col = n->col;
            }
            return;
        case NODE_CALL:
            final_pos(n->left, out_line, out_col);
            return;
        default:
            *out_line = n->line;
            *out_col = n->col;
            return;
    }
}

static int line_col_for_stmt(Node *stmt, Node *expr, int *out_col) {
    int l = stmt ? stmt->line : 0;
    int c = stmt ? stmt->col : 0;
    final_pos(expr, &l, &c);
    if (stmt && l != stmt->line) return 0;
    *out_col = c;
    return l;
}

static void emit_get_name_at(FnCompiler *fc, const char *name, int len,
                             int line, int col, int compound) {
    int local = resolve_local(fc, name, len);
    if (local >= 0) {
        emit_at(fc, OP_GET_LOCAL, fc->locals[local].slot, 0, 0, 0, line, col);
        return;
    }
    BindingCandidate cand[MAX_BINDING_CANDIDATES];
    int n = binding_candidates(fc, name, len, cand,
                               MAX_BINDING_CANDIDATES);
    if (n > 0) {
        int done[MAX_BINDING_CANDIDATES];
        int done_count = 0;
        for (int i = 0; i < n; i++) {
            emit_at(fc, OP_UPVALUE_READY, cand[i].upvalue, 0, 0, 0, line, col);
            int next = emit_at(fc, OP_JUMP_IF_FALSE, 0, 0, 0, 0, line, col);
            emit_at(fc, OP_GET_UPVALUE, cand[i].upvalue, 0, 0, 0, line, col);
            done[done_count++] = emit_at(fc, OP_JUMP, 0, 0, 0, 0, line, col);
            patch_jump(fc, next, fc->proto->code_len);
        }
        emit_at(fc, compound ? OP_GET_COMPOUND_GLOBAL : OP_GET_GLOBAL,
                add_name_const(fc, name, len), 0, 0, 0, line, col);
        for (int i = 0; i < done_count; i++)
            patch_jump(fc, done[i], fc->proto->code_len);
        return;
    }
    int up = resolve_upvalue(fc, name, len);
    if (up >= 0) {
        emit_at(fc, OP_GET_UPVALUE, up, 0, 0, 0, line, col);
        return;
    }
    emit_at(fc, compound ? OP_GET_COMPOUND_GLOBAL : OP_GET_GLOBAL,
            add_name_const(fc, name, len), 0, 0, 0, line, col);
}

static void emit_get_name(FnCompiler *fc, const char *name, int len, Node *n) {
    emit_get_name_at(fc, name, len, n ? n->line : 0, n ? n->col : 0, 0);
}

static void emit_set_name_at(FnCompiler *fc, const char *name, int len,
                             int line, int col) {
    int local = resolve_local(fc, name, len);
    if (local >= 0) {
        emit_at(fc, OP_SET_LOCAL, fc->locals[local].slot, 0, 0, 0, line, col);
        return;
    }
    BindingCandidate cand[MAX_BINDING_CANDIDATES];
    int n = binding_candidates(fc, name, len, cand,
                               MAX_BINDING_CANDIDATES);
    if (n > 0) {
        int done[MAX_BINDING_CANDIDATES];
        int done_count = 0;
        for (int i = 0; i < n; i++) {
            emit_at(fc, OP_UPVALUE_READY, cand[i].upvalue, 0, 0, 0, line, col);
            int next = emit_at(fc, OP_JUMP_IF_FALSE, 0, 0, 0, 0, line, col);
            emit_at(fc, OP_SET_UPVALUE, cand[i].upvalue, 0, 0, 0, line, col);
            done[done_count++] = emit_at(fc, OP_JUMP, 0, 0, 0, 0, line, col);
            patch_jump(fc, next, fc->proto->code_len);
        }
        emit_at(fc, OP_SET_GLOBAL, add_name_const(fc, name, len), 0, 0, 0,
                line, col);
        for (int i = 0; i < done_count; i++)
            patch_jump(fc, done[i], fc->proto->code_len);
        return;
    }
    int up = resolve_upvalue(fc, name, len);
    if (up >= 0) {
        emit_at(fc, OP_SET_UPVALUE, up, 0, 0, 0, line, col);
        return;
    }
    emit_at(fc, OP_SET_GLOBAL, add_name_const(fc, name, len), 0, 0, 0,
            line, col);
}

static void emit_set_name(FnCompiler *fc, const char *name, int len, Node *n) {
    emit_set_name_at(fc, name, len, n ? n->line : 0, n ? n->col : 0);
}

static void begin_scope(FnCompiler *fc) {
    fc->scope_depth++;
}

static void end_scope(FnCompiler *fc, int mark, Node *n) {
    for (int i = fc->local_count - 1; i >= mark; i--) {
        if (fc->locals[i].is_captured)
            emit(fc, OP_CLOSE, fc->locals[i].slot, 0, 0, 0, n);
    }
    fc->local_count = mark;
    fc->scope_depth--;
}

static int alloc_local_slot(FnCompiler *fc) {
    int slot = fc->next_slot++;
    if (fc->next_slot > fc->proto->max_slots)
        fc->proto->max_slots = fc->next_slot;
    return slot;
}

static Local *find_local_in_scope(FnCompiler *fc, const char *name, int len) {
    for (int i = fc->local_count - 1; i >= 0; i--) {
        Local *l = &fc->locals[i];
        if (l->depth != fc->scope_depth) break;
        if (l->name_len == len && memcmp(l->name, name, (size_t)len) == 0)
            return l;
    }
    return NULL;
}

static Local *append_local(FnCompiler *fc, const char *name, int len,
                           int slot, int active) {
    if (fc->local_count >= fc->local_cap) {
        int next = fc->local_cap ? fc->local_cap * 2 : 8;
        Local *next_locals = realloc(fc->locals, sizeof(Local) * (size_t)next);
        if (!next_locals) {
            cp_report("Error: out of memory compiling bytecode\n");
            cp_abort();
        }
        fc->locals = next_locals;
        fc->local_cap = next;
    }
    Local *l = &fc->locals[fc->local_count++];
    *l = (Local){
        .name = name, .name_len = len, .slot = slot,
        .depth = fc->scope_depth, .is_captured = 0, .active = active
    };
    return l;
}

static int declare_local(FnCompiler *fc, const char *name, int len, Node *n) {
    /* `let` ulang di scope yang sama menimpa binding yang sama; deklarasi
     * yang sudah dipindai lebih awal diaktifkan memakai slot yang sama. */
    Local *existing = find_local_in_scope(fc, name, len);
    if (existing) {
        existing->active = 1;
        return existing->slot;
    }
    int slot = alloc_local_slot(fc);
    append_local(fc, name, len, slot, 1);
    (void)n;
    return slot;
}

static void predeclare_name(FnCompiler *fc, const char *name, int len) {
    if (!name || len <= 0) return;
    if (find_local_in_scope(fc, name, len)) return;
    int slot = alloc_local_slot(fc);
    append_local(fc, name, len, slot, 0);
}

static void predeclare_body(FnCompiler *fc, Node *body) {
    if (!body || body->type != NODE_BLOCK) return;
    for (int i = 0; i < body->stmt_count; i++) {
        Node *st = body->stmts[i];
        if (!st) continue;
        if (st->type == NODE_LET)
            predeclare_name(fc, st->name, st->name_len);
        else if (st->type == NODE_FUNC && st->name)
            predeclare_name(fc, st->name, st->name_len);
    }
}

static void add_local_entry(FnCompiler *fc, const char *name, int len,
                            int slot) {
    append_local(fc, name, len, slot, 1);
}

static int alloc_hidden_slot(FnCompiler *fc) {
    return alloc_local_slot(fc);
}

static void emit_define_name(FnCompiler *fc, const char *name, int len, Node *n) {
    if (is_global_scope(fc)) {
        emit(fc, OP_DEFINE_GLOBAL, add_name_const(fc, name, len), 0, 0, 0, n);
        return;
    }
    int slot = declare_local(fc, name, len, n);
    emit(fc, OP_SET_LOCAL, slot, 0, 0, 0, n);
}

static VmOp binary_opcode(TokenType op) {
    switch (op) {
        case TOK_PLUS: return OP_ADD;
        case TOK_MINUS: return OP_SUB;
        case TOK_STAR: return OP_MUL;
        case TOK_SLASH: return OP_DIV;
        case TOK_PERCENT: return OP_MOD;
        case TOK_EQEQ: return OP_EQ;
        case TOK_NEQ: return OP_NEQ;
        case TOK_LT: return OP_LT;
        case TOK_LE: return OP_LE;
        case TOK_GT: return OP_GT;
        case TOK_GE: return OP_GE;
        case TOK_IN: return OP_IN;
        default: return OP_OP_COUNT;
    }
}

static void compile_binary(FnCompiler *fc, Node *n) {
    if (n->op == TOK_AND || n->op == TOK_OR) {
        compile_expr(fc, n->left);
        emit(fc, OP_DUP, 0, 0, 0, 0, n);
        int jump = emit(fc, n->op == TOK_AND ? OP_JUMP_IF_FALSE : OP_JUMP_IF_TRUE,
                        0, 0, 0, 0, n);
        emit(fc, OP_POP, 0, 0, 0, 0, n);
        compile_expr(fc, n->right);
        patch_jump(fc, jump, fc->proto->code_len);
        return;
    }
    compile_expr(fc, n->left);
    compile_expr(fc, n->right);
    VmOp op = binary_opcode(n->op);
    if (op == OP_OP_COUNT) unsupported(n, "operator ini");
    emit(fc, op, 0, 0, 0, 0, n);
}

static int call_has_keyword(Node *n) {
    if (!n->arg_names) return 0;
    for (int i = 0; i < n->arg_count; i++)
        if (n->arg_names[i]) return 1;
    return 0;
}

static int emit_call_spec(FnCompiler *fc, Node *n) {
    int spec = proto_add_call_spec(fc->proto, n->arg_count);
    for (int i = 0; i < n->arg_count; i++) {
        if (!n->arg_names || !n->arg_names[i]) continue;
        int nl = n->arg_name_lens ? n->arg_name_lens[i]
                                  : (int)strlen(n->arg_names[i]);
        int ci = add_name_const(fc, n->arg_names[i], nl);
        proto_set_call_arg_name(fc->proto, spec, i, ci);
    }
    return spec;
}

static void compile_call(FnCompiler *fc, Node *n) {
    int has_kw = call_has_keyword(n);
    Node *callee = n->left;
    if (!callee) unsupported(n, "pemanggilan tanpa fungsi");



    if (callee->type == NODE_MEMBER) {
        Node *m = callee;
        int spec = has_kw ? emit_call_spec(fc, n) : -1;
        int name_const = add_name_const(fc, m->name, m->name_len);
        compile_expr(fc, m->left);
        /* Validasi/ resolusi member sebelum argumen dievaluasi agar urutan
         * efek samping dan error sama dengan AST. */
        emit_at(fc, OP_MEMBER_PREP, n->arg_count, name_const, spec, 0,
                n->line, m->col);
        for (int i = 0; i < n->arg_count; i++)
            compile_expr(fc, n->args[i]);
        emit_at(fc, OP_CALL_METHOD, n->arg_count, name_const, spec, 0,
                n->line, m->col);
        return;
    }

    int ident_const = -1;
    if (callee->type == NODE_IDENT) {
        ident_const = add_name_const(fc, callee->name, callee->name_len);
        compile_expr(fc, callee);
    } else {
        compile_expr(fc, callee);
    }
    int spec = has_kw ? emit_call_spec(fc, n) : -1;
    emit_at(fc, OP_CALL_PREP, n->arg_count, spec, ident_const, 0,
            n->line, callee->col);
    for (int i = 0; i < n->arg_count; i++)
        compile_expr(fc, n->args[i]);
    if (has_kw) {
        emit_at(fc, OP_CALL_KW, n->arg_count, spec, ident_const, 0,
                n->line, callee->col);
    } else {
        emit_at(fc, OP_CALL, n->arg_count, ident_const, 0, 0,
                n->line, callee->col);
    }
}

static void compile_expr(FnCompiler *fc, Node *n) {
    if (!n) unsupported(NULL, "ekspresi kosong");
    switch (n->type) {
        case NODE_NUMBER:
            emit(fc, OP_CONST, proto_add_const(fc->proto, value_number(n->ival)),
                 0, 0, 0, n);
            break;
        case NODE_FLOAT:
            emit(fc, OP_CONST, proto_add_const(fc->proto, value_float(n->fval)),
                 0, 0, 0, n);
            break;
        case NODE_STRING:
            emit(fc, OP_CONST,
                 proto_add_const(fc->proto, value_string(n->start, n->length)),
                 0, 0, 0, n);
            break;
        case NODE_BYTES:
            emit(fc, OP_CONST,
                 proto_add_const(fc->proto, value_bytes(n->start, n->length)),
                 0, 0, 0, n);
            break;
        case NODE_INTERP:
            for (int i = 0; i < n->arg_count; i++)
                compile_expr(fc, n->args[i]);
            emit(fc, OP_INTERP, n->arg_count, 0, 0, 0, n);
            break;
        case NODE_BOOL:
            emit(fc, n->ival ? OP_TRUE : OP_FALSE, 0, 0, 0, 0, n);
            break;
        case NODE_NIL:
            emit(fc, OP_NIL, 0, 0, 0, 0, n);
            break;
        case NODE_IDENT:
            emit_get_name(fc, n->name, n->name_len, n);
            break;
        case NODE_MEMBER:
            compile_expr(fc, n->left);
            emit(fc, OP_GET_MEMBER,
                 add_name_const(fc, n->name, n->name_len),
                 0, 0, 0, n);
            break;
        case NODE_SUPER_MEMBER:
            emit(fc, OP_SUPER_MEMBER,
                 add_name_const(fc, n->name, n->name_len),
                 0, 0, 0, n);
            break;
        case NODE_INDEX:
            compile_expr(fc, n->left);
            compile_expr(fc, n->right);
            emit(fc, OP_GET_INDEX, 0, 0, 0, 0, n);
            break;
        case NODE_UNARY: {
            if (n->op == TOK_AWAIT) {
                compile_expr(fc, n->operand);
                emit(fc, OP_AWAIT, 0, 0, 0, 0, n);
                break;
            }
            compile_expr(fc, n->operand);
            int col = 0;
            line_col_for_stmt(n, n->operand, &col);
            if (n->op == TOK_MINUS)
                emit_at(fc, OP_NEG, 0, 0, 0, 0, n->line, col);
            else if (n->op == TOK_NOT)
                emit_at(fc, OP_NOT, 0, 0, 0, 0, n->line, col);
            else unsupported(n, "operator unary ini");
            break;
        }
        case NODE_BINARY:
            compile_binary(fc, n);
            break;
        case NODE_CALL:
            compile_call(fc, n);
            break;
        case NODE_ARRAY:
            for (int i = 0; i < n->arg_count; i++)
                compile_expr(fc, n->args[i]);
            emit(fc, OP_ARRAY, n->arg_count, 0, 0, 0, n);
            break;
        case NODE_TUPLE:
            for (int i = 0; i < n->arg_count; i++)
                compile_expr(fc, n->args[i]);
            emit(fc, OP_TUPLE, n->arg_count, 0, 0, 0, n);
            break;
        case NODE_DICT:
            for (int i = 0; i + 1 < n->arg_count; i += 2) {
                compile_expr(fc, n->args[i]);
                emit_at(fc, OP_DICT_KEY, 0, 0, 0, 0, n->line, 0);
                compile_expr(fc, n->args[i + 1]);
            }
            emit(fc, OP_DICT, n->arg_count / 2, 0, 0, 0, n);
            break;
        case NODE_FUNC:
            compile_function(fc, n);
            break;
        default:
            unsupported(n, "node ekspresi ini");
            break;
    }
}

static void compile_block(FnCompiler *fc, Node *block) {
    if (!block) return;
    if (block->type != NODE_BLOCK) {
        compile_stmt(fc, block);
        return;
    }
    int mark = fc->local_count;
    begin_scope(fc);
    predeclare_body(fc, block);
    for (int i = 0; i < block->stmt_count; i++)
        compile_stmt(fc, block->stmts[i]);
    end_scope(fc, mark, block);
}

static void loop_add_patch(int **items, int *count, int *cap, int ip) {
    if (*count >= *cap) {
        int next = *cap ? *cap * 2 : 4;
        int *next_items = realloc(*items, sizeof(int) * (size_t)next);
        if (!next_items) {
            cp_report("Error: out of memory compiling bytecode\n");
            cp_abort();
        }
        *items = next_items;
        *cap = next;
    }
    (*items)[(*count)++] = ip;
}

static void emit_scope_closes_to(FnCompiler *fc, int local_mark, Node *n) {
    for (int i = fc->local_count - 1; i >= local_mark; i--) {
        if (fc->locals[i].is_captured)
            emit(fc, OP_CLOSE, fc->locals[i].slot, 0, 0, 0, n);
    }
}

static void compile_if(FnCompiler *fc, Node *n) {
    compile_expr(fc, n->cond);
    int jump_false = emit(fc, OP_JUMP_IF_FALSE, 0, 0, 0, 0, n);
    if (n->then_branch) compile_block(fc, n->then_branch);
    if (n->else_branch) {
        int jump_end = emit(fc, OP_JUMP, 0, 0, 0, 0, n);
        patch_jump(fc, jump_false, fc->proto->code_len);
        compile_block(fc, n->else_branch);
        patch_jump(fc, jump_end, fc->proto->code_len);
    } else {
        patch_jump(fc, jump_false, fc->proto->code_len);
    }
}

static void compile_while(FnCompiler *fc, Node *n) {
    LoopCtx loop;
    memset(&loop, 0, sizeof loop);
    loop.parent = fc->loop;
    loop.local_mark = fc->local_count;
    loop.handler_depth = fc->handler_depth;
    loop.finally_depth = fc->finally_depth;
    fc->loop = &loop;

    int loop_start = fc->proto->code_len;
    compile_expr(fc, n->cond);
    int jump_false = emit(fc, OP_JUMP_IF_FALSE, 0, 0, 0, 0, n);
    compile_block(fc, n->then_branch);
    emit(fc, OP_JUMP, loop_start, 0, 0, 0, n);

    int exit_ip = fc->proto->code_len;
    patch_jump(fc, jump_false, exit_ip);
    for (int i = 0; i < loop.break_count; i++)
        patch_jump(fc, loop.break_patches[i], exit_ip);
    for (int i = 0; i < loop.continue_count; i++)
        patch_jump(fc, loop.continue_patches[i], loop_start);

    fc->loop = loop.parent;
    free(loop.break_patches);
    free(loop.continue_patches);
}

static void compile_for(FnCompiler *fc, Node *n) {
    if (!n->value) return;
    compile_expr(fc, n->value);
    int iter_slot = alloc_hidden_slot(fc);
    int idx_slot = alloc_hidden_slot(fc);
    int count_slot = alloc_hidden_slot(fc);
    int iter_col = 0;
    line_col_for_stmt(n, n->value, &iter_col);
    emit_at(fc, OP_ITER_INIT, iter_slot, idx_slot, count_slot, 0,
            n->line, iter_col);

    int outer_mark = fc->local_count;
    LoopCtx loop;
    memset(&loop, 0, sizeof loop);
    loop.parent = fc->loop;
    loop.local_mark = outer_mark;
    loop.handler_depth = fc->handler_depth;
    loop.finally_depth = fc->finally_depth;
    fc->loop = &loop;

    begin_scope(fc);
    int var_slot = declare_local(fc, n->name, n->name_len, n);
    int var_local_index = fc->local_count - 1;

    int loop_start = fc->proto->code_len;
    emit(fc, OP_ITER_NEXT, iter_slot, idx_slot, var_slot, count_slot, n);
    int jump_false = emit(fc, OP_JUMP_IF_FALSE, 0, 0, 0, 0, n);
    compile_block(fc, n->then_branch);

    int continue_ip = fc->proto->code_len;
    if (fc->locals[var_local_index].is_captured)
        emit(fc, OP_CLOSE, var_slot, 0, 0, 0, n);
    emit(fc, OP_JUMP, loop_start, 0, 0, 0, n);
    for (int i = 0; i < loop.continue_count; i++)
        patch_jump(fc, loop.continue_patches[i], continue_ip);

    end_scope(fc, outer_mark, n);
    int exit_ip = fc->proto->code_len;
    emit(fc, OP_CLEAR, iter_slot, 0, 0, 0, n);
    emit(fc, OP_CLEAR, idx_slot, 0, 0, 0, n);
    emit(fc, OP_CLEAR, count_slot, 0, 0, 0, n);
    patch_jump(fc, jump_false, exit_ip);
    for (int i = 0; i < loop.break_count; i++)
        patch_jump(fc, loop.break_patches[i], exit_ip);

    fc->loop = loop.parent;
    free(loop.break_patches);
    free(loop.continue_patches);
}

static void compile_try(FnCompiler *fc, Node *n) {
    int base_depth = fc->handler_depth;
    int slot_mark = fc->next_slot;
    int try_ip = emit(fc, OP_TRY_BEGIN, -1, -1, -1, slot_mark, n);

    fc->handler_depth = base_depth + 1;
    if (n->then_branch) compile_block(fc, n->then_branch);
    emit(fc, OP_TRY_FINISH, 0, 0, 0, 0, n);

    int catch_ip = -1;
    int has_finally = n->finally_branch != NULL;
    if (n->else_branch) {
        catch_ip = fc->proto->code_len;
        int mark = fc->local_count;
        begin_scope(fc);
        int catch_slot = declare_local(fc, n->name, n->name_len, n);
        /* Pesan error sudah didorong VM ke operand stack saat lompat ke catch. */
        emit(fc, OP_SET_LOCAL, catch_slot, 0, 0, 0, n);
        fc->handler_depth = has_finally ? base_depth + 1 : base_depth;
        compile_block(fc, n->else_branch);
        end_scope(fc, mark, n->else_branch);
        if (has_finally) emit(fc, OP_TRY_FINISH, 0, 0, 0, 0, n);
    }

    int finally_ip = -1;
    if (has_finally) {
        finally_ip = fc->proto->code_len;
        fc->handler_depth = base_depth + 1;
        FinallyCtx fctx = { .line = n->finally_branch->line,
                            .parent = fc->finally_ctx };
        fc->finally_ctx = &fctx;
        fc->finally_depth++;
        compile_block(fc, n->finally_branch);
        fc->finally_depth--;
        fc->finally_ctx = fctx.parent;
        emit(fc, OP_FINALLY_END, 0, 0, 0, 0, n->finally_branch);
    }

    int after_ip = fc->proto->code_len;
    fc->handler_depth = base_depth;
    fc->proto->code[try_ip].a = catch_ip;
    fc->proto->code[try_ip].b = finally_ip;
    fc->proto->code[try_ip].c = after_ip;
}

static void compile_with_item(FnCompiler *fc, Node *n, int idx) {
    if (idx >= n->manager_count) {
        if (n->then_branch) compile_block(fc, n->then_branch);
        return;
    }

    compile_expr(fc, n->managers[idx]);
    int exit_slot = alloc_hidden_slot(fc);
    emit_at(fc, OP_WITH_PREPARE, exit_slot, 0, 0, 0, n->line, n->col);
    /* Panggil __enter__() tanpa argumen lewat jalur call biasa agar fungsi
     * bytecode/AST berjalan sama. Kolom 1 meniru eval_call_value AST. */
    emit_at(fc, OP_CALL, 0, -1, 0, 0, n->line, 1);

    int slot_mark = fc->next_slot;
    int local_mark = fc->local_count;
    begin_scope(fc);
    if (n->manager_aliases && n->manager_aliases[idx]) {
        int slot = declare_local(fc, n->manager_aliases[idx],
                                 n->manager_alias_lens[idx], n);
        emit(fc, OP_SET_LOCAL, slot, 0, 0, 0, n);
    } else {
        emit(fc, OP_POP, 0, 0, 0, 0, n);
    }

    int push_ip = emit(fc, OP_WITH_PUSH, slot_mark, exit_slot, -1, -1, n);
    int base_depth = fc->handler_depth;
    fc->handler_depth = base_depth + 1;
    compile_with_item(fc, n, idx + 1);
    fc->handler_depth = base_depth;
    end_scope(fc, local_mark, n);

    emit(fc, OP_WITH_NORMAL, 0, 0, 0, 0, n);

    int cleanup_ip = fc->proto->code_len;
    emit(fc, OP_GET_LOCAL, exit_slot, 0, 0, 0, n);
    emit_at(fc, OP_WITH_EXIT_ARG, 0, 0, 0, 0, n->line, 1);
    emit_at(fc, OP_CALL, 1, -1, 0, 0, n->line, 1);
    emit(fc, OP_POP, 0, 0, 0, 0, n);
    emit(fc, OP_WITH_EXIT_END, 0, 0, 0, 0, n);

    int after_ip = fc->proto->code_len;
    fc->proto->code[push_ip].c = cleanup_ip;
    fc->proto->code[push_ip].d = after_ip;
}

static void compile_with(FnCompiler *fc, Node *n) {
    if (!n->manager_count) {
        if (n->then_branch) compile_block(fc, n->then_branch);
        return;
    }
    compile_with_item(fc, n, 0);
}

static void compile_stmt(FnCompiler *fc, Node *n) {
    if (!n) return;
    switch (n->type) {
        case NODE_LET:
            compile_expr(fc, n->value);
            emit_define_name(fc, n->name, n->name_len, n);
            break;
        case NODE_ASSIGN: {
            compile_expr(fc, n->value);
            int col = 0;
            line_col_for_stmt(n, n->value, &col);
            emit_set_name_at(fc, n->name, n->name_len, n->line, col);
            break;
        }
        case NODE_INDEX_ASSIGN: {
            Node *target = n->left;
            compile_expr(fc, target->left);
            if (target->type == NODE_INDEX) {
                compile_expr(fc, target->right);
            } else if (target->type == NODE_MEMBER) {
                emit(fc, OP_CONST,
                     proto_add_const(fc->proto,
                                     value_string(target->name, target->name_len)),
                     0, 0, 0, target);
            } else {
                unsupported(n, "assignment index");
            }
            compile_expr(fc, n->value);
            emit(fc, OP_SET_INDEX, 0, 0, 0, 0, n);
            break;
        }
        case NODE_MEMBER_ASSIGN: {
            Node *target = n->left;
            compile_expr(fc, target->left);
            compile_expr(fc, n->value);
            emit(fc, OP_SET_MEMBER,
                 add_name_const(fc, target->name, target->name_len),
                 0, 0, 0, n);
            break;
        }
        case NODE_COMPOUND_ASSIGN: {
            if (!n->left) {
                int local = resolve_local(fc, n->name, n->name_len);
                int up = local < 0 ? resolve_upvalue(fc, n->name, n->name_len) : -1;
                if (local >= 0)
                    emit(fc, OP_GET_LOCAL, fc->locals[local].slot, 0, 0, 0, n);
                else if (up >= 0)
                    emit(fc, OP_GET_UPVALUE, up, 0, 0, 0, n);
                else
                    emit(fc, OP_GET_COMPOUND_GLOBAL,
                         add_name_const(fc, n->name, n->name_len),
                         0, 0, 0, n);
                compile_expr(fc, n->value);
                VmOp op = binary_opcode(n->op);
                if (op == OP_OP_COUNT) unsupported(n, "operator compound assignment");
                emit(fc, op, 0, 0, 0, 0, n);
                emit_set_name(fc, n->name, n->name_len, n);
                break;
            }
            Node *target = n->left;
            compile_expr(fc, target->left);
            Node *pos_node = target->left;
            int is_member = 0;
            if (target->type == NODE_INDEX) {
                compile_expr(fc, target->right);
                pos_node = target->right;
            } else if (target->type == NODE_MEMBER) {
                emit(fc, OP_CONST,
                     proto_add_const(fc->proto,
                                     value_string(target->name, target->name_len)),
                     0, 0, 0, target);
                is_member = 1;
            } else {
                unsupported(n, "compound assignment");
            }
            int get_col = 0;
            line_col_for_stmt(n, pos_node, &get_col);
            emit_at(fc, OP_COMPOUND_GET, 0, 0, 0, is_member, n->line, get_col);
            compile_expr(fc, n->value);
            VmOp op = binary_opcode(n->op);
            if (op == OP_OP_COUNT) unsupported(n, "operator compound assignment");
            emit(fc, op, 0, 0, 0, 0, n);
            emit(fc, OP_COMPOUND_SET, 0, 0, 0, is_member, n);
            break;
        }
        case NODE_CLASS: {
            if (n->left) compile_expr(fc, n->left);
            else emit(fc, OP_NIL, 0, 0, 0, 0, n);
            for (int i = 0; i < n->arg_count; i++) {
                Node *m = n->args[i];
                emit(fc, OP_CONST,
                     proto_add_const(fc->proto,
                                     value_string(m->name, m->name_len)),
                     0, 0, 0, m);
                int kind;
                if (m->type == NODE_FUNC) {
                    kind = m->is_static ? 1 : 0;
                    emit(fc, OP_CONST,
                         proto_add_const(fc->proto, value_number(kind)),
                         0, 0, 0, m);
                    compile_function(fc, m);
                } else {
                    kind = m->is_static ? 3 : 2;
                    emit(fc, OP_CONST,
                         proto_add_const(fc->proto, value_number(kind)),
                         0, 0, 0, m);
                    compile_expr(fc, m->value);
                }
            }
            emit(fc, OP_MAKE_CLASS, n->arg_count,
                 add_name_const(fc, n->name, n->name_len), 0, 0,
                 n->left ? n->left : n);
            emit_define_name(fc, n->name, n->name_len, n);
            break;
        }
        case NODE_FUNC:
            if (!n->name) {
                compile_function(fc, n);
                emit(fc, OP_POP, 0, 0, 0, 0, n);
            } else if (is_global_scope(fc)) {
                compile_function(fc, n);
                emit_define_name(fc, n->name, n->name_len, n);
            } else {
                int slot = declare_local(fc, n->name, n->name_len, n);
                compile_function(fc, n);
                emit(fc, OP_SET_LOCAL, slot, 0, 0, 0, n);
            }
            break;
        case NODE_RETURN: {
            if (fc->finally_ctx) {
                if (n->value) compile_expr(fc, n->value);
                else emit(fc, OP_NIL, 0, 0, 0, 0, n);
                emit(fc, OP_FINALLY_VIOLATION, 0, fc->finally_ctx->line,
                     0, 0, n);
                break;
            }
            if (n->value) compile_expr(fc, n->value);
            else emit(fc, OP_NIL, 0, 0, 0, 0, n);
            int msg_line = fc->top_stmt_line ? fc->top_stmt_line : n->line;
            emit(fc, OP_RETURN, fc->is_script ? msg_line : 0, 0, 0, 0, n);
            break;
        }
        case NODE_IF:
            compile_if(fc, n);
            break;
        case NODE_WHILE:
            compile_while(fc, n);
            break;
        case NODE_FOR:
            compile_for(fc, n);
            break;
        case NODE_BREAK:
        case NODE_CONTINUE:
            if (fc->finally_ctx &&
                (!fc->loop || fc->loop->finally_depth < fc->finally_depth)) {
                emit(fc, OP_FINALLY_VIOLATION, 1, fc->finally_ctx->line,
                     0, 0, n);
                break;
            }
            if (!fc->loop) {
                int msg_line = fc->top_stmt_line ? fc->top_stmt_line : n->line;
                emit(fc, OP_BREAK_OUTSIDE, msg_line, 0, 0, 0, n);
                break;
            }
            emit_scope_closes_to(fc, fc->loop->local_mark, n);
            {
                int unwind = fc->handler_depth > fc->loop->handler_depth;
                int at = unwind
                    ? emit(fc, OP_UNWIND_JUMP, 0, fc->loop->handler_depth,
                           0, 0, n)
                    : emit(fc, OP_JUMP, 0, 0, 0, 0, n);
                if (n->type == NODE_BREAK)
                    loop_add_patch(&fc->loop->break_patches,
                                   &fc->loop->break_count,
                                   &fc->loop->break_cap, at);
                else
                    loop_add_patch(&fc->loop->continue_patches,
                                   &fc->loop->continue_count,
                                   &fc->loop->continue_cap, at);
            }
            break;
        case NODE_BLOCK:
            compile_block(fc, n);
            break;
        case NODE_IMPORT: {
            int spec_const = add_name_const(fc, n->start, n->length);
            if (n->symbol_count <= 0) {
                emit(fc, OP_IMPORT, spec_const, -1, -1, 0, n);
            } else {
                for (int i = 0; i < n->symbol_count; i++) {
                    int sym_const = add_name_const(fc, n->symbols[i], n->symbol_lens[i]);
                    int alias_const = -1;
                    if (n->aliases && n->aliases[i])
                        alias_const = add_name_const(fc, n->aliases[i], n->alias_lens[i]);
                    emit(fc, OP_IMPORT, spec_const, sym_const, alias_const, 0, n);
                }
            }
            break;
        }
        case NODE_TRY:
            compile_try(fc, n);
            break;
        case NODE_WITH:
            compile_with(fc, n);
            break;
        default:
            compile_expr(fc, n);
            emit(fc, OP_POP, 0, 0, 0, 0, n);
            break;
    }
}

static void compile_function(FnCompiler *fc, Node *n) {
    int proto_index = -1;
    char namebuf[256];
    const char *fname = "<fn>";
    if (n->name && n->name_len > 0) {
        int nl = n->name_len < (int)sizeof(namebuf) - 1 ? n->name_len : (int)sizeof(namebuf) - 1;
        memcpy(namebuf, n->name, (size_t)nl);
        namebuf[nl] = '\0';
        fname = namebuf;
    }
    Proto *p = program_add_proto(fc->program, &proto_index, fname);
    p->is_script = 0;
    p->is_async = n->is_async ? 1 : 0;
    p->arity = n->arg_count;
    p->param_count = n->arg_count;
    int required = n->arg_count;
    while (required > 0 && n->args[required - 1]->value) required--;
    p->required_params = required;
    if (n->arg_count > 0) {
        p->param_names = calloc((size_t)n->arg_count, sizeof(char *));
        p->param_name_lens = calloc((size_t)n->arg_count, sizeof(int));
        if (!p->param_names || !p->param_name_lens) {
            cp_report("Error: out of memory compiling bytecode\n");
            cp_abort();
        }
        for (int i = 0; i < n->arg_count; i++) {
            Node *param = n->args[i];
            p->param_names[i] = malloc((size_t)param->name_len + 1);
            if (!p->param_names[i]) {
                cp_report("Error: out of memory compiling bytecode\n");
                cp_abort();
            }
            memcpy(p->param_names[i], param->name, (size_t)param->name_len);
            p->param_names[i][param->name_len] = '\0';
            p->param_name_lens[i] = param->name_len;
        }
    }

    FnCompiler child;
    memset(&child, 0, sizeof child);
    child.enclosing = fc;
    child.program = fc->program;
    child.proto = p;
    child.is_script = 0;
    child.scope_depth = 1;
    child.next_slot = n->arg_count;
    if (child.next_slot > p->max_slots) p->max_slots = child.next_slot;

    /* Prolog default parameter: argumen yang tidak diberikan dievaluasi di
     * scope fungsi memakai parameter sebelumnya. */
    for (int i = 0; i < n->arg_count; i++) {
        Node *param = n->args[i];
        if (param->value) {
            emit(&child, OP_PROVIDED, i, 0, 0, 0, param);
            int jump_skip = emit(&child, OP_JUMP_IF_TRUE, 0, 0, 0, 0, param);
            compile_expr(&child, param->value);
            emit(&child, OP_SET_LOCAL, i, 0, 0, 0, param);
            patch_jump(&child, jump_skip, child.proto->code_len);
        }
        add_local_entry(&child, param->name, param->name_len, i);
    }

    Node *body = n->then_branch;
    if (body) {
        predeclare_body(&child, body);
        for (int i = 0; i < body->stmt_count; i++) {
            child.top_stmt_line = body->stmts[i]->line;
            compile_stmt(&child, body->stmts[i]);
        }
    }
    p->max_slots = child.next_slot;
    emit(&child, OP_NIL, 0, 0, 0, 0, NULL);
    emit(&child, OP_RETURN, 0, 0, 0, 0, NULL);
    free(child.locals);

    emit(fc, OP_MAKE_CLOSURE, proto_index, 0, 0, 0, n);
}

Program *compile_program(Node *program) {
    Program *prog = program_new();
    if (!prog) {
        cp_report("Error: out of memory compiling bytecode\n");
        cp_abort();
    }
    int root_index = -1;
    Proto *root = program_add_proto(prog, &root_index, "<script>");
    root->is_script = 1;
    root->arity = 0;

    FnCompiler root_fc;
    memset(&root_fc, 0, sizeof root_fc);
    root_fc.program = prog;
    root_fc.proto = root;
    root_fc.is_script = 1;
    root_fc.scope_depth = 0;

    if (program->type == NODE_PROGRAM) {
        for (int i = 0; i < program->stmt_count; i++) {
            Node *st = program->stmts[i];
            if (st && st->is_exported && st->name && st->name_len > 0)
                program_add_export(prog, st->name, st->name_len);
            root_fc.top_stmt_line = st->line;
            compile_stmt(&root_fc, st);
        }
    } else {
        root_fc.top_stmt_line = program->line;
        compile_stmt(&root_fc, program);
    }
    root->max_slots = root_fc.next_slot;
    emit(&root_fc, OP_NIL, 0, 0, 0, 0, NULL);
    emit(&root_fc, OP_RETURN, 0, 0, 0, 0, NULL);
    free(root_fc.locals);
    return prog;
}
