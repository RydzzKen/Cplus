#include "http.h"
#include "error.h"
#include "context.h"
#include "worker_pool.h"
#include "async_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <pthread.h>
#ifdef HAVE_CURL
#include <curl/curl.h>
#endif

#define HTTP_MAX_BODY   (16 * 1024 * 1024)   /* batas ukuran respons */
#define HTTP_TIMEOUT    30L                   /* detik, total per request */
#define HTTP_CONNECT_TO 10L                   /* detik, untuk menyambung */
#define HTTP_WORKER_MAGIC 0x43504854U
#define HTTP_WORKER_MAX_CONFIG (70U * 1024U * 1024U)

#ifndef CPLUS_VERSION
#define CPLUS_VERSION "0.0.0"
#endif
#define HTTP_DEFAULT_UA "cplus-http/" CPLUS_VERSION

static CP_TLS int  g_status = 0;
static CP_TLS char g_error[256] = "";
#ifdef HAVE_CURL
static pthread_once_t g_curl_once = PTHREAD_ONCE_INIT;
static CURLcode g_curl_init_status = CURLE_FAILED_INIT;
static void curl_global_ensure(void);
#endif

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
    if (v.type != VAL_STRING && v.type != VAL_BYTES) {
        cp_report("Error line %d: http.%s() requires %s to be a string or bytes\n", line, name, what);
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
typedef struct { unsigned char *buf; size_t len, cap; } RawBody;

typedef struct {
    uint32_t magic;
    uint32_t method_len;
    uint32_t body_len;
    uint32_t proxy_len;
    uint32_t user_agent_len;
    uint32_t header_count;
    int64_t timeout_seconds;
    int64_t connect_seconds;
    int64_t max_redirects;
    int32_t follow_redirects;
    int32_t has_body;
    int32_t has_proxy;
} HTTPWorkerConfig;

typedef struct {
    unsigned char *data;
    size_t len;
    size_t cap;
} HTTPWireBuffer;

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
    env_define(e, "body", 4, value_bytes(text, len));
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

/* pencarian opsi; nilai non-dictionary dianggap tidak punya opsi */
static Value *opt_get(Value opts, const char *name, int len) {
    return opts.type == VAL_DICT ? value_dict_get(opts, name, len) : NULL;
}

static int64_t opt_long(int line, const char *name, Value *v, const char *opt) {
    if (v->type != VAL_NUMBER) {
        cp_report("Error line %d: http.%s() option '%s' must be a number\n",
                  line, name, opt);
        cp_abort();
    }
    return v->ival;
}

static const char *opt_string(int line, const char *name, Value *v, const char *opt) {
    if (v->type != VAL_STRING && v->type != VAL_BYTES) {
        cp_report("Error line %d: http.%s() option '%s' must be a string or bytes\n",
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
            if (val->type == VAL_STRING || val->type == VAL_BYTES) {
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
                    if (item->type != VAL_STRING && item->type != VAL_BYTES) {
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

static int http_wire_append(HTTPWireBuffer *buffer, const void *bytes, size_t len) {
    if (len > HTTP_WORKER_MAX_CONFIG ||
        buffer->len > HTTP_WORKER_MAX_CONFIG - len)
        return 0;
    if (buffer->len + len > buffer->cap) {
        size_t cap = buffer->cap ? buffer->cap : 1024;
        while (cap < buffer->len + len) {
            if (cap > HTTP_WORKER_MAX_CONFIG / 2) {
                cap = HTTP_WORKER_MAX_CONFIG;
                break;
            }
            cap *= 2;
        }
        unsigned char *next = realloc(buffer->data, cap);
        if (!next) return 0;
        buffer->data = next;
        buffer->cap = cap;
    }
    if (len) memcpy(buffer->data + buffer->len, bytes, len);
    buffer->len += len;
    return 1;
}

static int http_wire_string(HTTPWireBuffer *buffer, const char *text,
                            size_t len, uint32_t *field_len) {
    if (len > UINT32_MAX) return 0;
    *field_len = (uint32_t)len;
    return http_wire_append(buffer, text, len);
}

static int http_wire_u32(HTTPWireBuffer *buffer, uint32_t n) {
    return http_wire_append(buffer, &n, sizeof(n));
}

/* method == NULL -> GET (atau POST kalau body != NULL). body == NULL -> tanpa body.
 * options boleh nil/dictionary berisi "headers", "timeout", "connect_timeout",
 * "max_redirects", "follow_redirects", "proxy", "user_agent".
 * return: objek respons, atau nil kalau gagal */
static Value do_request(int line, const char *name, const char *method,
                        const char *url, const char *body, int body_len,
                        Value options, int as_json) {
    g_status = 0;
    g_error[0] = '\0';
    int64_t timeout = HTTP_TIMEOUT;
    int64_t connect_to = HTTP_CONNECT_TO;
    int64_t max_redirs = 10;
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
    HTTPWorkerConfig config = {
        .magic = HTTP_WORKER_MAGIC,
        .timeout_seconds = timeout,
        .connect_seconds = connect_to,
        .max_redirects = max_redirs,
        .follow_redirects = follow,
        .has_body = body != NULL,
        .has_proxy = proxy != NULL
    };
    HTTPWireBuffer wire = {0};
    int wire_ok = http_wire_append(&wire, &config, sizeof(config)) &&
                  http_wire_string(&wire, method ? method : "GET",
                                   strlen(method ? method : "GET"),
                                   &config.method_len) &&
                  http_wire_string(&wire, body ? body : "",
                                   body ? (size_t)body_len : 0,
                                   &config.body_len) &&
                  http_wire_string(&wire, proxy ? proxy : "",
                                   proxy ? strlen(proxy) : 0,
                                   &config.proxy_len) &&
                  http_wire_string(&wire,
                                   user_agent ? user_agent : HTTP_DEFAULT_UA,
                                   strlen(user_agent ? user_agent : HTTP_DEFAULT_UA),
                                   &config.user_agent_len);
    for (struct curl_slist *h = hdrs; wire_ok && h; h = h->next) {
        size_t len = strlen(h->data);
        if (len > UINT32_MAX ||
            !http_wire_u32(&wire, (uint32_t)len) ||
            !http_wire_append(&wire, h->data, len))
            wire_ok = 0;
        else
            config.header_count++;
    }
    if (wire_ok) memcpy(wire.data, &config, sizeof(config));
    curl_slist_free_all(hdrs);
    if (!wire_ok) {
        free(wire.data);
        snprintf(g_error, sizeof g_error, "request configuration is too large");
        return value_nil();
    }

    int timeout_ms = timeout > 0 && timeout <= INT_MAX / 1000 ?
                     (int)(timeout * 1000) : 0;
    CPIORequest request = {
        .operation = CP_IO_HTTP_REQUEST,
        .a = url,
        .a_len = strlen(url),
        .b = wire.data,
        .b_len = wire.len,
        .operation_timeout_ms = timeout_ms
    };
    CPIOResult result;
    int executed = cp_io_execute(&request, &result);
    free(wire.data);
    if (!executed) {
        snprintf(g_error, sizeof g_error, "worker pool could not run request");
        return value_nil();
    }
    if (result.status != CP_WORK_OK) {
        snprintf(g_error, sizeof g_error, "%.*s",
                 (int)sizeof(g_error) - 1,
                 result.error[0] ? result.error : "request failed");
        cp_io_result_clear(&result);
        return value_nil();
    }

    g_status = result.code;
    ResponseHeaders response_headers;
    headers_init(&response_headers);
    size_t pos = 0;
    while (pos < result.aux_len) {
        size_t end = pos;
        while (end < result.aux_len && result.aux[end] != '\n') end++;
        if (end < result.aux_len) end++;
        (void)on_header((char *)result.aux + pos, 1, end - pos,
                        &response_headers);
        pos = end;
    }
    Value out = make_response(result.code,
                              result.data ? (const char *)result.data : "",
                              (int)result.data_len, &response_headers);
    headers_free(&response_headers);
    cp_io_result_clear(&result);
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

#ifdef HAVE_CURL
static void curl_global_ensure(void) {
    g_curl_init_status = curl_global_init(CURL_GLOBAL_DEFAULT);
}

static size_t raw_body_write(char *data, size_t size, size_t nmemb, void *ud) {
    RawBody *body = ud;
    size_t add = size * nmemb;
    if (add > HTTP_MAX_BODY || body->len > HTTP_MAX_BODY - add) return 0;
    if (body->len + add + 1 > body->cap) {
        size_t cap = body->cap ? body->cap : 4096;
        while (cap < body->len + add + 1) cap *= 2;
        unsigned char *next = realloc(body->buf, cap);
        if (!next) return 0;
        body->buf = next;
        body->cap = cap;
    }
    memcpy(body->buf + body->len, data, add);
    body->len += add;
    body->buf[body->len] = 0;
    return add;
}

static size_t raw_header_write(char *data, size_t size, size_t nmemb, void *ud) {
    RawBody *headers = ud;
    size_t add = size * nmemb;
    if (add > 64 * 1024 || headers->len > 64 * 1024 - add) return 0;
    if (headers->len + add + 1 > headers->cap) {
        size_t cap = headers->cap ? headers->cap : 1024;
        while (cap < headers->len + add + 1) cap *= 2;
        unsigned char *next = realloc(headers->buf, cap);
        if (!next) return 0;
        headers->buf = next;
        headers->cap = cap;
    }
    memcpy(headers->buf + headers->len, data, add);
    headers->len += add;
    headers->buf[headers->len] = 0;
    return add;
}

static int raw_progress(void *ud, curl_off_t dltotal, curl_off_t dlnow,
                        curl_off_t ultotal, curl_off_t ulnow) {
    (void)dltotal; (void)dlnow; (void)ultotal; (void)ulnow;
    return cp_worker_cancelled((CPWorkerJob *)ud) ? 1 : 0;
}
#endif

void http_worker_request(CPWorkerJob *job,
                         const unsigned char *url, size_t url_len,
                         const unsigned char *config_bytes, size_t config_len,
                         CPWorkerResult *result) {
#ifndef HAVE_CURL
    (void)job; (void)url; (void)url_len; (void)config_bytes; (void)config_len;
    result->status = CP_WORK_ERROR;
    snprintf(result->error, sizeof(result->error),
             "this C+ was built without libcurl");
#else
    if (!url || !url_len || memchr(url, '\0', url_len) ||
        !config_bytes || config_len < sizeof(HTTPWorkerConfig)) {
        result->status = CP_WORK_ERROR;
        snprintf(result->error, sizeof(result->error), "invalid HTTP request bytes");
        return;
    }
    HTTPWorkerConfig config;
    memcpy(&config, config_bytes, sizeof(config));
    if (config.magic != HTTP_WORKER_MAGIC ||
        config.timeout_seconds < 0 || config.connect_seconds < 0 ||
        config.max_redirects < 0 || config.method_len == 0 ||
        (size_t)config.method_len > config_len - sizeof(config)) {
        result->status = CP_WORK_ERROR;
        snprintf(result->error, sizeof(result->error), "invalid HTTP request config");
        return;
    }
    const unsigned char *cursor = config_bytes + sizeof(config);
    size_t remaining = config_len - sizeof(config);
    const unsigned char *method_bytes = cursor;
    cursor += config.method_len;
    remaining -= config.method_len;
    if ((size_t)config.body_len > remaining) goto bad_config;
    const unsigned char *body_bytes = cursor;
    cursor += config.body_len;
    remaining -= config.body_len;
    if ((size_t)config.proxy_len > remaining) goto bad_config;
    const unsigned char *proxy_bytes = cursor;
    cursor += config.proxy_len;
    remaining -= config.proxy_len;
    if ((size_t)config.user_agent_len > remaining) goto bad_config;
    const unsigned char *agent_bytes = cursor;
    cursor += config.user_agent_len;
    remaining -= config.user_agent_len;
    if (memchr(method_bytes, '\0', config.method_len) ||
        (config.proxy_len && memchr(proxy_bytes, '\0', config.proxy_len)) ||
        (config.user_agent_len &&
         memchr(agent_bytes, '\0', config.user_agent_len)))
        goto bad_config;

    struct curl_slist *headers = NULL;
    for (uint32_t i = 0; i < config.header_count; i++) {
        if (remaining < sizeof(uint32_t)) {
            curl_slist_free_all(headers);
            goto bad_config;
        }
        uint32_t header_len;
        memcpy(&header_len, cursor, sizeof(header_len));
        cursor += sizeof(header_len);
        remaining -= sizeof(header_len);
        if (!header_len || header_len > remaining ||
            memchr(cursor, '\0', header_len)) {
            curl_slist_free_all(headers);
            goto bad_config;
        }
        char *header = malloc((size_t)header_len + 1);
        if (!header) {
            curl_slist_free_all(headers);
            result->status = CP_WORK_ERROR;
            snprintf(result->error, sizeof(result->error), "out of memory");
            return;
        }
        memcpy(header, cursor, header_len);
        header[header_len] = '\0';
        struct curl_slist *next = curl_slist_append(headers, header);
        free(header);
        if (!next) {
            curl_slist_free_all(headers);
            result->status = CP_WORK_ERROR;
            snprintf(result->error, sizeof(result->error), "out of memory");
            return;
        }
        headers = next;
        cursor += header_len;
        remaining -= header_len;
    }
    if (remaining != 0) {
        curl_slist_free_all(headers);
        goto bad_config;
    }

    char *url_c = malloc(url_len + 1);
    char *method = malloc((size_t)config.method_len + 1);
    char *proxy = config.has_proxy ? malloc((size_t)config.proxy_len + 1) : NULL;
    char *agent = malloc((size_t)config.user_agent_len + 1);
    if (!url_c || !method || (config.has_proxy && !proxy) || !agent) {
        free(url_c); free(method); free(proxy); free(agent);
        curl_slist_free_all(headers);
        result->status = CP_WORK_ERROR;
        snprintf(result->error, sizeof(result->error), "out of memory");
        return;
    }
    memcpy(url_c, url, url_len); url_c[url_len] = '\0';
    memcpy(method, method_bytes, config.method_len); method[config.method_len] = '\0';
    if (proxy) {
        if (config.proxy_len) memcpy(proxy, proxy_bytes, config.proxy_len);
        proxy[config.proxy_len] = '\0';
    }
    memcpy(agent, agent_bytes, config.user_agent_len); agent[config.user_agent_len] = '\0';

    pthread_once(&g_curl_once, curl_global_ensure);
    if (g_curl_init_status != CURLE_OK) {
        result->status = CP_WORK_ERROR;
        snprintf(result->error, sizeof(result->error), "failed to initialise libcurl");
        goto request_cleanup;
    }
    CURL *curl = curl_easy_init();
    if (!curl) {
        result->status = CP_WORK_ERROR;
        snprintf(result->error, sizeof(result->error), "failed to initialise request");
        goto request_cleanup;
    }

    RawBody body = {0}, raw_headers = {0};
    char error_buffer[CURL_ERROR_SIZE] = "";
    curl_easy_setopt(curl, CURLOPT_URL, url_c);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, raw_body_write);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, raw_header_write);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &raw_headers);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error_buffer);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, config.follow_redirects ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, (long)config.max_redirects);
    int timeout_is_ms = 0;
    int connect_is_ms = 0;
    long timeout_seconds = (long)config.timeout_seconds;
    long connect_seconds = (long)config.connect_seconds;
    long timeout_ms = 0;
    long connect_ms = 0;
    if (config.timeout_seconds > 0 &&
        config.timeout_seconds <= INT_MAX / 1000) {
        int remaining_ms = cp_worker_remaining_timeout_ms(job);
        if (remaining_ms < 0) {
            result->status = CP_WORK_ERROR;
            snprintf(result->error, sizeof(result->error), "operation timed out");
            curl_easy_cleanup(curl);
            goto request_cleanup;
        }
        timeout_ms = (long)(config.timeout_seconds * 1000);
        if (remaining_ms > 0 && remaining_ms < timeout_ms)
            timeout_ms = remaining_ms;
        connect_ms = config.connect_seconds > INT_MAX / 1000 ?
                     INT_MAX : (long)(config.connect_seconds * 1000);
        if (connect_ms > timeout_ms) connect_ms = timeout_ms;
        timeout_is_ms = 1;
        connect_is_ms = 1;
    } else if (timeout_seconds > 0 &&
               connect_seconds > timeout_seconds) {
        connect_seconds = timeout_seconds;
    }
    if (timeout_is_ms)
        curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, timeout_ms);
    else
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_seconds);
    if (connect_is_ms)
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, connect_ms);
    else
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, connect_seconds);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, agent);
    if (config.has_proxy) curl_easy_setopt(curl, CURLOPT_PROXY, proxy);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
#else
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS,
                     (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
#endif
    if (config.has_body) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, (const char *)body_bytes);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)config.body_len);
    }
    if (strcmp(method, "HEAD") == 0)
        curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method);
    if (headers) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, raw_progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, job);

    CURLcode rc = curl_easy_perform(curl);
    if (cp_worker_cancelled(job)) {
        result->status = CP_WORK_CANCELLED;
    } else if (rc != CURLE_OK) {
        result->status = CP_WORK_ERROR;
        const char *message = error_buffer[0] ? error_buffer : curl_easy_strerror(rc);
        if (rc == CURLE_WRITE_ERROR && body.len >= HTTP_MAX_BODY)
            message = "response too large";
        snprintf(result->error, sizeof(result->error), "%s", message);
    } else {
        long status_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status_code);
        result->code = (int)status_code;
        result->data = body.buf;
        result->data_len = body.len;
        result->aux = raw_headers.buf;
        result->aux_len = raw_headers.len;
        body.buf = raw_headers.buf = NULL;
    }
    free(body.buf);
    free(raw_headers.buf);
    curl_easy_cleanup(curl);

request_cleanup:
    free(url_c); free(method); free(proxy); free(agent);
    curl_slist_free_all(headers);
    return;

bad_config:
    result->status = CP_WORK_ERROR;
    snprintf(result->error, sizeof(result->error), "invalid HTTP request config");
#endif
}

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
                if (b->type != VAL_STRING && b->type != VAL_BYTES) {
                    cp_report("Error line %d: http.request() option 'body' must be a "
                              "string or bytes\n", line);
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

void http_after_fork_child(void) {
    g_status = 0;
    g_error[0] = '\0';
#ifdef HAVE_CURL
    /* once/status libcurl warisan parent tidak boleh dipakai ulang apa adanya
     * di child; biarkan permintaan pertama child menginisialisasi ulang. */
    g_curl_once = PTHREAD_ONCE_INIT;
    g_curl_init_status = CURLE_FAILED_INIT;
#endif
}
