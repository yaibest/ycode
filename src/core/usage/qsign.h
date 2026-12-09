/* A request signed the SigV4 way (docs/design/product/usage.md Q8: Volcengine's quota API wants an AK/SK signature, not
 * the inference key): the canonical request, the string to sign, the derived key, the Authorization header. Volcengine's
 * is AWS's with other names (no "AWS4" before the key, "request" as the scope's end, "HMAC-SHA256", "X-Date"); AWS's
 * own example checks the chain (tests/unit/test_quota.c). Pure. */
#ifndef YC_QSIGN_H
#define YC_QSIGN_H

#include <stddef.h>

typedef struct {
    const char *algorithm;    /* "AWS4-HMAC-SHA256", "HMAC-SHA256" */
    const char *key_prefix;   /* "AWS4", "" */
    const char *terminator;   /* "aws4_request", "request" */
} yc_sigv4_style;
extern const yc_sigv4_style YC_SIGV4_AWS, YC_SIGV4_VOLC;

/* The Authorization header's value (malloc'd). query: already canonical (sorted, encoded); headers: n "name:value" with
 * lower-case names, the date's among them, in any order (sorted here); datetime "YYYYMMDDTHHMMSSZ"; NULL on nonsense. */
char *yc_sigv4(const yc_sigv4_style *st, const char *method, const char *path, const char *query, const char *const *headers, int n,
               const char *body, size_t body_len, const char *ak, const char *sk, const char *datetime, const char *region, const char *service);

#endif
