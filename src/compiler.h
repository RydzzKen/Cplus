#ifndef CPLUS_COMPILER_H
#define CPLUS_COMPILER_H

#include "ast.h"
#include "bytecode.h"

/* Kompilasi AST program menjadi Program bytecode. Root proto berada di
 * indeks 0. Fitur yang belum didukung spike Fase 0 akan menghasilkan error
 * kompilasi yang jelas (bukan crash). */
Program *compile_program(Node *program);

#endif
