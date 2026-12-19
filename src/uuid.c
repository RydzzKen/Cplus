#define _POSIX_C_SOURCE 200809L
#include "uuid.h"
#include "error.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define UUID_LEN       16
#define UUID_TEXT_LEN  36
#define UUID_HEX_LEN   32

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, (size_t)fnlen) == 0;
}

static void want_count(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: uuid.%s() requires %d argument(s)\n",
                  line, name, want);
        cp_abort();
    }
}

/* Ambil argumen UUID sebagai teks. Tipe yang salah adalah error, bukan nil:
 * kesalahan pemanggilan harus terlihat, sedangkan isi teks yang tidak valid
 * ditangani oleh pemanggil. */
static const char *need_text(int line, const char *name, const Value *v, int *len) {
    if (v->type != VAL_STRING && v->type != VAL_BYTES) {
        cp_report("Error line %d: uuid.%s() requires a string or bytes\n", line, name);
        cp_abort();
    }
    *len = v->slen;
    return v->sval;
}

static void random_fill(int line, unsigned char *buf, size_t n) {
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        cp_report("Error line %d: uuid: cannot open /dev/urandom: %s\n",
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
            cp_report("Error line %d: uuid: cannot read /dev/urandom: %s\n",
                      line, strerror(saved));
            cp_abort();
        }
        if (r == 0) {
            close(fd);
            cp_report("Error line %d: uuid: /dev/urandom returned no data\n", line);
            cp_abort();
        }
        got += (size_t)r;
    }
    close(fd);
}

static int hexval(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Bandingkan awalan ASCII case-insensitive; `prefix` harus huruf kecil. */
static int ci_prefix(const char *s, const char *prefix) {
    for (int i = 0; prefix[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c - 'A' + 'a');
        if (c != (unsigned char)prefix[i]) return 0;
    }
    return 1;
}

static void make_canonical(const unsigned char b[UUID_LEN],
                           char out[UUID_TEXT_LEN + 1]) {
    static const char HEX[] = "0123456789abcdef";
    int o = 0;
    for (int i = 0; i < UUID_LEN; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out[o++] = '-';
        out[o++] = HEX[b[i] >> 4];
        out[o++] = HEX[b[i] & 15];
    }
    out[UUID_TEXT_LEN] = '\0';
}

/* Terima bentuk kanonik 8-4-4-4-12, 32 hex, dan variasi dengan awalan
 * "urn:uuid:" / kurung kurawal. Mengembalikan 1 kalau berhasil. */
static int parse_text(const char *s, int len, unsigned char out[UUID_LEN]) {
    int i = 0;
    if (len >= 9 && ci_prefix(s, "urn:uuid:")) i = 9;
    if (i < len && s[i] == '{') {
        if (len - i < 2 || s[len - 1] != '}') return 0;
        i++;
        len--;
    }
    int n = len - i;
    if (n != UUID_TEXT_LEN && n != UUID_HEX_LEN) return 0;
    if (n == UUID_TEXT_LEN) {
        static const int dash[4] = { 8, 13, 18, 23 };
        for (int k = 0; k < 4; k++)
            if (s[i + dash[k]] != '-') return 0;
    }

    int hi = -1, bi = 0;
    for (int k = 0; k < n; k++) {
        unsigned char c = (unsigned char)s[i + k];
        if (c == '-') continue;
        int h = hexval(c);
        if (h < 0) return 0;
        if (hi < 0) {
            hi = h;
        } else {
            if (bi >= UUID_LEN) return 0;
            out[bi++] = (unsigned char)((hi << 4) | h);
            hi = -1;
        }
    }
    return bi == UUID_LEN && hi < 0;
}

static int uuid_is_nil(const unsigned char b[UUID_LEN]) {
    for (int i = 0; i < UUID_LEN; i++)
        if (b[i] != 0) return 0;
    return 1;
}

static const char *variant_name(unsigned char b8) {
    if ((b8 & 0x80) == 0x00) return "ncs";
    if ((b8 & 0xc0) == 0x80) return "rfc4122";
    if ((b8 & 0xe0) == 0xc0) return "microsoft";
    return "future";
}

static Value text_value(const unsigned char b[UUID_LEN]) {
    char out[UUID_TEXT_LEN + 1];
    make_canonical(b, out);
    return value_string(out, UUID_TEXT_LEN);
}

static Value make_v4(int line) {
    unsigned char b[UUID_LEN];
    random_fill(line, b, UUID_LEN);
    b[6] = (unsigned char)((b[6] & 0x0f) | 0x40);   /* versi 4 */
    b[8] = (unsigned char)((b[8] & 0x3f) | 0x80);   /* varian RFC 4122 */
    return text_value(b);
}

static Value make_v7(int line) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        cp_report("Error line %d: uuid.v7() cannot read the clock: %s\n",
                  line, strerror(errno));
        cp_abort();
    }
    uint64_t ms = (uint64_t)ts.tv_sec * 1000ULL +
                  (uint64_t)(ts.tv_nsec / 1000000);

    unsigned char b[UUID_LEN];
    random_fill(line, b, UUID_LEN);
    for (int i = 0; i < 6; i++)                       /* unix_ts_ms, 48 bit */
        b[i] = (unsigned char)((ms >> (8 * (5 - i))) & 0xff);
    b[6] = (unsigned char)((b[6] & 0x0f) | 0x70);     /* versi 7 */
    b[8] = (unsigned char)((b[8] & 0x3f) | 0x80);     /* varian RFC 4122 */
    return text_value(b);
}

/* Ambil dan parse satu argumen UUID. Mengembalikan 0 kalau teks bukan UUID
 * yang valid; argumen yang salah tipe/jumlah tetap menjadi error. */
static int arg_uuid(int line, const char *name, Value *args, int argc,
                    unsigned char out[UUID_LEN]) {
    want_count(line, name, argc, 1);
    int len;
    const char *s = need_text(line, name, &args[0], &len);
    return parse_text(s, len, out);
}

Value uuid_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "v4")) {
        want_count(line, "v4", argc, 0);
        return make_v4(line);
    }
    if (fn_is(fn, fnlen, "v7")) {
        want_count(line, "v7", argc, 0);
        return make_v7(line);
    }
    if (fn_is(fn, fnlen, "zero")) {
        want_count(line, "zero", argc, 0);
        static const char ZERO[] = "00000000-0000-0000-0000-000000000000";
        return value_string(ZERO, UUID_TEXT_LEN);
    }
    if (fn_is(fn, fnlen, "is_valid")) {
        unsigned char b[UUID_LEN];
        return value_bool(arg_uuid(line, "is_valid", args, argc, b));
    }
    if (fn_is(fn, fnlen, "parse")) {
        unsigned char b[UUID_LEN];
        if (!arg_uuid(line, "parse", args, argc, b)) return value_nil();

        char hex[UUID_HEX_LEN + 1];
        static const char HEX[] = "0123456789abcdef";
        for (int i = 0; i < UUID_LEN; i++) {
            hex[i * 2]     = HEX[b[i] >> 4];
            hex[i * 2 + 1] = HEX[b[i] & 15];
        }
        hex[UUID_HEX_LEN] = '\0';

        Value d = value_collection(VAL_DICT);
        value_dict_set(&d, "canonical", 9, text_value(b));
        value_dict_set(&d, "hex", 3, value_string(hex, UUID_HEX_LEN));
        value_dict_set(&d, "bytes", 5,
                       value_bytes((const char *)b, UUID_LEN));
        value_dict_set(&d, "version", 7,
                       value_number((int64_t)(b[6] >> 4)));
        const char *vn = variant_name(b[8]);
        value_dict_set(&d, "variant", 7,
                       value_string(vn, (int)strlen(vn)));
        value_dict_set(&d, "is_nil", 6, value_bool(uuid_is_nil(b)));
        return d;
    }
    if (fn_is(fn, fnlen, "to_bytes")) {
        unsigned char b[UUID_LEN];
        if (!arg_uuid(line, "to_bytes", args, argc, b)) return value_nil();
        return value_bytes((const char *)b, UUID_LEN);
    }
    if (fn_is(fn, fnlen, "from_bytes")) {
        want_count(line, "from_bytes", argc, 1);
        if (args[0].type != VAL_STRING && args[0].type != VAL_BYTES) {
            cp_report("Error line %d: uuid.from_bytes() requires a string or bytes\n",
                      line);
            cp_abort();
        }
        if (args[0].slen != UUID_LEN) return value_nil();
        return text_value((const unsigned char *)args[0].sval);
    }
    if (fn_is(fn, fnlen, "version")) {
        unsigned char b[UUID_LEN];
        if (!arg_uuid(line, "version", args, argc, b)) return value_nil();
        return value_number((int64_t)(b[6] >> 4));
    }
    if (fn_is(fn, fnlen, "variant")) {
        unsigned char b[UUID_LEN];
        if (!arg_uuid(line, "variant", args, argc, b)) return value_nil();
        const char *vn = variant_name(b[8]);
        return value_string(vn, (int)strlen(vn));
    }

    cp_report("Error line %d: unknown uuid function '%.*s'\n", line, fnlen, fn);
    cp_abort();
    return value_nil();
}
