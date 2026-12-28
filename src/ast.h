#ifndef CPLUS_AST_H
#define CPLUS_AST_H

#include "token.h"

typedef enum {
    NODE_NUMBER,
    NODE_FLOAT,
    NODE_STRING,
    NODE_BYTES,
    NODE_INTERP,
    NODE_BOOL,
    NODE_NIL,
    NODE_IDENT,
    NODE_BINARY,
    NODE_UNARY,
    NODE_LET,
    NODE_ASSIGN,
    NODE_INDEX_ASSIGN,
    NODE_MEMBER_ASSIGN,
    NODE_COMPOUND_ASSIGN,
    NODE_PRINT,
    NODE_CALL,
    NODE_MEMBER,
    NODE_INDEX,
    NODE_ARRAY,
    NODE_TUPLE,
    NODE_DICT,
    NODE_FUNC,
    NODE_RETURN,
    NODE_IMPORT,
    NODE_IF,
    NODE_WHILE,
    NODE_FOR,
    NODE_TRY,
    NODE_WITH,
    NODE_BREAK,
    NODE_CONTINUE,
    NODE_BLOCK,
    NODE_PROGRAM,
    NODE_CLASS,          /* deklarasi class: left=parent, args=methods */
    NODE_SUPER_MEMBER,   /* super.nama */
    NODE_PREVAL          /* internal: argumen sudah dievaluasi (jembatan VM/AST) */
} NodeType;

typedef struct Node Node;
typedef struct {
    char path[4096];
    const char *text;
} NodeSource;

struct Node {
    NodeType type;
    int line;
    int col;            /* kolom token pembentuk node (1-based); buat caret error */
    NodeSource *source;
    void *preval;        /* NODE_PREVAL: pointer ke Value yang sudah dievaluasi */

    /* literals */
    int64_t ival;
    double fval;
    const char *start;
    int length;

    /* binary / unary */
    TokenType op;
    Node *left;
    Node *right;
    Node *operand;

    /* let: name + value; for-in: iterable expression (arrays) */
    const char *name;
    int name_len;
    int is_async;        /* NODE_FUNC: call schedules a coroutine */
    int is_static;       /* member class: static fn/attr */
    int is_exported;     /* deklarasi top-level diawali `export` */
    Node *value;

    /* NODE_IMPORT: `import "spec"` (symbol_count == 0) atau
     * `from "spec" use NAME [as ALIAS] [, NAME [as ALIAS]]...`. */
    const char **symbols;
    int *symbol_lens;
    const char **aliases;      /* NULL entry bila tanpa alias */
    int *alias_lens;
    int symbol_count;

    /* block / program: list of statements */
    Node **stmts;
    int stmt_count;

    /* if: cond + then + else; try: try + catch + finally */
    Node *cond;
    Node *then_branch;
    Node *else_branch;
    Node *finally_branch;

    /* call: callee + args; arg_names[i] NULL untuk argumen posisional */
    Node **args;
    const char **arg_names;
    int *arg_name_lens;
    int arg_count;

    /* with: managers[i] dengan alias opsional (manager_aliases[i] NULL) */
    Node **managers;
    const char **manager_aliases;
    int *manager_alias_lens;
    int manager_count;
};

const char *node_type_name(NodeType type);

#endif
