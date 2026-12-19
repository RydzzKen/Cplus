#ifndef CPLUS_TOKEN_H
#define CPLUS_TOKEN_H

#include <stddef.h>
#include <stdint.h>

/* ============================================================
 * TokenType — "kosakata" bahasa C+
 * ============================================================ */
typedef enum {
    /* literals */
    TOK_NUMBER,     /* 123        */
    TOK_FLOAT,      /* 3.14       */
    TOK_STRING,     /* "halo"     */
    TOK_BYTES,      /* b"..."     */
    TOK_TRUE,       /* true       */
    TOK_NIL,        /* nil        */
    TOK_FALSE,      /* false      */
    TOK_IDENT,      /* nama var / fungsi */

    /* keywords */
    TOK_LET,        /* let        */
    TOK_IF,         /* if         */
    TOK_WHILE,      /* while      */
    TOK_FOR,        /* for        */
    TOK_IN,         /* in         */
    TOK_ELSE,       /* else       */
    TOK_FUNC,       /* fn         */
    TOK_ASYNC,      /* async      */
    TOK_AWAIT,      /* await      */
    TOK_RETURN,     /* return     */
    TOK_IMPORT,     /* import     */
    TOK_TRY,        /* try        */
    TOK_CATCH,      /* catch      */
    TOK_FINALLY,    /* finally    */
    TOK_BREAK,      /* break      */
    TOK_CONTINUE,   /* continue   */
    TOK_AND,        /* and        */
    TOK_OR,         /* or         */
    TOK_NOT,        /* not        */

    /* operators */
    TOK_PLUS,       /* +          */
    TOK_MINUS,      /* -          */
    TOK_STAR,       /* *          */
    TOK_SLASH,      /* /          */
    TOK_PERCENT,    /* %          */
    TOK_PLUS_ASSIGN,   /* +=         */
    TOK_MINUS_ASSIGN,  /* -=         */
    TOK_STAR_ASSIGN,   /* *=         */
    TOK_SLASH_ASSIGN,  /* /=         */
    TOK_PERCENT_ASSIGN,/* %=         */
    TOK_GT,         /* >          */
    TOK_LT,         /* <          */
    TOK_GE,         /* >=         */
    TOK_LE,         /* <=         */
    TOK_EQEQ,       /* ==         */
    TOK_NEQ,        /* !=         */
    TOK_ASSIGN,     /* =          */

    /* punctuation */
    TOK_LPAREN,     /* (          */
    TOK_RPAREN,     /* )          */
    TOK_LBRACE,     /* {          */
    TOK_RBRACE,     /* }          */
    TOK_LBRACKET,   /* [          */
    TOK_RBRACKET,   /* ]          */
    TOK_COLON,      /* :          */
    TOK_COMMA,      /* ,          */
    TOK_DOT,        /* .          */
    TOK_NEWLINE,    /* \n         */

    /* special */
    TOK_EOF         /* akhir file */
} TokenType;

/* ============================================================
 * Token — satu "kata" hasil lexer
 * ============================================================ */
typedef struct {
    TokenType   type;   /* jenis token            */
    const char *start;  /* pointer ke source      */
    int         length; /* panjang teks di source */
    int         line;   /* baris (buat error msg) */
    int         col;    /* kolom 1-based dari awal baris, hitung byte (buat caret error) */

    /* nilai yang sudah di-parse (opsional, diisi lexer) */
    int64_t ival;       /* untuk TOK_NUMBER       */
    double fval;        /* untuk TOK_FLOAT        */
} Token;

/* ============================================================
 * Helper — nama token buat debugging
 * ============================================================ */
const char *token_type_name(TokenType type);

#endif /* CPLUS_TOKEN_H */
