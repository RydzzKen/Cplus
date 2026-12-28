#include "parser.h"
#include "error.h"
#include "lexer.h"
#include "context.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static Token *peek(Parser *p) {
    Token *t = &p->tokens[p->pos];
    /* posisi token yang sedang dilihat parser: dipakai renderer error
     * untuk menaruh caret (barisnya harus cocok dengan pesan error) */
    cp_error_pos_set(t->line, t->col);
    return t;
}
static Token *advance(Parser *p) { return &p->tokens[p->pos++]; }
static CP_TLS NodeSource *g_parser_source = NULL;

static int check(Parser *p, TokenType t) { return peek(p)->type == t; }
static int match(Parser *p, TokenType t) {
    if (check(p, t)) { advance(p); return 1; }
    return 0;
}

/* Deskripsi token yang ramah dibaca untuk pesan error, mis. "end of file",
 * "'}'", "identifier 'nama'", atau "number 42". */
static const char *token_desc(Token *t) {
    static char buf[128];
    int max = 60;
    int n = t->length > max ? max : t->length;
    const char *ellipsis = t->length > max ? "..." : "";

    switch (t->type) {
        case TOK_EOF:
            return "end of file";
        case TOK_NEWLINE:
            return "a newline";
        case TOK_IDENT:
            snprintf(buf, sizeof buf, "identifier '%.*s%s'", n, t->start, ellipsis);
            return buf;
        case TOK_NUMBER:
        case TOK_FLOAT:
            snprintf(buf, sizeof buf, "number %.*s%s", n, t->start, ellipsis);
            return buf;
        case TOK_STRING:
        case TOK_BYTES: {
            /* isi string multi-baris diringkas agar pesan tetap satu baris */
            char text[64];
            int k = t->length > 50 ? 50 : t->length;
            for (int i = 0; i < k; i++) {
                char c = t->start[i];
                text[i] = (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
            }
            text[k] = '\0';
            snprintf(buf, sizeof buf, "string %s%s", text, t->length > k ? "..." : "");
            return buf;
        }
        default:
            if (t->length > 0) {
                snprintf(buf, sizeof buf, "'%.*s%s'", n, t->start, ellipsis);
                return buf;
            }
            return token_type_name(t->type);
    }
}

static void expect(Parser *p, TokenType t, const char *what) {
    if (match(p, t)) return;
    cp_report("Parse error line %d: expected %s, found %s\n",
            peek(p)->line, what, token_desc(peek(p)));
    cp_abort();
}

static void skip_newlines(Parser *p) {
    while (check(p, TOK_NEWLINE)) advance(p);
}

static Node *new_node(NodeType type, Token *tok) {
    Node *n = calloc(1, sizeof(Node));
    n->type = type;
    n->line = tok ? tok->line : 1;
    n->col = tok ? tok->col : 1;
    n->source = g_parser_source;
    return n;
}

/* Geser kolom semua node di pohon e sebesar delta (dipakai untuk
 * ekspresi interpolasi yang diparse dari potongan teks terpisah). */
static void shift_node_cols(Node *n, int delta) {
    if (!n || delta == 0) return;
    if (n->col > 0) n->col += delta;
    shift_node_cols(n->left, delta);
    shift_node_cols(n->right, delta);
    shift_node_cols(n->operand, delta);
    shift_node_cols(n->value, delta);
    shift_node_cols(n->cond, delta);
    shift_node_cols(n->then_branch, delta);
    shift_node_cols(n->else_branch, delta);
    shift_node_cols(n->finally_branch, delta);
    for (int i = 0; i < n->arg_count; i++) shift_node_cols(n->args[i], delta);
    for (int i = 0; i < n->manager_count; i++) shift_node_cols(n->managers[i], delta);
    for (int i = 0; i < n->stmt_count; i++) shift_node_cols(n->stmts[i], delta);
}

/* forward */
static Node *parse_expr(Parser *p);
static Node *parse_statement(Parser *p);
static Node *parse_block(Parser *p);
static Node *parse_postfix(Parser *p);
static Node *parse_class(Parser *p, Token *tok);
static int is_contextual(Token *t, const char *word);
static Node *parse_expression_source_mode(const char *source, int line, int in_method);

static int is_contextual(Token *t, const char *word) {
    int len = (int)strlen(word);
    return t->type == TOK_IDENT && t->length == len &&
           memcmp(t->start, word, (size_t)len) == 0;
}

/* ---------- string + interpolasi: "i = ${i}" ---------- */
/* nilai satu digit hex, atau -1 kalau bukan digit hex */
static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* baca n digit hex mulai dari start[from]; -1 kalau tidak lengkap/bukan hex */
static int read_hex(const char *start, int from, int len, int n) {
    if (from + n > len) return -1;
    int v = 0;
    for (int k = 0; k < n; k++) {
        int d = hex_digit(start[from + k]);
        if (d < 0) return -1;
        v = v * 16 + d;
    }
    return v;
}

/* tulis satu code point Unicode sebagai UTF-8 */
static void append_utf8(char *buf, int *o, unsigned cp) {
    if (cp < 0x80) {
        buf[(*o)++] = (char)cp;
    } else if (cp < 0x800) {
        buf[(*o)++] = (char)(0xC0 | (cp >> 6));
        buf[(*o)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        buf[(*o)++] = (char)(0xE0 | (cp >> 12));
        buf[(*o)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[(*o)++] = (char)(0x80 | (cp & 0x3F));
    } else {
        buf[(*o)++] = (char)(0xF0 | (cp >> 18));
        buf[(*o)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        buf[(*o)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        buf[(*o)++] = (char)(0x80 | (cp & 0x3F));
    }
}

/* Escape di literal string: \" \\ \n \t \r \$ \xNN \uXXXX dan \ooo;
 * escape lain
 * dibiarkan apa adanya (backslash tetap ada), supaya path seperti "C:\\dir"
 * tidak rusak. */
static Node *make_str_part(const char *start, int len, Token *t) {
    int line = t->line;
    Node *n = new_node(NODE_STRING, t);
    int has_esc = 0;
    for (int i = 0; i < len; i++) if (start[i] == '\\') { has_esc = 1; break; }
    if (!has_esc) {
        n->start = start;
        n->length = len;
        return n;
    }
    char *buf = malloc(len + 1);   /* sengaja tidak di-free: AST menunjuk ke sini */
    int o = 0;
    for (int i = 0; i < len; i++) {
        if (start[i] == '\\' && i + 1 < len) {
            char c = start[i + 1];
            char r = 0;
            if (c >= '0' && c <= '7') {
                int byte = c - '0';
                int digits = 1;
                while (digits < 3 && i + digits + 1 < len &&
                       start[i + digits + 1] >= '0' && start[i + digits + 1] <= '7') {
                    byte = byte * 8 + (start[i + digits + 1] - '0');
                    digits++;
                }
                if (byte == 0) {
                    cp_report("Parse error line %d: octal \\%03o NUL escape is not allowed "
                              "in a source string literal (runtime strings can contain NUL)\n",
                              line, byte);
                    cp_abort();
                }
                if (byte > 255) {
                    cp_report("Parse error line %d: octal escape must be at most \\377\n", line);
                    cp_abort();
                }
                buf[o++] = (char)byte;
                i += digits;
                continue;
            }
            switch (c) {
                case '"':  r = '"';  break;
                case '\'': r = '\''; break;
                case '\\': r = '\\'; break;
                case 'n':  r = '\n'; break;
                case 't':  r = '\t'; break;
                case 'r':  r = '\r'; break;
                case '$':  r = '$';  break;
                case 'x': {
                    /* \xNN: satu byte hex, mis. \x41 = 'A', \x1b = ESC */
                    int byte = read_hex(start, i + 2, len, 2);
                    if (byte >= 0) {
                        if (byte == 0) {
                            cp_report("Parse error line %d: \\x00 is not allowed in a source "
                                      "string literal (runtime strings can contain NUL)\n",
                                      line);
                            cp_abort();
                        }
                        buf[o++] = (char)byte;
                        i += 3;            /* lewati \\ x N N */
                        continue;
                    }
                    break;                 /* bukan dua digit hex: biarkan apa adanya */
                }
                case 'u': {
                    /* \uXXXX: satu code point Unicode, ditulis sebagai UTF-8 */
                    int cp = read_hex(start, i + 2, len, 4);
                    if (cp >= 0) {
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            /* high surrogate: butuh pasangan \uDC00-\uDFFF */
                            int lo = -1;
                            if (i + 7 < len && start[i + 6] == '\\' && start[i + 7] == 'u')
                                lo = read_hex(start, i + 8, len, 4);
                            if (lo < 0xDC00 || lo > 0xDFFF) {
                                cp_report("Parse error line %d: invalid \\u escape: high surrogate "
                                          "\\u%04X must be followed by a low surrogate\n", line, cp);
                                cp_abort();
                            }
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            i += 6;        /* lewati \\uXXXX pasangan low */
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            cp_report("Parse error line %d: invalid \\u escape: low surrogate "
                                      "\\u%04X without a high surrogate\n", line, cp);
                            cp_abort();
                        }
                        if (cp == 0) {
                            cp_report("Parse error line %d: \\u0000 is not allowed in a source "
                                      "string literal (runtime strings can contain NUL)\n",
                                      line);
                            cp_abort();
                        }
                        append_utf8(buf, &o, (unsigned)cp);
                        i += 5;            /* lewati \\ u X X X X */
                        continue;
                    }
                    break;                 /* bukan empat digit hex: biarkan apa adanya */
                }
            }
            if (r) { buf[o++] = r; i++; continue; }
        }
        buf[o++] = start[i];
    }
    buf[o] = '\0';
    n->start = buf;
    n->length = o;
    return n;
}

static Node *parse_string_literal(Token *t, int in_method) {
    const char *s = t->start + 1;      /* lewati kutip buka */
    int len = t->length - 2;           /* lewati kutip buka & tutup */
    if (len < 0) len = 0;              /* string tak tertutup */

    /* cek dulu: ada '$' ? kalau tidak, string biasa */
    int special = 0;
    for (int i = 0; i < len; i++) if (s[i] == '$') { special = 1; break; }
    if (!special) return make_str_part(s, len, t);

    Node *n = new_node(NODE_INTERP, t);
    int cap = 4;
    n->args = malloc(sizeof(Node*) * cap);
    n->arg_count = 0;

    int i = 0, lit = 0;                /* lit = awal potongan teks biasa */
    #define PUSH(part) do { \
        if (n->arg_count >= cap) { cap *= 2; n->args = realloc(n->args, sizeof(Node*) * cap); } \
        n->args[n->arg_count++] = (part); } while (0)

    while (i < len) {
        if (s[i] == '\\' && i + 1 < len) {
            i += 2;                    /* \$ dan \\ bukan awal interpolasi */
        } else if (s[i] == '$' && i + 1 < len && s[i + 1] == '$') {
            /* "$$" = tanda '$' literal */
            PUSH(make_str_part(s + lit, i + 1 - lit, t));
            i += 2; lit = i;
        } else if (s[i] == '$' && i + 1 < len && s[i + 1] == '{') {
            if (i > lit) PUSH(make_str_part(s + lit, i - lit, t));
            int internal_brace = 0;
            int j = lexer_find_interp_close(s, len, i + 2, &internal_brace);
            if (j < 0) {
                cp_report("Parse error line %d: unclosed '${' in string (missing '}')\n", t->line);
                cp_abort();
            }
            if (internal_brace) {
                cp_report("Parse error line %d: expression inside ${...} cannot contain '}'\n"
                          "  hint: compute it first and store the result in a variable\n", t->line);
                cp_abort();
            }
            int elen = j - (i + 2);
            char *src = malloc(elen + 1);   /* sengaja tidak di-free: AST menunjuk ke sini */
            memcpy(src, s + i + 2, elen);
            src[elen] = '\0';
            Node *e = parse_expression_source_mode(src, t->line, in_method);
            e->line = t->line;
            /* Kolom di dalam potongan teks relatif terhadap awal potongan;
             * geser ke posisi aslinya di baris sumber (kalau stringnya
             * satu baris sampai titik ini). */
            int has_nl = 0;
            for (int k = 0; k < i + 2; k++) if (s[k] == '\n') { has_nl = 1; break; }
            if (!has_nl && t->col > 0) shift_node_cols(e, t->col + i + 2);
            PUSH(e);
            i = j + 1; lit = i;
        } else {
            i++;
        }
    }
    if (len > lit) PUSH(make_str_part(s + lit, len - lit, t));
    #undef PUSH
    return n;
}

/* Escape di literal bytes: sama seperti string, tetapi byte NUL (\0, \000,
 * \x00, \u0000) diperbolehkan karena bytes adalah data biner. Tidak ada
 * interpolasi ${...}. */
static Node *parse_bytes_literal(Token *t) {
    const char *start = t->start + 2;      /* lewati b dan kutip buka */
    int len = t->length - 3;               /* lewati b, kutip buka & tutup */
    if (len < 0) len = 0;
    Node *n = new_node(NODE_BYTES, t);
    int has_esc = 0;
    for (int i = 0; i < len; i++) if (start[i] == '\\') { has_esc = 1; break; }
    if (!has_esc) {
        n->start = start;
        n->length = len;
        return n;
    }
    char *buf = malloc((size_t)len + 1);   /* sengaja tidak di-free: AST menunjuk ke sini */
    if (!buf) {
        cp_report("Parse error line %d: out of memory parsing bytes literal\n", t->line);
        cp_abort();
    }
    int o = 0;
    for (int i = 0; i < len; i++) {
        if (start[i] == '\\' && i + 1 < len) {
            char c = start[i + 1];
            char r = 0;
            if (c >= '0' && c <= '7') {
                int byte = c - '0';
                int digits = 1;
                while (digits < 3 && i + digits + 1 < len &&
                       start[i + digits + 1] >= '0' && start[i + digits + 1] <= '7') {
                    byte = byte * 8 + (start[i + digits + 1] - '0');
                    digits++;
                }
                if (byte > 255) {
                    cp_report("Parse error line %d: octal escape must be at most \\377\n", t->line);
                    cp_abort();
                }
                buf[o++] = (char)byte;
                i += digits;
                continue;
            }
            switch (c) {
                case '"':  r = '"';  break;
                case '\'': r = '\''; break;
                case '\\': r = '\\'; break;
                case 'n':  r = '\n'; break;
                case 't':  r = '\t'; break;
                case 'r':  r = '\r'; break;
                case '$':  r = '$';  break;
                case 'x': {
                    int byte = read_hex(start, i + 2, len, 2);
                    if (byte >= 0) {
                        buf[o++] = (char)byte;
                        i += 3;
                        continue;
                    }
                    break;
                }
                case 'u': {
                    int cp = read_hex(start, i + 2, len, 4);
                    if (cp >= 0) {
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            int lo = -1;
                            if (i + 7 < len && start[i + 6] == '\\' && start[i + 7] == 'u')
                                lo = read_hex(start, i + 8, len, 4);
                            if (lo < 0xDC00 || lo > 0xDFFF) {
                                cp_report("Parse error line %d: invalid \\u escape: high surrogate "
                                          "\\u%04X must be followed by a low surrogate\n", t->line, cp);
                                cp_abort();
                            }
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            i += 6;
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            cp_report("Parse error line %d: invalid \\u escape: low surrogate "
                                      "\\u%04X without a high surrogate\n", t->line, cp);
                            cp_abort();
                        }
                        append_utf8(buf, &o, (unsigned)cp);
                        i += 5;
                        continue;
                    }
                    break;
                }
            }
            if (r) { buf[o++] = r; i++; continue; }
        }
        buf[o++] = start[i];
    }
    buf[o] = '\0';
    n->start = buf;
    n->length = o;
    return n;
}

/* ---------- fungsi ---------- */
static Node *parse_function_mode(Parser *p, Token *tok, int named, int is_async, int is_method) {
    Node *n = new_node(NODE_FUNC, tok);
    n->is_async = is_async;
    if (named) {
        Token *nm = advance(p);
        n->name = nm->start;
        n->name_len = nm->length;
    }
    expect(p, TOK_LPAREN, "'(' for function parameters");
    int saved_in_method = p->in_method;
    if (!is_method) p->in_method = 0;
    int cap = 4;
    n->args = malloc(sizeof(Node*) * cap);
    n->arg_count = 0;
    int saw_default = 0;
    if (!check(p, TOK_RPAREN)) {
        do {
            Token *pt = peek(p);
            if (pt->type != TOK_IDENT) {
                cp_report("Parse error line %d: function parameter must be a name, found %s\n",
                          pt->line, token_desc(pt));
                cp_abort();
            }
            advance(p);
            Node *id = new_node(NODE_IDENT, pt);
            id->name = pt->start;
            id->name_len = pt->length;
            if (match(p, TOK_ASSIGN)) {
                saw_default = 1;
                id->value = parse_expr(p);
            } else if (saw_default) {
                cp_report("Parse error line %d: required parameters must come before parameters with defaults\n",
                          pt->line);
                cp_abort();
            }
            if (n->arg_count >= cap) { cap *= 2; n->args = realloc(n->args, sizeof(Node*) * cap); }
            n->args[n->arg_count++] = id;
        } while (match(p, TOK_COMMA));
    }
    expect(p, TOK_RPAREN, "')' to close parameters");
    if (is_method) {
        if (n->arg_count < 1 || n->args[0]->name_len != 4 ||
            memcmp(n->args[0]->name, "self", 4) != 0) {
            cp_report("Parse error line %d: method '%.*s' must have 'self' as its first parameter\n",
                      tok->line, n->name_len, n->name ? n->name : "?");
            cp_abort();
        }
        if (is_async && n->name && n->name_len == 8 &&
            memcmp(n->name, "__init__", 8) == 0) {
            cp_report("Parse error line %d: method '__init__' cannot be async\n",
                      tok->line);
            cp_abort();
        }
    }
    skip_newlines(p);
    if (!check(p, TOK_LBRACE)) {
        cp_report("Parse error line %d: function requires a '{ ... }' block\n", tok->line);
        cp_abort();
    }
    p->in_method = is_method ? 1 : 0;
    n->then_branch = parse_block(p);
    p->in_method = saved_in_method;
    return n;
}

static Node *parse_function(Parser *p, Token *tok, int named, int is_async) {
    return parse_function_mode(p, tok, named, is_async, 0);
}

static Node *parse_class(Parser *p, Token *tok) {
    if (p->block_depth > 0) {
        cp_report("Parse error line %d: class declarations are only allowed at the top level of a module\n",
                  tok->line);
        cp_abort();
    }
    Token *nm = peek(p);
    if (nm->type != TOK_IDENT) {
        cp_report("Parse error line %d: class requires a name, found %s\n",
                  tok->line, token_desc(nm));
        cp_abort();
    }
    advance(p);
    Node *n = new_node(NODE_CLASS, tok);
    n->name = nm->start;
    n->name_len = nm->length;

    if (is_contextual(peek(p), "extends")) {
        advance(p); /* contextual extends */
        Token *pt = peek(p);
        if (pt->type != TOK_IDENT) {
            cp_report("Parse error line %d: extends requires a class name, found %s\n",
                      pt->line, token_desc(pt));
            cp_abort();
        }
        advance(p);
        Node *parent = new_node(NODE_IDENT, pt);
        parent->name = pt->start;
        parent->name_len = pt->length;
        while (match(p, TOK_DOT)) {
            Token *dot = &p->tokens[p->pos - 1];
            Token *mt = peek(p);
            if (mt->type != TOK_IDENT) {
                cp_report("Parse error line %d: expected a name after '.', found %s\n",
                          dot->line, token_desc(mt));
                cp_abort();
            }
            advance(p);
            Node *m = new_node(NODE_MEMBER, dot);
            m->left = parent;
            m->name = mt->start;
            m->name_len = mt->length;
            m->col = mt->col;
            parent = m;
        }
        n->left = parent;
    }

    skip_newlines(p);
    if (!check(p, TOK_LBRACE)) {
        cp_report("Parse error line %d: class requires a '{ ... }' body\n", tok->line);
        cp_abort();
    }
    Token *brace = advance(p);
    int cap = 4;
    n->args = malloc(sizeof(Node *) * (size_t)cap);
    n->arg_count = 0;
    int saved_in_method = p->in_method;
    p->in_method = 0;
    skip_newlines(p);
    while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
        Token *mt = peek(p);
        Node *member = NULL;
        int is_static_decl = 0;
        if (is_contextual(mt, "static")) {
            /* `static` is contextual: `static = expr` tetap field bernama static. */
            Token *next = p->pos + 1 < p->count ? &p->tokens[p->pos + 1] : NULL;
            if (!(next && next->type == TOK_ASSIGN)) {
                advance(p); /* static */
                is_static_decl = 1;
                mt = peek(p);
            }
        }

        if (mt->type == TOK_FUNC && p->pos + 1 < p->count &&
            p->tokens[p->pos + 1].type == TOK_IDENT) {
            advance(p);
            member = parse_function_mode(p, mt, 1, 0, !is_static_decl);
            member->is_static = is_static_decl;
            if (is_static_decl && member->name && member->name_len == 8 &&
                memcmp(member->name, "__init__", 8) == 0) {
                cp_report("Parse error line %d: method '__init__' cannot be static\n",
                          mt->line);
                cp_abort();
            }
        } else if (mt->type == TOK_ASYNC && p->pos + 2 < p->count &&
                   p->tokens[p->pos + 1].type == TOK_FUNC &&
                   p->tokens[p->pos + 2].type == TOK_IDENT) {
            advance(p); /* async */
            advance(p); /* fn */
            member = parse_function_mode(p, mt, 1, 1, !is_static_decl);
            member->is_static = is_static_decl;
            if (is_static_decl && member->name && member->name_len == 8 &&
                memcmp(member->name, "__init__", 8) == 0) {
                cp_report("Parse error line %d: method '__init__' cannot be static\n",
                          mt->line);
                cp_abort();
            }
        } else if (mt->type == TOK_IDENT && p->pos + 1 < p->count &&
                   p->tokens[p->pos + 1].type == TOK_ASSIGN) {
            Token *nm_tok = advance(p);
            advance(p); /* = */
            member = new_node(NODE_LET, nm_tok);
            member->name = nm_tok->start;
            member->name_len = nm_tok->length;
            member->is_static = is_static_decl;
            member->value = parse_expr(p);
        } else {
            if (is_static_decl) {
                cp_report("Parse error line %d: expected 'fn', 'async fn', or 'name = value' after 'static', found %s\n",
                          mt->line, token_desc(mt));
            } else {
                cp_report("Parse error line %d: class body may only contain fn, async fn, or field declarations, found %s\n",
                          mt->line, token_desc(mt));
            }
            cp_abort();
        }
        for (int i = 0; i < n->arg_count; i++) {
            Node *prev = n->args[i];
            if (prev->name_len == member->name_len &&
                memcmp(prev->name, member->name, (size_t)member->name_len) == 0) {
                if (prev->type == NODE_FUNC && member->type == NODE_FUNC) {
                    cp_report("Parse error line %d: duplicate method '%.*s' in class '%.*s'\n",
                              member->line, member->name_len, member->name,
                              n->name_len, n->name);
                } else {
                    cp_report("Parse error line %d: duplicate member '%.*s' in class '%.*s'\n",
                              member->line, member->name_len, member->name,
                              n->name_len, n->name);
                }
                cp_abort();
            }
        }
        if (n->arg_count >= cap) {
            cap *= 2;
            n->args = realloc(n->args, sizeof(Node *) * (size_t)cap);
        }
        n->args[n->arg_count++] = member;
        skip_newlines(p);
    }
    if (!check(p, TOK_RBRACE)) {
        cp_report("Parse error line %d: expected '}' to close class opened at line %d, found %s\n",
                  peek(p)->line, brace->line, token_desc(peek(p)));
        cp_abort();
    }
    advance(p);
    p->in_method = saved_in_method;
    return n;
}

/* ---------- primary ---------- */
static Node *parse_primary(Parser *p) {
    Token *t = peek(p);

    if (t->type == TOK_NUMBER) {
        /* Token INT64_MIN dari lexer berarti magnitudo literal
         * 9223372036854775808: hanya sah tepat sesudah unary minus
         * (lihat cabang TOK_MINUS), sebagai literal positif ini di luar
         * rentang integer 64-bit. */
        if (t->ival == INT64_MIN) {
            cp_report("Parse error line %d: integer literal too large (max 9223372036854775807)\n",
                      t->line);
            cp_abort();
        }
        advance(p);
        Node *n = new_node(NODE_NUMBER, t);
        n->ival = t->ival;
        return n;
    }
    if (t->type == TOK_FLOAT) {
        advance(p);
        Node *n = new_node(NODE_FLOAT, t);
        n->fval = t->fval;
        return n;
    }
    if (t->type == TOK_LBRACKET) {
        advance(p);
        Node *n = new_node(NODE_ARRAY, t);
        int cap = 4;
        n->args = malloc(sizeof(Node*) * cap);
        skip_newlines(p);
        while (!check(p, TOK_RBRACKET) && !check(p, TOK_EOF)) {
            if (n->arg_count >= cap) { cap *= 2; n->args = realloc(n->args, sizeof(Node*) * cap); }
            n->args[n->arg_count++] = parse_expr(p);
            skip_newlines(p);
            if (!match(p, TOK_COMMA)) break;
            skip_newlines(p);
        }
        expect(p, TOK_RBRACKET, "']' to close array");
        return n;
    }
    if (t->type == TOK_LBRACE) {
        advance(p);
        Node *n = new_node(NODE_DICT, t);
        int cap = 8;
        n->args = malloc(sizeof(Node*) * cap);
        skip_newlines(p);
        while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
            if (n->arg_count + 2 > cap) { cap *= 2; n->args = realloc(n->args, sizeof(Node*) * cap); }
            Node *key = parse_expr(p);
            expect(p, TOK_COLON, "':' after dictionary key");
            n->args[n->arg_count++] = key;
            n->args[n->arg_count++] = parse_expr(p);
            skip_newlines(p);
            if (!match(p, TOK_COMMA)) break;
            skip_newlines(p);
        }
        expect(p, TOK_RBRACE, "'}' to close dictionary");
        return n;
    }
    if (t->type == TOK_STRING) {
        advance(p);
        return parse_string_literal(t, p->in_method);
    }
    if (t->type == TOK_BYTES) {
        advance(p);
        return parse_bytes_literal(t);
    }
    if (t->type == TOK_TRUE || t->type == TOK_FALSE) {
        advance(p);
        Node *n = new_node(NODE_BOOL, t);
        n->ival = (t->type == TOK_TRUE);
        return n;
    }
    if (t->type == TOK_NIL) {
        advance(p);
        return new_node(NODE_NIL, t);
    }
    if (t->type == TOK_IDENT) {
        if (t->length == 5 && memcmp(t->start, "super", 5) == 0) {
            if (p->in_method) {
                advance(p);
                if (!check(p, TOK_DOT)) {
                    cp_report("Parse error line %d: super can only be used as super.member inside a class method\n",
                              t->line);
                    cp_abort();
                }
                Token *dot = advance(p);
                Token *nm = peek(p);
                if (nm->type != TOK_IDENT) {
                    cp_report("Parse error line %d: expected a name after 'super.', found %s\n",
                              dot->line, token_desc(nm));
                    cp_abort();
                }
                advance(p);
                Node *sp = new_node(NODE_SUPER_MEMBER, dot);
                sp->name = nm->start;
                sp->name_len = nm->length;
                sp->col = nm->col;
                return sp;
            }
            if (p->pos + 1 < p->count &&
                p->tokens[p->pos + 1].type == TOK_DOT) {
                cp_report("Parse error line %d: super can only be used as super.member inside a class method\n",
                          t->line);
                cp_abort();
            }
        }
        advance(p);
        Node *n = new_node(NODE_IDENT, t);
        n->name = t->start;
        n->name_len = t->length;
        return n;
    }
    if (t->type == TOK_FUNC) {          /* fungsi anonim: fn(a) { ... } */
        advance(p);
        return parse_function(p, t, 0, 0);
    }
    if (t->type == TOK_ASYNC) {         /* fungsi anonim: async fn(a) { ... } */
        advance(p);
        expect(p, TOK_FUNC, "'fn' after 'async'");
        return parse_function(p, t, 0, 1);
    }
    if (t->type == TOK_AWAIT) {
        advance(p);
        Node *n = new_node(NODE_UNARY, t);
        n->op = TOK_AWAIT;
        n->operand = parse_postfix(p);
        return n;
    }
    if (t->type == TOK_LPAREN) {
        advance(p);
        skip_newlines(p);
        if (match(p, TOK_RPAREN)) {
            Node *tup = new_node(NODE_TUPLE, t);
            tup->args = NULL;
            tup->arg_count = 0;
            return tup;
        }
        Node *first = parse_expr(p);
        skip_newlines(p);
        if (match(p, TOK_COMMA)) {
            Node *tup = new_node(NODE_TUPLE, t);
            int cap = 4;
            tup->args = malloc(sizeof(Node*) * (size_t)cap);
            tup->arg_count = 0;
            tup->args[tup->arg_count++] = first;
            skip_newlines(p);
            while (!check(p, TOK_RPAREN) && !check(p, TOK_EOF)) {
                if (tup->arg_count >= cap) {
                    cap *= 2;
                    tup->args = realloc(tup->args, sizeof(Node*) * (size_t)cap);
                }
                tup->args[tup->arg_count++] = parse_expr(p);
                skip_newlines(p);
                if (!match(p, TOK_COMMA)) break;
                skip_newlines(p);
            }
            expect(p, TOK_RPAREN, "')' to close tuple");
            return tup;
        }
        expect(p, TOK_RPAREN, "')' to close grouped expression");
        return first;
    }
    if (t->type == TOK_MINUS) {
        advance(p);
        /* -9223372036854775808: magnitudonya disimpan lexer sebagai
         * INT64_MIN; lipat langsung jadi konstanta INT64_MIN di sini
         * (satu-satunya tempat literal itu sah). Negasi INT64_MIN lain
         * tetap overflow. */
        Token *num = peek(p);
        if (num->type == TOK_NUMBER && num->ival == INT64_MIN) {
            advance(p);
            Node *n = new_node(NODE_NUMBER, t);
            n->ival = num->ival;
            return n;
        }
        Node *n = new_node(NODE_UNARY, t);
        n->op = TOK_MINUS;
        n->operand = parse_postfix(p);
        return n;
    }
    cp_report("Parse error line %d: unexpected %s\n", t->line, token_desc(t));
    cp_abort();
}

/* ---------- postfix: a.b  dan  f(args), bisa dirantai ---------- */
static Node *parse_postfix(Parser *p) {
    Node *e = parse_primary(p);
    while (1) {
        if (check(p, TOK_DOT)) {
            Token *dot = advance(p);
            Token *nm = peek(p);
            if (nm->type != TOK_IDENT) {
                cp_report("Parse error line %d: expected a name after '.', found %s\n",
                          dot->line, token_desc(nm));
                cp_abort();
            }
            advance(p);
            Node *m = new_node(NODE_MEMBER, dot);
            m->left = e;
            m->name = nm->start;
            m->name_len = nm->length;
            m->col = nm->col;   /* error soal member menunjuk namanya */
            e = m;
        } else if (check(p, TOK_LBRACKET)) {
            Token *lb = advance(p);
            Node *idx = new_node(NODE_INDEX, lb);
            idx->left = e;
            idx->right = parse_expr(p);
            expect(p, TOK_RBRACKET, "']' after index");
            e = idx;
        } else if (check(p, TOK_LPAREN)) {
            Token *lp = advance(p);
            Node *c = new_node(NODE_CALL, lp);
            c->left = e;
            int cap = 4;
            c->args = malloc(sizeof(Node*) * cap);
            c->arg_names = calloc((size_t)cap, sizeof(const char*));
            c->arg_name_lens = calloc((size_t)cap, sizeof(int));
            c->arg_count = 0;
            int saw_keyword = 0;
            if (!check(p, TOK_RPAREN)) {
                do {
                    if (c->arg_count >= cap) {
                        cap *= 2;
                        c->args = realloc(c->args, sizeof(Node*) * cap);
                        c->arg_names = realloc(c->arg_names, sizeof(const char*) * cap);
                        c->arg_name_lens = realloc(c->arg_name_lens, sizeof(int) * cap);
                    }
                    Token *at = peek(p);
                    c->arg_names[c->arg_count] = NULL;
                    c->arg_name_lens[c->arg_count] = 0;
                    if (at->type == TOK_IDENT &&
                        p->pos + 1 < p->count &&
                        p->tokens[p->pos + 1].type == TOK_ASSIGN) {
                        advance(p); /* nama */
                        advance(p); /* = */
                        saw_keyword = 1;
                        for (int i = 0; i < c->arg_count; i++) {
                            if (c->arg_names[i] &&
                                c->arg_name_lens[i] == at->length &&
                                memcmp(c->arg_names[i], at->start,
                                       (size_t)at->length) == 0) {
                                cp_report("Parse error line %d: duplicate keyword "
                                          "argument '%.*s' in call\n",
                                          at->line, at->length, at->start);
                                cp_abort();
                            }
                        }
                        c->arg_names[c->arg_count] = at->start;
                        c->arg_name_lens[c->arg_count] = at->length;
                        c->args[c->arg_count++] = parse_expr(p);
                    } else {
                        if (saw_keyword) {
                            cp_report("Parse error line %d: positional argument "
                                      "follows keyword argument\n", at->line);
                            cp_abort();
                        }
                        c->args[c->arg_count++] = parse_expr(p);
                    }
                } while (match(p, TOK_COMMA));
            }
            expect(p, TOK_RPAREN, "')' to close the call");
            e = c;
        } else {
            break;
        }
    }
    return e;
}

/* ---------- factor: * / ---------- */
static Node *parse_factor(Parser *p) {
    Node *left = parse_postfix(p);
    while (check(p, TOK_STAR) || check(p, TOK_SLASH) || check(p, TOK_PERCENT)) {
        Token *op = advance(p);
        Node *n = new_node(NODE_BINARY, op);
        n->op = op->type;
        n->left = left;
        n->right = parse_postfix(p);
        left = n;
    }
    return left;
}

/* ---------- term: + - ---------- */
static Node *parse_term(Parser *p) {
    Node *left = parse_factor(p);
    while (check(p, TOK_PLUS) || check(p, TOK_MINUS)) {
        Token *op = advance(p);
        Node *n = new_node(NODE_BINARY, op);
        n->op = op->type;
        n->left = left;
        n->right = parse_factor(p);
        left = n;
    }
    return left;
}

/* ---------- comparison: > < >= <= == != ---------- */
static Node *parse_comparison(Parser *p) {
    Node *left = parse_term(p);
    while (1) {
        if (check(p, TOK_NOT) && p->pos + 1 < p->count &&
            p->tokens[p->pos + 1].type == TOK_IN) {
            Token *nt = advance(p);
            advance(p); /* in */
            Node *in = new_node(NODE_BINARY, nt);
            in->op = TOK_IN;
            in->left = left;
            in->right = parse_term(p);
            Node *neg = new_node(NODE_UNARY, nt);
            neg->op = TOK_NOT;
            neg->operand = in;
            left = neg;
            continue;
        }
        if (!(check(p, TOK_GT) || check(p, TOK_LT) || check(p, TOK_GE) ||
              check(p, TOK_LE) || check(p, TOK_EQEQ) || check(p, TOK_NEQ) ||
              check(p, TOK_IN)))
            break;
        Token *op = advance(p);
        Node *n = new_node(NODE_BINARY, op);
        n->op = op->type;
        n->left = left;
        n->right = parse_term(p);
        left = n;
    }
    return left;
}

/* ---------- not (unary, lebih rendah dari perbandingan) ---------- */
static Node *parse_not(Parser *p) {
    if (check(p, TOK_NOT)) {
        Token *op = advance(p);
        Node *n = new_node(NODE_UNARY, op);
        n->op = TOK_NOT;
        n->operand = parse_not(p);
        return n;
    }
    return parse_comparison(p);
}

/* ---------- and ---------- */
static Node *parse_and(Parser *p) {
    Node *left = parse_not(p);
    while (check(p, TOK_AND)) {
        Token *op = advance(p);
        Node *n = new_node(NODE_BINARY, op);
        n->op = TOK_AND;
        n->left = left;
        n->right = parse_not(p);
        left = n;
    }
    return left;
}

/* ---------- or ---------- */
static Node *parse_or(Parser *p) {
    Node *left = parse_and(p);
    while (check(p, TOK_OR)) {
        Token *op = advance(p);
        Node *n = new_node(NODE_BINARY, op);
        n->op = TOK_OR;
        n->left = left;
        n->right = parse_and(p);
        left = n;
    }
    return left;
}

static Node *parse_expr(Parser *p) { return parse_or(p); }

/* ---------- block ---------- */
static Node *parse_block(Parser *p) {
    Token *brace = advance(p); /* { */
    Node *n = new_node(NODE_BLOCK, brace);
    int cap = 8;
    n->stmts = malloc(sizeof(Node*) * cap);
    n->stmt_count = 0;
    p->block_depth++;

    skip_newlines(p);
    while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
        Node *s = parse_statement(p);
        if (s) {
            if (n->stmt_count >= cap) { cap *= 2; n->stmts = realloc(n->stmts, sizeof(Node*) * cap); }
            n->stmts[n->stmt_count++] = s;
        }
        skip_newlines(p);
    }
    if (!check(p, TOK_RBRACE)) {
        cp_report("Parse error line %d: expected '}' to close block opened at line %d, found %s\n",
                  peek(p)->line, brace->line, token_desc(peek(p)));
        cp_abort();
    }
    advance(p);
    p->block_depth--;
    return n;
}

/* ---------- statement ---------- */

/* `with` adalah contextual keyword: hanya statement dengan yang
 * dimulai dengan ekspresi manager yang dikenali, sehingga variabel/fungsi
 * lama bernama `with` (with = ..., with.foo, with(), with[...]) tetap sah. */
static int is_with_statement(Parser *p) {
    Token *t = peek(p);
    if (t->type != TOK_IDENT || t->length != 4 ||
        memcmp(t->start, "with", 4) != 0) return 0;
    if (p->pos + 1 >= p->count) return 0;
    Token *next = &p->tokens[p->pos + 1];
    switch (next->type) {
        case TOK_IDENT:
        case TOK_STRING:
        case TOK_NUMBER:
        case TOK_FLOAT:
        case TOK_TRUE:
        case TOK_FALSE:
        case TOK_NIL:
        case TOK_LBRACE:
            return 1;
        default:
            return 0;
    }
}

/* `from` adalah contextual keyword: `from "spec" use NAMA [as ALIAS]`.
 * Hanya dikenali kalau diikuti string, sehingga variabel lama bernama `from`
 * (from = ..., from.foo, from()) tetap sah. */
static int is_from_statement(Parser *p) {
    Token *t = peek(p);
    if (t->type != TOK_IDENT || t->length != 4 ||
        memcmp(t->start, "from", 4) != 0) return 0;
    if (p->pos + 1 >= p->count) return 0;
    return p->tokens[p->pos + 1].type == TOK_STRING;
}

/* `export` adalah contextual keyword: hanya deklarasi top-level yang diawali
 * `export fn`, `export async fn`, `export class`, atau `export let`. Variabel bernama `export`
 * (export = ..., export(), export.foo) tetap sah. */
static int is_export_statement(Parser *p) {
    Token *t = peek(p);
    if (!is_contextual(t, "export")) return 0;
    if (p->pos + 1 >= p->count) return 0;
    Token *next = &p->tokens[p->pos + 1];
    if (next->type == TOK_LET || next->type == TOK_FUNC) return 1;
    if (next->type == TOK_ASYNC && p->pos + 2 < p->count &&
        p->tokens[p->pos + 2].type == TOK_FUNC)
        return 1;
    if (is_contextual(next, "class") && p->pos + 2 < p->count &&
        p->tokens[p->pos + 2].type == TOK_IDENT)
        return 1;
    return 0;
}

/* operator assignment majemuk (+=, -=, ...) -> operator biner dasarnya */
static int compound_base_op(TokenType t, TokenType *op) {
    switch (t) {
        case TOK_PLUS_ASSIGN:    *op = TOK_PLUS;    return 1;
        case TOK_MINUS_ASSIGN:   *op = TOK_MINUS;   return 1;
        case TOK_STAR_ASSIGN:    *op = TOK_STAR;    return 1;
        case TOK_SLASH_ASSIGN:   *op = TOK_SLASH;   return 1;
        case TOK_PERCENT_ASSIGN: *op = TOK_PERCENT; return 1;
        default: return 0;
    }
}

static Node *parse_statement(Parser *p) {
    skip_newlines(p);
    Token *t = peek(p);

    if (is_export_statement(p)) {
        if (p->block_depth > 0) {
            cp_report("Parse error line %d: export is only allowed at the top level of a module\n",
                      t->line);
            cp_abort();
        }
        advance(p); /* contextual 'export' */
        Node *decl = parse_statement(p);
        if (!decl || decl->is_exported || !decl->name || decl->name_len <= 0 ||
            (decl->type != NODE_LET && decl->type != NODE_FUNC &&
             decl->type != NODE_CLASS)) {
            cp_report("Parse error line %d: export must be followed by fn, async fn, class, or let\n",
                      t->line);
            cp_abort();
        }
        decl->is_exported = 1;
        return decl;
    }

    if (is_contextual(t, "class") && p->pos + 1 < p->count &&
        p->tokens[p->pos + 1].type == TOK_IDENT) {
        advance(p); /* contextual class */
        return parse_class(p, t);
    }

    if (t->type == TOK_LET) {
        advance(p);
        Token *name = advance(p); /* ident */
        Node *n = new_node(NODE_LET, t);
        n->name = name->start;
        n->name_len = name->length;
        match(p, TOK_ASSIGN);
        n->value = parse_expr(p);
        return n;
    }

    if (t->type == TOK_IF) {
        advance(p);
        Node *n = new_node(NODE_IF, t);
        n->cond = parse_expr(p);
        skip_newlines(p);
        if (check(p, TOK_LBRACE)) n->then_branch = parse_block(p);
        skip_newlines(p);
        if (match(p, TOK_ELSE)) {
            skip_newlines(p);
            if (check(p, TOK_LBRACE)) {
                n->else_branch = parse_block(p);
            } else if (check(p, TOK_IF)) {
                /* else if: bungkus 'if' berikutnya dalam blok sintetis */
                Node *blk = new_node(NODE_BLOCK, peek(p));
                blk->stmts = malloc(sizeof(Node*));
                blk->stmts[0] = parse_statement(p);
                blk->stmt_count = 1;
                n->else_branch = blk;
            }
        }
        return n;
    }

    if (t->type == TOK_FOR) {
        advance(p);
        Node *n = new_node(NODE_FOR, t);
        Token *var = peek(p);
        if (var->type != TOK_IDENT) {
            cp_report("Parse error line %d: for requires a variable name, found %s "
                      "(e.g. for i in range(10) { ... })\n", t->line, token_desc(var));
            cp_abort();
        }
        advance(p);
        n->name = var->start;
        n->name_len = var->length;
        expect(p, TOK_IN, "'in' after the loop variable");
        n->value = parse_expr(p);
        skip_newlines(p);
        if (check(p, TOK_LBRACE)) n->then_branch = parse_block(p);
        else {
            cp_report("Parse error line %d: for requires a '{ ... }' block\n", t->line);
            cp_abort();
        }
        return n;
    }

    if (t->type == TOK_TRY) {
        /* try { ... } [catch nama { ... }] [finally { ... }]
         * then_branch = try, else_branch = catch, finally_branch = finally */
        advance(p);
        Node *n = new_node(NODE_TRY, t);
        skip_newlines(p);
        if (!check(p, TOK_LBRACE)) {
            cp_report("Parse error line %d: try requires a '{ ... }' block\n", t->line);
            cp_abort();
        }
        n->then_branch = parse_block(p);
        skip_newlines(p);
        if (match(p, TOK_CATCH)) {
            Token *var = peek(p);
            if (var->type != TOK_IDENT) {
                cp_report("Parse error line %d: catch requires a variable name, found %s "
                          "(e.g. catch e { ... })\n", t->line, token_desc(var));
                cp_abort();
            }
            advance(p);
            n->name = var->start;
            n->name_len = var->length;
            skip_newlines(p);
            if (!check(p, TOK_LBRACE)) {
                cp_report("Parse error line %d: catch requires a '{ ... }' block\n", t->line);
                cp_abort();
            }
            n->else_branch = parse_block(p);
            skip_newlines(p);
        }
        if (match(p, TOK_FINALLY)) {
            skip_newlines(p);
            if (!check(p, TOK_LBRACE)) {
                cp_report("Parse error line %d: finally requires a '{ ... }' block\n", t->line);
                cp_abort();
            }
            n->finally_branch = parse_block(p);
        } else if (!n->else_branch) {
            cp_report("Parse error line %d: try must be followed by 'catch' or 'finally', "
                      "e.g. try { ... } catch e { ... } or try { ... } finally { ... }\n", t->line);
            cp_abort();
        }
        return n;
    }

    if (t->type == TOK_WHILE) {
        advance(p);
        Node *n = new_node(NODE_WHILE, t);
        n->cond = parse_expr(p);
        skip_newlines(p);
        if (check(p, TOK_LBRACE)) n->then_branch = parse_block(p);
        else {
            cp_report("Parse error line %d: while requires a '{ ... }' block\n", t->line);
            cp_abort();
        }
        return n;
    }

    if (t->type == TOK_ASYNC) {
        if (p->tokens[p->pos + 1].type != TOK_FUNC) {
            cp_report("Parse error line %d: 'async' must be followed by 'fn'\n",
                      t->line);
            cp_abort();
        }
        if (p->tokens[p->pos + 2].type == TOK_IDENT) {
            advance(p); /* async */
            advance(p); /* fn */
            return parse_function(p, t, 1, 1);
        }
        return parse_expr(p);           /* anonymous async function expression */
    }

    if (t->type == TOK_FUNC && p->tokens[p->pos + 1].type == TOK_IDENT) {
        advance(p);
        return parse_function(p, t, 1, 0);
    }

    if (t->type == TOK_RETURN) {
        advance(p);
        Node *n = new_node(NODE_RETURN, t);
        if (!check(p, TOK_NEWLINE) && !check(p, TOK_RBRACE) && !check(p, TOK_EOF))
            n->value = parse_expr(p);
        return n;
    }

    if (is_from_statement(p)) {
        advance(p); /* contextual 'from' */
        Token *s = advance(p); /* string */
        Token *use = peek(p);
        if (!is_contextual(use, "use")) {
            cp_report("Parse error line %d: expected 'use' after from \"...\", found %s "
                      "(e.g. from \"rich.panel\" use Panel)\n",
                      use->line, token_desc(use));
            cp_abort();
        }
        advance(p); /* contextual 'use' */

        Node *n = new_node(NODE_IMPORT, t);
        n->start = s->start + 1;
        n->length = s->length - 2;
        int cap = 4;
        n->symbols = malloc(sizeof(const char *) * (size_t)cap);
        n->symbol_lens = malloc(sizeof(int) * (size_t)cap);
        n->aliases = calloc((size_t)cap, sizeof(const char *));
        n->alias_lens = calloc((size_t)cap, sizeof(int));
        n->symbol_count = 0;

        while (1) {
            Token *sym = peek(p);
            if (sym->type != TOK_IDENT) {
                cp_report("Parse error line %d: 'use' requires a symbol name, found %s "
                          "(e.g. from \"rich.panel\" use Panel)\n",
                          sym->line, token_desc(sym));
                cp_abort();
            }
            advance(p);
            if (n->symbol_count >= cap) {
                cap *= 2;
                n->symbols = realloc(n->symbols, sizeof(const char *) * (size_t)cap);
                n->symbol_lens = realloc(n->symbol_lens, sizeof(int) * (size_t)cap);
                n->aliases = realloc(n->aliases, sizeof(const char *) * (size_t)cap);
                n->alias_lens = realloc(n->alias_lens, sizeof(int) * (size_t)cap);
                for (int k = n->symbol_count; k < cap; k++) { n->aliases[k] = NULL; n->alias_lens[k] = 0; }
            }
            int idx = n->symbol_count;
            n->symbols[idx] = sym->start;
            n->symbol_lens[idx] = sym->length;
            n->aliases[idx] = NULL;
            n->alias_lens[idx] = 0;
            if (is_contextual(peek(p), "as")) {
                advance(p); /* contextual 'as' */
                Token *alias = peek(p);
                if (alias->type != TOK_IDENT) {
                    cp_report("Parse error line %d: alias after 'as' requires a name, found %s\n",
                              alias->line, token_desc(alias));
                    cp_abort();
                }
                advance(p);
                n->aliases[idx] = alias->start;
                n->alias_lens[idx] = alias->length;
            }
            n->symbol_count++;
            if (!match(p, TOK_COMMA)) break;
        }
        return n;
    }

    if (t->type == TOK_IMPORT) {
        advance(p);
        Token *s = peek(p);
        if (s->type != TOK_STRING) {
            cp_report("Parse error line %d: import requires a string, found %s "
                      "(e.g. import \"math\")\n", t->line, token_desc(s));
            cp_abort();
        }
        advance(p);
        Node *n = new_node(NODE_IMPORT, t);
        n->start = s->start + 1;
        n->length = s->length - 2;
        return n;
    }

    if (t->type == TOK_BREAK || t->type == TOK_CONTINUE) {
        advance(p);
        return new_node(t->type == TOK_BREAK ? NODE_BREAK : NODE_CONTINUE, t);
    }

    if (is_with_statement(p)) {
        advance(p); /* contextual 'with' */
        Node *n = new_node(NODE_WITH, t);
        int cap = 4;
        n->managers = malloc(sizeof(Node*) * (size_t)cap);
        n->manager_aliases = calloc((size_t)cap, sizeof(const char*));
        n->manager_alias_lens = calloc((size_t)cap, sizeof(int));
        n->manager_count = 0;
        while (1) {
            if (n->manager_count >= cap) {
                cap *= 2;
                n->managers = realloc(n->managers, sizeof(Node*) * (size_t)cap);
                n->manager_aliases = realloc(n->manager_aliases,
                                             sizeof(const char*) * (size_t)cap);
                n->manager_alias_lens = realloc(n->manager_alias_lens,
                                                sizeof(int) * (size_t)cap);
            }
            int idx = n->manager_count;
            n->managers[idx] = parse_expr(p);
            n->manager_aliases[idx] = NULL;
            n->manager_alias_lens[idx] = 0;
            Token *alias = peek(p);
            if (alias->type == TOK_IDENT && alias->length == 2 &&
                memcmp(alias->start, "as", 2) == 0) {
                advance(p); /* contextual 'as' */
                Token *name = peek(p);
                if (name->type != TOK_IDENT) {
                    cp_report("Parse error line %d: with alias after 'as' requires a name, found %s\n",
                              name->line, token_desc(name));
                    cp_abort();
                }
                advance(p);
                n->manager_aliases[idx] = name->start;
                n->manager_alias_lens[idx] = name->length;
            }
            n->manager_count++;
            if (!match(p, TOK_COMMA)) break;
        }
        skip_newlines(p);
        if (!check(p, TOK_LBRACE)) {
            cp_report("Parse error line %d: with requires a '{ ... }' block\n",
                      t->line);
            cp_abort();
        }
        n->then_branch = parse_block(p);
        return n;
    }

    /* assignment: nama = ekspresi (variabel harus sudah di-let) */
    if (t->type == TOK_IDENT && p->tokens[p->pos + 1].type == TOK_ASSIGN) {
        advance(p); /* ident */
        advance(p); /* = */
        Node *n = new_node(NODE_ASSIGN, t);
        n->name = t->start;
        n->name_len = t->length;
        n->value = parse_expr(p);
        return n;
    }

    /* assignment majemuk pada variabel: nama op= ekspresi */
    {
        TokenType base_op;
        if (t->type == TOK_IDENT &&
            compound_base_op(p->tokens[p->pos + 1].type, &base_op)) {
            advance(p); /* ident */
            advance(p); /* op= */
            Node *n = new_node(NODE_COMPOUND_ASSIGN, t);
            n->op = base_op;
            n->name = t->start;
            n->name_len = t->length;
            n->value = parse_expr(p);
            return n;
        }
    }

    /* assignment target: variabel, indeks, atau member (dict/modul) */
    {
        Node *target = parse_expr(p);
        TokenType base_op;
        if (compound_base_op(peek(p)->type, &base_op)) {
            advance(p); /* op= */
            if (target->type != NODE_INDEX && target->type != NODE_MEMBER) {
                cp_report("Parse error line %d: compound assignment target must be an array index or member\n", t->line);
                cp_abort();
            }
            Node *n = new_node(NODE_COMPOUND_ASSIGN, t);
            n->op = base_op;
            n->left = target;
            n->value = parse_expr(p);
            return n;
        }
        if (match(p, TOK_ASSIGN)) {
            if (target->type == NODE_INDEX) {
                Node *n = new_node(NODE_INDEX_ASSIGN, t);
                n->left = target;
                n->value = parse_expr(p);
                return n;
            }
            if (target->type == NODE_MEMBER) {
                Node *n = new_node(NODE_MEMBER_ASSIGN, t);
                n->left = target;
                n->value = parse_expr(p);
                return n;
            }
            cp_report("Parse error line %d: invalid assignment target "
                      "(expected a variable, array index, or member)\n", t->line);
            cp_abort();
        }
        return target;
    }
}

/* ---------- parse satu ekspresi dari potongan teks (dipakai interpolasi) ---------- */
static Node *parse_expression_source_mode(const char *source, int line, int in_method) {
    int count;
    Token *toks = lexer_tokenize(source, &count);
    Parser p;
    p.tokens = toks;
    p.count = count;
    p.pos = 0;
    p.block_depth = 0;
    p.in_method = in_method;
    Node *e = parse_expr(&p);
    if (!check(&p, TOK_EOF)) {
        cp_report("Parse error line %d: invalid expression '${%.120s}', found %s\n",
                  line, source, token_desc(peek(&p)));
        cp_abort();
    }
    free(toks);
    return e;
}

Node *parse_expression_source(const char *source, int line) {
    return parse_expression_source_mode(source, line, 0);
}

/* ---------- entry ---------- */
void parser_after_fork_child(void) {
    g_parser_source = NULL;
}

Node *parse(const char *source) {
    NodeSource *saved_source = g_parser_source;
    NodeSource *current_source = malloc(sizeof(NodeSource));
    CPErrorSource error_source;
    cp_error_source_get(&error_source);
    snprintf(current_source->path, sizeof current_source->path, "%s", error_source.path);
    current_source->text = source;
    g_parser_source = current_source;

    int count;
    Token *toks = lexer_tokenize(source, &count);

    Parser p;
    p.tokens = toks;
    p.count = count;
    p.pos = 0;
    p.block_depth = 0;
    p.in_method = 0;

    Node *prog = new_node(NODE_PROGRAM, &p.tokens[0]);
    int cap = 16;
    prog->stmts = malloc(sizeof(Node*) * cap);
    prog->stmt_count = 0;

    skip_newlines(&p);
    while (!check(&p, TOK_EOF)) {
        Node *s = parse_statement(&p);
        if (s) {
            if (prog->stmt_count >= cap) { cap *= 2; prog->stmts = realloc(prog->stmts, sizeof(Node*) * cap); }
            prog->stmts[prog->stmt_count++] = s;
        }
        skip_newlines(&p);
    }
    free(toks);
    g_parser_source = saved_source;
    return prog;
}
