#include "parser.h"
#include "error.h"
#include "lexer.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static Token *peek(Parser *p)   { return &p->tokens[p->pos]; }
static Token *advance(Parser *p) { return &p->tokens[p->pos++]; }
static NodeSource *g_parser_source = NULL;

static int check(Parser *p, TokenType t) { return peek(p)->type == t; }
static int match(Parser *p, TokenType t) {
    if (check(p, t)) { advance(p); return 1; }
    return 0;
}

static void expect(Parser *p, TokenType t, const char *what) {
    if (match(p, t)) return;
    cp_report("Parse error line %d: expected %s, found %s\n",
            peek(p)->line, what, token_type_name(peek(p)->type));
    cp_abort();
}

static void skip_newlines(Parser *p) {
    while (check(p, TOK_NEWLINE)) advance(p);
}

static Node *new_node(NodeType type, int line) {
    Node *n = calloc(1, sizeof(Node));
    n->type = type;
    n->line = line;
    n->source = g_parser_source;
    return n;
}

/* forward */
static Node *parse_expr(Parser *p);
static Node *parse_statement(Parser *p);
static Node *parse_block(Parser *p);
static Node *parse_postfix(Parser *p);

/* ---------- string + interpolasi: "i = ${i}" ---------- */
/* Escape di literal string: \" \\ \n \t \r \$ ; escape lain dibiarkan apa adanya
 * (backslash tetap ada), supaya path seperti "C:\\dir" tidak rusak. */
static Node *make_str_part(const char *start, int len, int line) {
    Node *n = new_node(NODE_STRING, line);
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
            switch (c) {
                case '"':  r = '"';  break;
                case '\\': r = '\\'; break;
                case 'n':  r = '\n'; break;
                case 't':  r = '\t'; break;
                case 'r':  r = '\r'; break;
                case '$':  r = '$';  break;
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

static Node *parse_string_literal(Token *t) {
    const char *s = t->start + 1;      /* lewati kutip buka */
    int len = t->length - 2;           /* lewati kutip buka & tutup */
    if (len < 0) len = 0;              /* string tak tertutup */

    /* cek dulu: ada '$' ? kalau tidak, string biasa */
    int special = 0;
    for (int i = 0; i < len; i++) if (s[i] == '$') { special = 1; break; }
    if (!special) return make_str_part(s, len, t->line);

    Node *n = new_node(NODE_INTERP, t->line);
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
            PUSH(make_str_part(s + lit, i + 1 - lit, t->line));
            i += 2; lit = i;
        } else if (s[i] == '$' && i + 1 < len && s[i + 1] == '{') {
            if (i > lit) PUSH(make_str_part(s + lit, i - lit, t->line));
            int j = i + 2;
            while (j < len && s[j] != '}') j++;
            if (j >= len) {
                cp_report("Parse error line %d: unclosed '${' in string (missing '}')\n", t->line);
                cp_abort();
            }
            int elen = j - (i + 2);
            char *src = malloc(elen + 1);   /* sengaja tidak di-free: AST menunjuk ke sini */
            memcpy(src, s + i + 2, elen);
            src[elen] = '\0';
            Node *e = parse_expression_source(src);
            e->line = t->line;
            PUSH(e);
            i = j + 1; lit = i;
        } else {
            i++;
        }
    }
    if (len > lit) PUSH(make_str_part(s + lit, len - lit, t->line));
    #undef PUSH
    return n;
}

/* ---------- fungsi ---------- */
static Node *parse_function(Parser *p, int line, int named) {
    Node *n = new_node(NODE_FUNC, line);
    if (named) {
        Token *nm = advance(p);
        n->name = nm->start;
        n->name_len = nm->length;
    }
    expect(p, TOK_LPAREN, "'(' for function parameters");
    int cap = 4;
    n->args = malloc(sizeof(Node*) * cap);
    n->arg_count = 0;
    if (!check(p, TOK_RPAREN)) {
        do {
            Token *pt = peek(p);
            if (pt->type != TOK_IDENT) {
                cp_report("Parse error line %d: parameter name must be an identifier\n", pt->line);
                cp_abort();
            }
            advance(p);
            Node *id = new_node(NODE_IDENT, pt->line);
            id->name = pt->start;
            id->name_len = pt->length;
            if (n->arg_count >= cap) { cap *= 2; n->args = realloc(n->args, sizeof(Node*) * cap); }
            n->args[n->arg_count++] = id;
        } while (match(p, TOK_COMMA));
    }
    expect(p, TOK_RPAREN, "')' to close parameters");
    skip_newlines(p);
    if (!check(p, TOK_LBRACE)) {
        cp_report("Parse error line %d: function requires a '{ ... }' block\n", line);
        cp_abort();
    }
    n->then_branch = parse_block(p);
    return n;
}

/* ---------- primary ---------- */
static Node *parse_primary(Parser *p) {
    Token *t = peek(p);

    if (t->type == TOK_NUMBER) {
        advance(p);
        Node *n = new_node(NODE_NUMBER, t->line);
        n->ival = t->ival;
        return n;
    }
    if (t->type == TOK_FLOAT) {
        advance(p);
        Node *n = new_node(NODE_FLOAT, t->line);
        n->fval = t->fval;
        return n;
    }
    if (t->type == TOK_LBRACKET) {
        advance(p);
        Node *n = new_node(NODE_ARRAY, t->line);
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
        Node *n = new_node(NODE_DICT, t->line);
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
        return parse_string_literal(t);
    }
    if (t->type == TOK_TRUE || t->type == TOK_FALSE) {
        advance(p);
        Node *n = new_node(NODE_BOOL, t->line);
        n->ival = (t->type == TOK_TRUE);
        return n;
    }
    if (t->type == TOK_NIL) {
        advance(p);
        return new_node(NODE_NIL, t->line);
    }
    if (t->type == TOK_IDENT) {
        advance(p);
        Node *n = new_node(NODE_IDENT, t->line);
        n->name = t->start;
        n->name_len = t->length;
        return n;
    }
    if (t->type == TOK_FUNC) {          /* fungsi anonim: fn(a) { ... } */
        advance(p);
        return parse_function(p, t->line, 0);
    }
    if (t->type == TOK_LPAREN) {
        advance(p);
        Node *n = parse_expr(p);
        match(p, TOK_RPAREN);
        return n;
    }
    if (t->type == TOK_MINUS) {
        advance(p);
        Node *n = new_node(NODE_UNARY, t->line);
        n->op = TOK_MINUS;
        n->operand = parse_postfix(p);
        return n;
    }
    cp_report("Parse error line %d: unexpected token %s\n", t->line, token_type_name(t->type));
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
                cp_report("Parse error line %d: expected a name after '.'\n", dot->line);
                cp_abort();
            }
            advance(p);
            Node *m = new_node(NODE_MEMBER, dot->line);
            m->left = e;
            m->name = nm->start;
            m->name_len = nm->length;
            e = m;
        } else if (check(p, TOK_LBRACKET)) {
            Token *lb = advance(p);
            Node *idx = new_node(NODE_INDEX, lb->line);
            idx->left = e;
            idx->right = parse_expr(p);
            expect(p, TOK_RBRACKET, "']' after index");
            e = idx;
        } else if (check(p, TOK_LPAREN)) {
            Token *lp = advance(p);
            Node *c = new_node(NODE_CALL, lp->line);
            c->left = e;
            int cap = 4;
            c->args = malloc(sizeof(Node*) * cap);
            c->arg_count = 0;
            if (!check(p, TOK_RPAREN)) {
                do {
                    if (c->arg_count >= cap) { cap *= 2; c->args = realloc(c->args, sizeof(Node*) * cap); }
                    c->args[c->arg_count++] = parse_expr(p);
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
        Node *n = new_node(NODE_BINARY, op->line);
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
        Node *n = new_node(NODE_BINARY, op->line);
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
    while (check(p, TOK_GT) || check(p, TOK_LT) || check(p, TOK_GE) ||
           check(p, TOK_LE) || check(p, TOK_EQEQ) || check(p, TOK_NEQ)) {
        Token *op = advance(p);
        Node *n = new_node(NODE_BINARY, op->line);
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
        Node *n = new_node(NODE_UNARY, op->line);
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
        Node *n = new_node(NODE_BINARY, op->line);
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
        Node *n = new_node(NODE_BINARY, op->line);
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
    Node *n = new_node(NODE_BLOCK, brace->line);
    int cap = 8;
    n->stmts = malloc(sizeof(Node*) * cap);
    n->stmt_count = 0;

    skip_newlines(p);
    while (!check(p, TOK_RBRACE) && !check(p, TOK_EOF)) {
        Node *s = parse_statement(p);
        if (s) {
            if (n->stmt_count >= cap) { cap *= 2; n->stmts = realloc(n->stmts, sizeof(Node*) * cap); }
            n->stmts[n->stmt_count++] = s;
        }
        skip_newlines(p);
    }
    expect(p, TOK_RBRACE, "'}' to close block");
    return n;
}

/* ---------- statement ---------- */
static Node *parse_statement(Parser *p) {
    skip_newlines(p);
    Token *t = peek(p);

    if (t->type == TOK_LET) {
        advance(p);
        Token *name = advance(p); /* ident */
        Node *n = new_node(NODE_LET, t->line);
        n->name = name->start;
        n->name_len = name->length;
        match(p, TOK_ASSIGN);
        n->value = parse_expr(p);
        return n;
    }

    if (t->type == TOK_IF) {
        advance(p);
        Node *n = new_node(NODE_IF, t->line);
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
                Node *blk = new_node(NODE_BLOCK, peek(p)->line);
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
        Node *n = new_node(NODE_FOR, t->line);
        Token *var = peek(p);
        if (var->type != TOK_IDENT) {
            cp_report("Parse error line %d: for requires a variable name, e.g. for i in range(10) { ... }\n", t->line);
            cp_abort();
        }
        advance(p);
        n->name = var->start;
        n->name_len = var->length;
        expect(p, TOK_IN, "'in' after the loop variable");
        Token *r = peek(p);
        if (r->type != TOK_IDENT || r->length != 5 || strncmp(r->start, "range", 5) != 0) {
            cp_report("Parse error line %d: for requires range(...), e.g. for i in range(10) { ... }\n", t->line);
            cp_abort();
        }
        advance(p);
        expect(p, TOK_LPAREN, "'(' after range");
        n->args = malloc(sizeof(Node*) * 3);
        n->arg_count = 0;
        while (1) {
            if (n->arg_count >= 3) {
                cp_report("Parse error line %d: range() takes 1 to 3 arguments (stop | start, stop | start, stop, step)\n", t->line);
                cp_abort();
            }
            n->args[n->arg_count++] = parse_expr(p);
            if (!match(p, TOK_COMMA)) break;
        }
        expect(p, TOK_RPAREN, "')' to close range");
        skip_newlines(p);
        if (check(p, TOK_LBRACE)) n->then_branch = parse_block(p);
        else {
            cp_report("Parse error line %d: for requires a '{ ... }' block\n", t->line);
            cp_abort();
        }
        return n;
    }

    if (t->type == TOK_TRY) {
        /* try { ... } catch nama { ... }  -> then_branch = try, else_branch = catch */
        advance(p);
        Node *n = new_node(NODE_TRY, t->line);
        skip_newlines(p);
        if (!check(p, TOK_LBRACE)) {
            cp_report("Parse error line %d: try requires a '{ ... }' block\n", t->line);
            cp_abort();
        }
        n->then_branch = parse_block(p);
        skip_newlines(p);
        if (!match(p, TOK_CATCH)) {
            cp_report("Parse error line %d: try must be followed by catch, e.g. try { ... } catch e { ... }\n", t->line);
            cp_abort();
        }
        Token *var = peek(p);
        if (var->type != TOK_IDENT) {
            cp_report("Parse error line %d: catch requires a variable name, e.g. catch e { ... }\n", t->line);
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
        return n;
    }

    if (t->type == TOK_WHILE) {
        advance(p);
        Node *n = new_node(NODE_WHILE, t->line);
        n->cond = parse_expr(p);
        skip_newlines(p);
        if (check(p, TOK_LBRACE)) n->then_branch = parse_block(p);
        else {
            cp_report("Parse error line %d: while requires a '{ ... }' block\n", t->line);
            cp_abort();
        }
        return n;
    }

    if (t->type == TOK_FUNC && p->tokens[p->pos + 1].type == TOK_IDENT) {
        advance(p);
        return parse_function(p, t->line, 1);
    }

    if (t->type == TOK_RETURN) {
        advance(p);
        Node *n = new_node(NODE_RETURN, t->line);
        if (!check(p, TOK_NEWLINE) && !check(p, TOK_RBRACE) && !check(p, TOK_EOF))
            n->value = parse_expr(p);
        return n;
    }

    if (t->type == TOK_IMPORT) {
        advance(p);
        Token *s = peek(p);
        if (s->type != TOK_STRING) {
            cp_report("Parse error line %d: import requires a string, e.g. import \"math\"\n", t->line);
            cp_abort();
        }
        advance(p);
        Node *n = new_node(NODE_IMPORT, t->line);
        n->start = s->start + 1;
        n->length = s->length - 2;
        return n;
    }

    if (t->type == TOK_BREAK || t->type == TOK_CONTINUE) {
        advance(p);
        return new_node(t->type == TOK_BREAK ? NODE_BREAK : NODE_CONTINUE, t->line);
    }

    /* assignment: nama = ekspresi (variabel harus sudah di-let) */
    if (t->type == TOK_IDENT && p->tokens[p->pos + 1].type == TOK_ASSIGN) {
        advance(p); /* ident */
        advance(p); /* = */
        Node *n = new_node(NODE_ASSIGN, t->line);
        n->name = t->start;
        n->name_len = t->length;
        n->value = parse_expr(p);
        return n;
    }

    if (t->type == TOK_IDENT) {
        Node *target = parse_expr(p);
        if (match(p, TOK_ASSIGN)) {
            if (target->type != NODE_INDEX && target->type != NODE_MEMBER) {
                cp_report("Parse error line %d: assignment target must be an array index or dictionary key\n", t->line);
                cp_abort();
            }
            Node *n = new_node(NODE_INDEX_ASSIGN, t->line);
            n->left = target;
            n->value = parse_expr(p);
            return n;
        }
        return target;
    }

    /* expression statement (termasuk call seperti print) */
    return parse_expr(p);
}

/* ---------- parse satu ekspresi dari potongan teks (dipakai interpolasi) ---------- */
Node *parse_expression_source(const char *source) {
    int count;
    Token *toks = lexer_tokenize(source, &count);
    Parser p;
    p.tokens = toks;
    p.count = count;
    p.pos = 0;
    Node *e = parse_expr(&p);
    if (!check(&p, TOK_EOF)) {
        cp_report("Parse error: invalid expression '${%s}' inside string\n", source);
        cp_abort();
    }
    free(toks);
    return e;
}

/* ---------- entry ---------- */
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

    Node *prog = new_node(NODE_PROGRAM, 1);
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
