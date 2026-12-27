#ifndef CPLUS_PARSER_H
#define CPLUS_PARSER_H

#include "ast.h"

typedef struct {
    Token  *tokens;
    int     count;
    int     pos;
    int     block_depth;   /* 0 di top-level; >0 di dalam blok/fungsi */
    int     in_method;     /* 1 saat memparse body method (super valid) */
} Parser;

Node *parse(const char *source);
Node *parse_expression_source(const char *source, int line);

/* Fork-safety: reset sumber parser TLS di proses child. */
void parser_after_fork_child(void);

#endif
