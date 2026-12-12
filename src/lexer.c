#include "lexer.h"
#include "error.h"
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

void lexer_init(Lexer *lx, const char *source) {
    lx->source = source;
    lx->pos = 0;
    /* lewati UTF-8 BOM kalau ada */
    if ((unsigned char)source[0] == 0xEF &&
        (unsigned char)source[1] == 0xBB &&
        (unsigned char)source[2] == 0xBF)
        lx->pos = 3;
    lx->line = 1;
}

static char peek(Lexer *lx)        { return lx->source[lx->pos]; }
static char peek_next(Lexer *lx)   { return lx->source[lx->pos + 1]; }
static char advance(Lexer *lx)     { return lx->source[lx->pos++]; }

static Token make_token(Lexer *lx, TokenType type, int start, int length) {
    Token t;
    t.type = type;
    t.start = lx->source + start;
    t.length = length;
    t.line = lx->line;
    t.ival = 0;
    t.fval = 0;
    return t;
}

static int is_ident_start(char c) { return isalpha((unsigned char)c) || c == '_'; }
static int is_ident_char(char c)  { return isalnum((unsigned char)c) || c == '_'; }

Token lexer_next(Lexer *lx) {
    while (peek(lx) != '\0') {
        char c = peek(lx);

        /* spasi & tab: skip */
        if (c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f') { advance(lx); continue; }

        /* newline: token sendiri (pemisah statement) */
        if (c == '\n') {
            int start = lx->pos;
            advance(lx);
            Token t = make_token(lx, TOK_NEWLINE, start, 1);
            lx->line++;
            return t;
        }

        /* ';' juga pemisah statement, mis. print(1); print(2) */
        if (c == ';') {
            int start = lx->pos;
            advance(lx);
            return make_token(lx, TOK_NEWLINE, start, 1);
        }

        /* komentar '#' sampai newline */
        if (c == '#') {
            while (peek(lx) != '\0' && peek(lx) != '\n') advance(lx);
            continue;
        }

        /* number */
        if (isdigit((unsigned char)c)) {
            int start = lx->pos;
            while (isdigit((unsigned char)peek(lx))) advance(lx);
            int is_float = 0;
            if (peek(lx) == '.' && isdigit((unsigned char)peek_next(lx))) {
                is_float = 1;
                advance(lx);
                while (isdigit((unsigned char)peek(lx))) advance(lx);
            }
            if ((peek(lx) == 'e' || peek(lx) == 'E') &&
                (isdigit((unsigned char)peek_next(lx)) ||
                 ((peek_next(lx) == '+' || peek_next(lx) == '-') &&
                  isdigit((unsigned char)lx->source[lx->pos + 2])))) {
                is_float = 1;
                advance(lx);
                if (peek(lx) == '+' || peek(lx) == '-') advance(lx);
                while (isdigit((unsigned char)peek(lx))) advance(lx);
            }
            Token t = make_token(lx, is_float ? TOK_FLOAT : TOK_NUMBER, start, lx->pos - start);
            if (is_float) {
                char *num = malloc((size_t)t.length + 1);
                memcpy(num, t.start, (size_t)t.length);
                num[t.length] = '\0';
                t.fval = strtod(num, NULL);
                free(num);
                return t;
            }
            /* parse angka: akumulasi di long long supaya literal batas
             * seperti 2147483648 tidak memicu signed overflow. */
            long long val = 0;
            for (int i = 0; i < t.length; i++) {
                if (val > 2147483648LL) break;
                val = val * 10 + (t.start[i] - '0');
            }
            if (val > 2147483648LL) {
                cp_report("Parse error line %d: integer literal too large (max 2147483647)\n",
                          t.line);
                cp_abort();
            }
            /* 2147483648 hanya bermakna sebagai magnitudo -2147483648.
             * Simpan langsung sebagai INT_MIN agar unary minus di evaluator
             * tidak perlu menegasikan -2147483648 (yang juga overflow). */
            t.ival = (val == 2147483648LL) ? (-2147483647 - 1) : (int)val;
            return t;
        }

        /* identifier / keyword */
        if (is_ident_start(c)) {
            int start = lx->pos;
            while (is_ident_char(peek(lx))) advance(lx);
            int len = lx->pos - start;
            const char *s = lx->source + start;

            #define KW(str, tok) if (len == (int)strlen(str) && strncmp(s, str, len) == 0) return make_token(lx, tok, start, len)
            KW("let", TOK_LET);
            KW("if", TOK_IF);
            KW("else", TOK_ELSE);
            KW("while", TOK_WHILE);
            KW("for", TOK_FOR);
            KW("in", TOK_IN);
            KW("fn", TOK_FUNC);
            KW("async", TOK_ASYNC);
            KW("await", TOK_AWAIT);
            KW("import", TOK_IMPORT);
            KW("return", TOK_RETURN);
            KW("try", TOK_TRY);
            KW("catch", TOK_CATCH);
            KW("finally", TOK_FINALLY);
            KW("break", TOK_BREAK);
            KW("continue", TOK_CONTINUE);
            KW("and", TOK_AND);
            KW("or", TOK_OR);
            KW("not", TOK_NOT);
            KW("true", TOK_TRUE);
            KW("false", TOK_FALSE);
            KW("nil", TOK_NIL);
            #undef KW

            return make_token(lx, TOK_IDENT, start, len);
        }

        /* string "..." atau '...' (keduanya boleh multi-baris) */
        if (c == '"' || c == '\'') {
            char quote = c;
            int start = lx->pos;
            int start_line = lx->line;
            advance(lx);
            while (peek(lx) != '\0' && peek(lx) != quote) {
                if (peek(lx) == '\\' && peek_next(lx) != '\0') {
                    advance(lx);                    /* \" \\ \n ...: lewati karakter setelah backslash */
                }
                if (peek(lx) == '\n') lx->line++;
                advance(lx);
            }
            if (peek(lx) != quote) {
                cp_report("Parse error line %d: unclosed string literal (missing closing '%c')\n",
                          start_line, quote);
                cp_abort();
            }
            advance(lx);
            /* token termasuk tanda kutip */
            return make_token(lx, TOK_STRING, start, lx->pos - start);
        }

        /* operator dua karakter dulu */
        int start = lx->pos;
        if (c == '>' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_GE, start, 2); }
        if (c == '<' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_LE, start, 2); }
        if (c == '=' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_EQEQ, start, 2); }
        if (c == '!' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_NEQ, start, 2); }

        /* operator & punctuation satu karakter */
        advance(lx);
        switch (c) {
            case '+': return make_token(lx, TOK_PLUS,   start, 1);
            case '-': return make_token(lx, TOK_MINUS,  start, 1);
            case '*': return make_token(lx, TOK_STAR,   start, 1);
            case '/': return make_token(lx, TOK_SLASH,  start, 1);
            case '%': return make_token(lx, TOK_PERCENT, start, 1);
            case '>': return make_token(lx, TOK_GT,     start, 1);
            case '<': return make_token(lx, TOK_LT,     start, 1);
            case '=': return make_token(lx, TOK_ASSIGN, start, 1);
            case '(': return make_token(lx, TOK_LPAREN, start, 1);
            case ')': return make_token(lx, TOK_RPAREN, start, 1);
            case '{': return make_token(lx, TOK_LBRACE, start, 1);
            case '}': return make_token(lx, TOK_RBRACE, start, 1);
            case '[': return make_token(lx, TOK_LBRACKET, start, 1);
            case ']': return make_token(lx, TOK_RBRACKET, start, 1);
            case ':': return make_token(lx, TOK_COLON, start, 1);
            case ',': return make_token(lx, TOK_COMMA,  start, 1);
            case '.': return make_token(lx, TOK_DOT,    start, 1);
            default:
                if (isprint((unsigned char)c))
                    cp_report("Parse error line %d: unexpected character '%c'\n", lx->line, c);
                else
                    cp_report("Parse error line %d: unexpected character (byte 0x%02X)\n",
                              lx->line, (unsigned char)c);
                cp_abort();
        }
    }
    return make_token(lx, TOK_EOF, lx->pos, 0);
}

Token *lexer_tokenize(const char *source, int *count) {
    Lexer lx;
    lexer_init(&lx, source);
    int cap = 64, n = 0;
    Token *arr = malloc(sizeof(Token) * cap);
    while (1) {
        Token t = lexer_next(&lx);
        if (n >= cap) { cap *= 2; arr = realloc(arr, sizeof(Token) * cap); }
        arr[n++] = t;
        if (t.type == TOK_EOF) break;
    }
    *count = n;
    return arr;
}
