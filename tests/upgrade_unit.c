#include "sha256.h"
#include "version.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void check(int condition, const char *name) {
    if (condition) {
        printf("  ok    %s\n", name);
    } else {
        failures++;
        printf("  FAIL  %s\n", name);
    }
}

static void check_sha(const char *input, const char *expected, const char *name) {
    unsigned char digest[32];
    char hex[65];
    cp_sha256_bytes(input, strlen(input), digest);
    cp_sha256_hex(digest, hex);
    check(strcmp(hex, expected) == 0, name);
}

int main(void) {
    printf("== unit: sha256 / versi\n");
    check_sha("", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
              "sha256 kosong");
    check_sha("abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
              "sha256 abc");
    check_sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
              "sha256 blok ganda");

    check(cp_version_cmp("0.9", "0.10") < 0, "versi 0.9 < 0.10");
    check(cp_version_cmp("v1.2.3", "1.2.3") == 0, "prefix v diabaikan");
    check(cp_version_cmp("1.2.3", "1.2.3-rc1") > 0, "rilis > pre-release");
    check(cp_version_cmp("1.0", "1.0.0") == 0, "segmen versi hilang = 0");

    const char *tags[] = { "v1.7.2", "v1.7.1", "v1.7.0", "v1.6.0", "v1.0" };
    const char *s = cp_suggest_tag("v1", tags, 5);
    check(s && strcmp(s, "v1.7.2") == 0, "saran tag: prefix pilih terbaru");
    s = cp_suggest_tag("v1.7.3", tags, 5);
    check(s && strcmp(s, "v1.7.2") == 0, "saran tag: typo Levenshtein");
    s = cp_suggest_tag("v1.7", tags, 5);
    check(s && strcmp(s, "v1.7.2") == 0, "saran tag: prefix minor pilih terbaru");
    check(cp_suggest_tag("v9.9.9", tags, 5) == NULL,
          "saran tag: tanpa kandidat dekat");

    if (failures) {
        printf("unit: %d gagal\n", failures);
        return 1;
    }
    printf("unit: lulus\n");
    return 0;
}
