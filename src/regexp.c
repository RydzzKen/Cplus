#define _POSIX_C_SOURCE 200809L
#include "regexp.h"
#include "error.h"
#include <regex.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, fnlen) == 0;
}

static void need_argc(int line, const char *fn, int argc, int min, int max) {
    if (argc >= min && argc <= max) return;
    if (min == max)
        cp_report("Error line %d: regex.%s() requires %d argument(s)\n", line, fn, min);
    else
        cp_report("Error line %d: regex.%s() requires %d to %d arguments\n",
                  line, fn, min, max);
    cp_abort();
}

/* String C+ boleh berisi NUL, tetapi regexec berhenti di NUL. Tolak dengan
 * pesan jelas daripada mencocokkan sebagian teks secara diam-diam. */
static void need_text(int line, const char *fn, const Value *v, const char *what) {
    if (v->type != VAL_STRING && v->type != VAL_BYTES) {
        cp_report("Error line %d: regex.%s() requires %s to be a string or bytes\n",
                  line, fn, what);
        cp_abort();
    }
    if (v->slen > 0 && memchr(v->sval, '\0', (size_t)v->slen)) {
        cp_report("Error line %d: regex.%s() requires %s without NUL bytes\n",
                  line, fn, what);
        cp_abort();
    }
}

static int compile_flags(int line, const char *fn, const Value *flags) {
    int cflags = REG_EXTENDED;
    if (!flags) return cflags;
    need_text(line, fn, flags, "flags");
    for (int i = 0; i < flags->slen; i++) {
        switch (flags->sval[i]) {
            case 'i': cflags |= REG_ICASE; break;
            case 'm': cflags |= REG_NEWLINE; break;
            default:
                cp_report("Error line %d: regex.%s() has unknown flag '%c' "
                          "(use \"i\", \"m\", or \"im\")\n",
                          line, fn, flags->sval[i]);
                cp_abort();
        }
    }
    return cflags;
}

static void compile_pattern(int line, const char *fn, const Value *pattern,
                            int cflags, regex_t *re) {
    char *pat = malloc((size_t)pattern->slen + 1);
    if (!pat) {
        cp_report("Error line %d: regex.%s(): out of memory\n", line, fn);
        cp_abort();
    }
    memcpy(pat, pattern->sval, (size_t)pattern->slen);
    pat[pattern->slen] = '\0';

    int rc = regcomp(re, pat, cflags);
    free(pat);
    if (rc != 0) {
        char msg[256];
        regerror(rc, re, msg, sizeof msg);
        cp_report("Error line %d: regex.%s(): invalid pattern: %s\n", line, fn, msg);
        cp_abort();
    }
}

static regmatch_t *match_alloc(int line, const char *fn, size_t nsub) {
    if (nsub > SIZE_MAX / sizeof(regmatch_t) - 1) {
        cp_report("Error line %d: regex.%s(): pattern has too many groups\n", line, fn);
        cp_abort();
    }
    regmatch_t *m = calloc(nsub + 1, sizeof *m);
    if (!m) {
        cp_report("Error line %d: regex.%s(): out of memory\n", line, fn);
        cp_abort();
    }
    return m;
}

/* Jalankan regexec pada teks mulai `base`. Offset di `m` relatif terhadap
 * `base`, jadi hasilnya harus ditambah `base` saat dipakai. REG_NOTBOL
 * mencegah `^` ikut cocok di awal potongan yang bukan awal teks asli. */
static int exec_at(const regex_t *re, const char *text, int base,
                   regmatch_t *m, size_t nmatch) {
    int eflags = base > 0 ? REG_NOTBOL : 0;
    return regexec(re, text + base, nmatch, m, eflags) == 0;
}

static Value make_match(const char *text, int base, const regmatch_t *m, size_t nsub) {
    Value d = value_collection(VAL_DICT);
    int start = base + (int)m[0].rm_so;
    int len = (int)(m[0].rm_eo - m[0].rm_so);

    value_dict_set(&d, "text", 4, value_string(text + start, len));
    value_dict_set(&d, "index", 5, value_number(start));
    value_dict_set(&d, "length", 6, value_number(len));

    Value groups = value_collection(VAL_ARRAY);
    for (size_t i = 0; i <= nsub; i++) {
        if (m[i].rm_so < 0)
            value_array_push(&groups, value_nil());
        else
            value_array_push(&groups,
                value_string(text + base + (int)m[i].rm_so,
                             (int)(m[i].rm_eo - m[i].rm_so)));
    }
    value_dict_set(&d, "groups", 6, groups);
    return d;
}

static Value do_match(int line, const char *fn, Value *args, int argc, int anchored) {
    need_argc(line, fn, argc, 2, 3);
    need_text(line, fn, &args[0], "pattern");
    need_text(line, fn, &args[1], "text");
    int cflags = compile_flags(line, fn, argc == 3 ? &args[2] : NULL);

    regex_t re;
    compile_pattern(line, fn, &args[0], cflags, &re);
    size_t nmatch = re.re_nsub + 1;
    regmatch_t *m = match_alloc(line, fn, re.re_nsub);

    Value out = value_nil();
    if (exec_at(&re, args[1].sval, 0, m, nmatch)) {
        if (!anchored || m[0].rm_so == 0)
            out = make_match(args[1].sval, 0, m, re.re_nsub);
    }
    free(m);
    regfree(&re);
    return out;
}

static Value do_find_all(int line, const char *fn, Value *args, int argc) {
    need_argc(line, fn, argc, 2, 3);
    need_text(line, fn, &args[0], "pattern");
    need_text(line, fn, &args[1], "text");
    int cflags = compile_flags(line, fn, argc == 3 ? &args[2] : NULL);

    regex_t re;
    compile_pattern(line, fn, &args[0], cflags, &re);
    size_t nmatch = re.re_nsub + 1;
    regmatch_t *m = match_alloc(line, fn, re.re_nsub);

    const char *text = args[1].sval;
    int textlen = args[1].slen;
    int base = 0;
    Value out = value_collection(VAL_ARRAY);
    while (base <= textlen && exec_at(&re, text, base, m, nmatch)) {
        int start = base + (int)m[0].rm_so;
        int end = base + (int)m[0].rm_eo;
        value_array_push(&out, make_match(text, base, m, re.re_nsub));
        if (end > start)
            base = end;
        else if (start < textlen)
            base = start + 1;       /* match kosong: maju satu byte */
        else
            break;
    }
    free(m);
    regfree(&re);
    return out;
}

/* Buffer byte untuk replace; string C+ menyimpan panjang eksplisit. */
typedef struct {
    char *data;
    size_t len, cap;
} Buf;

static void buf_reserve(Buf *b, size_t extra) {
    if (extra > (size_t)INT32_MAX || b->len > (size_t)INT32_MAX - extra) {
        cp_report("Error: regex replacement result is too large\n");
        cp_abort();
    }
    size_t need = b->len + extra;
    if (need <= b->cap) return;
    size_t next = b->cap ? b->cap : 64;
    while (next < need) {
        if (next > (size_t)INT32_MAX / 2) {
            next = need;
            break;
        }
        next *= 2;
    }
    char *grown = realloc(b->data, next);
    if (!grown) {
        cp_report("Error: regex replacement: out of memory\n");
        cp_abort();
    }
    b->data = grown;
    b->cap = next;
}

static void buf_add(Buf *b, const char *s, int n) {
    if (n <= 0) return;
    buf_reserve(b, (size_t)n);
    memcpy(b->data + b->len, s, (size_t)n);
    b->len += (size_t)n;
}

static void buf_add_char(Buf *b, char c) { buf_add(b, &c, 1); }

/* Perluas `ganti` dengan backreference $0..$9 dan $$. */
static void buf_add_replacement(Buf *b, const char *rep, int replen,
                                const char *text, int base,
                                const regmatch_t *m, size_t nsub) {
    for (int i = 0; i < replen; i++) {
        if (rep[i] != '$' || i + 1 >= replen) {
            buf_add_char(b, rep[i]);
            continue;
        }
        char next = rep[i + 1];
        if (next == '$') {
            buf_add_char(b, '$');
            i++;
        } else if (next >= '0' && next <= '9') {
            size_t group = (size_t)(next - '0');
            if (group <= nsub) {
                if (m[group].rm_so >= 0)
                    buf_add(b, text + base + (int)m[group].rm_so,
                            (int)(m[group].rm_eo - m[group].rm_so));
                i++;                /* grup tak cocok -> string kosong */
            } else {
                buf_add_char(b, '$');   /* grup tidak ada -> literal */
            }
        } else {
            buf_add_char(b, '$');
        }
    }
}

static Value do_replace(int line, const char *fn, Value *args, int argc) {
    need_argc(line, fn, argc, 3, 4);
    need_text(line, fn, &args[0], "pattern");
    need_text(line, fn, &args[1], "text");
    need_text(line, fn, &args[2], "replacement");
    int cflags = compile_flags(line, fn, argc == 4 ? &args[3] : NULL);

    regex_t re;
    compile_pattern(line, fn, &args[0], cflags, &re);
    size_t nmatch = re.re_nsub + 1;
    regmatch_t *m = match_alloc(line, fn, re.re_nsub);

    const char *text = args[1].sval;
    int textlen = args[1].slen;
    Buf out = {0};
    int base = 0, last = 0;
    while (base <= textlen && exec_at(&re, text, base, m, nmatch)) {
        int start = base + (int)m[0].rm_so;
        int end = base + (int)m[0].rm_eo;
        buf_add(&out, text + last, start - last);
        buf_add_replacement(&out, args[2].sval, args[2].slen,
                            text, base, m, re.re_nsub);
        last = end;
        if (end > start) {
            base = end;
        } else if (end < textlen) {
            /* Match kosong: salin satu byte agar loop maju tanpa menghilangkan
             * teks, lalu lanjut mencari setelah byte itu. */
            buf_add_char(&out, text[end]);
            last = end + 1;
            base = end + 1;
        } else {
            base = textlen + 1;
        }
    }
    buf_add(&out, text + last, textlen - last);

    Value result = value_string(out.data ? out.data : "", (int)out.len);
    free(out.data);
    free(m);
    regfree(&re);
    return result;
}

static Value do_split(int line, const char *fn, Value *args, int argc) {
    need_argc(line, fn, argc, 2, 3);
    need_text(line, fn, &args[0], "pattern");
    need_text(line, fn, &args[1], "text");
    int cflags = compile_flags(line, fn, argc == 3 ? &args[2] : NULL);

    regex_t re;
    compile_pattern(line, fn, &args[0], cflags, &re);
    size_t nmatch = re.re_nsub + 1;
    regmatch_t *m = match_alloc(line, fn, re.re_nsub);

    const char *text = args[1].sval;
    int textlen = args[1].slen;
    int base = 0, last = 0;
    Value out = value_collection(VAL_ARRAY);
    while (base <= textlen && exec_at(&re, text, base, m, nmatch)) {
        int start = base + (int)m[0].rm_so;
        int end = base + (int)m[0].rm_eo;
        if (end > start) {
            value_array_push(&out, value_string(text + last, start - last));
            last = end;
            base = end;
        } else if (start < textlen) {
            /* Pemisah kosong diabaikan; maju agar tidak berputar selamanya. */
            base = start + 1;
        } else {
            break;
        }
    }
    value_array_push(&out, value_string(text + last, textlen - last));

    free(m);
    regfree(&re);
    return out;
}

/* ---------------------------------------------------------------- entry */

Value regex_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "match"))
        return do_match(line, "match", args, argc, 1);
    if (fn_is(fn, fnlen, "search"))
        return do_match(line, "search", args, argc, 0);
    if (fn_is(fn, fnlen, "find_all"))
        return do_find_all(line, "find_all", args, argc);
    if (fn_is(fn, fnlen, "replace"))
        return do_replace(line, "replace", args, argc);
    if (fn_is(fn, fnlen, "split"))
        return do_split(line, "split", args, argc);

    cp_report("Error line %d: module 'regex' has no function '%.*s'\n",
              line, fnlen, fn);
    cp_abort();
    return value_nil();
}
