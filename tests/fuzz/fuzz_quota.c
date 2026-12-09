/* Quota and balance answers (core/usage/qparse.c), any bytes: byte 0 picks the kind and the HTTP status, the rest is
 * the answer (a mapping's kind: up to the first NUL is the mapping, then the answer; billing's: its two answers). What
 * comes out is one JSON of the shape, or nothing; the URLs stay on the base's host. The same bytes as a CLI's own answer
 * (Claude's get_usage, Codex's rateLimits/read, agy's /usage, omp's usage --json: byte 0 picks). */
#include "core/usage/qparse.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!size) return 0;
    int kind = 1 + data[0] % (YC_Q_CUSTOM);
    int http = data[0] & 0x80 ? 401 : 200;
    const char *s = (const char *)data + 1;
    size_t n = size - 1;
    char *a = malloc(n + 1);
    if (!a) return 0;
    memcpy(a, s, n);
    a[n] = 0;
    const char *body = a, *second = NULL, *mapping = NULL;
    size_t bn = n, sn = 0;
    const char *nul = memchr(a, 0, n);
    if (nul && (kind == YC_Q_CUSTOM || kind == YC_Q_BILLING || kind == YC_Q_MOONSHOT)) {
        if (kind == YC_Q_BILLING) { second = nul + 1; sn = n - (size_t)(nul + 1 - a); bn = (size_t)(nul - a); }
        else { mapping = a; body = nul + 1; bn = n - (size_t)(nul + 1 - a); }
    }
    char *why = NULL;
    char *out = yc_quota_parse(kind, body, bn, second, sn, http, mapping, &why);
    if (out) {
        yyjson_doc *d = yyjson_read(out, strlen(out), 0);
        if (!d || !yyjson_is_arr(yyjson_obj_get(yyjson_doc_get_root(d), "windows"))) abort();
        yyjson_doc_free(d);
    }
    free(out);
    free(why);
    char *u = yc_quota_url(YC_Q_CUSTOM, "https://host.example/v1", a, 0);
    if (u && strncmp(u, "https://host.example/", 21)) abort();
    free(u);
    yc_quota_kind_of(a);
    free(yc_quota_from_limits(a));
    char *why2 = NULL;
    char *cli = yc_quota_from_cli(YC_QCLI_CLAUDE + data[0] % 4, a, n, &why2);   /* a CLI's own answer (step 4) */
    if (cli) {
        yyjson_doc *d = yyjson_read(cli, strlen(cli), 0);
        if (!d) abort();
        yyjson_doc_free(d);
    }
    free(cli);
    free(why2);
    free(a);
    return 0;
}
