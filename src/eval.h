#ifndef CPLUS_EVAL_H
#define CPLUS_EVAL_H

#include "ast.h"
#include "env.h"

void eval_program(Node *prog, Env *env);
void eval_repl(Node *prog, Env *env);   /* seperti eval_program, tapi menampilkan hasil ekspresi */
void eval_reset(void);
void eval_set_args(int argc, char **argv);   /* argumen skrip untuk argc() / arg(i) */
/* Bersihkan state setelah error di REPL. */
/* Menjalankan Value fungsi dengan argumen yang dipinjam (thread coroutine). */
Value eval_call_value(Value fn, const Value *args, int nargs, int line);

/* Fase 0 fork-safety: reset TLS evaluator di proses child. */
void eval_after_fork_child(void);

#endif
