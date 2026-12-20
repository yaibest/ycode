/* SHA-256 and HMAC-SHA256 (FIPS 180-4, RFC 2104), for signing requests (a provider's quota API that wants its own
 * signature: Volcengine's). Not for passwords, not constant time. Pure. */
#ifndef YB_SHA256_H
#define YB_SHA256_H

#include <stddef.h>
#include <stdint.h>

typedef struct { uint32_t h[8]; uint64_t len; unsigned char buf[64]; size_t nbuf; } yb_sha256;

void yb_sha256_init(yb_sha256 *s);
void yb_sha256_add(yb_sha256 *s, const void *data, size_t n);
void yb_sha256_done(yb_sha256 *s, unsigned char out[32]);
void yb_sha256_of(const void *data, size_t n, unsigned char out[32]);
void yb_hmac_sha256(const void *key, size_t keylen, const void *data, size_t n, unsigned char out[32]);
void yb_hex(const unsigned char *b, size_t n, char *out);   /* 2n lower-case digits and a NUL */

#endif
