#include "json.h"
#include "error.h"
#include "coroutine.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <math.h>

#define JSON_MAX_DEPTH 256   /* batas kedalaman objek/array (cegah stack overflow) */

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, fnlen) == 0;
}

/* ---------------------------------------------------------------- scanner
 * Semua fungsi skip_* menerima pointer ke awal token dan mengembalikan
 * pointer tepat setelah token, atau NULL kalau JSON tidak valid. */

static const char *ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static const char *skip_value(const char *p, int depth);

static const char *skip_string(const char *p) {
    if (*p != '"') return NULL;
    p++;
    for (;;) {
        unsigned char c = (unsigned char)*p;
        if (c == '\0' || c < 0x20) return NULL;      /* tak tertutup / kontrol mentah */
        if (c == '"') return p + 1;
        if (c == '\\') {
            p++;
            switch (*p) {
                case '"': case '\\': case '/': case 'b': case 'f':
                case 'n': case 'r': case 't': break;
                case 'u':
                    for (int i = 1; i <= 4; i++) {
                        char h = p[i];
                        if (!((h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') || (h >= 'A' && h <= 'F')))
                            return NULL;
                    }
                    p += 4;
                    break;
                default: return NULL;
            }
        }
        p++;
    }
}

static const char *skip_number(const char *p) {
    if (*p == '-') p++;
    if (*p == '0') p++;
    else if (*p >= '1' && *p <= '9') { while (*p >= '0' && *p <= '9') p++; }
    else return NULL;
    if (*p == '.') {
        p++;
        if (!(*p >= '0' && *p <= '9')) return NULL;
        while (*p >= '0' && *p <= '9') p++;
    }
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-') p++;
        if (!(*p >= '0' && *p <= '9')) return NULL;
        while (*p >= '0' && *p <= '9') p++;
    }
    return p;
}

static const char *skip_literal(const char *p, const char *word) {
    size_t n = strlen(word);
    return strncmp(p, word, n) == 0 ? p + n : NULL;
}

static const char *skip_value(const char *p, int depth) {
    if (depth > JSON_MAX_DEPTH) return NULL;
    p = ws(p);
    switch (*p) {
        case '"': return skip_string(p);
        case 't': return skip_literal(p, "true");
        case 'f': return skip_literal(p, "false");
        case 'n': return skip_literal(p, "null");
        case '[': {
            p = ws(p + 1);
            if (*p == ']') return p + 1;
            for (;;) {
                p = skip_value(p, depth + 1);
                if (!p) return NULL;
                p = ws(p);
                if (*p == ',') { p++; continue; }
                if (*p == ']') return p + 1;
                return NULL;
            }
        }
        case '{': {
            p = ws(p + 1);
            if (*p == '}') return p + 1;
            for (;;) {
                p = ws(p);
                p = skip_string(p);
                if (!p) return NULL;
                p = ws(p);
                if (*p != ':') return NULL;
                p = skip_value(p + 1, depth + 1);
                if (!p) return NULL;
                p = ws(p);
                if (*p == ',') { p++; continue; }
                if (*p == '}') return p + 1;
                return NULL;
            }
        }
        default:
            if (*p == '-' || (*p >= '0' && *p <= '9')) return skip_number(p);
            return NULL;
    }
}

/* ------------------------------------------------------------ string decode */

static int hex4(const char *p) {
    int v = 0;
    for (int i = 0; i < 4; i++) {
        char h = p[i];
        v <<= 4;
        if      (h >= '0' && h <= '9') v |= h - '0';
        else if (h >= 'a' && h <= 'f') v |= h - 'a' + 10;
        else                           v |= h - 'A' + 10;
    }
    return v;
}

static char *put_utf8(char *o, unsigned long cp) {
    if (cp < 0x80)         { *o++ = (char)cp; }
    else if (cp < 0x800)   { *o++ = (char)(0xC0 | (cp >> 6));
                             *o++ = (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { *o++ = (char)(0xE0 | (cp >> 12));
                             *o++ = (char)(0x80 | ((cp >> 6) & 0x3F));
                             *o++ = (char)(0x80 | (cp & 0x3F)); }
    else                   { *o++ = (char)(0xF0 | (cp >> 18));
                             *o++ = (char)(0x80 | ((cp >> 12) & 0x3F));
                             *o++ = (char)(0x80 | ((cp >> 6) & 0x3F));
                             *o++ = (char)(0x80 | (cp & 0x3F)); }
    return o;
}

/* Urai string JSON di p (p menunjuk ke '"' pembuka, sudah divalidasi skip_string).
 * Hasil malloc, diakhiri '\0'; *outlen = panjang. Hasil tidak pernah memuat
 * byte NUL: \u0000 diganti U+FFFD karena string C+ berakhir di NUL. */
static char *decode_string(const char *p, int *outlen) {
    const char *end = skip_string(p);
    size_t cap = (size_t)(end - p) + 1;       /* hasil tidak pernah lebih panjang dari sumber */
    char *out = malloc(cap + 4);
    char *o = out;
    for (p++; *p != '"'; p++) {
        if (*p != '\\') { *o++ = *p; continue; }
        p++;
        switch (*p) {
            case 'b': *o++ = '\b'; break;
            case 'f': *o++ = '\f'; break;
            case 'n': *o++ = '\n'; break;
            case 'r': *o++ = '\r'; break;
            case 't': *o++ = '\t'; break;
            case 'u': {
                unsigned long cp = (unsigned long)hex4(p + 1);
                p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF) {          /* pasangan surrogate */
                    if (p[1] == '\\' && p[2] == 'u') {
                        unsigned long lo = (unsigned long)hex4(p + 3);
                        if (lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        } else cp = 0xFFFD;
                    } else cp = 0xFFFD;
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    cp = 0xFFFD;
                }
                if (cp == 0) cp = 0xFFFD;
                o = put_utf8(o, cp);
                break;
            }
            default: *o++ = *p;      /* " \ / */
        }
    }
    *o = '\0';
    *outlen = (int)(o - out);
    return out;
}

/* ------------------------------------------------------------ path lookup */

/* apakah string JSON di p (kunci objek) sama dengan seg[0..seglen)? */
static int key_equals(const char *p, const char *seg, int seglen) {
    int n;
    char *k = decode_string(p, &n);
    int eq = (n == seglen && memcmp(k, seg, (size_t)n) == 0);
    free(k);
    return eq;
}

/* Turun satu langkah dari nilai di p memakai segmen seg.
 * return: awal nilai anak, atau NULL kalau tidak ada. Dokumen sudah valid. */
static const char *step(const char *p, const char *seg, int seglen) {
    p = ws(p);
    if (*p == '{') {
        p = ws(p + 1);
        while (*p != '}') {
            const char *key = p;
            p = ws(skip_string(p));
            p = ws(p + 1);                 /* lewati ':' */
            if (key_equals(key, seg, seglen)) return p;
            p = ws(skip_value(p, 0));
            if (*p == ',') p = ws(p + 1);
        }
        return NULL;
    }
    if (*p == '[') {
        if (seglen == 0 || seglen > 9) return NULL;
        long want = 0;
        for (int i = 0; i < seglen; i++) {
            if (seg[i] < '0' || seg[i] > '9') return NULL;
            want = want * 10 + (seg[i] - '0');
        }
        if (seglen > 1 && seg[0] == '0') return NULL;   /* "01" bukan indeks */
        p = ws(p + 1);
        for (long i = 0; *p != ']'; i++) {
            if (i == want) return p;
            p = ws(skip_value(p, 0));
            if (*p == ',') p = ws(p + 1);
        }
        return NULL;
    }
    return NULL;
}

/* Ubah nilai JSON di p menjadi Value C+ */
static Value to_value(const char *p) {
    p = ws(p);
    switch (*p) {
        case '"': {
            int n;
            char *s = decode_string(p, &n);
            Value v = value_string(s, n);
            free(s);
            return v;
        }
        case 't': return value_bool(1);
        case 'f': return value_bool(0);
        case 'n': return value_nil();
        case '{': case '[': {
            const char *end = skip_value(p, 0);
            return value_string(p, (int)(end - p));
        }
        default: {
            const char *end = skip_number(p);
            int n = (int)(end - p);
            int integral = 1;
            for (int i = 0; i < n; i++)
                if (p[i] == '.' || p[i] == 'e' || p[i] == 'E') { integral = 0; break; }
            if (integral && n < 24) {
                char buf[32];
                memcpy(buf, p, (size_t)n);
                buf[n] = '\0';
                errno = 0;
                char *num_end = NULL;
                long long x = strtoll(buf, &num_end, 10);
                if (errno != ERANGE && num_end && *num_end == '\0')
                    return value_number((int64_t)x);
            }
            if (!integral) {
                char buf[128];
                if (n < (int)sizeof(buf)) {
                    memcpy(buf, p, (size_t)n);
                    buf[n] = '\0';
                    char *tail;
                    double d = strtod(buf, &tail);
                    if (*tail == '\0' && isfinite(d)) return value_float(d);
                }
            }
            return value_string(p, n);   /* angka bulat di luar jangkauan 64-bit */
        }
    }
}

static Value json_get(const char *text, const char *path) {
    const char *end = skip_value(text, 0);
    if (!end || *ws(end) != '\0') return value_nil();   /* bukan JSON valid */

    const char *p = ws(text);
    if (*path == '\0') return to_value(p);

    for (;;) {
        const char *dot = strchr(path, '.');
        int seglen = dot ? (int)(dot - path) : (int)strlen(path);
        p = step(p, path, seglen);
        if (!p) return value_nil();
        if (!dot) break;
        path = dot + 1;
    }
    return to_value(p);
}

/* ------------------------------------------------------------ full parsing */

static int parse_json_value(const char **cursor, int depth, Value *out) {
    const char *p = ws(*cursor);
    if (depth > JSON_MAX_DEPTH) return 0;

    if (*p == '{') {
        Value dict = value_collection(VAL_DICT);
        p = ws(p + 1);
        if (*p == '}') {
            *cursor = p + 1;
            *out = dict;
            return 1;
        }
        int since_checkpoint = 0;
        for (;;) {
            if (*p != '"') { value_free(dict); return 0; }
            const char *key_end = skip_string(p);
            if (!key_end) { value_free(dict); return 0; }
            int key_len = 0;
            char *key = decode_string(p, &key_len);
            p = ws(key_end);
            if (*p != ':') { free(key); value_free(dict); return 0; }

            Value child = value_nil();
            *cursor = p + 1;
            if (!parse_json_value(cursor, depth + 1, &child)) {
                free(key);
                value_free(dict);
                return 0;
            }
            value_dict_set(&dict, key, key_len, child);
            free(key);
            if (++since_checkpoint >= 64) {
                since_checkpoint = 0;
                cp_co_checkpoint();
            }

            p = ws(*cursor);
            if (*p == ',') {
                p = ws(p + 1);
                continue;
            }
            if (*p == '}') {
                *cursor = p + 1;
                *out = dict;
                return 1;
            }
            value_free(dict);
            return 0;
        }
    }

    if (*p == '[') {
        Value array = value_collection(VAL_ARRAY);
        p = ws(p + 1);
        if (*p == ']') {
            *cursor = p + 1;
            *out = array;
            return 1;
        }
        int since_checkpoint = 0;
        for (;;) {
            Value child = value_nil();
            *cursor = p;
            if (!parse_json_value(cursor, depth + 1, &child)) {
                value_free(array);
                return 0;
            }
            value_array_push(&array, child);
            if (++since_checkpoint >= 64) {
                since_checkpoint = 0;
                cp_co_checkpoint();
            }
            p = ws(*cursor);
            if (*p == ',') {
                p = ws(p + 1);
                continue;
            }
            if (*p == ']') {
                *cursor = p + 1;
                *out = array;
                return 1;
            }
            value_free(array);
            return 0;
        }
    }

    const char *end = skip_value(p, depth);
    if (!end) return 0;
    *out = to_value(p);
    *cursor = end;
    return 1;
}

static int parse_json(const char *text, Value *out) {
    const char *p = ws(text);
    Value parsed = value_nil();
    if (!parse_json_value(&p, 0, &parsed) || *ws(p) != '\0') {
        value_free(parsed);
        return 0;
    }
    *out = parsed;
    return 1;
}

static char *read_json_file(int line, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        cp_report("Error line %d: json.read() cannot open '%s': %s\n",
                  line, path, strerror(errno));
        cp_abort();
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        int saved = errno;
        fclose(f);
        cp_report("Error line %d: json.read() cannot seek '%s': %s\n",
                  line, path, strerror(saved));
        cp_abort();
    }
    long size = ftell(f);
    if (size < 0 || size > 64L * 1024L * 1024L) {
        fclose(f);
        cp_report("Error line %d: json.read() file is too large (maximum 64 MiB)\n", line);
        cp_abort();
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        int saved = errno;
        fclose(f);
        cp_report("Error line %d: json.read() cannot seek '%s': %s\n",
                  line, path, strerror(saved));
        cp_abort();
    }
    size_t cap = (size_t)size;
    char *buf = malloc(cap + 1);
    if (!buf) {
        fclose(f);
        cp_report("Error line %d: json.read() out of memory\n", line);
        cp_abort();
    }
    size_t got = fread(buf, 1, cap, f);
    int failed = ferror(f) || got != cap;
    int saved = errno;
    fclose(f);
    if (failed) {
        free(buf);
        cp_report("Error line %d: json.read() failed reading '%s': %s\n",
                  line, path, strerror(saved ? saved : EIO));
        cp_abort();
    }
    if (memchr(buf, '\0', got)) {
        free(buf);
        cp_report("Error line %d: json.read() file contains a NUL byte\n", line);
        cp_abort();
    }
    buf[got] = '\0';
    return buf;
}

/* ---------------------------------------------------------------- quote */

/* teks -> literal string JSON lengkap dengan tanda kutip. Byte >= 0x80 (UTF-8)
 * dibiarkan apa adanya; karakter kontrol ditulis sebagai escape. */
static Value json_quote(const char *s, int len) {
    size_t n = (size_t)len;
    char *out = malloc(n * 6 + 3);
    char *o = out;
    *o++ = '"';
    for (int i = 0; i < len; i++) {
        if (i > 0 && i % 4096 == 0) cp_co_checkpoint();
        unsigned char ch = (unsigned char)s[i];
        switch (ch) {
            case '"':  *o++ = '\\'; *o++ = '"';  break;
            case '\\': *o++ = '\\'; *o++ = '\\'; break;
            case '\n': *o++ = '\\'; *o++ = 'n';  break;
            case '\r': *o++ = '\\'; *o++ = 'r';  break;
            case '\t': *o++ = '\\'; *o++ = 't';  break;
            case '\b': *o++ = '\\'; *o++ = 'b';  break;
            case '\f': *o++ = '\\'; *o++ = 'f';  break;
            default:
                if (ch < 0x20) o += sprintf(o, "\\u%04x", ch);
                else           *o++ = (char)ch;
        }
    }
    *o++ = '"';
    *o = '\0';
    Value v = value_string(out, (int)(o - out));
    free(out);
    return v;
}

typedef struct { char *data; size_t len, cap; const char *err; } JsonBuf;

static void jb_add(JsonBuf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 128;
        while (cap < b->len + n + 1) cap *= 2;
        b->data = realloc(b->data, cap);
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static int json_encode(JsonBuf *b, Value v, int depth) {
    if (depth > JSON_MAX_DEPTH) return 0;
    char num[64];
    switch (v.type) {
        case VAL_NIL: jb_add(b, "null", 4); return 1;
        case VAL_BOOL: {
            const char *s = v.ival ? "true" : "false";
            jb_add(b, s, strlen(s)); return 1;
        }
        case VAL_NUMBER:
            snprintf(num, sizeof num, "%" PRId64, v.ival);
            jb_add(b, num, strlen(num)); return 1;
        case VAL_FLOAT:
            if (!isfinite(v.fval)) return 0;
            snprintf(num, sizeof num, "%.17g", v.fval);
            jb_add(b, num, strlen(num)); return 1;
        case VAL_STRING:
        case VAL_BYTES: {
            Value q = json_quote(v.sval ? v.sval : "", v.slen);
            jb_add(b, q.sval, strlen(q.sval));
            value_free(q);
            return 1;
        }
        case VAL_ARRAY:
        case VAL_DICT: {
            int count = value_collection_length(v);
            char open = v.type == VAL_ARRAY ? '[' : '{';
            char close = v.type == VAL_ARRAY ? ']' : '}';
            jb_add(b, &open, 1);
            for (int i = 0; i < count; i++) {
                if (i > 0 && i % 64 == 0) cp_co_checkpoint();
                if (i) jb_add(b, ",", 1);
                if (v.type == VAL_DICT) {
                    Value key = value_string(value_collection_key(v, i),
                                             value_collection_key_length(v, i));
                    Value q = json_quote(key.sval, key.slen);
                    jb_add(b, q.sval, strlen(q.sval));
                    value_free(key); value_free(q);
                    jb_add(b, ":", 1);
                }
                Value *child = value_collection_at(v, i);
                if (!child || !json_encode(b, *child, depth + 1)) return 0;
            }
            jb_add(b, &close, 1);
            return 1;
        }
        case VAL_CLASS:
            b->err = "class";
            return 0;
        case VAL_INSTANCE:
            b->err = "instance";
            return 0;
        case VAL_BOUND_METHOD:
            b->err = "bound method";
            return 0;
        case VAL_PROPERTY:
            b->err = "property";
            return 0;
        default: return 0;
    }
}

static Value json_write(int line, Value *args, int argc) {
    if (argc != 2) {
        cp_report("Error line %d: json.write() requires 2 argument(s)\n", line);
        cp_abort();
    }
    if (args[0].type != VAL_STRING) {
        cp_report("Error line %d: json.write() requires path to be a string\n", line);
        cp_abort();
    }
    JsonBuf b = {0};
    if (!json_encode(&b, args[1], 0)) {
        const char *err = b.err;
        free(b.data);
        if (err)
            cp_report("Error line %d: json.write() cannot serialize value of type %s\n",
                      line, err);
        else
            cp_report("Error line %d: json.write() cannot serialize this value (or nesting is too deep)\n", line);
        cp_abort();
    }
    FILE *f = fopen(args[0].sval, "w");
    if (!f) {
        free(b.data);
        cp_report("Error line %d: json.write() cannot open '%s'\n", line, args[0].sval);
        cp_abort();
    }
    int ok = fputs(b.data ? b.data : "", f) >= 0;
    if (fputc('\n', f) == EOF) ok = 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok) {
        free(b.data);
        cp_report("Error line %d: json.write() failed writing '%s'\n", line, args[0].sval);
        cp_abort();
    }
    free(b.data);
    return value_bool(1);
}

/* ---------------------------------------------------------------- entry */

Value json_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "parse")) {
        if (argc != 1) {
            cp_report("Error line %d: json.parse() requires 1 argument\n", line);
            cp_abort();
        }
        if (args[0].type != VAL_STRING && args[0].type != VAL_BYTES) {
            cp_report("Error line %d: json.parse() requires text to be a string or bytes\n", line);
            cp_abort();
        }
        Value parsed = value_nil();
        if (!parse_json(args[0].sval, &parsed)) {
            cp_report("Error line %d: json.parse() received invalid JSON\n", line);
            cp_abort();
        }
        return parsed;
    }
    if (fn_is(fn, fnlen, "read")) {
        if (argc != 1) {
            cp_report("Error line %d: json.read() requires 1 argument\n", line);
            cp_abort();
        }
        if (args[0].type != VAL_STRING) {
            cp_report("Error line %d: json.read() requires path to be a string\n", line);
            cp_abort();
        }
        char *text = read_json_file(line, args[0].sval);
        Value parsed = value_nil();
        int ok = parse_json(text, &parsed);
        free(text);
        if (!ok) {
            cp_report("Error line %d: json.read() file '%s' contains invalid JSON\n",
                      line, args[0].sval);
            cp_abort();
        }
        return parsed;
    }
    if (fn_is(fn, fnlen, "stringify")) {
        if (argc != 1) {
            cp_report("Error line %d: json.stringify() requires 1 argument(s)\n", line);
            cp_abort();
        }
        JsonBuf b = {0};
        if (!json_encode(&b, args[0], 0)) {
            const char *err = b.err;
            free(b.data);
            if (err)
                cp_report("Error line %d: json.stringify() cannot serialize value of type %s\n",
                          line, err);
            else
                cp_report("Error line %d: json.stringify() cannot serialize this value "
                          "(or nesting is too deep)\n", line);
            cp_abort();
        }
        Value v = value_string(b.data ? b.data : "", (int)b.len);
        free(b.data);
        return v;
    }
    if (fn_is(fn, fnlen, "write")) return json_write(line, args, argc);
    if (fn_is(fn, fnlen, "quote")) {
        if (argc != 1) {
            cp_report("Error line %d: json.quote() requires 1 argument(s)\n", line);
            cp_abort();
        }
        if (args[0].type != VAL_STRING && args[0].type != VAL_BYTES) {
            cp_report("Error line %d: json.quote() requires text to be a string or bytes\n", line);
            cp_abort();
        }
        return json_quote(args[0].sval, args[0].slen);
    }
    if (!fn_is(fn, fnlen, "get")) {
        cp_report("Error line %d: module 'json' has no function '%.*s'\n", line, fnlen, fn);
        cp_abort();
    }
    if (argc != 2) {
        cp_report("Error line %d: json.get() requires 2 argument(s)\n", line);
        cp_abort();
    }
    if (args[0].type != VAL_STRING && args[0].type != VAL_BYTES) {
        cp_report("Error line %d: json.get() requires text to be a string or bytes\n", line);
        cp_abort();
    }
    if (args[1].type != VAL_STRING) {
        cp_report("Error line %d: json.get() requires path to be a string\n", line);
        cp_abort();
    }
    return json_get(args[0].sval, args[1].sval);
}
