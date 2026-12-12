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

/* Cari '}' penutup ${...} dalam isi string (len karakter mulai s). Mengembalikan
 * indeks penutupnya, atau -1. *internal diset bila ada '}' di dalam ekspresi
 * yang menutup '{' (literal dict); '}' di dalam string bersarang adalah isi
 * string biasa. */
int lexer_find_interp_close(const char *s, int len, int start, int *internal);

#endif
