#ifndef CPLUS_PARSER_H
#define CPLUS_PARSER_H

#include "ast.h"

typedef struct {
    Token  *tokens;
    int     count;
    int     pos;
} Parser;

Node *parse(const char *source);
Node *parse_expression_source(const char *source, int line);

/* Fase 0 fork-safety: reset sumber parser TLS di proses child. */
void parser_after_fork_child(void);

#endif
