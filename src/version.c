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
