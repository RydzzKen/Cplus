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
    if (v.type != VAL_STRING) {
        cp_report("Error line %d: crypto.%s() requires %s to be a string\n",
                  line, name, what);
        cp_abort();
    }
    if (len) *len = v.slen;
    return v.sval ? v.sval : "";
}

static int need_int(int line, const char *name, Value v, const char *what) {
    if (v.type != VAL_NUMBER) {
        cp_report("Error line %d: crypto.%s() requires %s to be a number\n",
                  line, name, what);
        cp_abort();
    }
    return v.ival;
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

static uint32_t random_u32(int line) {
    unsigned char b[4];
    random_fill(line, b, sizeof b);
    return ((uint32_t)b[0]) |
           ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) |
           ((uint32_t)b[3] << 24);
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
    Value out = value_string((const char *)buf, n);
    free(buf);
    return out;
}

static Value crypto_random_int(int line, Value *args, int argc) {
    need_count(line, "random_int", argc, 2);
    int min = need_int(line, "random_int", args[0], "min");
    int max = need_int(line, "random_int", args[1], "max");
    if (min > max) {
        cp_report("Error line %d: crypto.random_int() requires min <= max\n", line);
        cp_abort();
    }

    uint64_t range = (uint64_t)((int64_t)max - (int64_t)min) + 1;
    uint32_t r = random_u32(line);
    if (range < 4294967296ULL) {
        uint32_t width = (uint32_t)range;
        uint32_t threshold = (uint32_t)(0U - width) % width;
        while (r < threshold) r = random_u32(line);
        r = (uint32_t)(r % width);
    }
    return value_number((int)((int64_t)min + (int64_t)r));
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

    Value result = value_string((const char *)out, (int)o);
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
    Value result = value_string((const char *)out, outlen);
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
    Value result = value_string(out, (int)o);
    free(out);
    return result;
}

/* ---------------------------------------------------------------- utility */

static Value hash_shape(Value v, int want) {
    if (v.type != VAL_STRING) return value_bool(0);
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
    if (fn_is(fn, fnlen, "hmac_sha256")) return crypto_hmac_sha256(line, args, argc);
    if (fn_is(fn, fnlen, "pbkdf2"))      return crypto_pbkdf2(line, args, argc);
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
