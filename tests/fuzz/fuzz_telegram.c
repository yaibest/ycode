/* The Telegram channel (core/bot/ch_telegram.c): any bytes as a sequence of inputs. The first byte of each piece
 * (split at NUL) picks the input and its status; the rest is its body or text. Never more than YC_CH_ACTIONS_MAX
 * actions an input (overflow is said, not written past); every action's strings are there; no crash, no leak. */
#include "core/bot/channel.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void check(const yc_ch_out *o) {
    if (o->n > YC_CH_ACTIONS_MAX) abort();
    for (int i = 0; i < o->n; i++) {
        const yc_ch_action *a = &o->a[i];
        if (a->kind == YC_CHA_HTTP && (!a->url || !a->method || (a->body && strlen(a->body) != a->nbody) || (a->file && !a->boundary != !a->tail))) abort();
        if (a->kind == YC_CHA_EVENT && (a->ev.nfiles > YC_CH_FILES_MAX || (a->ev.nfiles && (!a->ev.file[a->ev.nfiles - 1].name || !a->ev.file[a->ev.nfiles - 1].ref)))) abort();
        if (a->kind == YC_CHA_EVENT && (!a->ev.key || !a->ev.text || !a->ev.ref || !a->ev.from_id || !a->ev.from_name || strlen(a->ev.text) > YC_CH_TEXT_MAX)) abort();
        if (a->kind == YC_CHA_SAVE && (!a->key || !a->value)) abort();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size > (256u << 10)) return 0;
    void *st = yc_ch_telegram.open();
    yc_ch_out o = { 0 };
    yc_ch_input start = { .kind = YC_CHI_START, .now = 1 };
    yc_ch_telegram.input(st, &start, &o);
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
        case 4: in.kind = YC_CHI_START; in.saved = body; break;
        case 5: in.kind = YC_CHI_STOP; break;
        case 6: in.kind = (k & 8) ? YC_CHI_FETCH : YC_CHI_SEND_FILE; in.ref = (k & 16) ? "7:11" : body; in.name = body; in.picture = (k & 32) != 0; in.size = bn; in.boundary = "b"; break;
        case 7: in.kind = YC_CHI_HTTP_DONE; in.status = statuses[(k >> 3) & 1]; in.body = body; in.nbody = bn; in.id = -(int64_t)((k >> 4) + 1); break;
        default: in.kind = YC_CHI_TIMER; break;
        }
        yc_ch_telegram.input(st, &in, &o);
        check(&o);
        yc_ch_out_free(&o);
        free(body);
        p += n + (nul ? 1 : 0);
    }
    yc_ch_telegram.close(st);
    return 0;
}
