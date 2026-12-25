/* What every channel shares (core/bot/channels.c), and the self tests' own (ch_test.c): any bytes as bots.json's value of a
 * channel, as a template to fill, then as a sequence of inputs. The first byte of each piece
 * (split at NUL) picks the input and its status; the rest is its body or text. Never more than YC_CH_ACTIONS_MAX
 * actions an input (overflow is said, not written past); every action's strings are there; no crash, no leak. */
#include "core/bot/channel.h"
#include "base/util.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static void check(const yc_ch_out *o) {
    if (o->n > YC_CH_ACTIONS_MAX) abort();
    for (int i = 0; i < o->n; i++) {
        const yc_ch_action *a = &o->a[i];
        if (a->kind == YC_CHA_HTTP && (!a->url || !a->method || (a->body && strlen(a->body) != a->nbody))) abort();
        if (a->kind == YC_CHA_EVENT && (!a->ev.key || !a->ev.text || !a->ev.ref || !a->ev.from_id || !a->ev.from_name || strlen(a->ev.text) > YC_CH_TEXT_MAX)) abort();
        if (a->kind == YC_CHA_SAVE && (!a->key || !a->value)) abort();
    }
}

static void shared(const uint8_t *data, size_t size) {
    char *v[YC_CH_FIELDS_MAX] = { 0 }, *s = malloc(size + 1);
    if (!s) abort();
    if (size) memcpy(s, data, size);
    s[size] = 0;
    yyjson_doc *d = yyjson_read(s, size, 0);
    yc_ch_secrets_read(&yc_ch_test, yyjson_doc_get_root(d), v);
    yyjson_doc_free(d);
    for (int i = 0; i < 2; i++) if (v[i] && !yc_ch_value_ok(v[i])) abort();
    if (!v[0]) v[0] = yb_strdup("k\"1");
    for (int in = YC_CH_IN_URL; in <= YC_CH_IN_HEADER; in++) {
        char *f = yc_ch_fill(&yc_ch_test, v, s, in);
        if (!f) abort();
        free(f);
    }
    free(yc_ch_config_get(s, "after"));
    char *name = yc_ch_file_name(s);
    if (!*name || strlen(name) > YC_CH_FILENAME_MAX + 1 || strpbrk(name, "/\\\"<>\r\n") || *name == '.' || !yb_utf8_valid(name, strlen(name))) abort();
    free(name);
    for (int i = 0; i < YC_CH_FIELDS_MAX; i++) free(v[i]);
    free(s);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size > (256u << 10)) return 0;
    shared(data, size);
    void *st = yc_ch_test.open();
    yc_ch_out o = { 0 };
    yc_ch_input start = { .kind = YC_CHI_START, .now = 1 };
    yc_ch_test.input(st, &start, &o);
    check(&o);
    yc_ch_out_free(&o);
    const char *p = (const char *)data, *end = p + size;
    int steps = 0;
    while (p < end && steps++ < 64) {
        const char *nul = memchr(p, 0, (size_t)(end - p));
        size_t n = nul ? (size_t)(nul - p) : (size_t)(end - p);
        unsigned char k = n ? (unsigned char)p[0] : 0;
        char *body = malloc(n + 1);
        if (!body) abort();
        if (n > 1) memcpy(body, p + 1, n - 1);
        body[n ? n - 1 : 0] = 0;
        size_t bn = n ? n - 1 : 0;
        static const int statuses[] = { 200, 0, 401, 404, 409, 429, 500, 403 };
        static const char *const opts[] = { "Allow", "Deny", "" };
        yc_ch_input in = { .now = 2 + steps, .id = (k >> 4) & 7 ? ((k >> 4) & 7) : 1 };
        switch (k & 7) {
        case 0: in.kind = YC_CHI_HTTP_DONE; in.status = statuses[(k >> 3) & 7]; in.body = body; in.nbody = bn; in.id = (k & 8) ? 2 : 1; break;
        case 1: in.kind = YC_CHI_HTTP_DONE; in.status = 200; in.body = body; in.nbody = bn; in.id = 16 + (k >> 3); break;
        case 2: in.kind = YC_CHI_SEND_REPLY; in.ref = (k & 8) ? "7:11" : body; in.text = body; break;
        case 3: in.kind = YC_CHI_SEND_PROMPT; in.ref = "-100:5"; in.text = body; in.options = opts; in.noptions = (k >> 3) % 4; break;
        case 4: in.kind = YC_CHI_START; in.saved = body; in.config = body; break;
        case 5: in.kind = YC_CHI_STOP; break;
        case 6: in.kind = YC_CHI_WAKE; break;
        default: in.kind = YC_CHI_TIMER; break;
        }
        yc_ch_test.input(st, &in, &o);
        check(&o);
        yc_ch_out_free(&o);
        free(body);
        p += n + (nul ? 1 : 0);
    }
    yc_ch_test.close(st);
    return 0;
}
