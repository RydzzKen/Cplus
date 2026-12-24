#include "argparse.h"
#include "error.h"
#include "eval.h"
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    ARG_KIND_STRING = 0,
    ARG_KIND_INT,
    ARG_KIND_FLOAT,
    ARG_KIND_BOOL
};

#define HELP_FORMATTER_KEY "help_formatter"
#define HELP_FORMATTER_KEY_LEN 14

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void want_count(int line, const char *fn, int argc, int min, int max) {
    if (argc >= min && argc <= max) return;
    if (min == max)
        cp_report("Error line %d: argparse.%s() requires %d argument(s)\n",
                  line, fn, min);
    else
        cp_report("Error line %d: argparse.%s() requires %d to %d arguments\n",
                  line, fn, min, max);
    cp_abort();
}

static void need_string(int line, const char *fn, const Value *v,
                        const char *what) {
    if (v->type != VAL_STRING) {
        cp_report("Error line %d: argparse.%s() requires %s to be a string\n",
                  line, fn, what);
        cp_abort();
    }
}

static void need_parser(int line, const char *fn, const Value *p,
                        Value **specs, Value **flags) {
    if (p->type != VAL_DICT) {
        cp_report("Error line %d: argparse.%s() requires p to be a dictionary\n",
                  line, fn);
        cp_abort();
    }
    Value *sp = value_dict_get(*p, "specs", 5);
    Value *fl = value_dict_get(*p, "flags", 5);
    if (!sp || sp->type != VAL_ARRAY || !fl || fl->type != VAL_DICT) {
        cp_report("Error line %d: argparse.%s() requires p to be a parser "
                  "created by argparse.create()\n", line, fn);
        cp_abort();
    }
    if (specs) *specs = sp;
    if (flags) *flags = fl;
}

static int kind_from_name(const char *s, int len) {
    if (len == 6 && memcmp(s, "string", 6) == 0) return ARG_KIND_STRING;
    if (len == 3 && memcmp(s, "int", 3) == 0)    return ARG_KIND_INT;
    if (len == 5 && memcmp(s, "float", 5) == 0)  return ARG_KIND_FLOAT;
    if (len == 4 && memcmp(s, "bool", 4) == 0)   return ARG_KIND_BOOL;
    return -1;
}

static const Value *spec_name(int line, const char *fn, const Value *spec) {
    if (spec->type != VAL_DICT) {
        cp_report("Error line %d: argparse.%s() requires parser specs to be "
                  "dictionaries\n", line, fn);
        cp_abort();
    }
    Value *name = value_dict_get(*spec, "name", 4);
    if (!name || name->type != VAL_STRING) {
        cp_report("Error line %d: argparse.%s() requires spec 'name' to be a "
                  "string\n", line, fn);
        cp_abort();
    }
    return name;
}

static int spec_kind(int line, const char *fn, const Value *spec,
                     const Value **type_value) {
    Value *type = value_dict_get(*spec, "type", 4);
    if (!type || type->type != VAL_STRING) {
        cp_report("Error line %d: argparse.%s() requires spec 'type' to be a "
                  "string\n", line, fn);
        cp_abort();
    }
    int kind = kind_from_name(type->sval ? type->sval : "", type->slen);
    if (kind < 0) {
        cp_report("Error line %d: argparse.%s() has unknown spec type '%.*s'\n",
                  line, fn, type->slen, type->sval ? type->sval : "");
        cp_abort();
    }
    if (type_value) *type_value = type;
    return kind;
}

static int value_truthy(const Value *v) {
    switch (v->type) {
        case VAL_NIL:    return 0;
        case VAL_BOOL:
        case VAL_NUMBER: return v->ival != 0;
        case VAL_FLOAT:  return v->fval != 0;
        case VAL_STRING:
        case VAL_BYTES:  return v->slen > 0;
        case VAL_ARRAY:
        case VAL_DICT:
        case VAL_TUPLE:
        case VAL_SET:
            return value_collection_length(*v) != 0;
        case VAL_RANGE: {
            int64_t n = 0;
            return value_range_length(*v, &n) ? n > 0 : 1;
        }
        default:
            return 1;
    }
}

static int parse_int_text(const char *s, int len, int64_t *out) {
    const char *p = s;
    const char *end = s + len;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    int neg = 0;
    if (p < end && (*p == '-' || *p == '+')) {
        neg = (*p == '-');
        p++;
    }
    const unsigned long long limit =
        neg ? 9223372036854775808ULL : 9223372036854775807ULL;
    unsigned long long acc = 0;
    int digits = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        unsigned int digit = (unsigned int)(*p - '0');
        if (acc > (limit - digit) / 10) return 0;
        acc = acc * 10 + digit;
        digits++;
        p++;
    }
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (digits == 0 || p != end) return 0;
    *out = neg
        ? (acc == 9223372036854775808ULL ? INT64_MIN : -(int64_t)acc)
        : (int64_t)acc;
    return 1;
}

static int ascii_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' ||
           c == '\r' || c == '\v' || c == '\f';
}

static int float_syntax(const char *s, const char *end) {
    const char *p = s;
    int digits = 0;
    if (p < end && (*p == '+' || *p == '-')) p++;
    while (p < end && *p >= '0' && *p <= '9') { p++; digits++; }
    if (p < end && *p == '.') {
        p++;
        while (p < end && *p >= '0' && *p <= '9') { p++; digits++; }
    }
    if (digits == 0) return 0;
    if (p < end && (*p == 'e' || *p == 'E')) {
        p++;
        if (p < end && (*p == '+' || *p == '-')) p++;
        int exp_digits = 0;
        while (p < end && *p >= '0' && *p <= '9') { p++; exp_digits++; }
        if (exp_digits == 0) return 0;
    }
    return p == end;
}

static int parse_float_text(const char *s, int len, double *out) {
    const char *p = s;
    const char *end = s + len;
    while (p < end && ascii_space(*p)) p++;
    while (end > p && ascii_space(end[-1])) end--;
    if (p == end || !float_syntax(p, end)) return 0;
    char *after = NULL;
    double parsed = strtod(p, &after);
    if (after != end) return 0;
    *out = parsed;
    return 1;
}

static Value convert_for_spec(int line, const char *fn,
                              const char *flag, int flag_len,
                              int kind, const char *raw, int raw_len) {
    if (kind == ARG_KIND_INT) {
        int64_t n = 0;
        if (!parse_int_text(raw, raw_len, &n)) {
            cp_report("Error line %d: argparse.%s(): %.*s requires an integer, "
                      "not '%.*s'\n", line, fn, flag_len, flag, raw_len, raw);
            cp_abort();
        }
        return value_number(n);
    }
    if (kind == ARG_KIND_FLOAT) {
        double d = 0;
        if (!parse_float_text(raw, raw_len, &d)) {
            cp_report("Error line %d: argparse.%s(): %.*s requires a float, "
                      "not '%.*s'\n", line, fn, flag_len, flag, raw_len, raw);
            cp_abort();
        }
        return value_float(d);
    }
    return value_string(raw, raw_len);
}

static Value create_parser(int line, const char *fn, int argc, Value *args) {
    want_count(line, fn, argc, 0, 1);
    const char *desc = "";
    int desc_len = 0;
    if (argc == 1) {
        need_string(line, fn, &args[0], "desc");
        desc = args[0].sval ? args[0].sval : "";
        desc_len = args[0].slen;
    }
    Value p = value_collection(VAL_DICT);
    value_dict_set(&p, "desc", 4, value_string(desc, desc_len));
    value_dict_set(&p, "specs", 5, value_collection(VAL_ARRAY));
    value_dict_set(&p, "flags", 5, value_collection(VAL_DICT));
    return p;
}

static Value add_flag(int line, const char *fn, int argc, Value *args) {
    want_count(line, fn, argc, 2, 3);
    Value *specs = NULL;
    Value *flags = NULL;
    need_parser(line, fn, &args[0], &specs, &flags);
    need_string(line, fn, &args[1], "name");
    Value *name = &args[1];
    if (name->slen == 0) {
        cp_report("Error line %d: argparse.%s() requires name to be a "
                  "non-empty string\n", line, fn);
        cp_abort();
    }

    Value *opts = NULL;
    if (argc == 3) {
        if (args[2].type != VAL_DICT) {
            cp_report("Error line %d: argparse.%s() requires opts to be a "
                      "dictionary\n", line, fn);
            cp_abort();
        }
        opts = &args[2];
    }

    Value *short_v = opts ? value_dict_get(*opts, "short", 5) : NULL;
    if (short_v && short_v->type == VAL_NIL) short_v = NULL;
    if (short_v) need_string(line, fn, short_v, "option 'short'");

    Value *type_v = opts ? value_dict_get(*opts, "type", 4) : NULL;
    int kind = ARG_KIND_STRING;
    if (type_v && type_v->type != VAL_NIL) {
        need_string(line, fn, type_v, "option 'type'");
        kind = kind_from_name(type_v->sval ? type_v->sval : "", type_v->slen);
        if (kind < 0) {
            cp_report("Error line %d: argparse.%s() option 'type' must be "
                      "'string', 'int', 'float', or 'bool'\n", line, fn);
            cp_abort();
        }
    } else {
        type_v = NULL;
    }

    Value *default_v = opts ? value_dict_get(*opts, "default", 7) : NULL;

    Value *required_v = opts ? value_dict_get(*opts, "required", 8) : NULL;
    int required = 0;
    if (required_v && required_v->type != VAL_NIL) {
        if (required_v->type != VAL_BOOL) {
            cp_report("Error line %d: argparse.%s() option 'required' must be "
                      "a boolean\n", line, fn);
            cp_abort();
        }
        required = required_v->ival != 0;
    }

    Value *help_v = opts ? value_dict_get(*opts, "help", 4) : NULL;
    if (help_v && help_v->type == VAL_NIL) help_v = NULL;
    if (help_v) need_string(line, fn, help_v, "option 'help'");

    Value spec = value_collection(VAL_DICT);
    value_dict_set(&spec, "name", 4, value_copy(*name));
    if (short_v) value_dict_set(&spec, "short", 5, value_copy(*short_v));
    else         value_dict_set(&spec, "short", 5, value_nil());
    if (type_v) value_dict_set(&spec, "type", 4, value_copy(*type_v));
    else        value_dict_set(&spec, "type", 4, value_string("string", 6));
    value_dict_set(&spec, "default", 7,
                   default_v ? value_copy(*default_v) : value_nil());
    value_dict_set(&spec, "required", 8, value_bool(required));
    if (help_v) value_dict_set(&spec, "help", 4, value_copy(*help_v));
    else        value_dict_set(&spec, "help", 4, value_string("", 0));

    value_array_push(specs, value_copy(spec));
    value_dict_set(flags, name->sval ? name->sval : "", name->slen,
                   value_copy(spec));
    if (short_v && short_v->slen > 0) {
        value_dict_set(flags, short_v->sval ? short_v->sval : "",
                       short_v->slen, value_copy(spec));
    }
    value_free(spec);
    return value_nil();
}

static Value find_flag_spec(int line, const char *fn, int argc, Value *args) {
    want_count(line, fn, argc, 2, 2);
    Value *flags = NULL;
    need_parser(line, fn, &args[0], NULL, &flags);
    need_string(line, fn, &args[1], "name");
    Value *found = value_dict_get(*flags, args[1].sval ? args[1].sval : "",
                                  args[1].slen);
    if (!found) return value_nil();
    return value_copy(*found);
}

static void out_text(const char *s, int len) {
    if (s && len > 0) fwrite(s, 1, (size_t)len, stdout);
}

typedef struct {
    Value *parser;
    Value saved;
} HelpCallState;

/* Kembalikan formatter ke parser. Dipakai juga saat formatter error agar
 * parser tidak tertinggal tanpa formatter. */
static void help_call_restore(void *arg) {
    HelpCallState *state = arg;
    value_dict_set(state->parser, HELP_FORMATTER_KEY, HELP_FORMATTER_KEY_LEN,
                   state->saved);
    state->saved = value_nil();
}

static void print_usage(int line, const char *fn, Value *p) {
    Value *specs = NULL;
    Value *flags = NULL;
    need_parser(line, fn, p, &specs, &flags);
    (void)flags;

    Value *formatter = value_dict_get(*p, HELP_FORMATTER_KEY,
                                      HELP_FORMATTER_KEY_LEN);
    if (formatter && formatter->type != VAL_NIL) {
        if (!((formatter->type == VAL_FUNC && formatter->fn) || (formatter->type == VAL_VM_FUNC && formatter->vmfn))) {
            cp_report("Error line %d: argparse.%s() requires help formatter "
                      "to be a function or nil\n", line, fn);
            cp_abort();
        }

        HelpCallState state;
        state.parser = p;
        state.saved = value_copy(*formatter);
        /* Sembunyikan formatter selama pemanggilan supaya formatter boleh
         * memanggil argparse.usage(p) tanpa rekursi. */
        value_dict_set(p, HELP_FORMATTER_KEY, HELP_FORMATTER_KEY_LEN,
                       value_nil());
        cp_cleanup_push(help_call_restore, &state);

        Value call_args[1] = { *p };
        Value out = eval_call_value(state.saved, call_args, 1, line);
        if (out.type != VAL_NIL && out.type != VAL_STRING) {
            value_free(out);
            cp_report("Error line %d: argparse.%s() requires help formatter "
                      "to return a string or nil\n", line, fn);
            cp_abort();
        }

        int custom = out.type == VAL_STRING;
        if (custom && out.slen > 0) {
            out_text(out.sval, out.slen);
            if (out.sval[out.slen - 1] != '\n') fputc('\n', stdout);
            fflush(stdout);
        }
        value_free(out);
        help_call_restore(&state);
        cp_cleanup_pop(0);
        if (custom) return;
    }

    Value *desc = value_dict_get(*p, "desc", 4);
    if (desc && desc->type != VAL_NIL) {
        if (desc->type != VAL_STRING) {
            cp_report("Error line %d: argparse.%s() requires parser 'desc' to "
                      "be a string\n", line, fn);
            cp_abort();
        }
        if (desc->slen > 0) {
            out_text(desc->sval, desc->slen);
            fputc('\n', stdout);
        }
    }
    fputs("Options:\n", stdout);

    int count = value_collection_length(*specs);
    for (int i = 0; i < count; i++) {
        Value *spec = value_collection_at(*specs, i);
        if (!spec) continue;
        const Value *name = spec_name(line, fn, spec);
        const Value *type = NULL;
        int kind = spec_kind(line, fn, spec, &type);
        Value *short_v = value_dict_get(*spec, "short", 5);
        if (short_v && short_v->type != VAL_NIL) {
            if (short_v->type != VAL_STRING) {
                cp_report("Error line %d: argparse.%s() requires spec 'short' "
                          "to be a string\n", line, fn);
                cp_abort();
            }
        } else {
            short_v = NULL;
        }
        Value *help_v = value_dict_get(*spec, "help", 4);
        if (help_v && help_v->type != VAL_NIL) {
            if (help_v->type != VAL_STRING) {
                cp_report("Error line %d: argparse.%s() requires spec 'help' "
                          "to be a string\n", line, fn);
                cp_abort();
            }
        } else {
            help_v = NULL;
        }
        Value *required_v = value_dict_get(*spec, "required", 8);
        int required = required_v && required_v->type != VAL_NIL
            ? value_truthy(required_v) : 0;

        fputs("  ", stdout);
        if (short_v && short_v->slen > 0) {
            out_text(short_v->sval, short_v->slen);
            fputs(", ", stdout);
        }
        out_text(name->sval, name->slen);
        if (kind != ARG_KIND_BOOL) {
            fputs(" <", stdout);
            out_text(type->sval, type->slen);
            fputc('>', stdout);
        }
        fputc('\t', stdout);
        int help_len = help_v ? help_v->slen : 0;
        if (help_v) out_text(help_v->sval, help_v->slen);
        if (required) {
            if (help_len > 0) fputc(' ', stdout);
            fputs("[required]", stdout);
        }
        fputc('\n', stdout);
    }
    fputs("  -h, --help\tShow this help message\n", stdout);
    fflush(stdout);
}

static Value print_usage_call(int line, const char *fn, int argc, Value *args) {
    want_count(line, fn, argc, 1, 1);
    print_usage(line, fn, &args[0]);
    return value_nil();
}

static Value set_help_call(int line, const char *fn, int argc, Value *args) {
    want_count(line, fn, argc, 2, 2);
    need_parser(line, fn, &args[0], NULL, NULL);
    if (args[1].type != VAL_NIL &&
        !((args[1].type == VAL_FUNC && args[1].fn) || (args[1].type == VAL_VM_FUNC && args[1].vmfn))) {
        cp_report("Error line %d: argparse.%s() requires fn to be a function "
                  "or nil\n", line, fn);
        cp_abort();
    }
    value_dict_set(&args[0], HELP_FORMATTER_KEY, HELP_FORMATTER_KEY_LEN,
                   value_copy(args[1]));
    return value_nil();
}

static Value convert_value_call(int line, const char *fn, int argc, Value *args) {
    want_count(line, fn, argc, 3, 3);
    need_string(line, fn, &args[0], "flag_name");
    if (args[1].type != VAL_DICT) {
        cp_report("Error line %d: argparse.%s() requires spec to be a "
                  "dictionary\n", line, fn);
        cp_abort();
    }
    int kind = spec_kind(line, fn, &args[1], NULL);
    need_string(line, fn, &args[2], "raw");
    return convert_for_spec(line, fn,
                            args[0].sval ? args[0].sval : "", args[0].slen,
                            kind,
                            args[2].sval ? args[2].sval : "", args[2].slen);
}

typedef struct {
    Value result;
    Value values;
    Value seen;
    Value positional;
} ParseState;

static void parse_state_cleanup(void *arg) {
    ParseState *s = arg;
    value_free(s->result);
    value_free(s->values);
    value_free(s->seen);
    value_free(s->positional);
    s->result = value_nil();
    s->values = value_nil();
    s->seen = value_nil();
    s->positional = value_nil();
}

static int arg_is(const char *a, int len, const char *lit) {
    int n = (int)strlen(lit);
    return len == n && memcmp(a, lit, (size_t)n) == 0;
}

static Value parse_args_call(int line, const char *fn, int argc, Value *args) {
    want_count(line, fn, argc, 1, 1);
    Value *specs = NULL;
    Value *flags = NULL;
    need_parser(line, fn, &args[0], &specs, &flags);

    ParseState state;
    state.result = value_nil();
    state.values = value_nil();
    state.seen = value_nil();
    state.positional = value_nil();
    cp_cleanup_push(parse_state_cleanup, &state);
    state.values = value_collection(VAL_DICT);
    state.seen = value_collection(VAL_DICT);
    state.positional = value_collection(VAL_ARRAY);

    int spec_count = value_collection_length(*specs);
    for (int idx = 0; idx < spec_count; idx++) {
        Value *spec = value_collection_at(*specs, idx);
        if (!spec) continue;
        const Value *name = spec_name(line, fn, spec);
        int kind = spec_kind(line, fn, spec, NULL);
        Value *def = value_dict_get(*spec, "default", 7);
        Value value;
        if (kind == ARG_KIND_BOOL)
            value = value_bool(def ? value_truthy(def) : 0);
        else
            value = def ? value_copy(*def) : value_nil();
        value_dict_set(&state.values, name->sval ? name->sval : "",
                       name->slen, value);
    }

    int script_argc = eval_arg_count();
    for (int i = 0; i < script_argc; i++) {
        const char *a = eval_arg_at(i);
        if (!a) a = "";
        int alen = (int)strlen(a);

        if (arg_is(a, alen, "-h") || arg_is(a, alen, "--help")) {
            print_usage(line, fn, &args[0]);
            cp_exit_request(0);
        }
        if (arg_is(a, alen, "--")) {
            for (i++; i < script_argc; i++) {
                const char *pos = eval_arg_at(i);
                if (!pos) pos = "";
                value_array_push(&state.positional,
                                 value_string(pos, (int)strlen(pos)));
            }
            break;
        }

        const char *eq = memchr(a, '=', (size_t)alen);
        int flag_len = alen;
        int has_inline = 0;
        const char *inline_val = NULL;
        int inline_len = 0;
        if (alen > 0 && a[0] == '-' && eq) {
            int pos = (int)(eq - a);
            if (pos > 0) {
                flag_len = pos;
                has_inline = 1;
                inline_val = eq + 1;
                inline_len = alen - pos - 1;
            }
        }

        Value *spec = value_dict_get(*flags, a, flag_len);
        if (spec) {
            const Value *name = spec_name(line, fn, spec);
            int kind = spec_kind(line, fn, spec, NULL);
            value_dict_set(&state.seen, name->sval ? name->sval : "",
                           name->slen, value_bool(1));
            if (kind == ARG_KIND_BOOL) {
                if (has_inline) {
                    cp_report("Error line %d: argparse.%s(): bool flag %.*s "
                              "does not accept a value\n",
                              line, fn, flag_len, a);
                    cp_abort();
                }
                value_dict_set(&state.values, name->sval ? name->sval : "",
                               name->slen, value_bool(1));
            } else {
                const char *raw = NULL;
                int raw_len = 0;
                if (has_inline) {
                    raw = inline_val;
                    raw_len = inline_len;
                } else {
                    if (i + 1 >= script_argc) {
                        cp_report("Error line %d: argparse.%s(): %.*s requires "
                                  "a value\n", line, fn, flag_len, a);
                        cp_abort();
                    }
                    i++;
                    raw = eval_arg_at(i);
                    if (!raw) raw = "";
                    raw_len = (int)strlen(raw);
                }
                Value converted = convert_for_spec(line, fn, a, flag_len,
                                                   kind, raw, raw_len);
                value_dict_set(&state.values, name->sval ? name->sval : "",
                               name->slen, converted);
            }
        } else if (alen > 1 && a[0] == '-') {
            cp_report("Error line %d: argparse.%s(): unknown flag: %.*s\n",
                      line, fn, alen, a);
            cp_abort();
        } else {
            value_array_push(&state.positional, value_string(a, alen));
        }
    }

    for (int idx = 0; idx < spec_count; idx++) {
        Value *spec = value_collection_at(*specs, idx);
        if (!spec) continue;
        const Value *name = spec_name(line, fn, spec);
        (void)spec_kind(line, fn, spec, NULL);
        Value *required_v = value_dict_get(*spec, "required", 8);
        int required = required_v && required_v->type != VAL_NIL
            ? value_truthy(required_v) : 0;
        if (!required) continue;
        int seen = value_dict_get(state.seen, name->sval ? name->sval : "",
                                  name->slen) != NULL;
        Value *current = value_dict_get(state.values,
                                        name->sval ? name->sval : "",
                                        name->slen);
        if (!seen && (!current || current->type == VAL_NIL)) {
            cp_report("Error line %d: argparse.%s(): required flag not "
                      "provided: %.*s\n", line, fn, name->slen,
                      name->sval ? name->sval : "");
            cp_abort();
        }
    }

    state.result = value_collection(VAL_DICT);
    value_dict_set(&state.result, "values", 6, state.values);
    state.values = value_nil();
    value_dict_set(&state.result, "args", 4, state.positional);
    state.positional = value_nil();
    value_free(state.seen);
    state.seen = value_nil();
    cp_cleanup_pop(0);
    return state.result;
}

Value argparse_call(int line, const char *fn, int fnlen,
                    Value *args, int argc) {
    if (fn_is(fn, fnlen, "create"))
        return create_parser(line, "create", argc, args);
    if (fn_is(fn, fnlen, "add"))
        return add_flag(line, "add", argc, args);
    if (fn_is(fn, fnlen, "find_spec"))
        return find_flag_spec(line, "find_spec", argc, args);
    if (fn_is(fn, fnlen, "usage"))
        return print_usage_call(line, "usage", argc, args);
    if (fn_is(fn, fnlen, "set_help"))
        return set_help_call(line, "set_help", argc, args);
    if (fn_is(fn, fnlen, "convert_value"))
        return convert_value_call(line, "convert_value", argc, args);
    if (fn_is(fn, fnlen, "parse"))
        return parse_args_call(line, "parse", argc, args);

    cp_report("Error line %d: module 'argparse' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
    return value_nil();
}
