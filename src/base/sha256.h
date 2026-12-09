/* SHA-256 and HMAC-SHA256 (FIPS 180-4, RFC 2104), for signing requests (a provider's quota API that wants its own
 * signature: Volcengine's). Not for passwords, not constant time. Pure. */
#ifndef YC_SHA256_H
#define YC_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct { uint32_t h[8]; uint64_t len; unsigned char buf[64]; size_t nbuf; } yc_sha256;

void yc_sha256_init(yc_sha256 *s);
void yc_sha256_add(yc_sha256 *s, const void *data, size_t n);
void yc_sha256_done(yc_sha256 *s, unsigned char out[32]);
void yc_sha256_of(const void *data, size_t n, unsigned char out[32]);
void yc_hmac_sha256(const void *key, size_t keylen, const void *data, size_t n, unsigned char out[32]);
void yc_hex(const unsigned char *b, size_t n, char *out);   /* 2n lower-case digits and a NUL */

#endif
