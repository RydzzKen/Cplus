#include "version.h"

#include <ctype.h>
#include <string.h>

typedef struct {
    int number[4];
    int count;
    const char *pre;      /* NULL kalau bukan pre-release */
} ParsedVersion;

static void parse_version(const char *text, ParsedVersion *out) {
    memset(out, 0, sizeof *out);
    const char *p = text;
    if (*p == 'v' || *p == 'V') p++;
    while (out->count < 4 && isdigit((unsigned char)*p)) {
        int value = 0;
        while (isdigit((unsigned char)*p)) {
            if (value < 1000000) value = value * 10 + (*p - '0');
            p++;
        }
        out->number[out->count++] = value;
        if (*p != '.') break;
        p++;
    }
    while (*p && *p != '-' && *p != '+') p++;
    if (*p == '-') out->pre = p + 1;
}

int cp_version_cmp(const char *a, const char *b) {
    ParsedVersion left, right;
    parse_version(a, &left);
    parse_version(b, &right);
    int count = left.count > right.count ? left.count : right.count;
    for (int i = 0; i < count; i++) {
        int l = i < left.count ? left.number[i] : 0;
        int r = i < right.count ? right.number[i] : 0;
        if (l != r) return l < r ? -1 : 1;
    }
    if (left.pre && !right.pre) return -1;
    if (!left.pre && right.pre) return 1;
    if (left.pre && right.pre) return strcmp(left.pre, right.pre);
    return 0;
}

static int tag_distance(const char *a, const char *b) {
    size_t na = strlen(a), nb = strlen(b);
    if (nb >= 256) return 1000;
    int prev[256], cur[256];
    for (size_t j = 0; j <= nb; j++) prev[j] = (int)j;
    for (size_t i = 1; i <= na; i++) {
        cur[0] = (int)i;
        for (size_t j = 1; j <= nb; j++) {
            int cost = a[i - 1] == b[j - 1] ? 0 : 1;
            int del = prev[j] + 1;
            int ins = cur[j - 1] + 1;
            int sub = prev[j - 1] + cost;
            int best = del < ins ? del : ins;
            cur[j] = best < sub ? best : sub;
        }
        for (size_t j = 0; j <= nb; j++) prev[j] = cur[j];
    }
    return prev[nb];
}

const char *cp_suggest_tag(const char *requested,
                           const char *const *tags, int count) {
    if (!requested || !*requested || !tags || count <= 0) return NULL;
    size_t req_len = strlen(requested);
    for (int i = 0; i < count; i++) {
        const char *cand = tags[i];
        if (!cand || !*cand || strcmp(cand, requested) == 0) continue;
        if (strncmp(cand, requested, req_len) == 0) return cand;
    }
    const char *best = NULL;
    int best_dist = 3;
    for (int i = 0; i < count; i++) {
        const char *cand = tags[i];
        if (!cand || !*cand || strcmp(cand, requested) == 0) continue;
        int dist = tag_distance(requested, cand);
        if (dist < best_dist) {
            best_dist = dist;
            best = cand;
        }
    }
    return best;
}
