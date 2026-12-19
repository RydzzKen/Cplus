#define _POSIX_C_SOURCE 200809L
#include "crypto.h"
#include "error.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifdef HAVE_OPENSSL
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/opensslv.h>
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
#include <openssl/core_names.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#endif
/* Nama parameter Argon2id baru tersedia di header OpenSSL yang lebih baru. */
#ifndef OSSL_KDF_PARAM_ARGON2_MEMCOST
#define OSSL_KDF_PARAM_ARGON2_MEMCOST "memcost"
#endif
#ifndef OSSL_KDF_PARAM_ARGON2_LANES
#define OSSL_KDF_PARAM_ARGON2_LANES "lanes"
#endif
#ifndef OSSL_KDF_PARAM_ARGON2_VERSION
#define OSSL_KDF_PARAM_ARGON2_VERSION "version"
#endif
#endif

#define CRYPTO_MAX_RANDOM (1024 * 1024)   /* 1 MiB per permintaan */
#define CRYPTO_MAX_DERIVED (1024 * 1024)  /* 1 MiB hasil PBKDF2 */

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void need_count(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: crypto.%s() requires %d argument(s)\n",
                  line, name, want);
        cp_abort();
    }
}

static const char *need_string(int line, const char *name, Value v,
                               int *len, const char *what) {
    if (v.type != VAL_STRING && v.type != VAL_BYTES) {
        cp_report("Error line %d: crypto.%s() requires %s to be a string or bytes\n",
                  line, name, what);
        cp_abort();
    }
    if (len) *len = v.slen;
    return v.sval ? v.sval : "";
}

static int64_t need_int64(int line, const char *name, Value v, const char *what) {
    if (v.type != VAL_NUMBER) {
        cp_report("Error line %d: crypto.%s() requires %s to be a number\n",
                  line, name, what);
        cp_abort();
    }
    return v.ival;
}

/* Seperti need_int64, tetapi nilai wajib muat di int C (dipakai untuk
 * parameter OpenSSL dan ukuran buffer bertipe int). */
static int need_int(int line, const char *name, Value v, const char *what) {
    int64_t x = need_int64(line, name, v, what);
    if (x < INT_MIN || x > INT_MAX) {
        cp_report("Error line %d: crypto.%s() requires %s between %d and %d\n",
                  line, name, what, INT_MIN, INT_MAX);
        cp_abort();
    }
    return (int)x;
}

#ifdef HAVE_OPENSSL
typedef struct {
    unsigned char *data;
    size_t len;
} CryptoSecret;

static void crypto_secret_clear(void *arg) {
    CryptoSecret *secret = arg;
    if (!secret || !secret->data) return;
    volatile unsigned char *p = secret->data;
    for (size_t i = 0; i < secret->len; i++) p[i] = 0;
    free(secret->data);
    secret->data = NULL;
    secret->len = 0;
}

static Value crypto_secret_hex(int line, const char *name,
                               const unsigned char *data, int len) {
    static const char HEX[] = "0123456789abcdef";
    if (len > INT_MAX / 2) {
        cp_report("Error line %d: crypto.%s() output is too large\n", line, name);
        cp_abort();
    }
    size_t encoded_len = (size_t)len * 2;
    CryptoSecret encoded = {
        .data = malloc(encoded_len + 1),
        .len = encoded_len + 1
    };
    if (!encoded.data) {
        cp_report("Error line %d: crypto.%s() out of memory\n", line, name);
        cp_abort();
    }
    cp_cleanup_push(crypto_secret_clear, &encoded);
    for (int i = 0; i < len; i++) {
        unsigned char c = data[i];
        encoded.data[i * 2] = (unsigned char)HEX[c >> 4];
        encoded.data[i * 2 + 1] = (unsigned char)HEX[c & 15];
    }
    encoded.data[encoded_len] = '\0';
    Value result = value_string((const char *)encoded.data, (int)encoded_len);
    cp_cleanup_pop(1);
    return result;
}
#endif

#ifndef HAVE_OPENSSL
static void crypto_unavailable(int line, const char *name) {
    cp_report("Error line %d: crypto.%s() is unavailable: this C+ was built "
              "without OpenSSL support\n", line, name);
    cp_abort();
}
#endif

/* ---------------------------------------------------------------- random */

static void random_fill(int line, unsigned char *buf, size_t n) {
    if (n == 0) return;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        cp_report("Error line %d: crypto: cannot open /dev/urandom: %s\n",
                  line, strerror(errno));
        cp_abort();
    }
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r < 0) {
            if (errno == EINTR) continue;
            int saved = errno;
            close(fd);
            cp_report("Error line %d: crypto: cannot read /dev/urandom: %s\n",
                      line, strerror(saved));
            cp_abort();
        }
        if (r == 0) {
            close(fd);
            cp_report("Error line %d: crypto: /dev/urandom returned no data\n", line);
            cp_abort();
        }
        got += (size_t)r;
    }
    close(fd);
}

static Value crypto_random_bytes(int line, Value *args, int argc) {
    need_count(line, "random_bytes", argc, 1);
    int n = need_int(line, "random_bytes", args[0], "n");
    if (n < 0 || n > CRYPTO_MAX_RANDOM) {
        cp_report("Error line %d: crypto.random_bytes() requires 0 <= n <= %d\n",
                  line, CRYPTO_MAX_RANDOM);
        cp_abort();
    }
    unsigned char *buf = malloc((size_t)n + 1);
    if (!buf) {
        cp_report("Error line %d: crypto.random_bytes() out of memory\n", line);
        cp_abort();
    }
    random_fill(line, buf, (size_t)n);
    Value out = value_bytes((const char *)buf, n);
    free(buf);
    return out;
}

static uint64_t random_u64(int line) {
    unsigned char b[8];
    random_fill(line, b, sizeof b);
    uint64_t r = 0;
    for (int i = 0; i < 8; i++) r |= (uint64_t)b[i] << (8 * i);
    return r;
}

static Value crypto_random_int(int line, Value *args, int argc) {
    need_count(line, "random_int", argc, 2);
    int64_t min = need_int64(line, "random_int", args[0], "min");
    int64_t max = need_int64(line, "random_int", args[1], "max");
    if (min > max) {
        cp_report("Error line %d: crypto.random_int() requires min <= max\n", line);
        cp_abort();
    }

    /* Uniform inklusif di seluruh rentang int64 (rejection sampling).
     * count==0 berarti rentang penuh INT64_MIN..INT64_MAX (2^64 nilai),
     * di mana setiap uint64 acak langsung merupakan hasil yang sah. */
    uint64_t count = (uint64_t)max - (uint64_t)min + 1;
    uint64_t bits;
    if (count == 0) {
        bits = random_u64(line);
    } else {
        uint64_t threshold = (uint64_t)0 - count;
        threshold %= count;
        uint64_t r;
        do { r = random_u64(line); } while (r < threshold);
        bits = (uint64_t)min + (r % count);
    }
    int64_t out;
    memcpy(&out, &bits, sizeof out);
    return value_number(out);
}

static Value crypto_random_hex(int line, Value *args, int argc) {
    static const char HEX[] = "0123456789abcdef";
    need_count(line, "random_hex", argc, 1);
    int n = need_int(line, "random_hex", args[0], "n");
    if (n < 0 || n > CRYPTO_MAX_RANDOM) {
        cp_report("Error line %d: crypto.random_hex() requires 0 <= n <= %d\n",
                  line, CRYPTO_MAX_RANDOM);
        cp_abort();
    }
    unsigned char *raw = malloc((size_t)n + 1);
    char *out = malloc((size_t)n * 2 + 1);
    if (!raw || !out) {
        free(raw);
        free(out);
        cp_report("Error line %d: crypto.random_hex() out of memory\n", line);
        cp_abort();
    }
    random_fill(line, raw, (size_t)n);
    for (int i = 0; i < n; i++) {
        out[i * 2]     = HEX[raw[i] >> 4];
        out[i * 2 + 1] = HEX[raw[i] & 15];
    }
    Value result = value_string(out, n * 2);
    free(raw);
    free(out);
    return result;
}

/* ---------------------------------------------------------------- repr */

/* Representasi byte string yang aman dicetak: b'6\xab@.\x0f\xa80'. Byte
 * yang tidak printable di-escape menjadi \xHH, sehingga hasilnya selalu
 * ASCII dan aman dicetak atau ditulis ke log. Aturan escape: \\ dan \'
 * di-escape, \t/\n/\r memakai bentuk pendek, 0x20..0x7e apa adanya. */
static Value bytes_repr(const char *s, int len) {
    static const char HEX[] = "0123456789abcdef";
    if (len < 0 || len > (INT_MAX - 3) / 4) {
        cp_report("Error line 0: crypto: string is too large to repr\n");
        cp_abort();
    }
    char *out = malloc((size_t)len * 4 + 4);
    if (!out) {
        cp_report("Error line 0: crypto: out of memory\n");
        cp_abort();
    }
    size_t o = 0;
    out[o++] = 'b';
    out[o++] = '\'';
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '\\': out[o++] = '\\'; out[o++] = '\\'; break;
        case '\'': out[o++] = '\\'; out[o++] = '\''; break;
        case '\t': out[o++] = '\\'; out[o++] = 't';  break;
        case '\n': out[o++] = '\\'; out[o++] = 'n';  break;
        case '\r': out[o++] = '\\'; out[o++] = 'r';  break;
        default:
            if (c >= 0x20 && c <= 0x7e) {
                out[o++] = (char)c;
            } else {
                out[o++] = '\\';
                out[o++] = 'x';
                out[o++] = HEX[c >> 4];
                out[o++] = HEX[c & 15];
            }
            break;
        }
    }
    out[o++] = '\'';
    Value result = value_string(out, (int)o);
    free(out);
    return result;
}

static Value crypto_repr(int line, Value *args, int argc) {
    need_count(line, "repr", argc, 1);
    int len = 0;
    const char *s = need_string(line, "repr", args[0], &len, "s");
    return bytes_repr(s, len);
}

static Value crypto_random_repr(int line, Value *args, int argc) {
    need_count(line, "random_repr", argc, 1);
    int n = need_int(line, "random_repr", args[0], "n");
    if (n < 0 || n > CRYPTO_MAX_RANDOM) {
        cp_report("Error line %d: crypto.random_repr() requires 0 <= n <= %d\n",
                  line, CRYPTO_MAX_RANDOM);
        cp_abort();
    }
    unsigned char *buf = malloc((size_t)n + 1);
    if (!buf) {
        cp_report("Error line %d: crypto.random_repr() out of memory\n", line);
        cp_abort();
    }
    random_fill(line, buf, (size_t)n);
    Value out = bytes_repr((const char *)buf, n);
    free(buf);
    return out;
}

/* ---------------------------------------------------------------- base64 */

static const char B64_STD[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static const char B64_URL[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static Value base64_encode(const char *s, int len, int url) {
    const char *tbl = url ? B64_URL : B64_STD;
    size_t groups = ((size_t)len + 2) / 3;
    if (groups > ((size_t)INT_MAX - 1) / 4) {
        cp_report("Error line 0: crypto: encoded string is too large\n");
        cp_abort();
    }
    char *out = malloc(groups * 4 + 1);
    if (!out) {
        cp_report("Error line 0: crypto: out of memory\n");
        cp_abort();
    }
    size_t o = 0;
    int i = 0;
    while (i < len) {
        unsigned a = (unsigned char)s[i];
        unsigned b = i + 1 < len ? (unsigned char)s[i + 1] : 0;
        unsigned c = i + 2 < len ? (unsigned char)s[i + 2] : 0;
        out[o++] = tbl[a >> 2];
        out[o++] = tbl[((a & 3) << 4) | (b >> 4)];
        if (i + 1 < len) out[o++] = tbl[((b & 15) << 2) | (c >> 6)];
        else if (!url)   out[o++] = '=';
        if (i + 2 < len) out[o++] = tbl[c & 63];
        else if (!url)   out[o++] = '=';
        i += 3;
    }
    Value result = value_string(out, (int)o);
    free(out);
    return result;
}

static int base64_value(unsigned char c, int url) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || (url && c == '-')) return 62;
    if (c == '/' || (url && c == '_')) return 63;
    return -1;
}

static int is_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static Value base64_decode(const char *s, int len, int url) {
    char *clean = malloc((size_t)len + 1);
    if (!clean) {
        cp_report("Error line 0: crypto: out of memory\n");
        cp_abort();
    }
    int n = 0;
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!is_space(c)) clean[n++] = (char)c;
    }

    if (n % 4 == 1) { free(clean); return value_nil(); }
    int pad = 0;
    if (n > 0 && clean[n - 1] == '=') pad = 1;
    if (n > 1 && clean[n - 2] == '=') pad = 2;
    if (pad > 0 && n % 4 != 0) { free(clean); return value_nil(); }
    for (int i = 0; i < n - pad; i++) {
        if (clean[i] == '=') { free(clean); return value_nil(); }
    }

    int data = n - pad;
    int rem = data % 4;
    if (rem == 1) { free(clean); return value_nil(); }

    size_t outlen = (size_t)(data / 4) * 3 + (rem == 2 ? 1 : rem == 3 ? 2 : 0);
    unsigned char *out = malloc(outlen + 1);
    if (!out) {
        free(clean);
        cp_report("Error line 0: crypto: out of memory\n");
        cp_abort();
    }

    size_t o = 0;
    int i = 0;
    while (i + 4 <= data) {
        int a = base64_value((unsigned char)clean[i], url);
        int b = base64_value((unsigned char)clean[i + 1], url);
        int c = base64_value((unsigned char)clean[i + 2], url);
        int d = base64_value((unsigned char)clean[i + 3], url);
        if (a < 0 || b < 0 || c < 0 || d < 0) {
            free(clean); free(out);
            return value_nil();
        }
        out[o++] = (unsigned char)((a << 2) | (b >> 4));
        out[o++] = (unsigned char)(((b & 15) << 4) | (c >> 2));
        out[o++] = (unsigned char)(((c & 3) << 6) | d);
        i += 4;
    }
    if (rem == 2) {
        int a = base64_value((unsigned char)clean[i], url);
        int b = base64_value((unsigned char)clean[i + 1], url);
        if (a < 0 || b < 0 || (b & 15) != 0) {
            free(clean); free(out); return value_nil();
        }
        out[o++] = (unsigned char)((a << 2) | (b >> 4));
    } else if (rem == 3) {
        int a = base64_value((unsigned char)clean[i], url);
        int b = base64_value((unsigned char)clean[i + 1], url);
        int c = base64_value((unsigned char)clean[i + 2], url);
        if (a < 0 || b < 0 || c < 0 || (c & 3) != 0) {
            free(clean); free(out); return value_nil();
        }
        out[o++] = (unsigned char)((a << 2) | (b >> 4));
        out[o++] = (unsigned char)(((b & 15) << 4) | (c >> 2));
    }

    Value result = value_bytes((const char *)out, (int)o);
    free(clean);
    free(out);
    return result;
}

/* ---------------------------------------------------------------- hex */

static Value hex_encode(const char *s, int len) {
    static const char HEX[] = "0123456789abcdef";
    if (len > (INT_MAX / 2)) {
        cp_report("Error line 0: crypto: encoded string is too large\n");
        cp_abort();
    }
    char *out = malloc((size_t)len * 2 + 1);
    if (!out) {
        cp_report("Error line 0: crypto: out of memory\n");
        cp_abort();
    }
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        out[i * 2]     = HEX[c >> 4];
        out[i * 2 + 1] = HEX[c & 15];
    }
    Value result = value_string(out, len * 2);
    free(out);
    return result;
}

static int hex_value(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static Value hex_decode(const char *s, int len) {
    if (len % 2 != 0) return value_nil();
    int outlen = len / 2;
    unsigned char *out = malloc((size_t)outlen + 1);
    if (!out) {
        cp_report("Error line 0: crypto: out of memory\n");
        cp_abort();
    }
    for (int i = 0; i < outlen; i++) {
        int hi = hex_value((unsigned char)s[i * 2]);
        int lo = hex_value((unsigned char)s[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            free(out);
            return value_nil();
        }
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    Value result = value_bytes((const char *)out, outlen);
    free(out);
    return result;
}

/* XOR byte-per-byte dengan key yang diulang. Hasil boleh berisi NUL. */
static Value crypto_xor(int line, Value *args, int argc) {
    need_count(line, "xor", argc, 2);
    int data_len = 0, key_len = 0;
    const char *data = need_string(line, "xor", args[0], &data_len, "data");
    const char *key = need_string(line, "xor", args[1], &key_len, "key");
    if (key_len <= 0) {
        cp_report("Error line %d: crypto.xor() requires a non-empty key\n", line);
        cp_abort();
    }
    if (data_len == INT_MAX) {
        cp_report("Error line %d: crypto.xor() data is too large\n", line);
        cp_abort();
    }
    char *out = malloc((size_t)data_len + 1);
    if (!out) {
        cp_report("Error line %d: crypto.xor() out of memory\n", line);
        cp_abort();
    }
    for (int i = 0; i < data_len; i++)
        out[i] = (char)((unsigned char)data[i] ^ (unsigned char)key[i % key_len]);
    Value result = value_bytes(out, data_len);
    free(out);
    return result;
}

/* ---------------------------------------------------------------- url */

static int url_unreserved(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
}

static Value url_encode(const char *s, int len) {
    static const char HEX[] = "0123456789ABCDEF";
    if (len > (INT_MAX / 3)) {
        cp_report("Error line 0: crypto: encoded string is too large\n");
        cp_abort();
    }
    char *out = malloc((size_t)len * 3 + 1);
    if (!out) {
        cp_report("Error line 0: crypto: out of memory\n");
        cp_abort();
    }
    size_t o = 0;
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (url_unreserved(c)) {
            out[o++] = (char)c;
        } else {
            out[o++] = '%';
            out[o++] = HEX[c >> 4];
            out[o++] = HEX[c & 15];
        }
    }
    Value result = value_string(out, (int)o);
    free(out);
    return result;
}

static Value url_decode(const char *s, int len) {
    char *out = malloc((size_t)len + 1);
    if (!out) {
        cp_report("Error line 0: crypto: out of memory\n");
        cp_abort();
    }
    size_t o = 0;
    for (int i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '%') {
            if (i + 2 >= len) { free(out); return value_nil(); }
            int hi = hex_value((unsigned char)s[i + 1]);
            int lo = hex_value((unsigned char)s[i + 2]);
            if (hi < 0 || lo < 0) { free(out); return value_nil(); }
            out[o++] = (char)((hi << 4) | lo);
            i += 2;
        } else if (c == '+') {
            out[o++] = ' ';
        } else {
            out[o++] = (char)c;
        }
    }
    Value result = value_bytes(out, (int)o);
    free(out);
    return result;
}

/* ---------------------------------------------------------------- utility */

static Value hash_shape(Value v, int want) {
    if (v.type != VAL_STRING && v.type != VAL_BYTES) return value_bool(0);
    if (v.slen != want) return value_bool(0);
    for (int i = 0; i < v.slen; i++)
        if (hex_value((unsigned char)v.sval[i]) < 0) return value_bool(0);
    return value_bool(1);
}

static Value timing_safe_equal(const char *a, int alen, const char *b, int blen) {
    int max = alen > blen ? alen : blen;
    volatile unsigned int diff = (unsigned int)(alen ^ blen);
    for (int i = 0; i < max; i++) {
        unsigned char x = i < alen ? (unsigned char)a[i] : 0;
        unsigned char y = i < blen ? (unsigned char)b[i] : 0;
        diff |= (unsigned int)(x ^ y);
    }
    return value_bool(diff == 0);
}

static Value crypto_hash(int line, const char *name, Value *args, int argc,
                         int algorithm) {
    need_count(line, name, argc, 1);
    int len = 0;
    const char *data = need_string(line, name, args[0], &len, "s");

#ifdef HAVE_OPENSSL
    const EVP_MD *md = algorithm == 0 ? EVP_md5() :
                       algorithm == 1 ? EVP_sha1() :
                       algorithm == 2 ? EVP_sha256() : EVP_sha512();
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    if (!ctx) {
        cp_report("Error line %d: crypto.%s() could not allocate an OpenSSL digest context\n",
                  line, name);
        cp_abort();
    }

    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digest_len = 0;
    int ok = EVP_DigestInit_ex(ctx, md, NULL) == 1 &&
             EVP_DigestUpdate(ctx, data, (size_t)len) == 1 &&
             EVP_DigestFinal_ex(ctx, digest, &digest_len) == 1;
    EVP_MD_CTX_free(ctx);
    if (!ok) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, name);
        cp_abort();
    }
    return hex_encode((const char *)digest, (int)digest_len);
#else
    (void)data;
    (void)len;
    (void)algorithm;
    crypto_unavailable(line, name);
    return value_nil();
#endif
}

static Value crypto_hmac_sha256(int line, Value *args, int argc) {
    const char *name = "hmac_sha256";
    need_count(line, name, argc, 2);
    int key_len = 0, data_len = 0;
    const char *key = need_string(line, name, args[0], &key_len, "key");
    const char *data = need_string(line, name, args[1], &data_len, "data");

#ifdef HAVE_OPENSSL
    CryptoSecret digest = {
        .data = malloc(EVP_MAX_MD_SIZE),
        .len = EVP_MAX_MD_SIZE
    };
    if (!digest.data) {
        cp_report("Error line %d: crypto.%s() out of memory\n", line, name);
        cp_abort();
    }
    cp_cleanup_push(crypto_secret_clear, &digest);

    unsigned int digest_len = 0;
    if (!HMAC(EVP_sha256(), key, key_len, (const unsigned char *)data,
              (size_t)data_len, digest.data, &digest_len) || digest_len != 32) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, name);
        cp_abort();
    }
    Value result = crypto_secret_hex(line, name, digest.data, (int)digest_len);
    cp_cleanup_pop(1);
    return result;
#else
    (void)key;
    (void)key_len;
    (void)data;
    (void)data_len;
    crypto_unavailable(line, name);
    return value_nil();
#endif
}

static Value crypto_pbkdf2(int line, Value *args, int argc) {
    const char *name = "pbkdf2";
    need_count(line, name, argc, 4);
    int password_len = 0, salt_len = 0;
    const char *password = need_string(line, name, args[0], &password_len, "password");
    const char *salt = need_string(line, name, args[1], &salt_len, "salt");
    int iterations = need_int(line, name, args[2], "iterations");
    int derived_len = need_int(line, name, args[3], "len");

    if (iterations <= 0) {
        cp_report("Error line %d: crypto.%s() requires iterations > 0\n", line, name);
        cp_abort();
    }
    if (derived_len < 1 || derived_len > CRYPTO_MAX_DERIVED) {
        cp_report("Error line %d: crypto.%s() requires 1 <= len <= %d\n",
                  line, name, CRYPTO_MAX_DERIVED);
        cp_abort();
    }

#ifdef HAVE_OPENSSL
    CryptoSecret derived = {
        .data = malloc((size_t)derived_len),
        .len = (size_t)derived_len
    };
    if (!derived.data) {
        cp_report("Error line %d: crypto.%s() out of memory\n", line, name);
        cp_abort();
    }
    cp_cleanup_push(crypto_secret_clear, &derived);

    if (PKCS5_PBKDF2_HMAC(password, password_len,
                          (const unsigned char *)salt, salt_len,
                          iterations, EVP_sha256(), derived_len,
                          derived.data) != 1) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, name);
        cp_abort();
    }
    Value result = crypto_secret_hex(line, name, derived.data, derived_len);
    cp_cleanup_pop(1);
    return result;
#else
    (void)password;
    (void)password_len;
    (void)salt;
    (void)salt_len;
    crypto_unavailable(line, name);
    return value_nil();
#endif
}

/* -------------------------------------------------------- password hashes */

#define PWHASH_MIN_SALT      8
#define PWHASH_MAX_SALT      64
#define PWHASH_MAX_LEN       1024
#define PWHASH_MAX_ITER      10000000
#define PWHASH_MAX_MEM_KIB   (1024 * 1024)          /* 1 GiB */
#define PWHASH_MAX_SCRYPT_N  (1 << 20)
#define PWHASH_MAX_SCRYPT_R  32
#define PWHASH_MAX_SCRYPT_P  16
#define PWHASH_MAX_ARGON2_T  64
#define PWHASH_MAX_ARGON2_P  16
#define PWHASH_MAX_TEXT      4096
#define PWHASH_SCRYPT_MAXMEM (2ULL * 1024 * 1024 * 1024)

#ifdef HAVE_OPENSSL

typedef struct {
    int algorithm;      /* 0 = pbkdf2-sha256, 1 = scrypt, 2 = argon2id */
    int len;
    int salt_len;
    int iterations;     /* PBKDF2 atau Argon2id */
    int memory;         /* Argon2id, KiB */
    int parallelism;    /* Argon2id */
    int scrypt_n;
    int scrypt_r;
    int scrypt_p;
} PwOptions;

typedef struct {
    const char *key;
    int key_len;
    long value;
} PwParam;

static void secure_wipe(void *p, size_t n) {
    volatile unsigned char *v = p;
    for (size_t i = 0; i < n; i++) v[i] = 0;
}

static void pw_check_int(int line, const char *fn, const char *what,
                         int value, int lo, int hi) {
    if (value < lo || value > hi) {
        cp_report("Error line %d: crypto.%s() requires %d <= %s <= %d\n",
                  line, fn, lo, what, hi);
        cp_abort();
    }
}

static Value *pw_opt(Value opts, const char *name) {
    return opts.type == VAL_DICT
        ? value_dict_get(opts, name, (int)strlen(name)) : NULL;
}

static int pw_opt_int(int line, Value opts, const char *fn,
                      const char *name, int fallback) {
    Value *v = pw_opt(opts, name);
    if (!v) return fallback;
    if (v->type != VAL_NUMBER) {
        cp_report("Error line %d: crypto.%s() option '%s' must be a number\n",
                  line, fn, name);
        cp_abort();
    }
    if (v->ival < INT_MIN || v->ival > INT_MAX) {
        cp_report("Error line %d: crypto.%s() option '%s' must be between %d and %d\n",
                  line, fn, name, INT_MIN, INT_MAX);
        cp_abort();
    }
    return (int)v->ival;
}

static const char *pw_opt_string(int line, Value opts, const char *fn,
                                 const char *name) {
    Value *v = pw_opt(opts, name);
    if (!v) return NULL;
    if (v->type != VAL_STRING && v->type != VAL_BYTES) {
        cp_report("Error line %d: crypto.%s() option '%s' must be a string or bytes\n",
                  line, fn, name);
        cp_abort();
    }
    if (v->sval && memchr(v->sval, '\0', (size_t)v->slen)) {
        cp_report("Error line %d: crypto.%s() option '%s' must not contain "
                  "NUL bytes\n", line, fn, name);
        cp_abort();
    }
    return v->sval ? v->sval : "";
}

static PwOptions pw_parse_options(int line, const char *fn, Value opts) {
    PwOptions o = {
        .algorithm = 0,
        .len = 32,
        .salt_len = 16,
        .iterations = 600000,
        .memory = 65536,
        .parallelism = 1,
        .scrypt_n = 16384,
        .scrypt_r = 8,
        .scrypt_p = 1
    };

    const char *algorithm = pw_opt_string(line, opts, fn, "algorithm");
    if (algorithm) {
        if (strcmp(algorithm, "pbkdf2") == 0 ||
            strcmp(algorithm, "pbkdf2-sha256") == 0) {
            o.algorithm = 0;
        } else if (strcmp(algorithm, "scrypt") == 0) {
            o.algorithm = 1;
        } else if (strcmp(algorithm, "argon2id") == 0) {
            o.algorithm = 2;
        } else {
            cp_report("Error line %d: crypto.%s() option 'algorithm' must be "
                      "\"pbkdf2\", \"scrypt\", or \"argon2id\"\n", line, fn);
            cp_abort();
        }
    }

    o.len = pw_opt_int(line, opts, fn, "len", o.len);
    pw_check_int(line, fn, "len", o.len, 1, PWHASH_MAX_LEN);
    o.salt_len = pw_opt_int(line, opts, fn, "salt_len", o.salt_len);
    pw_check_int(line, fn, "salt_len", o.salt_len,
                 PWHASH_MIN_SALT, PWHASH_MAX_SALT);

    if (o.algorithm == 0) {
        o.iterations = pw_opt_int(line, opts, fn, "iterations", o.iterations);
        pw_check_int(line, fn, "iterations", o.iterations, 1, PWHASH_MAX_ITER);
    } else if (o.algorithm == 1) {
        o.scrypt_n = pw_opt_int(line, opts, fn, "n", o.scrypt_n);
        o.scrypt_r = pw_opt_int(line, opts, fn, "r", o.scrypt_r);
        o.scrypt_p = pw_opt_int(line, opts, fn, "p", o.scrypt_p);
        pw_check_int(line, fn, "n", o.scrypt_n, 2, PWHASH_MAX_SCRYPT_N);
        if ((o.scrypt_n & (o.scrypt_n - 1)) != 0) {
            cp_report("Error line %d: crypto.%s() option 'n' must be a power "
                      "of two\n", line, fn);
            cp_abort();
        }
        pw_check_int(line, fn, "r", o.scrypt_r, 1, PWHASH_MAX_SCRYPT_R);
        pw_check_int(line, fn, "p", o.scrypt_p, 1, PWHASH_MAX_SCRYPT_P);
        uint64_t mem = (uint64_t)o.scrypt_n * (uint64_t)o.scrypt_r * 128ULL;
        if (mem > 1073741824ULL) {
            cp_report("Error line %d: crypto.%s() scrypt parameters need more "
                      "than 1 GiB of memory\n", line, fn);
            cp_abort();
        }
    } else {
        o.memory = pw_opt_int(line, opts, fn, "memory", o.memory);
        o.iterations = pw_opt_int(line, opts, fn, "iterations", o.iterations);
        o.parallelism = pw_opt_int(line, opts, fn, "parallelism", o.parallelism);
        pw_check_int(line, fn, "memory", o.memory, 8, PWHASH_MAX_MEM_KIB);
        pw_check_int(line, fn, "iterations", o.iterations, 1, PWHASH_MAX_ARGON2_T);
        pw_check_int(line, fn, "parallelism", o.parallelism, 1,
                     PWHASH_MAX_ARGON2_P);
    }
    return o;
}

static void pw_derive_pbkdf2(int line, const char *fn, const char *password,
                             int password_len, const unsigned char *salt,
                             int salt_len, int iterations,
                             unsigned char *out, int out_len) {
    if (PKCS5_PBKDF2_HMAC(password, password_len, salt, salt_len, iterations,
                          EVP_sha256(), out_len, out) != 1) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, fn);
        cp_abort();
    }
}

static void pw_derive_scrypt(int line, const char *fn, const char *password,
                             int password_len, const unsigned char *salt,
                             int salt_len, int n, int r, int p,
                             unsigned char *out, int out_len) {
#if !defined(OPENSSL_NO_SCRYPT) && OPENSSL_VERSION_NUMBER >= 0x10100000L
    if (EVP_PBE_scrypt(password, (size_t)password_len, salt, (size_t)salt_len,
                       (uint64_t)n, (uint64_t)r, (uint64_t)p,
                       PWHASH_SCRYPT_MAXMEM, out, (size_t)out_len) != 1) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, fn);
        cp_abort();
    }
#else
    (void)password;
    (void)password_len;
    (void)salt;
    (void)salt_len;
    (void)n;
    (void)r;
    (void)p;
    (void)out;
    (void)out_len;
    cp_report("Error line %d: crypto.%s() is unavailable: this build has no "
              "scrypt support\n", line, fn);
    cp_abort();
#endif
}

static void pw_derive_argon2id(int line, const char *fn, const char *password,
                               int password_len, const unsigned char *salt,
                               int salt_len, int memory, int iterations,
                               int parallelism, unsigned char *out,
                               int out_len) {
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
    EVP_KDF *kdf = EVP_KDF_fetch(NULL, "ARGON2ID", NULL);
    if (!kdf) {
        cp_report("Error line %d: crypto.%s() is unavailable: this OpenSSL "
                  "build has no Argon2id support\n", line, fn);
        cp_abort();
    }
    EVP_KDF_CTX *ctx = EVP_KDF_CTX_new(kdf);
    EVP_KDF_free(kdf);
    if (!ctx) {
        cp_report("Error line %d: crypto.%s() could not allocate an OpenSSL "
                  "KDF context\n", line, fn);
        cp_abort();
    }

    unsigned int mem = (unsigned int)memory;
    unsigned int iter = (unsigned int)iterations;
    unsigned int lanes = (unsigned int)parallelism;
    unsigned int version = 19;
    OSSL_PARAM params[7];
    int n = 0;
    params[n++] = OSSL_PARAM_construct_octet_string(
        OSSL_KDF_PARAM_PASSWORD, (void *)password, (size_t)password_len);
    params[n++] = OSSL_PARAM_construct_octet_string(
        OSSL_KDF_PARAM_SALT, (void *)salt, (size_t)salt_len);
    params[n++] = OSSL_PARAM_construct_uint(
        OSSL_KDF_PARAM_ARGON2_MEMCOST, &mem);
    params[n++] = OSSL_PARAM_construct_uint(OSSL_KDF_PARAM_ITER, &iter);
    /* Lanes memengaruhi hasil; threads tidak. Biarkan OpenSSL memakai satu
     * thread agar tidak perlu mengaktifkan dukungan thread global. */
    params[n++] = OSSL_PARAM_construct_uint(
        OSSL_KDF_PARAM_ARGON2_LANES, &lanes);
    params[n++] = OSSL_PARAM_construct_uint(
        OSSL_KDF_PARAM_ARGON2_VERSION, &version);
    params[n] = OSSL_PARAM_construct_end();

    int ok = EVP_KDF_derive(ctx, out, (size_t)out_len, params);
    EVP_KDF_CTX_free(ctx);
    if (ok != 1) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, fn);
        cp_abort();
    }
#else
    (void)password;
    (void)password_len;
    (void)salt;
    (void)salt_len;
    (void)memory;
    (void)iterations;
    (void)parallelism;
    (void)out;
    (void)out_len;
    cp_report("Error line %d: crypto.%s() requires OpenSSL 3.0 or newer\n",
              line, fn);
    cp_abort();
#endif
}

static int pw_b64_encode(const unsigned char *data, int len,
                         char *out, size_t cap) {
    size_t need = ((size_t)len + 2) / 3 * 4 + 1;
    if (need > cap) return 0;
    size_t o = 0;
    for (int i = 0; i < len; i += 3) {
        unsigned a = data[i];
        unsigned b = i + 1 < len ? data[i + 1] : 0;
        unsigned c = i + 2 < len ? data[i + 2] : 0;
        out[o++] = B64_STD[a >> 2];
        out[o++] = B64_STD[((a & 3) << 4) | (b >> 4)];
        if (i + 1 < len) out[o++] = B64_STD[((b & 15) << 2) | (c >> 6)];
        if (i + 2 < len) out[o++] = B64_STD[c & 63];
    }
    out[o] = '\0';
    return (int)o;
}

static int pw_b64_decode(const char *s, int len, unsigned char *out,
                         int cap, int *out_len) {
    if (len < 0 || (size_t)len > ((size_t)cap + 2) / 3 * 4) return 0;
    Value v = base64_decode(s, len, 0);
    if (v.type != VAL_BYTES) return 0;
    int ok = v.slen <= cap;
    if (ok) {
        memcpy(out, v.sval, (size_t)v.slen);
        *out_len = v.slen;
    }
    secure_wipe(v.sval, (size_t)v.slen);
    value_free(v);
    return ok;
}

static int pw_parse_uint(const char *s, int len, long *out) {
    if (len < 1 || len > 9) return 0;
    long v = 0;
    for (int i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') return 0;
        v = v * 10 + (s[i] - '0');
        if (v > 2147483647L) return 0;
    }
    *out = v;
    return 1;
}

/* Format parameter PHC: "k=v,k=v,...". Urutan bebas, kunci unik. */
static int pw_parse_params(const char *s, int len, PwParam *out, int max,
                           int *count) {
    int n = 0;
    int pos = 0;
    while (pos < len) {
        int start = pos;
        while (pos < len && s[pos] != ',') pos++;
        int tok_len = pos - start;
        if (tok_len <= 0) return 0;
        int eq = -1;
        for (int i = 0; i < tok_len; i++) {
            if (s[start + i] == '=') { eq = i; break; }
        }
        if (eq <= 0 || eq >= tok_len - 1 || eq > 15) return 0;
        for (int i = 0; i < n; i++) {
            if (out[i].key_len == eq &&
                strncmp(out[i].key, s + start, (size_t)eq) == 0) return 0;
        }
        if (n >= max) return 0;
        long value = 0;
        if (!pw_parse_uint(s + start + eq + 1, tok_len - eq - 1, &value))
            return 0;
        out[n].key = s + start;
        out[n].key_len = eq;
        out[n].value = value;
        n++;
        if (pos < len) {
            pos++;                      /* lewati koma */
            if (pos == len) return 0;   /* koma di akhir */
        }
    }
    *count = n;
    return 1;
}

static int pw_param(const PwParam *ps, int n, const char *key, long *out) {
    int klen = (int)strlen(key);
    for (int i = 0; i < n; i++) {
        if (ps[i].key_len == klen &&
            strncmp(ps[i].key, key, (size_t)klen) == 0) {
            *out = ps[i].value;
            return 1;
        }
    }
    return 0;
}

static int pw_params_known(const PwParam *ps, int n,
                           const char *const *keys) {
    for (int i = 0; i < n; i++) {
        int found = 0;
        for (int k = 0; keys[k]; k++) {
            if (ps[i].key_len == (int)strlen(keys[k]) &&
                strncmp(ps[i].key, keys[k], (size_t)ps[i].key_len) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) return 0;
    }
    return 1;
}

/* Pisahkan "$skema$parameter$salt$hash" menjadi field. */
static int pw_split(const char *s, int len, const char **field, int *field_len,
                    int max) {
    if (len <= 0 || s[0] != '$') return -1;
    int n = 0;
    int pos = 0;
    for (;;) {
        if (n >= max) return -1;
        int start = pos;
        while (pos < len && s[pos] != '$') pos++;
        field[n] = s + start;
        field_len[n] = pos - start;
        n++;
        if (pos >= len) break;
        pos++;                          /* lewati '$' */
    }
    return n;
}

static int pw_bytes_equal(const unsigned char *a, const unsigned char *b,
                          int len) {
    volatile unsigned int diff = 0;
    for (int i = 0; i < len; i++) diff |= (unsigned int)(a[i] ^ b[i]);
    return diff == 0;
}

static int pw_scheme_is(const char *s, int len, const char *want) {
    return len == (int)strlen(want) && strncmp(s, want, (size_t)len) == 0;
}

static Value crypto_password_hash(int line, Value *args, int argc) {
    const char *name = "password_hash";
    if (argc != 1 && argc != 2) {
        cp_report("Error line %d: crypto.%s() requires 1 or 2 argument(s)\n",
                  line, name);
        cp_abort();
    }
    int password_len = 0;
    const char *password = need_string(line, name, args[0], &password_len,
                                       "password");
    Value opts = argc == 2 ? args[1] : value_nil();
    if (argc == 2 && opts.type != VAL_DICT) {
        cp_report("Error line %d: crypto.%s() option argument must be a "
                  "dictionary\n", line, name);
        cp_abort();
    }
    PwOptions o = pw_parse_options(line, name, opts);

    unsigned char salt[PWHASH_MAX_SALT];
    unsigned char derived[PWHASH_MAX_LEN];
    char salt_b64[128];
    char hash_b64[1400];
    char params[128];
    char encoded[2048];
    const char *scheme = NULL;

    random_fill(line, salt, (size_t)o.salt_len);
    if (o.algorithm == 0) {
        pw_derive_pbkdf2(line, name, password, password_len, salt, o.salt_len,
                         o.iterations, derived, o.len);
        snprintf(params, sizeof params, "i=%d", o.iterations);
        scheme = "pbkdf2-sha256";
    } else if (o.algorithm == 1) {
        pw_derive_scrypt(line, name, password, password_len, salt, o.salt_len,
                         o.scrypt_n, o.scrypt_r, o.scrypt_p, derived, o.len);
        int ln = 1;
        while ((1 << ln) < o.scrypt_n) ln++;
        snprintf(params, sizeof params, "ln=%d,r=%d,p=%d",
                 ln, o.scrypt_r, o.scrypt_p);
        scheme = "scrypt";
    } else {
        pw_derive_argon2id(line, name, password, password_len, salt,
                           o.salt_len, o.memory, o.iterations, o.parallelism,
                           derived, o.len);
        scheme = "argon2id";
    }

    if (!pw_b64_encode(salt, o.salt_len, salt_b64, sizeof salt_b64) ||
        !pw_b64_encode(derived, o.len, hash_b64, sizeof hash_b64)) {
        cp_report("Error line %d: crypto.%s() encoded value is too large\n",
                  line, name);
        cp_abort();
    }
    int n;
    if (o.algorithm == 2) {
        /* Format PHC Argon2id: versi berada di field tersendiri. */
        n = snprintf(encoded, sizeof encoded, "$%s$v=19$m=%d,t=%d,p=%d$%s$%s",
                     scheme, o.memory, o.iterations, o.parallelism,
                     salt_b64, hash_b64);
    } else {
        n = snprintf(encoded, sizeof encoded, "$%s$%s$%s$%s",
                     scheme, params, salt_b64, hash_b64);
    }
    if (n < 0 || (size_t)n >= sizeof encoded) {
        cp_report("Error line %d: crypto.%s() encoded value is too large\n",
                  line, name);
        cp_abort();
    }

    Value result = value_string(encoded, n);
    secure_wipe(salt, sizeof salt);
    secure_wipe(derived, sizeof derived);
    secure_wipe(encoded, sizeof encoded);
    return result;
}

/* Parse parameter hash, lalu turunkan ulang dan bandingkan constant-time.
 * Hash yang rusak/tidak didukung menghasilkan false, bukan error. */
static Value crypto_password_verify(int line, Value *args, int argc) {
    const char *name = "password_verify";
    need_count(line, name, argc, 2);
    int password_len = 0, encoded_len = 0;
    const char *password = need_string(line, name, args[0], &password_len,
                                       "password");
    const char *encoded = need_string(line, name, args[1], &encoded_len,
                                      "hash");

    if (encoded_len <= 0 || encoded_len > PWHASH_MAX_TEXT) return value_bool(0);
    if (memchr(encoded, '\0', (size_t)encoded_len)) return value_bool(0);

    const char *field[7];
    int field_len[7];
    int nf = pw_split(encoded, encoded_len, field, field_len, 7);
    if (nf < 5) return value_bool(0);

    int algorithm;
    if (pw_scheme_is(field[1], field_len[1], "pbkdf2-sha256")) algorithm = 0;
    else if (pw_scheme_is(field[1], field_len[1], "scrypt")) algorithm = 1;
    else if (pw_scheme_is(field[1], field_len[1], "argon2id")) algorithm = 2;
    else return value_bool(0);

    /* Argon2id standar memakai field versi tersendiri: $argon2id$v=19$... */
    const char *params_field;
    int params_len;
    const char *salt_field;
    int salt_field_len;
    const char *hash_field;
    int hash_field_len;
    if (algorithm == 2) {
        if (nf != 6 || !pw_scheme_is(field[2], field_len[2], "v=19"))
            return value_bool(0);
        params_field = field[3];
        params_len = field_len[3];
        salt_field = field[4];
        salt_field_len = field_len[4];
        hash_field = field[5];
        hash_field_len = field_len[5];
    } else {
        if (nf != 5) return value_bool(0);
        params_field = field[2];
        params_len = field_len[2];
        salt_field = field[3];
        salt_field_len = field_len[3];
        hash_field = field[4];
        hash_field_len = field_len[4];
    }

    PwParam ps[8];
    int np = 0;
    if (!pw_parse_params(params_field, params_len, ps, 8, &np))
        return value_bool(0);

    unsigned char salt[PWHASH_MAX_SALT];
    unsigned char expected[PWHASH_MAX_LEN];
    unsigned char derived[PWHASH_MAX_LEN];
    int salt_len = 0;
    int expected_len = 0;
    long v1 = 0, v2 = 0, v3 = 0;

    if (algorithm == 0) {
        static const char *const keys[] = { "i", NULL };
        if (!pw_params_known(ps, np, keys) ||
            !pw_param(ps, np, "i", &v1) ||
            v1 < 1 || v1 > PWHASH_MAX_ITER) return value_bool(0);
    } else if (algorithm == 1) {
        static const char *const keys[] = { "ln", "r", "p", NULL };
        if (!pw_params_known(ps, np, keys) ||
            !pw_param(ps, np, "ln", &v1) ||
            !pw_param(ps, np, "r", &v2) ||
            !pw_param(ps, np, "p", &v3) ||
            v1 < 1 || v1 > 20 ||
            v2 < 1 || v2 > PWHASH_MAX_SCRYPT_R ||
            v3 < 1 || v3 > PWHASH_MAX_SCRYPT_P) return value_bool(0);
        if (((uint64_t)1 << v1) * (uint64_t)v2 * 128ULL > 1073741824ULL)
            return value_bool(0);
    } else {
        static const char *const keys[] = { "m", "t", "p", NULL };
        long mem = 0, iter = 0, par = 0;
        if (!pw_params_known(ps, np, keys) ||
            !pw_param(ps, np, "m", &mem) ||
            !pw_param(ps, np, "t", &iter) ||
            !pw_param(ps, np, "p", &par) ||
            mem < 8 || mem > PWHASH_MAX_MEM_KIB ||
            iter < 1 || iter > PWHASH_MAX_ARGON2_T ||
            par < 1 || par > PWHASH_MAX_ARGON2_P) return value_bool(0);
        v1 = mem; v2 = iter; v3 = par;
    }

    if (!pw_b64_decode(salt_field, salt_field_len, salt, (int)sizeof salt,
                       &salt_len) ||
        !pw_b64_decode(hash_field, hash_field_len, expected,
                       (int)sizeof expected, &expected_len))
        return value_bool(0);
    if (salt_len < PWHASH_MIN_SALT || salt_len > PWHASH_MAX_SALT ||
        expected_len < 1 || expected_len > PWHASH_MAX_LEN)
        return value_bool(0);

    if (algorithm == 0) {
        pw_derive_pbkdf2(line, name, password, password_len, salt, salt_len,
                         (int)v1, derived, expected_len);
    } else if (algorithm == 1) {
        pw_derive_scrypt(line, name, password, password_len, salt, salt_len,
                         (int)(1L << v1), (int)v2, (int)v3, derived,
                         expected_len);
    } else {
        pw_derive_argon2id(line, name, password, password_len, salt, salt_len,
                           (int)v1, (int)v2, (int)v3, derived, expected_len);
    }

    Value result = value_bool(pw_bytes_equal(derived, expected, expected_len));
    secure_wipe(salt, sizeof salt);
    secure_wipe(expected, sizeof expected);
    secure_wipe(derived, sizeof derived);
    return result;
}

#else

static Value crypto_password_hash(int line, Value *args, int argc) {
    (void)args;
    (void)argc;
    crypto_unavailable(line, "password_hash");
    return value_nil();
}

static Value crypto_password_verify(int line, Value *args, int argc) {
    (void)args;
    (void)argc;
    crypto_unavailable(line, "password_verify");
    return value_nil();
}

#endif

/* ------------------------------------------------------------ AES-GCM */

/* Decode an even-length hex string into a fresh buffer. Returns 1 on
 * success (caller frees *out), 0 on malformed input. */
static int cp_hex_to_bytes(const char *s, int len, unsigned char **out,
                           int *outlen) {
    if (len < 0 || len % 2 != 0) return 0;
    unsigned char *buf = malloc((size_t)len / 2 + 1);
    if (!buf) return 0;
    for (int i = 0; i < len / 2; i++) {
        int hi = hex_value((unsigned char)s[i * 2]);
        int lo = hex_value((unsigned char)s[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            free(buf);
            return 0;
        }
        buf[i] = (unsigned char)((hi << 4) | lo);
    }
    *out = buf;
    *outlen = len / 2;
    return 1;
}

static void cp_aead_need_count(int line, const char *name, int argc,
                               int min_argc, int max_argc) {
    if (argc < min_argc || argc > max_argc) {
        if (min_argc == max_argc) {
            cp_report("Error line %d: crypto.%s() requires %d argument(s)\n",
                      line, name, min_argc);
        } else {
            cp_report("Error line %d: crypto.%s() requires %d or %d argument(s)\n",
                      line, name, min_argc, max_argc);
        }
        cp_abort();
    }
}

static Value crypto_aes_gcm_encrypt(int line, Value *args, int argc) {
    const char *name = "aes_gcm_encrypt";
    cp_aead_need_count(line, name, argc, 3, 4);
    int key_hex_len = 0, nonce_hex_len = 0, pt_len = 0, aad_len = 0;
    const char *key_hex = need_string(line, name, args[0], &key_hex_len, "key");
    const char *nonce_hex =
        need_string(line, name, args[1], &nonce_hex_len, "nonce");
    const char *pt = need_string(line, name, args[2], &pt_len, "plaintext");
    const char *aad = "";
    if (argc == 4) aad = need_string(line, name, args[3], &aad_len, "aad");

#ifdef HAVE_OPENSSL
    unsigned char *key = NULL, *nonce = NULL;
    int key_len = 0, nonce_len = 0;
    if (!cp_hex_to_bytes(key_hex, key_hex_len, &key, &key_len) ||
        key_len != 32) {
        free(key);
        cp_report("Error line %d: crypto.%s() requires a 32-byte key "
                  "(64 hex chars)\n", line, name);
        cp_abort();
    }
    if (!cp_hex_to_bytes(nonce_hex, nonce_hex_len, &nonce, &nonce_len) ||
        nonce_len != 12) {
        free(key);
        free(nonce);
        cp_report("Error line %d: crypto.%s() requires a 12-byte nonce "
                  "(24 hex chars)\n", line, name);
        cp_abort();
    }
    unsigned char *out = malloc(pt_len > 0 ? (size_t)pt_len : 1);
    unsigned char tag[16];
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int ok = out != NULL && ctx != NULL;
    int len = 0, total = 0;
    if (ok) ok = EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1;
    if (ok) ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) == 1;
    if (ok) ok = EVP_EncryptInit_ex(ctx, NULL, NULL, key, nonce) == 1;
    if (ok && aad_len > 0)
        ok = EVP_EncryptUpdate(ctx, NULL, &len,
                               (const unsigned char *)aad, aad_len) == 1;
    if (ok && pt_len > 0) {
        ok = EVP_EncryptUpdate(ctx, out, &len,
                               (const unsigned char *)pt, pt_len) == 1;
        total = len;
    }
    if (ok) ok = EVP_EncryptFinal_ex(ctx, out + total, &len) == 1;
    if (ok) ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag) == 1;
    if (ctx) EVP_CIPHER_CTX_free(ctx);
    free(key);
    free(nonce);
    if (!ok) {
        free(out);
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, name);
        cp_abort();
    }
    Value result = value_collection(VAL_DICT);
    value_dict_set(&result, "ciphertext", 10,
                   crypto_secret_hex(line, name, out, pt_len));
    free(out);
    value_dict_set(&result, "tag", 3,
                   crypto_secret_hex(line, name, tag, 16));
    return result;
#else
    (void)key_hex; (void)nonce_hex; (void)pt; (void)aad;
    crypto_unavailable(line, name);
    return value_nil();
#endif
}

static Value crypto_aes_gcm_decrypt(int line, Value *args, int argc) {
    const char *name = "aes_gcm_decrypt";
    cp_aead_need_count(line, name, argc, 4, 5);
    int key_hex_len = 0, nonce_hex_len = 0, ct_hex_len = 0, tag_hex_len = 0;
    int aad_len = 0;
    const char *key_hex = need_string(line, name, args[0], &key_hex_len, "key");
    const char *nonce_hex =
        need_string(line, name, args[1], &nonce_hex_len, "nonce");
    const char *ct_hex =
        need_string(line, name, args[2], &ct_hex_len, "ciphertext");
    const char *tag_hex = need_string(line, name, args[3], &tag_hex_len, "tag");
    const char *aad = "";
    if (argc == 5) aad = need_string(line, name, args[4], &aad_len, "aad");

#ifdef HAVE_OPENSSL
    unsigned char *key = NULL, *nonce = NULL, *ct = NULL, *tag = NULL;
    int key_len = 0, nonce_len = 0, ct_len = 0, tag_len = 0;
    int bad = !cp_hex_to_bytes(key_hex, key_hex_len, &key, &key_len) ||
              key_len != 32 ||
              !cp_hex_to_bytes(nonce_hex, nonce_hex_len, &nonce, &nonce_len) ||
              nonce_len != 12 ||
              !cp_hex_to_bytes(ct_hex, ct_hex_len, &ct, &ct_len) ||
              !cp_hex_to_bytes(tag_hex, tag_hex_len, &tag, &tag_len) ||
              tag_len != 16;
    if (bad) {
        free(key); free(nonce); free(ct); free(tag);
        return value_nil();
    }
    unsigned char *out = malloc(ct_len > 0 ? (size_t)ct_len : 1);
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    int ok = out != NULL && ctx != NULL;
    int len = 0, total = 0;
    if (ok) ok = EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) == 1;
    if (ok) ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) == 1;
    if (ok) ok = EVP_DecryptInit_ex(ctx, NULL, NULL, key, nonce) == 1;
    if (ok && aad_len > 0)
        ok = EVP_DecryptUpdate(ctx, NULL, &len,
                               (const unsigned char *)aad, aad_len) == 1;
    if (ok && ct_len > 0) {
        ok = EVP_DecryptUpdate(ctx, out, &len, ct, ct_len) == 1;
        total = len;
    }
    if (ok) {
        ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, tag) == 1;
    }
    if (ok) ok = EVP_DecryptFinal_ex(ctx, out + total, &len) == 1;
    if (ctx) EVP_CIPHER_CTX_free(ctx);
    free(key); free(nonce); free(ct); free(tag);
    if (!ok) {
        free(out);
        return value_nil();
    }
    Value result = value_bytes((const char *)out, ct_len);
    free(out);
    return result;
#else
    (void)key_hex; (void)nonce_hex; (void)ct_hex; (void)tag_hex; (void)aad;
    crypto_unavailable(line, name);
    return value_nil();
#endif
}

/* ------------------------------------------------------------- Ed25519 */

static Value crypto_ed25519_keygen(int line, Value *args, int argc) {
    const char *name = "ed25519_keygen";
    need_count(line, name, argc, 0);
    (void)args;
#ifdef HAVE_OPENSSL
    if (!EVP_PKEY_ED25519) {
        cp_report("Error line %d: crypto.%s() is unavailable in this OpenSSL\n",
                  line, name);
        cp_abort();
    }
    EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, NULL);
    EVP_PKEY *pkey = NULL;
    int ok = pctx != NULL &&
             EVP_PKEY_keygen_init(pctx) == 1 &&
             EVP_PKEY_keygen(pctx, &pkey) == 1 && pkey != NULL;
    if (pctx) EVP_PKEY_CTX_free(pctx);
    if (!ok) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, name);
        cp_abort();
    }
    unsigned char priv_raw[32], pub_raw[32];
    size_t priv_len = sizeof(priv_raw), pub_len = sizeof(pub_raw);
    ok = EVP_PKEY_get_raw_private_key(pkey, priv_raw, &priv_len) == 1 &&
         priv_len == sizeof(priv_raw) &&
         EVP_PKEY_get_raw_public_key(pkey, pub_raw, &pub_len) == 1 &&
         pub_len == sizeof(pub_raw);
    EVP_PKEY_free(pkey);
    if (!ok) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, name);
        cp_abort();
    }
    Value result = value_collection(VAL_DICT);
    value_dict_set(&result, "private", 7,
                   crypto_secret_hex(line, name, priv_raw, 32));
    value_dict_set(&result, "public", 6,
                   crypto_secret_hex(line, name, pub_raw, 32));
    return result;
#else
    crypto_unavailable(line, name);
    return value_nil();
#endif
}

static Value crypto_ed25519_public_key(int line, Value *args, int argc) {
    const char *name = "ed25519_public_key";
    need_count(line, name, argc, 1);
    int priv_hex_len = 0;
    const char *priv_hex =
        need_string(line, name, args[0], &priv_hex_len, "private");
#ifdef HAVE_OPENSSL
    unsigned char *priv = NULL;
    int priv_len = 0;
    if (!cp_hex_to_bytes(priv_hex, priv_hex_len, &priv, &priv_len) ||
        priv_len != 32) {
        free(priv);
        cp_report("Error line %d: crypto.%s() requires a 32-byte private key "
                  "(64 hex chars)\n", line, name);
        cp_abort();
    }
    EVP_PKEY *pkey = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL,
                                                   priv, 32);
    free(priv);
    unsigned char pub_raw[32];
    size_t pub_len = sizeof(pub_raw);
    int ok = pkey != NULL &&
             EVP_PKEY_get_raw_public_key(pkey, pub_raw, &pub_len) == 1 &&
             pub_len == sizeof(pub_raw);
    if (pkey) EVP_PKEY_free(pkey);
    if (!ok) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, name);
        cp_abort();
    }
    return crypto_secret_hex(line, name, pub_raw, 32);
#else
    (void)priv_hex;
    crypto_unavailable(line, name);
    return value_nil();
#endif
}

static Value crypto_ed25519_sign(int line, Value *args, int argc) {
    const char *name = "ed25519_sign";
    need_count(line, name, argc, 2);
    int priv_hex_len = 0, data_len = 0;
    const char *priv_hex =
        need_string(line, name, args[0], &priv_hex_len, "private");
    const char *data = need_string(line, name, args[1], &data_len, "data");
#ifdef HAVE_OPENSSL
    unsigned char *priv = NULL;
    int priv_len = 0;
    if (!cp_hex_to_bytes(priv_hex, priv_hex_len, &priv, &priv_len) ||
        priv_len != 32) {
        free(priv);
        cp_report("Error line %d: crypto.%s() requires a 32-byte private key "
                  "(64 hex chars)\n", line, name);
        cp_abort();
    }
    EVP_PKEY *pkey = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL,
                                                   priv, 32);
    free(priv);
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    unsigned char sig[64];
    size_t sig_len = sizeof(sig);
    int ok = pkey != NULL && ctx != NULL &&
             EVP_DigestSignInit(ctx, NULL, NULL, NULL, pkey) == 1 &&
             EVP_DigestSign(ctx, sig, &sig_len,
                            (const unsigned char *)data, (size_t)data_len) == 1 &&
             sig_len == sizeof(sig);
    if (ctx) EVP_MD_CTX_free(ctx);
    if (pkey) EVP_PKEY_free(pkey);
    if (!ok) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, name);
        cp_abort();
    }
    return crypto_secret_hex(line, name, sig, 64);
#else
    (void)priv_hex; (void)data;
    crypto_unavailable(line, name);
    return value_nil();
#endif
}

static Value crypto_ed25519_verify(int line, Value *args, int argc) {
    const char *name = "ed25519_verify";
    need_count(line, name, argc, 3);
    int pub_hex_len = 0, data_len = 0, sig_hex_len = 0;
    const char *pub_hex =
        need_string(line, name, args[0], &pub_hex_len, "public");
    const char *data = need_string(line, name, args[1], &data_len, "data");
    const char *sig_hex =
        need_string(line, name, args[2], &sig_hex_len, "signature");
#ifdef HAVE_OPENSSL
    unsigned char *pub = NULL, *sig = NULL;
    int pub_len = 0, sig_len = 0;
    int bad = !cp_hex_to_bytes(pub_hex, pub_hex_len, &pub, &pub_len) ||
              pub_len != 32 ||
              !cp_hex_to_bytes(sig_hex, sig_hex_len, &sig, &sig_len) ||
              sig_len != 64;
    if (bad) {
        free(pub);
        free(sig);
        return value_bool(0);
    }
    EVP_PKEY *pkey = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL,
                                                  pub, 32);
    free(pub);
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    int ok = pkey != NULL && ctx != NULL &&
             EVP_DigestVerifyInit(ctx, NULL, NULL, NULL, pkey) == 1;
    int verified = 0;
    if (ok) {
        int rc = EVP_DigestVerify(ctx, sig, sig_len,
                                   (const unsigned char *)data,
                                   (size_t)data_len);
        verified = rc == 1;
        ok = rc == 1 || rc == 0;
    }
    if (ctx) EVP_MD_CTX_free(ctx);
    if (pkey) EVP_PKEY_free(pkey);
    free(sig);
    if (!ok) {
        cp_report("Error line %d: crypto.%s() failed in OpenSSL\n", line, name);
        cp_abort();
    }
    return value_bool(verified);
#else
    (void)pub_hex; (void)data; (void)sig_hex;
    crypto_unavailable(line, name);
    return value_nil();
#endif
}

Value crypto_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "base64_encode") || fn_is(fn, fnlen, "base64_decode") ||
        fn_is(fn, fnlen, "base64url_encode") || fn_is(fn, fnlen, "base64url_decode")) {
        int url = fnlen >= 9 && strncmp(fn, "base64url", 9) == 0;
        int decode = fn_is(fn, fnlen, "base64_decode") ||
                     fn_is(fn, fnlen, "base64url_decode");
        const char *name = decode ? (url ? "base64url_decode" : "base64_decode")
                                  : (url ? "base64url_encode" : "base64_encode");
        need_count(line, name, argc, 1);
        int len = 0;
        const char *s = need_string(line, name, args[0], &len, "s");
        return decode ? base64_decode(s, len, url) : base64_encode(s, len, url);
    }
    if (fn_is(fn, fnlen, "hex_encode")) {
        need_count(line, "hex_encode", argc, 1);
        int len = 0;
        const char *s = need_string(line, "hex_encode", args[0], &len, "s");
        return hex_encode(s, len);
    }
    if (fn_is(fn, fnlen, "hex_decode")) {
        need_count(line, "hex_decode", argc, 1);
        int len = 0;
        const char *s = need_string(line, "hex_decode", args[0], &len, "s");
        return hex_decode(s, len);
    }
    if (fn_is(fn, fnlen, "xor")) return crypto_xor(line, args, argc);
    if (fn_is(fn, fnlen, "url_encode")) {
        need_count(line, "url_encode", argc, 1);
        int len = 0;
        const char *s = need_string(line, "url_encode", args[0], &len, "s");
        return url_encode(s, len);
    }
    if (fn_is(fn, fnlen, "url_decode")) {
        need_count(line, "url_decode", argc, 1);
        int len = 0;
        const char *s = need_string(line, "url_decode", args[0], &len, "s");
        return url_decode(s, len);
    }
    if (fn_is(fn, fnlen, "random_bytes")) return crypto_random_bytes(line, args, argc);
    if (fn_is(fn, fnlen, "random_hex"))   return crypto_random_hex(line, args, argc);
    if (fn_is(fn, fnlen, "random_int"))   return crypto_random_int(line, args, argc);
    if (fn_is(fn, fnlen, "random_repr"))  return crypto_random_repr(line, args, argc);
    if (fn_is(fn, fnlen, "repr"))         return crypto_repr(line, args, argc);
    if (fn_is(fn, fnlen, "hmac_sha256")) return crypto_hmac_sha256(line, args, argc);
    if (fn_is(fn, fnlen, "pbkdf2"))      return crypto_pbkdf2(line, args, argc);
    if (fn_is(fn, fnlen, "password_hash"))
        return crypto_password_hash(line, args, argc);
    if (fn_is(fn, fnlen, "password_verify"))
        return crypto_password_verify(line, args, argc);
    if (fn_is(fn, fnlen, "aes_gcm_encrypt"))
        return crypto_aes_gcm_encrypt(line, args, argc);
    if (fn_is(fn, fnlen, "aes_gcm_decrypt"))
        return crypto_aes_gcm_decrypt(line, args, argc);
    if (fn_is(fn, fnlen, "ed25519_keygen"))
        return crypto_ed25519_keygen(line, args, argc);
    if (fn_is(fn, fnlen, "ed25519_public_key"))
        return crypto_ed25519_public_key(line, args, argc);
    if (fn_is(fn, fnlen, "ed25519_sign"))
        return crypto_ed25519_sign(line, args, argc);
    if (fn_is(fn, fnlen, "ed25519_verify"))
        return crypto_ed25519_verify(line, args, argc);
    if (fn_is(fn, fnlen, "md5"))    return crypto_hash(line, "md5", args, argc, 0);
    if (fn_is(fn, fnlen, "sha1"))   return crypto_hash(line, "sha1", args, argc, 1);
    if (fn_is(fn, fnlen, "sha256")) return crypto_hash(line, "sha256", args, argc, 2);
    if (fn_is(fn, fnlen, "sha512")) return crypto_hash(line, "sha512", args, argc, 3);
    if (fn_is(fn, fnlen, "timing_safe_equal")) {
        need_count(line, "timing_safe_equal", argc, 2);
        int alen = 0, blen = 0;
        const char *a = need_string(line, "timing_safe_equal", args[0], &alen, "a");
        const char *b = need_string(line, "timing_safe_equal", args[1], &blen, "b");
        return timing_safe_equal(a, alen, b, blen);
    }
    if (fn_is(fn, fnlen, "is_md5") || fn_is(fn, fnlen, "is_sha1") ||
        fn_is(fn, fnlen, "is_sha256")) {
        int want = fn_is(fn, fnlen, "is_md5") ? 32 :
                   fn_is(fn, fnlen, "is_sha1") ? 40 : 64;
        const char *name = want == 32 ? "is_md5" : want == 40 ? "is_sha1" : "is_sha256";
        need_count(line, name, argc, 1);
        int ignored = 0;
        (void)need_string(line, name, args[0], &ignored, "s");
        return hash_shape(args[0], want);
    }

    cp_report("Error line %d: module 'crypto' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
    return value_nil();
}
