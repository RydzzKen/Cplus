#ifndef CPLUS_DOTENV_H
#define CPLUS_DOTENV_H

#include "env.h"

/* Built-in `env` module. env.load(path) returns a dictionary of string values. */
Value dotenv_call(int line, const char *fn, int fnlen, Value *args, int argc);

#endif
