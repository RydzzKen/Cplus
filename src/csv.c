#define _POSIX_C_SOURCE 200809L
#include "csv.h"
#include "error.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CSV_MAX_BYTES ((size_t)64 * 1024 * 1024)

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} Buf;

typedef struct {
    char delim;
    char quote;
    const char *newline;
    int newline_len;
    int has_columns;
    Value columns;
    int header;
    int header_set;
    int quote_all;
} CsvOpts;

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void want_count(int line, const char *fn, int argc, int min, int max) {
    if (argc >= min && argc <= max) return;
    if (min == max)
        cp_report("Error line %d: csv.%s() requires %d argument(s)\n",
                  line, fn, min);
    else
        cp_report("Error line %d: csv.%s() requires %d to %d arguments\n",
                  line, fn, min, max);
    cp_abort();
}

static const char *need_string(int line, const char *fn, const Value *v,
                               const char *what, int *len) {
    if (v->type != VAL_STRING && v->type != VAL_BYTES) {
        cp_report("Error line %d: csv.%s() requires %s to be a string or bytes\n",
                  line, fn, what);
        cp_abort();
    }
    *len = v->slen;
    return v->sval;
}

/* ---------------------------------------------------------------- buffer */

static void buf_reserve(Buf *b, size_t extra) {
    if (extra > CSV_MAX_BYTES || b->len > CSV_MAX_BYTES - extra) {
        free(b->data);
        b->data = NULL;
        cp_report("Error line: csv output exceeds %zu bytes\n", CSV_MAX_BYTES);
        cp_abort();
    }
    size_t need = b->len + extra;
    if (need <= b->cap) return;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < need) {
        if (cap > CSV_MAX_BYTES / 2) { cap = CSV_MAX_BYTES; break; }
        cap *= 2;
    }
    char *grown = realloc(b->data, cap);
    if (!grown) {
        free(b->data);
        b->data = NULL;
        cp_report("Error line: csv out of memory\n");
        cp_abort();
    }
    b->data = grown;
    b->cap = cap;
}

static void buf_put(Buf *b, const char *s, size_t n) {
    if (n == 0) return;
    buf_reserve(b, n);
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

static void buf_putc(Buf *b, char c) {
    buf_reserve(b, 1);
    b->data[b->len++] = c;
}

static void buf_free(Buf *b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

/* Cleanup stack: cp_abort() meng-unwind sebelum longjmp, jadi alamat stack
 * di argumen masih valid dan buffer sementara tidak bocor. */
static void csv_buf_release(void *arg) {
    buf_free(arg);
}

static void csv_value_release(void *arg) {
    Value *v = arg;
    value_free(*v);
    *v = value_nil();
}

typedef struct {
    Buf *out;
    Buf *field;
    Value *cols;
    int free_cols;
} StringifyState;

static void csv_stringify_release(void *arg) {
    StringifyState *st = arg;
    buf_free(st->out);
    buf_free(st->field);
    if (st->free_cols && st->cols) {
        value_free(*st->cols);
        *st->cols = value_nil();
    }
}

/* --------------------------------------------------------------- options */

static void opt_error(int line, const char *fn, const char *key,
                      const char *want) {
    cp_report("Error line %d: csv.%s() option \"%s\" must be %s\n",
              line, fn, key, want);
    cp_abort();
}

static char opt_char(int line, const char *fn, Value *opts, const char *key,
                     char dflt, char other) {
    Value *v = value_dict_get(*opts, key, (int)strlen(key));
    if (!v) return dflt;
    if (v->type != VAL_STRING || v->slen != 1)
        opt_error(line, fn, key, "a 1-byte string");
    char c = v->sval[0];
    if (c == '\r' || c == '\n')
        opt_error(line, fn, key, "a byte other than CR or LF");
    if (other && c == other)
        opt_error(line, fn, key, "different from the delimiter");
    return c;
}

static void read_opts(int line, const char *fn, Value *opts, CsvOpts *o) {
    o->delim = ',';
    o->quote = '"';
    o->newline = "\n";
    o->newline_len = 1;
    o->has_columns = 0;
    o->columns = value_nil();
    o->header = 0;
    o->header_set = 0;
    o->quote_all = 0;
    if (!opts) return;

    if (opts->type != VAL_DICT)
        opt_error(line, fn, "options", "a dictionary");
    o->delim = opt_char(line, fn, opts, "delimiter", ',', 0);
    o->quote = opt_char(line, fn, opts, "quote", '"', o->delim);
    if (o->delim == o->quote)
        opt_error(line, fn, "quote", "different from the delimiter");

    Value *nl = value_dict_get(*opts, "newline", 7);
    if (nl) {
        if (nl->type != VAL_STRING ||
            !((nl->slen == 1 && nl->sval[0] == '\n') ||
              (nl->slen == 2 && nl->sval[0] == '\r' && nl->sval[1] == '\n')))
            opt_error(line, fn, "newline", "\"\\n\" or \"\\r\\n\"");
        o->newline = nl->sval;
        o->newline_len = nl->slen;
    }

    Value *qa = value_dict_get(*opts, "quote_all", 9);
    if (qa) {
        if (qa->type != VAL_BOOL)
            opt_error(line, fn, "quote_all", "a boolean");
        o->quote_all = qa->ival != 0;
    }

    Value *cols = value_dict_get(*opts, "columns", 7);
    if (cols) {
        if (cols->type != VAL_ARRAY)
            opt_error(line, fn, "columns", "an array of strings");
        for (int i = 0; i < value_collection_length(*cols); i++) {
            Value *c = value_collection_at(*cols, i);
            if (c->type != VAL_STRING)
                opt_error(line, fn, "columns", "an array of strings");
        }
        o->has_columns = 1;
        o->columns = *cols;
    }

    Value *h = value_dict_get(*opts, "header", 6);
    if (h) {
        if (h->type == VAL_BOOL) {
            o->header = h->ival != 0;
            o->header_set = 1;
        } else if (h->type == VAL_ARRAY) {
            for (int i = 0; i < value_collection_length(*h); i++) {
                Value *c = value_collection_at(*h, i);
                if (c->type != VAL_STRING)
                    opt_error(line, fn, "header", "a boolean or array of strings");
            }
            o->has_columns = 1;
            o->columns = *h;
            o->header = 1;
            o->header_set = 1;
        } else {
            opt_error(line, fn, "header", "a boolean or array of strings");
        }
    }
}

/* ----------------------------------------------------------------- parse */

static void finish_record(Value *rows, Value *row, Buf *field) {
    const char *s = field->len ? field->data : "";
    value_array_push(row, value_string(s, (int)field->len));
    field->len = 0;
    value_array_push(rows, *row);
    *row = value_collection(VAL_ARRAY);
}

static Value parse_rows(int line, const char *fn, const Value *text,
                        const CsvOpts *o) {
    const char *s = text->sval;
    int len = text->slen;
    int i = 0;

    /* Lewati BOM UTF-8 agar header tidak ikut tercemar. */
    if (len >= 3 && (unsigned char)s[0] == 0xEF &&
        (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        i = 3;

    Value rows = value_collection(VAL_ARRAY);
    Value row = value_collection(VAL_ARRAY);
    Buf field = {0};
    cp_cleanup_push(csv_value_release, &rows);
    cp_cleanup_push(csv_value_release, &row);
    cp_cleanup_push(csv_buf_release, &field);
    int in_quotes = 0, record_started = 0, field_started = 0;

    while (i < len) {
        unsigned char c = (unsigned char)s[i];
        if (in_quotes) {
            if (c == (unsigned char)o->quote) {
                if (i + 1 < len &&
                    (unsigned char)s[i + 1] == (unsigned char)o->quote) {
                    buf_putc(&field, o->quote);
                    i += 2;
                } else {
                    in_quotes = 0;
                    i++;
                }
            } else {
                buf_putc(&field, (char)c);
                i++;
            }
            continue;
        }
        if (c == (unsigned char)o->quote && !field_started) {
            in_quotes = 1;
            field_started = 1;
            record_started = 1;
            i++;
        } else if (c == (unsigned char)o->delim) {
            value_array_push(&row,
                             value_string(field.len ? field.data : "",
                                          (int)field.len));
            field.len = 0;
            field_started = 0;
            record_started = 1;
            i++;
        } else if (c == '\r') {
            if (i + 1 < len && s[i + 1] == '\n') i++;
            i++;
            finish_record(&rows, &row, &field);
            field_started = 0;
            record_started = 0;
        } else if (c == '\n') {
            i++;
            finish_record(&rows, &row, &field);
            field_started = 0;
            record_started = 0;
        } else {
            buf_putc(&field, (char)c);
            field_started = 1;
            record_started = 1;
            i++;
        }
    }

    if (in_quotes) {
        cp_report("Error line %d: csv.%s() has an unterminated quoted field\n",
                  line, fn);
        cp_abort();
    }
    if (record_started) finish_record(&rows, &row, &field);

    cp_cleanup_pop(0);   /* field */
    cp_cleanup_pop(0);   /* row */
    cp_cleanup_pop(0);   /* rows */
    buf_free(&field);
    value_free(row);   /* baris kosong yang belum dipakai */
    return rows;
}

static Value rows_to_objects(int line, const char *fn, Value rows) {
    (void)line;
    (void)fn;
    Value out = value_collection(VAL_ARRAY);
    int n = value_collection_length(rows);
    if (n == 0) return out;

    Value header = *value_collection_at(rows, 0);
    int hc = value_collection_length(header);
    for (int i = 1; i < n; i++) {
        Value r = *value_collection_at(rows, i);
        int rc = value_collection_length(r);
        Value d = value_collection(VAL_DICT);
        for (int j = 0; j < hc; j++) {
            Value key = *value_collection_at(header, j);
            Value cell;
            if (j < rc) cell = value_copy(*value_collection_at(r, j));
            else        cell = value_string("", 0);
            value_dict_set(&d, key.sval, key.slen, cell);
        }
        value_array_push(&out, d);
    }
    return out;
}

/* ------------------------------------------------------------- stringify */

static void value_to_text(Buf *b, Value v, int line, const char *fn) {
    char tmp[64];
    switch (v.type) {
        case VAL_STRING:
        case VAL_BYTES:
            buf_put(b, v.sval, (size_t)v.slen);
            break;
        case VAL_NUMBER: {
            int n = snprintf(tmp, sizeof tmp, "%lld", (long long)v.ival);
            buf_put(b, tmp, (size_t)n);
            break;
        }
        case VAL_FLOAT: {
            int n = snprintf(tmp, sizeof tmp, "%g", v.fval);
            buf_put(b, tmp, (size_t)n);
            break;
        }
        case VAL_BOOL:
            buf_put(b, v.ival ? "true" : "false", v.ival ? 4 : 5);
            break;
        case VAL_NIL:
            break;
        default:
            if (v.type == VAL_CLASS || v.type == VAL_INSTANCE ||
                v.type == VAL_BOUND_METHOD || v.type == VAL_PROPERTY) {
                const char *kind = v.type == VAL_CLASS ? "class" :
                                   v.type == VAL_INSTANCE ? "instance" :
                                   v.type == VAL_PROPERTY ? "property" :
                                   "bound method";
                cp_report("Error line %d: csv.%s() cannot write value of type %s "
                          "as a CSV field\n", line, fn, kind);
            } else {
                cp_report("Error line %d: csv.%s() cannot write a %s value as a "
                          "CSV field\n", line, fn,
                          v.type == VAL_ARRAY ? "array" :
                          v.type == VAL_DICT ? "dictionary" : "non-scalar");
            }
            cp_abort();
    }
}

static void write_field(Buf *out, Buf *field, const CsvOpts *o) {
    int quoted = o->quote_all;
    for (size_t k = 0; k < field->len && !quoted; k++) {
        char c = field->data[k];
        if (c == o->delim || c == o->quote || c == '\n' || c == '\r')
            quoted = 1;
    }
    if (!quoted) {
        buf_put(out, field->data, field->len);
        return;
    }
    buf_putc(out, o->quote);
    for (size_t k = 0; k < field->len; k++) {
        char c = field->data[k];
        if (c == o->quote) buf_putc(out, o->quote);
        buf_putc(out, c);
    }
    buf_putc(out, o->quote);
}

static void write_cell(Buf *out, Buf *field, const CsvOpts *o, Value v,
                       int line, const char *fn) {
    field->len = 0;
    value_to_text(field, v, line, fn);
    write_field(out, field, o);
}

static void write_columns(Buf *out, Buf *field, const CsvOpts *o, Value cols,
                          int line, const char *fn) {
    int n = value_collection_length(cols);
    for (int j = 0; j < n; j++) {
        if (j) buf_putc(out, o->delim);
        write_cell(out, field, o, *value_collection_at(cols, j), line, fn);
    }
    buf_put(out, o->newline, (size_t)o->newline_len);
}

static Value stringify_rows(int line, const char *fn, Value rows,
                            const CsvOpts *o) {
    if (rows.type != VAL_ARRAY) {
        cp_report("Error line %d: csv.%s() requires rows to be an array\n",
                  line, fn);
        cp_abort();
    }
    int n = value_collection_length(rows);
    int objects = n > 0 && value_collection_at(rows, 0)->type == VAL_DICT;

    Value cols = value_nil();
    int cols_owned = 0;
    Buf out = {0};
    Buf field = {0};
    StringifyState st = {&out, &field, &cols, 0};
    cp_cleanup_push(csv_stringify_release, &st);
    if (objects) {
        if (o->has_columns) {
            cols = o->columns;
        } else {
            cols = value_collection(VAL_ARRAY);
            cols_owned = 1;
            st.free_cols = 1;
            Value first = *value_collection_at(rows, 0);
            for (int i = 0; i < value_collection_length(first); i++) {
                const char *k = value_collection_key(first, i);
                int kl = value_collection_key_length(first, i);
                value_array_push(&cols, value_string(k, kl));
            }
        }
    }

    if (objects) {
        int header = o->header_set ? o->header : 1;
        if (header) write_columns(&out, &field, o, cols, line, fn);
        for (int i = 0; i < n; i++) {
            Value r = *value_collection_at(rows, i);
            if (r.type != VAL_DICT) {
                cp_report("Error line %d: csv.%s() cannot mix dictionaries "
                          "and arrays in rows\n", line, fn);
                cp_abort();
            }
            int c = value_collection_length(cols);
            for (int j = 0; j < c; j++) {
                if (j) buf_putc(&out, o->delim);
                Value key = *value_collection_at(cols, j);
                Value *cell = value_dict_get(r, key.sval, key.slen);
                write_cell(&out, &field, o,
                           cell ? *cell : value_nil(), line, fn);
            }
            buf_put(&out, o->newline, (size_t)o->newline_len);
        }
    } else {
        int header = o->header_set ? o->header : 0;
        if (header) {
            if (!o->has_columns) {
                cp_report("Error line %d: csv.%s() option \"header\" for array "
                          "rows requires \"columns\"\n", line, fn);
                cp_abort();
            }
            write_columns(&out, &field, o, o->columns, line, fn);
        }
        for (int i = 0; i < n; i++) {
            Value r = *value_collection_at(rows, i);
            if (r.type != VAL_ARRAY) {
                cp_report("Error line %d: csv.%s() cannot mix arrays and "
                          "dictionaries in rows\n", line, fn);
                cp_abort();
            }
            int c = value_collection_length(r);
            for (int j = 0; j < c; j++) {
                if (j) buf_putc(&out, o->delim);
                write_cell(&out, &field, o, *value_collection_at(r, j),
                           line, fn);
            }
            buf_put(&out, o->newline, (size_t)o->newline_len);
        }
    }

    cp_cleanup_pop(0);
    buf_free(&field);
    if (cols_owned) value_free(cols);
    Value result = value_string(out.data ? out.data : "", (int)out.len);
    buf_free(&out);
    return result;
}

/* ------------------------------------------------------------------ file */

static Value read_file_value(int line, const char *fn, const Value *path) {
    if (memchr(path->sval, '\0', (size_t)path->slen)) {
        cp_report("Error line %d: csv.%s() path must not contain NUL bytes\n",
                  line, fn);
        cp_abort();
    }
    FILE *f = fopen(path->sval, "rb");
    if (!f) {
        cp_report("Error line %d: csv.%s() cannot open '%s'\n",
                  line, fn, path->sval);
        cp_abort();
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        cp_report("Error line %d: csv.%s() cannot seek '%s'\n",
                  line, fn, path->sval);
        cp_abort();
    }
    long size = ftell(f);
    if (size < 0) {
        fclose(f);
        cp_report("Error line %d: csv.%s() cannot size '%s'\n",
                  line, fn, path->sval);
        cp_abort();
    }
    if ((unsigned long)size > CSV_MAX_BYTES) {
        fclose(f);
        cp_report("Error line %d: csv.%s() refuses '%s' larger than %zu bytes\n",
                  line, fn, path->sval, CSV_MAX_BYTES);
        cp_abort();
    }
    rewind(f);
    char *buf = malloc((size_t)size + 1);
    if (!buf) {
        fclose(f);
        cp_report("Error line %d: csv.%s() out of memory\n", line, fn);
        cp_abort();
    }
    size_t got = fread(buf, 1, (size_t)size, f);
    fclose(f);
    if (got != (size_t)size) {
        free(buf);
        cp_report("Error line %d: csv.%s() cannot read '%s'\n",
                  line, fn, path->sval);
        cp_abort();
    }
    Value text = value_string(buf, (int)size);
    free(buf);
    return text;
}

static void write_file_value(int line, const char *fn, const Value *path,
                             Value text) {
    if (memchr(path->sval, '\0', (size_t)path->slen)) {
        cp_report("Error line %d: csv.%s() path must not contain NUL bytes\n",
                  line, fn);
        cp_abort();
    }
    FILE *f = fopen(path->sval, "wb");
    if (!f) {
        cp_report("Error line %d: csv.%s() cannot open '%s' for writing\n",
                  line, fn, path->sval);
        cp_abort();
    }
    size_t wrote = text.slen > 0
        ? fwrite(text.sval, 1, (size_t)text.slen, f) : 0;
    int bad = ferror(f) != 0;
    if (fclose(f) != 0) bad = 1;
    if (bad || wrote != (size_t)text.slen) {
        cp_report("Error line %d: csv.%s() cannot write '%s'\n",
                  line, fn, path->sval);
        cp_abort();
    }
}

/* -------------------------------------------------------------- dispatch */

static Value parse_dispatch(int line, const char *fn, Value *args, int argc,
                            int objects) {
    want_count(line, fn, argc, 1, 2);
    int len;
    const char *s = need_string(line, fn, &args[0], "text", &len);
    (void)s;
    CsvOpts o;
    read_opts(line, fn, argc >= 2 ? &args[1] : NULL, &o);
    Value rows = parse_rows(line, fn, &args[0], &o);
    if (!objects) return rows;
    Value out = rows_to_objects(line, fn, rows);
    value_free(rows);
    return out;
}

static Value read_dispatch(int line, const char *fn, Value *args, int argc,
                           int objects) {
    want_count(line, fn, argc, 1, 2);
    int len;
    (void)need_string(line, fn, &args[0], "path", &len);
    CsvOpts o;
    read_opts(line, fn, argc >= 2 ? &args[1] : NULL, &o);
    Value text = read_file_value(line, fn, &args[0]);
    Value rows = parse_rows(line, fn, &text, &o);
    value_free(text);
    if (!objects) return rows;
    Value out = rows_to_objects(line, fn, rows);
    value_free(rows);
    return out;
}

Value csv_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "parse"))
        return parse_dispatch(line, "parse", args, argc, 0);
    if (fn_is(fn, fnlen, "parse_objects"))
        return parse_dispatch(line, "parse_objects", args, argc, 1);
    if (fn_is(fn, fnlen, "read"))
        return read_dispatch(line, "read", args, argc, 0);
    if (fn_is(fn, fnlen, "read_objects"))
        return read_dispatch(line, "read_objects", args, argc, 1);
    if (fn_is(fn, fnlen, "stringify")) {
        want_count(line, "stringify", argc, 1, 2);
        CsvOpts o;
        read_opts(line, "stringify", argc >= 2 ? &args[1] : NULL, &o);
        return stringify_rows(line, "stringify", args[0], &o);
    }
    if (fn_is(fn, fnlen, "write")) {
        want_count(line, "write", argc, 2, 3);
        int len;
        (void)need_string(line, "write", &args[0], "path", &len);
        CsvOpts o;
        read_opts(line, "write", argc >= 3 ? &args[2] : NULL, &o);
        Value text = stringify_rows(line, "write", args[1], &o);
        write_file_value(line, "write", &args[0], text);
        value_free(text);
        return value_bool(1);
    }

    cp_report("Error line %d: unknown csv function '%.*s'\n", line, fnlen, fn);
    cp_abort();
    return value_nil();
}
