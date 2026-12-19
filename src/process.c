#include "process.h"
#include "error.h"

#include <stdio.h>
#include <string.h>

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void want_count(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: process.%s() requires %d argument(s)\n",
                  line, name, want);
        cp_abort();
    }
}

static void write_stream(int line, const char *name, FILE *stream,
                         Value *args, int argc) {
    want_count(line, name, argc, 1);
    if (args[0].type != VAL_STRING && args[0].type != VAL_BYTES) {
        cp_report("Error line %d: process.%s() requires text to be a string or bytes\n",
                  line, name);
        cp_abort();
    }
    if (args[0].slen > 0)
        fwrite(args[0].sval, 1, (size_t)args[0].slen, stream);
    fflush(stream);
}

Value process_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "write"))
        write_stream(line, "write", stdout, args, argc);
    else if (fn_is(fn, fnlen, "write_err"))
        write_stream(line, "write_err", stderr, args, argc);
    else if (fn_is(fn, fnlen, "flush")) {
        want_count(line, "flush", argc, 0);
        fflush(stdout);
        fflush(stderr);
    } else {
        cp_report("Error line %d: unknown process function '%.*s'\n",
                  line, fnlen, fn);
        cp_abort();
    }
    return value_nil();
}
