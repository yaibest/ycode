/* The usage statistics' parsers (core/usage/uparse.c), any bytes: byte 0 picks the format (Claude Code, Codex, omp);
 * the rest is a file, a line at a time. What comes out holds together: counts within the limit and not negative,
 * strings NUL ended, the parser's state saved and loaded back the same. */
#include "core/usage/uparse.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void check(void *u, const yc_urec *r) {
    (void)u;
    const int64_t c[5] = { r->in, r->out, r->cache_read, r->cache_write5, r->cache_write1h };
    for (int i = 0; i < 5; i++) if (c[i] < 0 || c[i] > YC_UPARSE_TOKENS_MAX) abort();
    if (r->ts < 0) abort();
    const char *s[4] = { r->model, r->provider, r->project, r->session };
    for (int i = 0; i < 4; i++) if (s[i] && strlen(s[i]) > (1u << 26)) abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!size) return 0;
    int src = YC_USRC_CLAUDE + data[0] % 3;
    yc_uparse p;
    yc_uparse_init(&p, src);
    const char *s = (const char *)data + 1, *end = s + size - 1;
    while (s < end) {
        const char *nl = memchr(s, '\n', (size_t)(end - s));
        size_t n = nl ? (size_t)(nl - s) : (size_t)(end - s);
        yc_uparse_line(&p, s, n, check, NULL);
        s += n + (nl ? 1 : 0);
    }
    char *saved = yc_uparse_save(&p);
    yc_uparse q;
    if (!yc_uparse_load(&q, src, saved)) abort();
    char *again = yc_uparse_save(&q);
    if (strcmp(saved, again)) abort();
    free(saved);
    free(again);
    yc_uparse_time((const char *)data + 1, size - 1);
    return 0;
}
