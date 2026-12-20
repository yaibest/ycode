/* qsign.h: SigV4 */
#include "core/usage/qsign.h"
#include "base/sha256.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

const yc_sigv4_style YC_SIGV4_AWS = { "AWS4-HMAC-SHA256", "AWS4", "aws4_request" };
const yc_sigv4_style YC_SIGV4_VOLC = { "HMAC-SHA256", "", "request" };

#define SIGV4_HEADERS 16

static int cmp_str(const void *a, const void *b) { return strcmp(*(const char *const *)a, *(const char *const *)b); }

char *yc_sigv4(const yc_sigv4_style *st, const char *method, const char *path, const char *query, const char *const *headers, int n,
               const char *body, size_t body_len, const char *ak, const char *sk, const char *datetime, const char *region, const char *service) {
    if (!st || !method || !ak || !sk || !datetime || strlen(datetime) != 16 || !region || !service || n < 1 || n > SIGV4_HEADERS) return NULL;
    const char *sorted[SIGV4_HEADERS];
    for (int i = 0; i < n; i++) { if (!headers[i] || !strchr(headers[i], ':')) return NULL; sorted[i] = headers[i]; }
    yb_qsort(sorted, (size_t)n, sizeof *sorted, cmp_str);
    unsigned char h[32];
    char body_hex[65], req_hex[65], sig_hex[65];
    yb_sha256_of(body ? body : "", body ? body_len : 0, h);
    yb_hex(h, 32, body_hex);
    yb_buf canon = { 0 }, names = { 0 };
    yb_buf_puts(&canon, method);
    yb_buf_puts(&canon, "\n");
    yb_buf_puts(&canon, path && *path ? path : "/");
    yb_buf_puts(&canon, "\n");
    yb_buf_puts(&canon, query ? query : "");
    yb_buf_puts(&canon, "\n");
    for (int i = 0; i < n; i++) {
        const char *colon = strchr(sorted[i], ':'), *v = colon + 1;
        while (*v == ' ') v++;
        yb_buf_append(&canon, sorted[i], (size_t)(colon - sorted[i]));
        yb_buf_puts(&canon, ":");
        yb_buf_puts(&canon, v);
        yb_buf_puts(&canon, "\n");
        if (i) yb_buf_puts(&names, ";");
        yb_buf_append(&names, sorted[i], (size_t)(colon - sorted[i]));
    }
    yb_buf_puts(&canon, "\n");
    yb_buf_puts(&canon, names.p);
    yb_buf_puts(&canon, "\n");
    yb_buf_puts(&canon, body_hex);
    yb_sha256_of(canon.p, canon.len, h);
    yb_hex(h, 32, req_hex);
    char date[9];
    memcpy(date, datetime, 8);
    date[8] = 0;
    char *scope = yb_printf("%s/%s/%s/%s", date, region, service, st->terminator);
    char *to_sign = yb_printf("%s\n%s\n%s\n%s", st->algorithm, datetime, scope, req_hex);
    char *k0 = yb_printf("%s%s", st->key_prefix, sk);
    unsigned char kd[32], kr[32], ks[32], kk[32], sig[32];
    yb_hmac_sha256(k0, strlen(k0), date, 8, kd);
    yb_hmac_sha256(kd, 32, region, strlen(region), kr);
    yb_hmac_sha256(kr, 32, service, strlen(service), ks);
    yb_hmac_sha256(ks, 32, st->terminator, strlen(st->terminator), kk);
    yb_hmac_sha256(kk, 32, to_sign, strlen(to_sign), sig);
    yb_hex(sig, 32, sig_hex);
    char *auth = yb_printf("%s Credential=%s/%s, SignedHeaders=%s, Signature=%s", st->algorithm, ak, scope, names.p, sig_hex);
    memset(k0, 0, strlen(k0));
    free(k0);
    free(scope);
    free(to_sign);
    yb_buf_free(&canon);
    yb_buf_free(&names);
    return auth;
}
