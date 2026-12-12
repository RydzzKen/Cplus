#ifndef CPLUS_SHA256_H
#define CPLUS_SHA256_H

#include <stddef.h>

/* SHA-256 mandiri (tanpa OpenSSL) untuk verifikasi unduhan `cplus upgrade`. */

typedef struct {
    unsigned int state[8];
    unsigned long long bits;
    unsigned char buffer[64];
    size_t used;
} CPSha256;

void cp_sha256_init(CPSha256 *ctx);
void cp_sha256_update(CPSha256 *ctx, const void *data, size_t len);
void cp_sha256_final(CPSha256 *ctx, unsigned char out[32]);

void cp_sha256_bytes(const void *data, size_t len, unsigned char out[32]);
int cp_sha256_file(const char *path, unsigned char out[32]);
void cp_sha256_hex(const unsigned char digest[32], char out[65]);
int cp_sha256_file_hex(const char *path, char out[65]);

#endif
