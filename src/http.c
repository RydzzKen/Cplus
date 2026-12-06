#include "http.h"
#include "error.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#define HTTP_MAX_BODY   (16 * 1024 * 1024)   /* batas ukuran respons */
#define HTTP_TIMEOUT    30L                   /* detik, total per request */
#define HTTP_CONNECT_TO 10L                   /* detik, untuk menyambung */

static int  g_status = 0;
static char g_error[256] = "";

static int fn_is(const char *fn, int fnlen, const char *s) {
    return fnlen == (int)strlen(s) && strncmp(fn, s, fnlen) == 0;
}

static void need(int line, const char *name, int argc, int want) {
    if (argc != want) {
        cp_report("Error line %d: http.%s() requires %d argument(s)\n", line, name, want);
        cp_abort();
    }
}

static void need_string(int line, const char *name, Value v, const char *what) {
    if (v.type != VAL_STRING) {
        cp_report("Error line %d: http.%s() requires %s to be a string\n", line, name, what);
        cp_abort();
    }
}

#ifdef HAVE_CURL
#include <curl/curl.h>

/* objek respons berisi status_code, text, ok, dan headers */
static Value make_response(int code, const char *text, int len, Value headers) {
    Env *e = env_new(NULL);
    e->native = "response";
    e->captured = 1;   /* hidup selama masih ada yang memegangnya */
    env_define(e, "status_code", 11, value_number(code));
    env_define(e, "text", 4, value_string(text, len));
    env_define(e, "ok", 2, value_bool(code >= 200 && code < 300));
    env_define(e, "headers", 7, headers);
    return value_module(e);
}

typedef struct { char *buf; size_t len, cap; } Body;
typedef struct { Value values; } ResponseHeaders;

static void headers_clear(ResponseHeaders *headers) {
    value_free(headers->values);
    headers->values = value_collection(VAL_DICT);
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

/* post_data == NULL -> GET. as_json != 0 -> kirim "Content-Type: application/json".
 * return: objek respons, atau nil kalau gagal */
static Value do_request(const char *url, const char *post_data, int as_json) {
    static int inited = 0;
    if (!inited) { curl_global_init(CURL_GLOBAL_DEFAULT); inited = 1; }

    g_status = 0;
    g_error[0] = '\0';

    CURL *c = curl_easy_init();
    if (!c) {
        snprintf(g_error, sizeof g_error, "failed to initialise libcurl");
        return value_nil();
    }
    Body body = { NULL, 0, 0 };
    ResponseHeaders headers = { value_collection(VAL_DICT) };
    char errbuf[CURL_ERROR_SIZE];
    errbuf[0] = '\0';

    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, &headers);
    curl_easy_setopt(c, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, HTTP_TIMEOUT);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, HTTP_CONNECT_TO);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "cplus-http/0.2");
    /* hanya http/https, tidak file://, ftp://, dst. (juga berlaku untuk redirect) */
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
    struct curl_slist *hdrs = NULL;
    if (post_data) {
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, post_data);
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)strlen(post_data));
        if (as_json) {
            hdrs = curl_slist_append(hdrs, "Content-Type: application/json");
            curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdrs);
        }
    }

    CURLcode rc = curl_easy_perform(c);
    Value out = value_nil();
    if (rc == CURLE_OK) {
        long code = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
        g_status = (int)code;
        out = make_response(g_status, body.buf ? body.buf : "", (int)body.len, headers.values);
        headers.values = value_nil();  /* kepemilikan berpindah ke objek respons */
    } else {
        const char *msg = errbuf[0] ? errbuf : curl_easy_strerror(rc);
        if (rc == CURLE_WRITE_ERROR && body.len + 1 >= HTTP_MAX_BODY)
            msg = "response too large";
        snprintf(g_error, sizeof g_error, "%s", msg);
    }
    free(body.buf);
    value_free(headers.values);
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(c);
    return out;
}
#else  /* tanpa libcurl */
static Value do_request(const char *url, const char *post_data, int as_json) {
    (void)url; (void)post_data; (void)as_json;
    return value_nil();
}
#endif

Value http_call(int line, const char *fn, int fnlen, Value *args, int argc) {
    if (fn_is(fn, fnlen, "get")) {
        need(line, "get", argc, 1);
        need_string(line, "get", args[0], "url");
    } else if (fn_is(fn, fnlen, "post")) {
        need(line, "post", argc, 2);
        need_string(line, "post", args[0], "url");
        need_string(line, "post", args[1], "data");
    } else if (fn_is(fn, fnlen, "post_json")) {
        need(line, "post_json", argc, 2);
        need_string(line, "post_json", args[0], "url");
        need_string(line, "post_json", args[1], "body");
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

#ifndef HAVE_CURL
    cp_report("Error line %d: this C+ was built without libcurl, so the http module "
                    "cannot send requests (install libcurl-dev and rebuild)\n", line);
    cp_abort();
#endif
    int is_json = fn_is(fn, fnlen, "post_json");
    int is_post = is_json || fn_is(fn, fnlen, "post");
    Value r = do_request(args[0].sval, is_post ? args[1].sval : NULL, is_json);
    if (r.type == VAL_NIL) {   /* gagal terhubung: bukan nilai, tapi error yang bisa di-catch */
        cp_report("Error line %d: http.%s() failed: %s\n", line,
                  is_json ? "post_json" : is_post ? "post" : "get", g_error);
        cp_abort();
    }
    return r;
}
