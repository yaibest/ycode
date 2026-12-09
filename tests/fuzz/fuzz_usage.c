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
    if ((data[0] & 0xc0) == 0x40) {   /* Antigravity's rows (protobuf): the bytes as a generation, a step, a conversation's */
        yc_uparse q;
        yc_uparse_init(&q, YC_USRC_AGY);
        int64_t steps[16] = { 0, 1795413384, 0, 1795413390 };
        const unsigned char *b = data + 1;
        yc_uparse_agy(&q, b, size - 1, "c", 1, steps, 16, 1795000000, check, NULL);
        yc_uparse_agy_step(&q, b, size - 1, "c", 1, 0, check, NULL);
        yc_uparse_agy_step_time(b, size - 1);
        yc_uparse_agy_conv_time(b, size - 1);
        return 0;
    }
    if (data[0] & 0x80) {   /* OpenCode's rows: each line a message's data */
        yc_uparse q;
        yc_uparse_init(&q, YC_USRC_OPENCODE);
        const char *t = (const char *)data + 1, *e = t + size - 1;
        while (t < e) {
            const char *nl = memchr(t, '\n', (size_t)(e - t));
            size_t n = nl ? (size_t)(nl - t) : (size_t)(e - t);
            yc_uparse_opencode(&q, "id", "session", t, n, check, NULL);
            t += n + (nl ? 1 : 0);
        }
        return 0;
    }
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
