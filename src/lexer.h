#ifndef CPLUS_LEXER_H
#define CPLUS_LEXER_H

#include "token.h"

typedef struct {
    const char *source;
    int         pos;
    int         line;
} Lexer;

void   lexer_init(Lexer *lx, const char *source);
Token  lexer_next(Lexer *lx);
Token *lexer_tokenize(const char *source, int *count);

#endif
