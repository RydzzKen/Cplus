#define _POSIX_C_SOURCE 200809L
#include "compression.h"
#include "context.h"
#include "error.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HAVE_ZLIB
#include <zlib.h>
#endif

#define CP_COMP_MAX_INPUT  ((size_t)64 * 1024 * 1024)
#define CP_COMP_MAX_OUTPUT ((size_t)256 * 1024 * 1024)

static CP_TLS char g_last_error[256];

static void set_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_error, sizeof g_last_error, fmt, ap);
    va_end(ap);
}

static void clear_error(void) {
    g_last_error[0] = '\0';
}

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void want_count(int line, const char *fn, int argc, int min, int max) {
    if (argc >= min && argc <= max) return;
    if (min == max)
        cp_report("Error line %d: compression_native.%s() requires %d argument(s)\n",
                  line, fn, min);
    else
        cp_report("Error line %d: compression_native.%s() requires %d to %d arguments\n",
                  line, fn, min, max);
    cp_abort();
}

static const char *need_string(int line, const char *fn, const Value *v,
                               const char *what, int *len) {
    if (v->type != VAL_STRING && v->type != VAL_BYTES) {
        cp_report("Error line %d: compression_native.%s() requires %s to be a string or bytes\n",
                  line, fn, what);
        cp_abort();
    }
    if ((size_t)v->slen > CP_COMP_MAX_INPUT) {
        cp_report("Error line %d: compression_native.%s() refuses %s larger than %zu bytes\n",
                  line, fn, what, CP_COMP_MAX_INPUT);
        cp_abort();
    }
    *len = v->slen;
    return v->sval;
}

#ifdef HAVE_ZLIB

static int need_level(int line, const char *fn, Value *args, int argc) {
    if (argc < 2) return Z_DEFAULT_COMPRESSION;
    if (args[1].type != VAL_NUMBER) {
        cp_report("Error line %d: compression_native.%s() requires level to be a number\n",
                  line, fn);
        cp_abort();
    }
    int64_t level = args[1].ival;
    if (level < Z_DEFAULT_COMPRESSION || level > Z_BEST_COMPRESSION) {
        cp_report("Error line %d: compression_native.%s() level must be -1..9\n",
                  line, fn);
        cp_abort();
    }
    return (int)level;
}

static Value do_compress(int line, const char *fn, Value *args, int argc,
                         int window, const char *label) {
    want_count(line, fn, argc, 1, 2);
    int len;
    const char *data = need_string(line, fn, &args[0], "data", &len);
    int level = need_level(line, fn, args, argc);
    clear_error();

    z_stream zs;
    memset(&zs, 0, sizeof zs);
    int rc = deflateInit2(&zs, level, Z_DEFLATED, window, 8, Z_DEFAULT_STRATEGY);
    if (rc != Z_OK) {
        set_error("%s: deflateInit2 failed (%d)", label, rc);
        return value_nil();
    }

    size_t cap = (size_t)deflateBound(&zs, (uLong)len) + 64;
    if (cap > CP_COMP_MAX_OUTPUT) cap = CP_COMP_MAX_OUTPUT;
    unsigned char *out = malloc(cap ? cap : 1);
    if (!out) {
        deflateEnd(&zs);
        cp_report("Error line %d: compression_native.%s() out of memory\n",
                  line, fn);
        cp_abort();
    }

    zs.next_in = (Bytef *)data;
    zs.avail_in = (uInt)len;
    size_t produced = 0;
    for (;;) {
        zs.next_out = out + produced;
        zs.avail_out = (uInt)(cap - produced);
        rc = deflate(&zs, Z_FINISH);
        produced = cap - zs.avail_out;
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK) {
            set_error("%s: compression failed (%d)", label, rc);
            deflateEnd(&zs);
            free(out);
            return value_nil();
        }
        if (produced < cap) {
            set_error("%s: compression stalled", label);
            deflateEnd(&zs);
            free(out);
            return value_nil();
        }
        size_t next = cap * 2;
        if (next > CP_COMP_MAX_OUTPUT) {
            set_error("%s: compressed output exceeds %zu bytes",
                      label, CP_COMP_MAX_OUTPUT);
            deflateEnd(&zs);
            free(out);
            return value_nil();
        }
        unsigned char *grown = realloc(out, next);
        if (!grown) {
            deflateEnd(&zs);
            free(out);
            cp_report("Error line %d: compression_native.%s() out of memory\n",
                      line, fn);
            cp_abort();
        }
        out = grown;
        cap = next;
    }

    deflateEnd(&zs);
    Value result = value_bytes((const char *)out, (int)produced);
    free(out);
    return result;
}

static Value do_decompress(int line, const char *fn, Value *args, int argc,
                           int window, const char *label) {
    want_count(line, fn, argc, 1, 1);
    int len;
    const char *data = need_string(line, fn, &args[0], "data", &len);
    clear_error();

    z_stream zs;
    memset(&zs, 0, sizeof zs);
    int rc = inflateInit2(&zs, window);
    if (rc != Z_OK) {
        set_error("%s: inflateInit2 failed (%d)", label, rc);
        return value_nil();
    }

    size_t cap = 8192;
    unsigned char *out = malloc(cap);
    if (!out) {
        inflateEnd(&zs);
        cp_report("Error line %d: compression_native.%s() out of memory\n",
                  line, fn);
        cp_abort();
    }

    zs.next_in = (Bytef *)data;
    zs.avail_in = (uInt)len;
    size_t produced = 0;
    for (;;) {
        if (produced == cap) {
            size_t next = cap * 2;
            if (next > CP_COMP_MAX_OUTPUT) {
                set_error("%s: decompressed output exceeds %zu bytes",
                          label, CP_COMP_MAX_OUTPUT);
                inflateEnd(&zs);
                free(out);
                return value_nil();
            }
            unsigned char *grown = realloc(out, next);
            if (!grown) {
                inflateEnd(&zs);
                free(out);
                cp_report("Error line %d: compression_native.%s() out of memory\n",
                          line, fn);
                cp_abort();
            }
            out = grown;
            cap = next;
        }
        zs.next_out = out + produced;
        zs.avail_out = (uInt)(cap - produced);
        rc = inflate(&zs, Z_NO_FLUSH);
        produced = cap - zs.avail_out;
        if (rc == Z_STREAM_END) break;
        if (rc != Z_OK) {
            set_error("%s: invalid or truncated data (%d)", label, rc);
            inflateEnd(&zs);
            free(out);
            return value_nil();
        }
        if (produced < cap && zs.avail_in == 0) {
            set_error("%s: invalid or truncated data", label);
            inflateEnd(&zs);
            free(out);
            return value_nil();
        }
    }

    inflateEnd(&zs);
    Value result = value_bytes((const char *)out, (int)produced);
    free(out);
    return result;
}

static Value do_checksum(int line, const char *fn, const char *name,
                         Value *args, int argc, int is_adler) {
    want_count(line, name, argc, 1, 1);
    int len;
    const char *data = need_string(line, name, &args[0], "data", &len);
    uLong sum = is_adler ? adler32(0L, Z_NULL, 0) : crc32(0L, Z_NULL, 0);
    size_t off = 0;
    while (off < (size_t)len) {
        uInt chunk = (uInt)((size_t)len - off > (size_t)1 << 20
                            ? (size_t)1 << 20 : (size_t)len - off);
        sum = is_adler ? adler32(sum, (const Bytef *)data + off, chunk)
                       : crc32(sum, (const Bytef *)data + off, chunk);
        off += chunk;
    }
    (void)fn;
    return value_number((int64_t)(uint32_t)sum);
}

#else  /* !HAVE_ZLIB */

static void unavailable(int line, const char *fn) {
    cp_report("Error line %d: compression_native.%s() is unavailable: this C+ "
              "was built without zlib support\n", line, fn);
    cp_abort();
}

#endif

Value compression_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "last_error")) {
        want_count(line, "last_error", argc, 0, 0);
        return value_string(g_last_error, (int)strlen(g_last_error));
    }

#ifdef HAVE_ZLIB
    if (fn_is(fn, fnlen, "gzip_compress"))
        return do_compress(line, "gzip_compress", args, argc, 15 + 16, "gzip");
    if (fn_is(fn, fnlen, "gzip_decompress"))
        return do_decompress(line, "gzip_decompress", args, argc, 15 + 16, "gzip");
    if (fn_is(fn, fnlen, "zlib_compress"))
        return do_compress(line, "zlib_compress", args, argc, 15, "zlib");
    if (fn_is(fn, fnlen, "zlib_decompress"))
        return do_decompress(line, "zlib_decompress", args, argc, 15, "zlib");
    if (fn_is(fn, fnlen, "deflate_compress"))
        return do_compress(line, "deflate_compress", args, argc, -15, "deflate");
    if (fn_is(fn, fnlen, "deflate_decompress"))
        return do_decompress(line, "deflate_decompress", args, argc, -15, "deflate");
    if (fn_is(fn, fnlen, "crc32"))
        return do_checksum(line, fn, "crc32", args, argc, 0);
    if (fn_is(fn, fnlen, "adler32"))
        return do_checksum(line, fn, "adler32", args, argc, 1);
#else
    if (fn_is(fn, fnlen, "gzip_compress") ||
        fn_is(fn, fnlen, "gzip_decompress") ||
        fn_is(fn, fnlen, "zlib_compress") ||
        fn_is(fn, fnlen, "zlib_decompress") ||
        fn_is(fn, fnlen, "deflate_compress") ||
        fn_is(fn, fnlen, "deflate_decompress") ||
        fn_is(fn, fnlen, "crc32") ||
        fn_is(fn, fnlen, "adler32"))
        unavailable(line, fn);
#endif

    cp_report("Error line %d: unknown compression_native function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
    return value_nil();
}
