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

/* Kolom 1-based token yang mulai di start: jarak byte dari newline
 * terakhir sebelum start (BOM di awal file tidak dihitung). Tab dihitung
 * satu kolom, sama seperti spasi-padding caret di renderer. */
static int col_at(const char *source, int start) {
    int ls = start;
    while (ls > 0 && source[ls - 1] != '\n') ls--;
    int col = start - ls + 1;
    if (ls == 0 && start >= 3 &&
        (unsigned char)source[0] == 0xEF &&
        (unsigned char)source[1] == 0xBB &&
        (unsigned char)source[2] == 0xBF)
        col -= 3;
    return col < 1 ? 1 : col;
}

static Token make_token(Lexer *lx, TokenType type, int start, int length) {
    Token t;
    t.type = type;
    t.start = lx->source + start;
    t.length = length;
    t.line = lx->line;
    t.col = col_at(lx->source, start);
    t.ival = 0;
    t.fval = 0;
    return t;
}

static int is_ident_start(char c) { return isalpha((unsigned char)c) || c == '_'; }
static int is_ident_char(char c)  { return isalnum((unsigned char)c) || c == '_'; }

/* Frame pemindaian interpolasi: string bersarang atau ekspresi ${...}.
 * depth pada frame ekspresi menghitung kurung kurawal di dalam ekspresi,
 * termasuk kurawal pembuka interpolasi itu sendiri (awal = 1). */
typedef struct { int is_string; char quote; int depth; } InterpFrame;

/* Cari '}' penutup ${...} di dalam satu token string (batas len), mulai dari
 * start (tepat setelah "${"). String bersarang (termasuk yang memakai kutip
 * yang sama dengan string luar) dan kurawal di dalam ekspresi dilewati dengan
 * sadar, jadi penutup yang benar ketemu; '}' di dalam string bersarang adalah
 * isi string biasa. Kalau ada '}' yang menutup '{' di dalam ekspresi (literal
 * dict), *internal diset 1: itu kasus "ekspresi mengandung '}'" yang memang
 * belum didukung, dan pemanggil melaporkan diagnosis khusus untuk itu.
 * Mengembalikan indeks '}' penutup, atau -1 kalau tidak ada. */
int lexer_find_interp_close(const char *s, int len, int start, int *internal) {
    InterpFrame fr[64];
    int n = 0;
    *internal = 0;
    fr[n++] = (InterpFrame){ 0, 0, 1 };
    for (int j = start; j < len; ) {
        InterpFrame *top = &fr[n - 1];
        char c = s[j];
        if (top->is_string) {
            if (c == '\\' && j + 1 < len) { j += 2; continue; }
            if (c == '$' && j + 1 < len && s[j + 1] == '$') { j += 2; continue; }
            if (c == '$' && j + 1 < len && s[j + 1] == '{') {
                if (n >= 64) return -1;
                fr[n++] = (InterpFrame){ 0, 0, 1 };
                j += 2;
                continue;
            }
            if (c == top->quote) n--;
            j++;
            continue;
        }
        if (c == '#') { while (j < len && s[j] != '\n') j++; continue; }
        if (c == '\\' && j + 1 < len) { j += 2; continue; }
        if (c == '"' || c == '\'') {
            if (n >= 64) return -1;
            fr[n++] = (InterpFrame){ 1, c, 0 };
            j++;
            continue;
        }
        if (c == '{') { top->depth++; j++; continue; }
        if (c == '}') {
            top->depth--;
            if (top->depth == 0) {
                n--;
                if (n == 0) return j;
            } else if (n == 1) {
                *internal = 1;                       /* menutup '{' di dalam ekspresi */
            }
            j++;
            continue;
        }
        j++;
    }
    return -1;
}

/* Pindai token string mulai dari kutip buka di source[start] dengan sadar
 * interpolasi: di dalam ${...}, kutip yang sama dengan kutip luar membuka
 * string bersarang, bukan menutup string luar ("${f("x")}" adalah satu token
 * utuh). Mengembalikan indeks kutip tutup luar, atau -1 bila tak ditemukan:
 * EOF, atau newline di dalam string bersarang-sekutip-luar (kemungkinan besar
 * ${ yang benar-benar tak tertutup diikuti kode baris berikutnya, jadi
 * pemindai naif dipakai sebagai fallback supaya diagnosisnya tetap tepat). */
static int scan_string_end(const char *source, int start) {
    char outer = source[start];
    InterpFrame fr[64];
    int n = 0;
    fr[n++] = (InterpFrame){ 1, outer, 0 };
    int p = start + 1;
    while (source[p]) {
        InterpFrame *top = &fr[n - 1];
        char c = source[p];
        if (top->is_string) {
            if (c == '\\' && source[p + 1]) { p += 2; continue; }
            if (c == '$' && source[p + 1] == '$') { p += 2; continue; }
            if (c == '$' && source[p + 1] == '{') {
                if (n >= 64) return -1;
                fr[n++] = (InterpFrame){ 0, 0, 1 };
                p += 2;
                continue;
            }
            if (c == '\n' && top->quote == outer && n > 1) return -1;
            if (c == top->quote) { n--; p++; if (n == 0) return p - 1; continue; }
            p++;
            continue;
        }
        if (c == '#') { while (source[p] && source[p] != '\n') p++; continue; }
        if (c == '\\' && source[p + 1]) { p += 2; continue; }
        if (c == '"' || c == '\'') {
            if (n >= 64) return -1;
            fr[n++] = (InterpFrame){ 1, c, 0 };
            p++;
            continue;
        }
        if (c == '{') { top->depth++; p++; continue; }
        if (c == '}') { if (--top->depth == 0) n--; p++; continue; }
        p++;
    }
    return -1;
}

/* Periksa interpolasi ${...} dalam satu token string yang baru selesai
 * dipindai (isi = source[start+1 .. start+len]). String bersarang di dalam
 * ${...} boleh memakai kutip yang sama dengan string luar: tokennya sudah
 * utuh dari scan_string_end. Yang dilaporkan di sini hanya '}' di dalam
 * ekspresi (literal dict). ${ yang benar-benar tak tertutup dibiarkan untuk
 * dilaporkan parser. */
static void check_string_interp(const char *source, int start, int len, int start_line) {
    const char *s = source + start + 1;
    int line = start_line;
    for (int i = 0; i < len; ) {
        char c = s[i];
        if (c == '\n') { line++; i++; continue; }
        if (c == '\\' && i + 1 < len) { if (s[i + 1] == '\n') line++; i += 2; continue; }
        if (c == '$' && i + 1 < len && s[i + 1] == '$') { i += 2; continue; }
        if (c == '$' && i + 1 < len && s[i + 1] == '{') {
            int internal = 0;
            int j = lexer_find_interp_close(s, len, i + 2, &internal);
            if (j < 0) return;   /* tak tertutup: parser yang melaporkan */
            if (internal) {
                cp_report("Parse error line %d: expression inside ${...} cannot contain '}'\n"
                          "  hint: compute it first and store the result in a variable\n", line);
                cp_abort();
            }
            for (int k = i; k <= j; k++) if (s[k] == '\n') line++;
            i = j + 1;
            continue;
        }
        i++;
    }
}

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
            /* parse angka: akumulasi unsigned dengan batas magnitudo
             * 9223372036854775808 (INT64_MIN) supaya literal batas tidak
             * memicu overflow. */
            const unsigned long long limit = 9223372036854775808ULL;
            unsigned long long val = 0;
            int too_large = 0;
            for (int i = 0; i < t.length; i++) {
                unsigned int digit = (unsigned int)(t.start[i] - '0');
                if (val > (limit - digit) / 10) { too_large = 1; break; }
                val = val * 10 + digit;
            }
            if (too_large) {
                cp_error_pos_set(t.line, t.col);
                cp_report("Parse error line %d: integer literal too large (max 9223372036854775807)\n",
                          t.line);
                cp_abort();
            }
            /* 9223372036854775808 hanya bermakna sebagai magnitudo
             * INT64_MIN. Simpan sebagai INT64_MIN; parser menolak token
             * ini sebagai literal positif dan hanya menerimanya sesudah
             * unary minus. */
            t.ival = (val == limit) ? INT64_MIN : (int64_t)val;
            return t;
        }

        /* literal bytes: b"..." atau b'...' (tanpa interpolasi, boleh NUL) */
        if ((c == 'b' || c == 'B') && (peek_next(lx) == '"' || peek_next(lx) == '\'')) {
            int start = lx->pos;
            int start_line = lx->line;
            advance(lx);                    /* b */
            char quote = peek(lx);
            advance(lx);                    /* kutip buka */
            while (peek(lx) != '\0' && peek(lx) != quote) {
                if (peek(lx) == '\\' && peek_next(lx) != '\0') {
                    advance(lx);
                    if (peek(lx) == '\n') lx->line++;
                    advance(lx);
                    continue;
                }
                if (peek(lx) == '\n') lx->line++;
                advance(lx);
            }
            if (peek(lx) != quote) {
                cp_error_pos_set(start_line, col_at(lx->source, start));
                cp_report("Parse error line %d: unclosed bytes literal (missing closing '%c')\n",
                          start_line, quote);
                cp_abort();
            }
            advance(lx);                    /* kutip tutup */
            Token t = make_token(lx, TOK_BYTES, start, lx->pos - start);
            t.line = start_line;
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
            /* Pemindaian sadar interpolasi dulu: string bersarang di dalam
             * ${...} boleh memakai kutip yang sama dengan kutip luar. Kalau
             * gagal (EOF / newline di string bersarang sekutip-luar), fallback
             * ke pemindaian naif supaya diagnosis tak-tertutupnya tetap tepat. */
            int end = scan_string_end(lx->source, start);
            if (end >= 0) {
                for (int k = start; k < end; k++)
                    if (lx->source[k] == '\n') lx->line++;
                lx->pos = end;
                check_string_interp(lx->source, start, end - start - 1, start_line);
                advance(lx);
                return make_token(lx, TOK_STRING, start, lx->pos - start);
            }
            advance(lx);
            while (peek(lx) != '\0' && peek(lx) != quote) {
                if (peek(lx) == '\\' && peek_next(lx) != '\0') {
                    advance(lx);                    /* \" \\ \n ...: lewati karakter setelah backslash */
                }
                if (peek(lx) == '\n') lx->line++;
                advance(lx);
            }
            if (peek(lx) != quote) {
                cp_error_pos_set(start_line, col_at(lx->source, start));
                cp_report("Parse error line %d: unclosed string literal (missing closing '%c')\n",
                          start_line, quote);
                cp_abort();
            }
            check_string_interp(lx->source, start, lx->pos - start - 1, start_line);
            advance(lx);
            /* token termasuk tanda kutip */
            return make_token(lx, TOK_STRING, start, lx->pos - start);
        }

        /* operator dua karakter dulu */
        int start = lx->pos;
        if (c == '>' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_GE, start, 2); }
        if (c == '<' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_LE, start, 2); }
        if (c == '+' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_PLUS_ASSIGN, start, 2); }
        if (c == '-' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_MINUS_ASSIGN, start, 2); }
        if (c == '*' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_STAR_ASSIGN, start, 2); }
        if (c == '/' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_SLASH_ASSIGN, start, 2); }
        if (c == '%' && peek_next(lx) == '=') { advance(lx); advance(lx); return make_token(lx, TOK_PERCENT_ASSIGN, start, 2); }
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
                cp_error_pos_set(lx->line, col_at(lx->source, start));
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
