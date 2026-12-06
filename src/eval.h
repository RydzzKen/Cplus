#ifndef CPLUS_EVAL_H
#define CPLUS_EVAL_H

#include "ast.h"
#include "env.h"

void eval_program(Node *prog, Env *env);
void eval_repl(Node *prog, Env *env);   /* seperti eval_program, tapi menampilkan hasil ekspresi */
void eval_reset(void);
void eval_set_args(int argc, char **argv);   /* argumen skrip untuk argc() / arg(i) */                  /* bersihkan state setelah error (REPL) */

#endif
