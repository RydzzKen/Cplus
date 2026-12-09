#include "http.h"
#include "error.h"
#include "context.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define HTTP_MAX_BODY   (16 * 1024 * 1024)   /* batas ukuran respons */
#define HTTP_TIMEOUT    30L                   /* detik, total per request */
#define HTTP_CONNECT_TO 10L                   /* detik, untuk menyambung */

static CP_TLS int  g_status = 0;
static CP_TLS char g_error[256] = "";

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, fnlen) == 0;
}

static void need(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: http.%s() requires %d argument(s)\n", line, name, want);
        cp_abort();
    }
}

/* min..max argumen; pesan untuk argumen kurang tetap sama dengan API lama */
static void need_range(int line, const char *name, int argc, int lo, int hi) {
    if (argc < lo) {
        cp_report("Error line %d: http.%s() requires %d argument(s)\n", line, name, lo);
        cp_abort();
    }
    if (argc > hi) {
        cp_report("Error line %d: http.%s() accepts at most %d argument(s)\n", line, name, hi);
        cp_abort();
    }
}

static void need_string(int line, const char *name, Value v, const char *what) {
    if (v.type != VAL_STRING) {
        cp_report("Error line %d: http.%s() requires %s to be a string\n", line, name, what);
        cp_abort();
    }
}

static void need_c_string(int line, const char *name, Value v, const char *what) {
    need_string(line, name, v, what);
    if (memchr(v.sval, '\0', (size_t)v.slen)) {
        cp_report("Error line %d: http.%s() requires %s not to contain NUL bytes\n",
                  line, name, what);
        cp_abort();
    }
}



/* opsi boolean dipakai juga saat build tanpa libcurl (validasi http.request) */
static int opt_bool(int line, const char *name, Value *v, const char *opt) {
    if (v->type != VAL_BOOL && v->type != VAL_NUMBER) {
        cp_report("Error line %d: http.%s() option '%s' must be a boolean\n",
                  line, name, opt);
        cp_abort();
    }
    return v->ival != 0;
}

#ifdef HAVE_CURL
#include <curl/curl.h>

typedef struct { char *buf; size_t len, cap; } Body;

typedef struct ResponseHeaders {
    Value values;   /* nama header (huruf kecil) -> nilai terakhir */
    Value all;      /* nama header (huruf kecil) -> array semua nilai */
    Value cookies;  /* array nilai header Set-Cookie */
} ResponseHeaders;

/* objek respons berisi status_code, text, ok, headers, headers_all, dan cookies */
static Value make_response(int code, const char *text, int len, ResponseHeaders *h);

static void headers_init(ResponseHeaders *h) {
    h->values = value_collection(VAL_DICT);
    h->all = value_collection(VAL_DICT);
    h->cookies = value_collection(VAL_ARRAY);
}

static void headers_clear(ResponseHeaders *h) {
    value_free(h->values);
    value_free(h->all);
    value_free(h->cookies);
    headers_init(h);
}

static void headers_free(ResponseHeaders *h) {
    value_free(h->values);
    value_free(h->all);
    value_free(h->cookies);
}

static Value make_response(int code, const char *text, int len, ResponseHeaders *h) {
    Env *e = env_new(NULL);
    e->native = "response";
    env_define(e, "status_code", 11, value_number(code));
    env_define(e, "text", 4, value_string(text, len));
    env_define(e, "ok", 2, value_bool(code >= 200 && code < 300));
    env_define(e, "headers", 7, h->values);
    env_define(e, "headers_all", 11, h->all);
    env_define(e, "cookies", 7, h->cookies);
    h->values = value_nil();   /* kepemilikan berpindah ke objek respons */
    h->all = value_nil();
    h->cookies = value_nil();
    Value out = value_module(e);   /* out memegang referensi ke env */
    env_release(e);                /* lepas referensi milik pembuat env */
    return out;
}

static size_t on_header(char *line, size_t size, size_t nmemb, void *ud) {
    size_t len = size * nmemb;
    ResponseHeaders *headers = ud;

    /* Redirect dan response interim memulai blok header baru; simpan yang terakhir saja. */
    if (len >= 5 && memcmp(line, "HTTP/", 5) == 0) {
        headers_clear(headers);
        return len;
    }

    char *colon = memchr(line, ':', len);
    if (!colon) return len;

    size_t key_start = 0;
    size_t key_end = (size_t)(colon - line);
    while (key_start < key_end && (line[key_start] == ' ' || line[key_start] == '\t'))
        key_start++;
    while (key_end > key_start && (line[key_end - 1] == ' ' || line[key_end - 1] == '\t'))
        key_end--;
    if (key_start == key_end) return len;

    size_t value_start = (size_t)(colon - line) + 1;
    while (value_start < len && (line[value_start] == ' ' || line[value_start] == '\t'))
        value_start++;
    size_t value_end = len;
    while (value_end > value_start &&
           (line[value_end - 1] == '\r' || line[value_end - 1] == '\n' ||
            line[value_end - 1] == ' ' || line[value_end - 1] == '\t'))
        value_end--;

    size_t key_len = key_end - key_start;
    char *key = malloc(key_len + 1);
    for (size_t i = 0; i < key_len; i++)
        key[i] = (char)tolower((unsigned char)line[key_start + i]);
    key[key_len] = '\0';

    Value value = value_string(line + value_start, (int)(value_end - value_start));

    /* simpan semua nilai (termasuk duplikat) dalam array per nama header */
    Value *bucket = value_dict_get(headers->all, key, (int)key_len);
    if (!bucket) {
        Value arr = value_collection(VAL_ARRAY);
        value_dict_set(&headers->all, key, (int)key_len, arr);
        bucket = value_dict_get(headers->all, key, (int)key_len);
    }
    if (bucket) value_array_push(bucket, value_copy(value));

    /* header Set-Cookie di kumpulkan terpisah agar mudah diaudit */
    if (key_len == 10 && memcmp(key, "set-cookie", 10) == 0)
        value_array_push(&headers->cookies, value_copy(value));

    value_dict_set(&headers->values, key, (int)key_len, value);
    free(key);
    return len;
}

static size_t on_write(char *p, size_t size, size_t nmemb, void *ud) {
    Body *b = ud;
    size_t add = size * nmemb;
    if (b->len + add > HTTP_MAX_BODY) return 0;   /* batalkan transfer */
    if (b->len + add + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->len + add + 1) cap *= 2;
        char *nb = realloc(b->buf, cap);
        if (!nb) return 0;
        b->buf = nb;
        b->cap = cap;
    }
    memcpy(b->buf + b->len, p, add);
    b->len += add;
    b->buf[b->len] = '\0';
    return add;
}

/* pencarian opsi; nilai non-dictionary dianggap tidak punya opsi */
static Value *opt_get(Value opts, const char *name, int len) {
    return opts.type == VAL_DICT ? value_dict_get(opts, name, len) : NULL;
}

static long opt_long(int line, const char *name, Value *v, const char *opt) {
    if (v->type != VAL_NUMBER) {
        cp_report("Error line %d: http.%s() option '%s' must be a number\n",
                  line, name, opt);
        cp_abort();
    }
    return (long)v->ival;
}

static const char *opt_string(int line, const char *name, Value *v, const char *opt) {
    if (v->type != VAL_STRING) {
        cp_report("Error line %d: http.%s() option '%s' must be a string\n",
                  line, name, opt);
        cp_abort();
    }
    if (memchr(v->sval, '\0', (size_t)v->slen)) {
        cp_report("Error line %d: http.%s() option '%s' must not contain NUL bytes\n",
                  line, name, opt);
        cp_abort();
    }
    return v->sval;
}

static int bytes_have_crlf(const char *s) {
    for (; *s; s++)
        if (*s == '\r' || *s == '\n') return 1;
    return 0;
}

static int key_is(const char *key, const char *want) {
    while (*key && *want) {
        if (tolower((unsigned char)*key) != *want) return 0;
        key++;
        want++;
    }
    return *key == '\0' && *want == '\0';
}

static void add_header(struct curl_slist **hdrs, int line, const char *name,
                       const char *key, const char *value) {
    if (bytes_have_crlf(key) || bytes_have_crlf(value)) {
        cp_report("Error line %d: http.%s() header '%s' contains CR or LF\n",
                  line, name, key);
        cp_abort();
    }
    size_t n = strlen(key) + strlen(value) + 3;
    char *buf = malloc(n);
    if (!buf) {
        cp_report("Error line %d: http.%s() out of memory building headers\n", line, name);
        cp_abort();
    }
    snprintf(buf, n, "%s: %s", key, value);
    *hdrs = curl_slist_append(*hdrs, buf);
    free(buf);
}

/* Tambahkan header dari opsi "headers" (string atau array of string per nama). */
static int build_headers(int line, const char *name, Value options, int as_json,
                         struct curl_slist **hdrs) {
    int has_content_type = 0;
    Value *hv = opt_get(options, "headers", 7);
    if (hv) {
        if (hv->type != VAL_DICT) {
            cp_report("Error line %d: http.%s() option 'headers' must be a dictionary\n",
                      line, name);
            cp_abort();
        }
        int n = value_collection_length(*hv);
        for (int i = 0; i < n; i++) {
            const char *key = value_collection_key(*hv, i);
            int key_len = value_collection_key_length(*hv, i);
            Value *val = value_collection_at(*hv, i);
            if (!key || !*key) {
                cp_report("Error line %d: http.%s() header name must not be empty\n",
                          line, name);
                cp_abort();
            }
            if (memchr(key, '\0', (size_t)key_len)) {
                cp_report("Error line %d: http.%s() header name must not contain NUL bytes\n",
                          line, name);
                cp_abort();
            }
            if (key_is(key, "content-type")) has_content_type = 1;
            if (val->type == VAL_STRING) {
                if (memchr(val->sval, '\0', (size_t)val->slen)) {
                    cp_report("Error line %d: http.%s() header '%s' must not contain NUL bytes\n",
                              line, name, key);
                    cp_abort();
                }
                add_header(hdrs, line, name, key, val->sval);
            } else if (val->type == VAL_ARRAY) {
                int m = value_collection_length(*val);
                for (int j = 0; j < m; j++) {
                    Value *item = value_collection_at(*val, j);
                    if (item->type != VAL_STRING) {
                        cp_report("Error line %d: http.%s() header '%s' must contain "
                                  "strings\n", line, name, key);
                        cp_abort();
                    }
                    if (memchr(item->sval, '\0', (size_t)item->slen)) {
                        cp_report("Error line %d: http.%s() header '%s' must not contain NUL bytes\n",
                                  line, name, key);
                        cp_abort();
                    }
                    add_header(hdrs, line, name, key, item->sval);
                }
            } else {
                cp_report("Error line %d: http.%s() header '%s' must be a string or "
                          "array of strings\n", line, name, key);
                cp_abort();
            }
        }
    }
    if (as_json && !has_content_type)
        add_header(hdrs, line, name, "Content-Type", "application/json");
    return has_content_type;
}

/* method == NULL -> GET (atau POST kalau body != NULL). body == NULL -> tanpa body.
 * options boleh nil/dictionary berisi "headers", "timeout", "connect_timeout",
 * "max_redirects", "follow_redirects", "proxy", "user_agent".
 * return: objek respons, atau nil kalau gagal */
static Value do_request(int line, const char *name, const char *method,
                        const char *url, const char *body, int body_len,
                        Value options, int as_json) {
    static int inited = 0;
    if (!inited) { curl_global_init(CURL_GLOBAL_DEFAULT); inited = 1; }

    g_status = 0;
    g_error[0] = '\0';

    CURL *c = curl_easy_init();
    if (!c) {
        snprintf(g_error, sizeof g_error, "failed to initialise libcurl");
        return value_nil();
    }
    Body body_buf = { NULL, 0, 0 };
    ResponseHeaders headers;
    headers_init(&headers);
    char errbuf[CURL_ERROR_SIZE];
    errbuf[0] = '\0';

    long timeout = HTTP_TIMEOUT;
    long connect_to = HTTP_CONNECT_TO;
    long max_redirs = 10;
    int follow = 1;
    const char *proxy = NULL;
    const char *user_agent = NULL;

    Value *o;
    if ((o = opt_get(options, "timeout", 7)))
        timeout = opt_long(line, name, o, "timeout");
    if ((o = opt_get(options, "connect_timeout", 15)))
        connect_to = opt_long(line, name, o, "connect_timeout");
    if ((o = opt_get(options, "follow_redirects", 16)))
        follow = opt_bool(line, name, o, "follow_redirects");
    if ((o = opt_get(options, "max_redirects", 13)))
        max_redirs = opt_long(line, name, o, "max_redirects");
    if (max_redirs == 0) follow = 0;   /* 0 berarti jangan ikuti redirect */
    if ((o = opt_get(options, "proxy", 5)))
        proxy = opt_string(line, name, o, "proxy");
    if ((o = opt_get(options, "user_agent", 10)))
        user_agent = opt_string(line, name, o, "user_agent");
    if (timeout < 0 || connect_to < 0 || max_redirs < 0) {
        cp_report("Error line %d: http.%s() timeouts and max_redirects must not be "
                  "negative\n", line, name);
        cp_abort();
    }

    struct curl_slist *hdrs = NULL;
    build_headers(line, name, options, as_json, &hdrs);

    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body_buf);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &headers);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, follow ? 1L : 0L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, max_redirs);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, connect_to);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, user_agent ? user_agent : "cplus-http/0.3");
    if (proxy) curl_easy_setopt(c, CURLOPT_PROXY, proxy);
    /* hanya http/https, tidak file://, ftp://, dst. (juga berlaku untuk redirect) */
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
    if (body) {
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)body_len);
    }
    if (method) {
        if (strcmp(method, "HEAD") == 0)
            curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
    }
    if (hdrs) curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdrs);

    CURLcode rc = curl_easy_perform(c);
    Value out = value_nil();
    if (rc == CURLE_OK) {
        long code = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
        g_status = (int)code;
        out = make_response(g_status, body_buf.buf ? body_buf.buf : "",
                            (int)body_buf.len, &headers);
    } else {
        const char *msg = errbuf[0] ? errbuf : curl_easy_strerror(rc);
        if (rc == CURLE_WRITE_ERROR && body_buf.len + 1 >= HTTP_MAX_BODY)
            msg = "response too large";
        snprintf(g_error, sizeof g_error, "%s", msg);
    }
    free(body_buf.buf);
    headers_free(&headers);
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(c);
    return out;
}
#else  /* tanpa libcurl */
static Value do_request(int line, const char *name, const char *method,
                        const char *url, const char *body, int body_len,
                        Value options, int as_json) {
    (void)line; (void)name; (void)method; (void)url; (void)body; (void)body_len;
    (void)options; (void)as_json;
    return value_nil();
}
#endif

/* method untuk http.request: huruf/angka/'-'/'_' saja, tidak boleh kosong */
static void need_method(int line, const char *method) {
    if (!*method) {
        cp_report("Error line %d: http.request() requires a non-empty method\n", line);
        cp_abort();
    }
    for (const char *p = method; *p; p++) {
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_') {
            cp_report("Error line %d: http.request() method may only contain letters, "
                      "digits, '-' or '_'\n", line);
            cp_abort();
        }
    }
}

Value http_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    const char *name = "";
    const char *method = NULL;
    const char *url = NULL;
    const char *body = NULL;
    int body_len = 0;
    Value options = value_nil();
    int as_json = 0;

    if (fn_is(fn, fnlen, "get")) {
        name = "get";
        need_range(line, name, argc, 1, 2);
        need_c_string(line, name, args[0], "url");
        method = "GET";
        url = args[0].sval;
        if (argc == 2) options = args[1];
    } else if (fn_is(fn, fnlen, "post")) {
        name = "post";
        need_range(line, name, argc, 2, 3);
        need_c_string(line, name, args[0], "url");
        need_string(line, name, args[1], "data");
        method = "POST";
        url = args[0].sval;
        body = args[1].sval;
        body_len = args[1].slen;
        if (argc == 3) options = args[2];
    } else if (fn_is(fn, fnlen, "post_json")) {
        name = "post_json";
        need_range(line, name, argc, 2, 3);
        need_c_string(line, name, args[0], "url");
        need_string(line, name, args[1], "body");
        method = "POST";
        url = args[0].sval;
        body = args[1].sval;
        body_len = args[1].slen;
        as_json = 1;
        if (argc == 3) options = args[2];
    } else if (fn_is(fn, fnlen, "request")) {
        name = "request";
        need_range(line, name, argc, 2, 3);
        need_c_string(line, name, args[0], "method");
        need_c_string(line, name, args[1], "url");
        method = args[0].sval;
        url = args[1].sval;
        need_method(line, method);
        if (argc == 3) options = args[2];
        if (options.type == VAL_DICT) {
            Value *b = value_dict_get(options, "body", 4);
            if (b) {
                if (b->type != VAL_STRING) {
                    cp_report("Error line %d: http.request() option 'body' must be a "
                              "string\n", line);
                    cp_abort();
                }
                body = b->sval;
                body_len = b->slen;
            }
            Value *j = value_dict_get(options, "json", 4);
            if (j) as_json = opt_bool(line, name, j, "json");
        }
    } else if (fn_is(fn, fnlen, "status")) {
        need(line, "status", argc, 0);
        return value_number(g_status);
    } else if (fn_is(fn, fnlen, "error")) {
        need(line, "error", argc, 0);
        return value_string(g_error, (int)strlen(g_error));
    } else {
        cp_report("Error line %d: module 'http' has no function '%.*s'\n", line, fnlen, fn);
        cp_abort();
    }

    if (options.type != VAL_NIL && options.type != VAL_DICT) {
        cp_report("Error line %d: http.%s() options must be a dictionary\n", line, name);
        cp_abort();
    }

#ifndef HAVE_CURL
    cp_report("Error line %d: this C+ was built without libcurl, so the http module "
                    "cannot send requests (install libcurl-dev and rebuild)\n", line);
    cp_abort();
#endif
    Value r = do_request(line, name, method, url, body, body_len, options, as_json);
    if (r.type == VAL_NIL) {   /* gagal terhubung: bukan nilai, tapi error yang bisa di-catch */
        cp_report("Error line %d: http.%s() failed: %s\n", line, name, g_error);
        cp_abort();
    }
    return r;
}
