#define _POSIX_C_SOURCE 200809L
#include "binary.h"
#include "error.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BIN_MAX_SIZE  ((uint64_t)64 * 1024 * 1024)
#define BIN_MAX_COUNT 1000000

typedef struct {
    char code;
    int64_t count;
} BinItem;

typedef struct {
    BinItem *items;
    int n;
    int cap;
    int little;
    size_t size;
} BinFormat;

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void want_count(int line, const char *name, int argc, int min, int max) {
    if (argc >= min && argc <= max) return;
    if (min == max)
        cp_report("Error line %d: binary.%s() requires %d argument(s)\n",
                  line, name, min);
    else
        cp_report("Error line %d: binary.%s() requires %d to %d arguments\n",
                  line, name, min, max);
    cp_abort();
}

static const char *need_string(int line, const char *name, const Value *v,
                               const char *what, int *len) {
    if (v->type != VAL_STRING && v->type != VAL_BYTES) {
        cp_report("Error line %d: binary.%s() requires %s to be a string or bytes\n",
                  line, name, what);
        cp_abort();
    }
    *len = v->slen;
    return v->sval;
}

static int host_little(void) {
    uint16_t v = 1;
    unsigned char b[2];
    memcpy(b, &v, sizeof b);
    return b[0] == 1;
}

static int is_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* Ukuran satu elemen kode (untuk 's' dikali panjang nanti). */
static size_t code_bytes(char c, int *known) {
    *known = 1;
    switch (c) {
        case 'b': case 'B': case 'c': case 'x': return 1;
        case 'h': case 'H': return 2;
        case 'i': case 'I': case 'f': return 4;
        case 'q': case 'Q': case 'd': return 8;
        case 's': return 1;
        default: *known = 0; return 0;
    }
}

/* Jumlah nilai yang dipakai/dihasilkan item ini. */
static int64_t item_values(const BinItem *it) {
    if (it->code == 'x') return 0;
    if (it->code == 's') return 1;
    return it->count;
}

static void fmt_abort(BinFormat *f, const char *fmt, ...) {
    free(f->items);
    f->items = NULL;

    va_list ap;
    va_start(ap, fmt);
    char msg[256];
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    cp_report("%s", msg);
    cp_abort();
}

static BinFormat parse_format(int line, const char *fn, const char *s, int len) {
    BinFormat f = {0};
    int i = 0;
    f.little = 0;

    while (i < len && is_space((unsigned char)s[i])) i++;
    if (i < len) {
        char c = s[i];
        if (c == '<') { f.little = 1; i++; }
        else if (c == '>') { f.little = 0; i++; }
        else if (c == '=') { f.little = host_little(); i++; }
        else if (c == '!') { f.little = 0; i++; }
    }

    while (i < len) {
        while (i < len && is_space((unsigned char)s[i])) i++;
        if (i >= len) break;

        int had_count = 0;
        int64_t count = 0;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            had_count = 1;
            if (count > BIN_MAX_COUNT) break;
            count = count * 10 + (s[i] - '0');
            i++;
        }
        if (!had_count) count = 1;
        if (i >= len) {
            fmt_abort(&f, "Error line %d: binary.%s(): format ends after a "
                          "repeat count\n", line, fn);
        }

        char code = s[i++];
        int known;
        size_t unit = code_bytes(code, &known);
        if (!known) {
            fmt_abort(&f, "Error line %d: binary.%s(): unknown format code '%c'\n",
                      line, fn, code);
        }
        if (code == 's' && !had_count) {
            fmt_abort(&f, "Error line %d: binary.%s(): format code 's' requires "
                          "a length, e.g. \"4s\"\n", line, fn);
        }
        if (count < 1 || count > BIN_MAX_COUNT) {
            fmt_abort(&f, "Error line %d: binary.%s(): repeat count must be "
                          "1..%d\n", line, fn, BIN_MAX_COUNT);
        }

        uint64_t bytes = (uint64_t)unit * (uint64_t)count;
        if (bytes > BIN_MAX_SIZE || bytes > BIN_MAX_SIZE - f.size) {
            fmt_abort(&f, "Error line %d: binary.%s(): format describes more "
                          "than %llu bytes\n", line, fn,
                      (unsigned long long)BIN_MAX_SIZE);
        }
        f.size += (size_t)bytes;

        if (f.n == f.cap) {
            int cap = f.cap ? f.cap * 2 : 8;
            BinItem *grown = realloc(f.items, sizeof(BinItem) * (size_t)cap);
            if (!grown) {
                fmt_abort(&f, "Error line %d: binary.%s(): out of memory\n",
                          line, fn);
            }
            f.items = grown;
            f.cap = cap;
        }
        f.items[f.n].code = code;
        f.items[f.n].count = count;
        f.n++;
    }

    if (f.n == 0)
        fmt_abort(&f, "Error line %d: binary.%s(): empty format\n", line, fn);
    return f;
}

/* ------------------------------------------------------------------ pack */

static int64_t checked_int(int line, const char *fn, Value v, char code,
                           int bytes, int is_signed) {
    if (v.type != VAL_NUMBER) {
        cp_report("Error line %d: binary.%s() requires a number for format "
                  "code '%c'\n", line, fn, code);
        cp_abort();
    }
    int64_t val = v.ival;
    if (is_signed) {
        int64_t min = (bytes >= 8) ? INT64_MIN
                                   : -(INT64_C(1) << (bytes * 8 - 1));
        int64_t max = (bytes >= 8) ? INT64_MAX
                                   : (INT64_C(1) << (bytes * 8 - 1)) - 1;
        if (val < min || val > max) {
            cp_report("Error line %d: binary.%s(): value %lld is out of range "
                      "for format code '%c'\n", line, fn, (long long)val, code);
            cp_abort();
        }
    } else {
        uint64_t max = (bytes >= 8) ? (uint64_t)INT64_MAX
                                    : ((UINT64_C(1) << (bytes * 8)) - 1);
        if (val < 0 || (uint64_t)val > max) {
            cp_report("Error line %d: binary.%s(): value %lld is out of range "
                      "for format code '%c'\n", line, fn, (long long)val, code);
            cp_abort();
        }
    }
    return val;
}

static double checked_double(int line, const char *fn, Value v, char code) {
    if (v.type == VAL_NUMBER) return (double)v.ival;
    if (v.type == VAL_FLOAT) return v.fval;
    cp_report("Error line %d: binary.%s() requires a number for format code "
              "'%c'\n", line, fn, code);
    cp_abort();
    return 0;
}

static void put_uint(unsigned char *p, uint64_t v, int bytes, int little) {
    for (int k = 0; k < bytes; k++) {
        int idx = little ? k : bytes - 1 - k;
        p[idx] = (unsigned char)((v >> (8 * k)) & 0xff);
    }
}

/* Cleanup stack: dipanggil cp_abort() saat error di dalam try, sehingga
 * buffer sementara tidak bocor. Stack frame masih hidup ketika cleanup
 * dijalankan (cp_abort meng-unwind sebelum longjmp). */
static void bin_items_release(void *arg) {
    BinFormat *f = arg;
    free(f->items);
    f->items = NULL;
}

static void bin_buf_release(void *arg) {
    unsigned char **p = arg;
    free(*p);
    *p = NULL;
}

static void bin_value_release(void *arg) {
    Value *v = arg;
    value_free(*v);
    *v = value_nil();
}

static Value binary_pack(int line, const char *fn, Value *args, int argc) {
    if (argc < 1) {
        cp_report("Error line %d: binary.%s() requires at least 1 argument\n",
                  line, fn);
        cp_abort();
    }
    int flen;
    const char *fs = need_string(line, fn, &args[0], "format", &flen);
    BinFormat f = parse_format(line, fn, fs, flen);
    cp_cleanup_push(bin_items_release, &f);

    int64_t expected = 0;
    for (int i = 0; i < f.n; i++) expected += item_values(&f.items[i]);
    if ((int64_t)(argc - 1) != expected) {
        int64_t n = expected;
        cp_report("Error line %d: binary.%s() format needs %lld value(s), "
                  "got %d\n", line, fn, (long long)n, argc - 1);
        cp_abort();
    }

    unsigned char *out = malloc(f.size ? f.size : 1);
    if (!out) {
        cp_report("Error line %d: binary.%s(): out of memory\n", line, fn);
        cp_abort();
    }
    cp_cleanup_push(bin_buf_release, &out);

    size_t off = 0;
    int ai = 1;
    for (int i = 0; i < f.n; i++) {
        BinItem it = f.items[i];
        if (it.code == 'x') {
            memset(out + off, 0, (size_t)it.count);
            off += (size_t)it.count;
            continue;
        }
        if (it.code == 's') {
            Value v = args[ai++];
            if ((v.type != VAL_STRING && v.type != VAL_BYTES) ||
                v.slen != (int)it.count) {
                cp_report("Error line %d: binary.%s() format code '%llds' "
                          "requires a string/bytes of exactly %lld byte(s)\n",
                          line, fn, (long long)it.count, (long long)it.count);
                cp_abort();
            }
            memcpy(out + off, v.sval, (size_t)it.count);
            off += (size_t)it.count;
            continue;
        }
        for (int64_t k = 0; k < it.count; k++) {
            Value v = args[ai++];
            switch (it.code) {
                case 'c': {
                    if ((v.type != VAL_STRING && v.type != VAL_BYTES) ||
                        v.slen != 1) {
                        cp_report("Error line %d: binary.%s() format code 'c' "
                                  "requires a 1-byte string/bytes\n", line, fn);
                        cp_abort();
                    }
                    out[off++] = (unsigned char)v.sval[0];
                    break;
                }
                case 'b': case 'h': case 'i': case 'q': {
                    int bytes = (it.code == 'b') ? 1 : (it.code == 'h') ? 2
                              : (it.code == 'i') ? 4 : 8;
                    int64_t n = checked_int(line, fn, v, it.code, bytes, 1);
                    put_uint(out + off, (uint64_t)n, bytes, f.little);
                    off += (size_t)bytes;
                    break;
                }
                case 'B': case 'H': case 'I': case 'Q': {
                    int bytes = (it.code == 'B') ? 1 : (it.code == 'H') ? 2
                              : (it.code == 'I') ? 4 : 8;
                    int64_t n = checked_int(line, fn, v, it.code, bytes, 0);
                    put_uint(out + off, (uint64_t)n, bytes, f.little);
                    off += (size_t)bytes;
                    break;
                }
                case 'f': {
                    float fv = (float)checked_double(line, fn, v, 'f');
                    uint32_t bits;
                    memcpy(&bits, &fv, sizeof bits);
                    put_uint(out + off, bits, 4, f.little);
                    off += 4;
                    break;
                }
                case 'd': {
                    double dv = checked_double(line, fn, v, 'd');
                    uint64_t bits;
                    memcpy(&bits, &dv, sizeof bits);
                    put_uint(out + off, bits, 8, f.little);
                    off += 8;
                    break;
                }
                default:
                    cp_report("Error line %d: binary.%s(): unsupported format "
                              "code '%c'\n", line, fn, it.code);
                    cp_abort();
            }
        }
    }

    cp_cleanup_pop(0);   /* out */
    cp_cleanup_pop(0);   /* items */
    free(f.items);
    Value result = value_bytes((const char *)out, (int)off);
    free(out);
    return result;
}

/* ---------------------------------------------------------------- unpack */

static uint64_t get_uint(const unsigned char *p, int bytes, int little) {
    uint64_t v = 0;
    for (int k = 0; k < bytes; k++) {
        int idx = little ? k : bytes - 1 - k;
        v |= (uint64_t)p[idx] << (8 * k);
    }
    return v;
}

static int64_t sign_extend(uint64_t u, int bytes) {
    if (bytes >= 8) return (int64_t)u;
    uint64_t sign = UINT64_C(1) << (bytes * 8 - 1);
    if (u & sign) u |= ~UINT64_C(0) << (bytes * 8);
    return (int64_t)u;
}

static void unpack_emit(Value *arr, Value *single, Value v) {
    if (arr) value_array_push(arr, v);
    else     *single = v;
}

static Value binary_unpack(int line, const char *fn, Value *args, int argc,
                           int want_one) {
    want_count(line, fn, argc, 2, 3);
    int flen, dlen;
    const char *fs = need_string(line, fn, &args[0], "format", &flen);
    const unsigned char *data =
        (const unsigned char *)need_string(line, fn, &args[1], "data", &dlen);
    BinFormat f = parse_format(line, fn, fs, flen);
    cp_cleanup_push(bin_items_release, &f);

    int64_t offset = 0;
    if (argc == 3) {
        if (args[2].type != VAL_NUMBER) {
            cp_report("Error line %d: binary.%s() requires offset to be a "
                      "number\n", line, fn);
            cp_abort();
        }
        offset = args[2].ival;
        if (offset < 0 || offset > dlen) {
            cp_report("Error line %d: binary.%s() offset %lld is outside "
                      "data (0..%d)\n", line, fn, (long long)offset, dlen);
            cp_abort();
        }
    }

    size_t avail = (size_t)(dlen - offset);
    if (avail < f.size) {
        cp_report("Error line %d: binary.%s() needs %zu byte(s) but only %zu "
                  "available\n", line, fn, f.size, avail);
        cp_abort();
    }

    int64_t produced = 0;
    for (int i = 0; i < f.n; i++) produced += item_values(&f.items[i]);
    if (want_one && produced != 1) {
        cp_report("Error line %d: binary.%s() requires a format that produces "
                  "exactly one value\n", line, fn);
        cp_abort();
    }

    Value arr;
    Value single = value_nil();
    if (want_one) arr = value_nil();
    else          arr = value_collection(VAL_ARRAY);
    Value *out = want_one ? NULL : &arr;
    if (!want_one) cp_cleanup_push(bin_value_release, &arr);

    const unsigned char *base = data + offset;
    size_t off = 0;
    for (int i = 0; i < f.n; i++) {
        BinItem it = f.items[i];
        if (it.code == 'x') {
            off += (size_t)it.count;
            continue;
        }
        if (it.code == 's') {
            unpack_emit(out, &single,
                        value_bytes((const char *)base + off, (int)it.count));
            off += (size_t)it.count;
            continue;
        }
        for (int64_t k = 0; k < it.count; k++) {
            const unsigned char *p = base + off;
            Value v = value_nil();
            switch (it.code) {
                case 'c':
                    v = value_bytes((const char *)p, 1);
                    off += 1;
                    break;
                case 'b': case 'h': case 'i': case 'q': {
                    int bytes = (it.code == 'b') ? 1 : (it.code == 'h') ? 2
                              : (it.code == 'i') ? 4 : 8;
                    v = value_number(sign_extend(get_uint(p, bytes, f.little),
                                                 bytes));
                    off += (size_t)bytes;
                    break;
                }
                case 'B': case 'H': case 'I': case 'Q': {
                    int bytes = (it.code == 'B') ? 1 : (it.code == 'H') ? 2
                              : (it.code == 'I') ? 4 : 8;
                    uint64_t u = get_uint(p, bytes, f.little);
                    if (u > (uint64_t)INT64_MAX) {
                        cp_report("Error line %d: binary.%s() value %llu does "
                                  "not fit C+ integers\n", line, fn,
                                  (unsigned long long)u);
                        cp_abort();
                    }
                    v = value_number((int64_t)u);
                    off += (size_t)bytes;
                    break;
                }
                case 'f': {
                    uint32_t bits = (uint32_t)get_uint(p, 4, f.little);
                    float fv;
                    memcpy(&fv, &bits, sizeof fv);
                    v = value_float((double)fv);
                    off += 4;
                    break;
                }
                case 'd': {
                    uint64_t bits = get_uint(p, 8, f.little);
                    double dv;
                    memcpy(&dv, &bits, sizeof dv);
                    v = value_float(dv);
                    off += 8;
                    break;
                }
                default:
                    cp_report("Error line %d: binary.%s(): unsupported format "
                              "code '%c'\n", line, fn, it.code);
                    cp_abort();
            }
            unpack_emit(out, &single, v);
        }
    }

    if (!want_one) cp_cleanup_pop(0);   /* arr */
    cp_cleanup_pop(0);                  /* items */
    free(f.items);
    return want_one ? single : arr;
}

Value binary_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "pack"))
        return binary_pack(line, "pack", args, argc);
    if (fn_is(fn, fnlen, "unpack"))
        return binary_unpack(line, "unpack", args, argc, 0);
    if (fn_is(fn, fnlen, "unpack_one"))
        return binary_unpack(line, "unpack_one", args, argc, 1);
    if (fn_is(fn, fnlen, "size")) {
        want_count(line, "size", argc, 1, 1);
        int flen;
        const char *fs = need_string(line, "size", &args[0], "format", &flen);
        BinFormat f = parse_format(line, "size", fs, flen);
        free(f.items);
        return value_number((int64_t)f.size);
    }

    cp_report("Error line %d: unknown binary function '%.*s'\n", line, fnlen, fn);
    cp_abort();
    return value_nil();
}
