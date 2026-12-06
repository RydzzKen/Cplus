#define _POSIX_C_SOURCE 200809L
#include "dotenv.h"
#include "error.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) *--end = '\0';
    return s;
}

Value dotenv_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    int is_load = fnlen == 4 && strncmp(fn, "load", 4) == 0;
    int is_try_load = fnlen == 8 && strncmp(fn, "try_load", 8) == 0;
    if (!is_load && !is_try_load) {
        cp_report("Error line %d: module 'env' has no function '%.*s'\n", line, fnlen, fn);
        cp_abort();
    }
    if (argc != 1) {
        cp_report("Error line %d: env.%s() requires 1 argument(s)\n",
                  line, is_try_load ? "try_load" : "load");
        cp_abort();
    }
    if (args[0].type != VAL_STRING) {
        cp_report("Error line %d: env.%s() requires path to be a string\n",
                  line, is_try_load ? "try_load" : "load");
        cp_abort();
    }
    FILE *f = fopen(args[0].sval, "r");
    if (!f) {
        if (is_try_load) return value_nil();
        cp_report("Error line %d: env.load() cannot open '%s'\n", line, args[0].sval);
        cp_abort();
    }

    Value out = value_collection(VAL_DICT);
    char *buf = NULL;
    size_t cap = 0;
    while (getline(&buf, &cap, f) >= 0) {
        char *s = trim(buf);
        if (!*s || *s == '#') continue;
        if (strncmp(s, "export ", 7) == 0) s = trim(s + 7);
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq++ = '\0';
        char *key = trim(s);
        char *value = trim(eq);
        if (!*key) continue;

        size_t n = strlen(value);
        if (n >= 2 && ((value[0] == '"' && value[n - 1] == '"') ||
                       (value[0] == '\'' && value[n - 1] == '\''))) {
            value[n - 1] = '\0';
            value++;
        } else {
            char *comment = strchr(value, '#');
            if (comment && (comment == value || isspace((unsigned char)comment[-1]))) {
                *comment = '\0';
                value = trim(value);
            }
        }
        Value v = value_string(value, (int)strlen(value));
        value_dict_set(&out, key, (int)strlen(key), v);
    }
    free(buf);
    fclose(f);
    return out;
}
