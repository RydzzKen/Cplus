#ifndef CPLUS_VM_H
#define CPLUS_VM_H

#include "ast.h"
#include "bytecode.h"
#include "env.h"

/* Jalankan program bytecode (Fase 1). Env `globals` dipakai untuk
 * binding top-level; kepemilikan Env tetap milik pemanggil.
 * Mengembalikan nilai hasil eksekusi script (biasanya nil). */
Value vm_run_program(Program *program, Env *globals);

/* Compile + jalankan AST yang sudah diparse (untuk modul/import). */
void vm_run_parsed(Node *prog, Env *globals);

/* Panggil closure bytecode secara sinkron. Argumen `args` dipinjam
 * (pemanggil tetap memilikinya); nama keyword `names[i]` NULL untuk
 * argumen posisional. Mengembalikan Value milik pemanggil. */
Value vm_call_function(Value fn_value, Value *args, const char *const *names,
                       const int *lens, int nargs, int line, int col);
Value vm_call_bound_method(Value bm_value, Value *args,
                           const char *const *names, const int *lens,
                           int nargs, int line, int col);
int vm_value_func_name(Value v, const char **name, int *len);
int vm_value_func_is_async(Value v);

#endif
