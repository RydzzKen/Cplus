#include "token.h"

const char *token_type_name(TokenType type) {
    switch (type) {
        case TOK_NUMBER:  return "TOK_NUMBER";
        case TOK_FLOAT:   return "TOK_FLOAT";
        case TOK_STRING:  return "TOK_STRING";
        case TOK_BYTES:   return "TOK_BYTES";
        case TOK_TRUE:    return "TOK_TRUE";
        case TOK_FALSE:   return "TOK_FALSE";
        case TOK_NIL:     return "TOK_NIL";
        case TOK_IDENT:   return "TOK_IDENT";
        case TOK_LET:     return "TOK_LET";
        case TOK_IF:      return "TOK_IF";
        case TOK_ELSE:    return "TOK_ELSE";
        case TOK_WHILE:   return "TOK_WHILE";
        case TOK_FOR:     return "TOK_FOR";
        case TOK_IN:      return "TOK_IN";
        case TOK_FUNC:    return "TOK_FUNC";
        case TOK_ASYNC:   return "TOK_ASYNC";
        case TOK_AWAIT:   return "TOK_AWAIT";
        case TOK_RETURN:  return "TOK_RETURN";
        case TOK_IMPORT:  return "TOK_IMPORT";
        case TOK_DOT:     return "TOK_DOT";
        case TOK_TRY:     return "TOK_TRY";
        case TOK_CATCH:   return "TOK_CATCH";
        case TOK_FINALLY: return "TOK_FINALLY";
        case TOK_BREAK:   return "TOK_BREAK";
        case TOK_CONTINUE: return "TOK_CONTINUE";
        case TOK_PLUS:    return "TOK_PLUS";
        case TOK_MINUS:   return "TOK_MINUS";
        case TOK_STAR:    return "TOK_STAR";
        case TOK_SLASH:   return "TOK_SLASH";
        case TOK_PERCENT: return "TOK_PERCENT";
        case TOK_PLUS_ASSIGN: return "TOK_PLUS_ASSIGN";
        case TOK_MINUS_ASSIGN: return "TOK_MINUS_ASSIGN";
        case TOK_STAR_ASSIGN: return "TOK_STAR_ASSIGN";
        case TOK_SLASH_ASSIGN: return "TOK_SLASH_ASSIGN";
        case TOK_PERCENT_ASSIGN: return "TOK_PERCENT_ASSIGN";
        case TOK_AND:     return "TOK_AND";
        case TOK_OR:      return "TOK_OR";
        case TOK_NOT:     return "TOK_NOT";
        case TOK_GT:      return "TOK_GT";
        case TOK_LT:      return "TOK_LT";
        case TOK_GE:      return "TOK_GE";
        case TOK_LE:      return "TOK_LE";
        case TOK_EQEQ:    return "TOK_EQEQ";
        case TOK_NEQ:     return "TOK_NEQ";
        case TOK_ASSIGN:  return "TOK_ASSIGN";
        case TOK_LPAREN:  return "TOK_LPAREN";
        case TOK_RPAREN:  return "TOK_RPAREN";
        case TOK_LBRACE:  return "TOK_LBRACE";
        case TOK_RBRACE:  return "TOK_RBRACE";
        case TOK_LBRACKET:return "TOK_LBRACKET";
        case TOK_RBRACKET:return "TOK_RBRACKET";
        case TOK_COLON:   return "TOK_COLON";
        case TOK_COMMA:   return "TOK_COMMA";
        case TOK_NEWLINE: return "TOK_NEWLINE";
        case TOK_EOF:     return "TOK_EOF";
    }
    return "TOK_UNKNOWN";
}
