/* The Feishu channel (core/bot/ch_feishu.c) and getting its app by scanning (ch_feishu_sign.c): any bytes as a sequence of
 * inputs, each a byte that picks it, two of length and that much body. No crash, no leak, no hang; every action's strings are
 * there, no more than an input may give, and the addresses asked for are the platform's own. */
#include "core/bot/ch_feishu.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void check(const yc_ch_out *o) {
    if (o->n > YC_CH_ACTIONS_MAX) abort();
    for (int i = 0; i < o->n; i++) {
        const yc_ch_action *a = &o->a[i];
        if (a->kind == YC_CHA_HTTP && (!a->url || !a->method || strncmp(a->url, "https://open.feishu.cn/", 23) * strncmp(a->url, "https://accounts.feishu.cn/", 27) *
                                       strncmp(a->url, "https://accounts.larksuite.com/", 31) || strpbrk(a->url, " \r\n") || (a->auth && strpbrk(a->auth, "\r\n")))) abort();
        if (a->kind == YC_CHA_HTTP && a->file && !a->boundary != !a->tail) abort();
        if (a->kind == YC_CHA_EVENT && (a->ev.nfiles > YC_CH_FILES_MAX || (a->ev.nfiles && (!a->ev.file[a->ev.nfiles - 1].name || !a->ev.file[a->ev.nfiles - 1].ref)))) abort();
        if (a->kind == YC_CHA_EVENT && (!a->ev.key || !a->ev.text || !a->ev.ref || !a->ev.from_id || !a->ev.from_name || !a->ev.place || strlen(a->ev.text) > YC_CH_TEXT_MAX)) abort();
        if (a->kind == YC_CHA_WS_OPEN && (!a->url || strncmp(a->url, "wss://", 6))) abort();
        if (a->kind == YC_CHA_WS_SEND && !a->body) abort();
        if (a->kind == YC_CHA_TIMER && (a->id < 0 || a->id >= YC_CH_TIMERS_MAX || a->ms < 0)) abort();
        if (a->kind == YC_CHA_FIELD && (!a->key || !yc_ch_value_ok(a->value))) abort();
        if (a->kind == YC_CHA_SIGN && a->sign == YC_CH_SIGN_SHOW && !a->url) abort();
    }
}

static void feed(bool sign, void *st, yc_ch_input in) {
    static yc_ch_out o;
    (sign ? yc_ch_feishu_signup.input : yc_ch_feishu.input)(st, &in, &o);
    check(&o);
    yc_ch_out_free(&o);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size < 1 || size > (256u << 10)) return 0;
    bool sign = data[0] & 1, on = data[0] & 2;
    void *st = sign ? yc_ch_feishu_signup.open() : yc_ch_feishu.open();
    feed(sign, st, (yc_ch_input){ .kind = YC_CHI_START, .now = 1, .config = "app_id=cli_1\nname=x\n" });
    if (!sign && on) {   /* connected: as far as most of them get */
        static const char *const UP[] = { "{\"code\":0,\"tenant_access_token\":\"t\",\"expire\":7200}", "{\"code\":0,\"bot\":{\"open_id\":\"ou_bot\"}}",
                                          "{\"code\":0,\"data\":{\"URL\":\"wss://x/?service_id=7\"}}" };
        for (int i = 0; i < 3; i++) feed(false, st, (yc_ch_input){ .kind = YC_CHI_HTTP_DONE, .now = 1, .id = i + 1, .status = 200, .body = UP[i], .nbody = strlen(UP[i]) });
        feed(false, st, (yc_ch_input){ .kind = YC_CHI_WS_OPEN, .now = 1 });
    }
    int64_t now = 1;
    size_t at = 1;
    for (int steps = 0; at + 3 <= size && steps < 64; steps++) {
        unsigned k = data[at], n = data[at + 1] | (unsigned)data[at + 2] << 8;
        at += 3;
        if (n > size - at) n = (unsigned)(size - at);
        char *body = malloc(n + 1);
        if (!body) abort();
        memcpy(body, data + at, n);
        body[n] = 0;
        at += n;
        static const char *const OPTS[] = { "Allow", "Deny", "" };
        static const int STATUS[] = { 200, 400, 0, 500 };
        now += k >> 6;
        yc_ch_input in = { .now = now, .id = (k >> 3) & 7, .body = body, .nbody = n, .text = body, .why = body, .ref = (k & 64) ? body : (k & 8) ? "u:ou_1" : "m:om_1", .status = STATUS[k >> 6] };
        switch (k & 7) {
        case 0: in.kind = YC_CHI_WS_MESSAGE; break;
        case 1: in.kind = YC_CHI_HTTP_DONE; break;
        case 2: in.kind = YC_CHI_HTTP_DONE; in.id = (k & 32) ? -in.id : 16 + (int64_t)(body[0] & 63); break;
        case 3: in.kind = YC_CHI_SEND_REPLY; break;
        case 4: in.kind = YC_CHI_SEND_PROMPT; in.options = OPTS; in.noptions = 3; break;
        case 5: in.kind = YC_CHI_TIMER; in.id &= 1; break;
        case 6: {   /* a file either way; and an answer's Markdown: nobody called with it, whatever it says */
            in.kind = (k & 16) ? YC_CHI_FETCH : YC_CHI_SEND_FILE;
            in.ref = (k & 64) ? body : (k & 16) ? "p:om_1:img_1" : "m:om_1";
            in.name = body; in.picture = (k & 32) != 0; in.size = n; in.boundary = "b";
            char *m = yc_feishu_markdown(body);
            for (const char *q = m; (q = strchr(q, '<')); q++) if ((q[1] | 32) == 'a' && (q[2] | 32) == 't') abort();
            free(m);
            break;
        }
        default: in.kind = (k & 8) ? YC_CHI_WS_OPEN : (k & 16) ? YC_CHI_WS_CLOSED : YC_CHI_STOP; break;
        }
        feed(sign, st, in);
        free(body);
    }
    if (sign) yc_ch_feishu_signup.close(st); else yc_ch_feishu.close(st);
    return 0;
}
