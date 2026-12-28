#ifndef CPLUS_EVAL_H
#define CPLUS_EVAL_H

#include "ast.h"
#include "env.h"

void eval_program(Node *prog, Env *env);
void eval_repl(Node *prog, Env *env);   /* seperti eval_program, tapi menampilkan hasil ekspresi */
void eval_reset(void);
void eval_set_args(int argc, char **argv);
int eval_arg_count(void);
const char *eval_arg_at(int index);   /* argumen skrip untuk argc() / arg(i) */
/* Menjalankan Value fungsi dengan argumen yang dipinjam (thread coroutine). */
Value eval_call_value(Value fn, const Value *args, int nargs, int line);
Value eval_call_value_ex(Value fn, const Value *args,
                         const char *const *names, const int *lens,
                         int nargs, int line);

/* ---------- operasi nilai inti bersama AST/VM ---------- */
const char *cp_value_type_name(Value v);
int cp_value_is_callable(Value v);
char *cp_value_to_text(Value v, int *out_len);
char *cp_value_to_text_ex(Value v, int line, int col, int *out_len);
int cp_value_truthy(Value v);
int cp_value_truthy_ex(Value v, int line, int col);
int cp_value_iter_hook(Value v, Value *out, int line, int col);
Value cp_super_member(struct ClassObj *owner, Value self,
                      const char *name, int name_len, int line, int col);
Value cp_binary_apply(TokenType op, Value l, Value r, int line, int col);
Value cp_member_get(Value obj, const char *name, int name_len, int line, int col);
void cp_member_set(Value obj, const char *name, int name_len, Value rhs, int line, int col);
Value cp_index_get(Value obj, Value key, int line, int col);
void cp_index_set(Value obj, Value key, Value rhs, int line, int col);
Value cp_compound_get(Value obj, Value key, int line, int col);
void cp_compound_set(Value obj, Value key, Value rhs, int line, int col);
Value cp_construct_class(Value cls_value, Value *args,
                         const char *const *names, const int *lens,
                         int nargs, int line, int col);
Value cp_invoke_bound_method(Value bm_value, Value *args,
                             const char *const *names, const int *lens,
                             int nargs, int line, int col);

/* ---------- native/module call (dipakai VM) ---------- */
Value cp_call_native_value(Value obj, const char *name, int name_len,
                           Value *args, int argc,
                           const char *const *names,
                           int line, int col);

/* ---------- builtin inti (argumen sudah dievaluasi, dipinjam) ---------- */
int cp_builtin_id_for_name(const char *name, int len);
const char *cp_builtin_name(int id);
/* Mengembalikan Value baru; args[] tetap milik pemanggil. */
Value cp_builtin_core(int id, Value *args, int argc, int line);
Value cp_set_method_core(Value set, const char *name, int len,
                         Value *args, int argc, int line, int has_kwargs);
void cp_set_method_validate(const char *name, int len, int argc,
                            int line, int has_kwargs);

/* ---------- jembatan fungsi AST/VM ---------- */
Value cp_call_ast_values(Value fn, Value *args, const char *const *names,
                         const int *lens, int nargs, int line, int col);
void cp_ast_validate_call(Value fn, const char *const *names,
                          const int *lens, int nargs, int line, int col);
int eval_depth_enter(int line);
void eval_depth_leave(void);
int eval_depth_get(void);
void eval_depth_set(int depth);
void eval_bind_file_constant(Env *env);

/* Fork-safety: reset TLS evaluator di proses child. */
void eval_after_fork_child(void);

#endif
