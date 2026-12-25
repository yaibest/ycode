/* A channel set up by scanning a code (plan 29 BR5; yc_ch_signup in channel.h): one signing up a bot, its state machine fed
 * here, its HTTP and its one timer done, what it shows kept for the window (RK_BOT_CHANNELS' "sign"). When it is done its
 * settings make the channel as the form would (yc_chan_signed); the secret among them is in nothing said here or logged.
 * On the loop. */
#include "core/core_internal.h"
#include "core/bot/channel.h"
#include "core/res.h"
#include "os/net.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define SIGNS_MAX 4                 /* at once; past it one that ended goes, else a new one is refused */
#define SIGN_BODY_MAX (64u << 10)   /* an answer's body */
#define SIGN_OWNER (1ull << 62)     /* its requests' owner: this and its number (the channels': their ids) */

typedef struct {
    int64_t no, bot, chan;          /* no 0: free; chan: the channel set up again, 0 a new one */
    const yc_channel_kind *k;
    void *st;                       /* NULL: ended */
    uv_timer_t *timer;              /* its data: no */
    int state;                      /* -1 starting, YC_CH_SIGN_* */
    char *url, *why, *key[YC_CH_FIELDS_MAX], *value[YC_CH_FIELDS_MAX];
    int nfields;
} signing;

static signing signs[SIGNS_MAX];

static signing *of_no(int64_t no) { for (int i = 0; no && i < SIGNS_MAX; i++) if (signs[i].no == no) return &signs[i]; return NULL; }
static signing *of_bot(int64_t bot) { for (int i = 0; i < SIGNS_MAX; i++) if (signs[i].no && signs[i].bot == bot) return &signs[i]; return NULL; }
static void changed(const signing *s) { yc_res_invalidate((yc_rkey){ RK_BOT_CHANNELS, s->bot, 0, NULL }); }

static void timer_closed(uv_handle_t *h) { free(h); }

static void end(signing *s) {   /* its machine gone; what it showed stays till it is cleared */
    if (!s->st) return;
    yb_net_cancel_owner(SIGN_OWNER + (uint64_t)s->no);
    uv_close((uv_handle_t *)s->timer, timer_closed);
    s->timer = NULL;
    s->k->signup->close(s->st);
    s->st = NULL;
    for (int i = 0; i < s->nfields; i++) { free(s->key[i]); memset(s->value[i], 0, strlen(s->value[i])); free(s->value[i]); }
    s->nfields = 0;
}

static void clear(signing *s) {
    end(s);
    free(s->url);
    free(s->why);
    memset(s, 0, sizeof *s);
}

static void gone(signing *s) { int64_t bot = s->bot; clear(s); yc_res_invalidate((yc_rkey){ RK_BOT_CHANNELS, bot, 0, NULL }); }   /* (said after: what is shown is made then) */

static void feed(signing *s, const yc_ch_input *in);

static void http_done(void *u, uint64_t id, const yb_net_result *r) {
    struct { int64_t no, aid; } *k = u;
    (void)id;
    signing *s = of_no(k->no);
    yc_ch_input in = { .kind = YC_CHI_HTTP_DONE, .now = yc_bot_now(), .id = k->aid, .status = r->status, .failed = r->err != YB_NET_OK, .body = r->body, .nbody = r->nbody };
    free(k);
    if (s && s->st) feed(s, &in);
}

static void timer_fire(uv_timer_t *h) {
    signing *s = of_no((int64_t)(intptr_t)h->data);
    if (s && s->st) feed(s, &(yc_ch_input){ .kind = YC_CHI_TIMER, .now = yc_bot_now() });
}

static void do_http(const signing *s, const yc_ch_action *a) {
    struct { int64_t no, aid; } *k = malloc(sizeof *k);
    if (!k) abort();
    k->no = s->no;
    k->aid = a->id;
    yb_http_header h = { .name = "Content-Type", .value = a->content_type };
    yb_net_start(&(yb_net_req){ .method = a->method, .url = a->url, .headers = &h, .nheaders = a->content_type ? 1 : 0, .body = a->body, .nbody = a->nbody,
                                .owner = SIGN_OWNER + (uint64_t)s->no, .total_ms = 30000, .idle_ms = 30000, .max_body = SIGN_BODY_MAX, .collect = true, .no_redirect = true },
                 &(yb_net_cb){ .on_done = http_done }, k);
}

static void feed(signing *s, const yc_ch_input *in) {
    yc_ch_out *out = calloc(1, sizeof *out);
    if (!out) abort();
    s->k->signup->input(s->st, in, out);
    for (int i = 0; i < out->n && s->st; i++) {
        yc_ch_action *a = &out->a[i];
        switch (a->kind) {
        case YC_CHA_HTTP: do_http(s, a); break;
        case YC_CHA_TIMER: uv_timer_start(s->timer, timer_fire, a->ms > 0 ? (uint64_t)a->ms : 0, 0); break;
        case YC_CHA_FIELD:
            if (s->nfields < YC_CH_FIELDS_MAX && a->key && a->value) { s->key[s->nfields] = yb_strdup(a->key); s->value[s->nfields++] = yb_strdup(a->value); }
            break;
        case YC_CHA_SIGN:
            s->state = a->sign;
            yb_replace(&s->url, a->url);
            yb_replace(&s->why, a->why);
            changed(s);
            if (a->sign == YC_CH_SIGN_SHOW) break;
            if (a->sign == YC_CH_SIGN_DONE) {
                yc_chan_signed(s->bot, s->chan, s->k->id, (const char *const *)s->key, (const char *const *)s->value, s->nfields, a->from_id);
                gone(s);
            } else {
                fprintf(stderr, "ycode bot: signing up at %s did not go through (%d)%s%s\n", s->k->name, a->sign, a->why ? ": " : "", a->why ? a->why : "");
                end(s);
            }
            break;
        default: break;
        }
    }
    yc_ch_out_free(out);
    free(out);
}

/* CMD_BOT_CHANNEL's i1 2 (s1 {kind, id: the channel set up again, 0 a new one}: started, again if one was going) and 3 (let go) */
void yc_chansign_command(int64_t bot, bool start, const char *json) {
    static int64_t next;
    signing *s = of_bot(bot);
    if (s && !start) gone(s);
    else if (s) { clear(s); s = NULL; }   /* (said with the new one's beginning: not as if it were done) */
    if (!start) return;
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const yc_channel_kind *k = yc_ch_kind(yyjson_get_str(yyjson_obj_get(o, "kind")));
    for (int i = 0; i < SIGNS_MAX && !s; i++) if (!signs[i].no) s = &signs[i];
    for (int i = 0; i < SIGNS_MAX && !s; i++) if (!signs[i].st) { s = &signs[i]; gone(s); }
    if (!s || !k || !k->signup || yc_bot_project(bot) <= 0) { yc_toast(YC_T("core-chan-bad"), 2); yyjson_doc_free(d); yc_res_invalidate((yc_rkey){ RK_BOT_CHANNELS, bot, 0, NULL }); return; }
    s->no = ++next;
    s->bot = bot;
    s->chan = yyjson_get_sint(yyjson_obj_get(o, "id"));
    s->k = k;
    s->state = -1;
    s->st = k->signup->open();
    s->timer = malloc(sizeof *s->timer);
    if (!s->timer) abort();
    uv_timer_init(&CORE.loop, s->timer);
    s->timer->data = (void *)(intptr_t)s->no;
    yyjson_doc_free(d);
    changed(s);
    char *config = yc_bot_name(bot) && !strpbrk(yc_bot_name(bot), "\r\n") ? yb_printf("name=%s\n", yc_bot_name(bot)) : NULL;
    feed(s, &(yc_ch_input){ .kind = YC_CHI_START, .now = yc_bot_now(), .config = config });
    free(config);
}

void yc_chansign_bot_gone(int64_t bot) { signing *s = of_bot(bot); if (s) clear(s); }
void yc_chansign_shutdown(void) { for (int i = 0; i < SIGNS_MAX; i++) if (signs[i].no) clear(&signs[i]); }

/* into RK_BOT_CHANNELS: "sign" {kind, id, state: starting show refused expired failed, url, why} */
void yc_chansign_put(int64_t bot, struct yyjson_mut_doc *d, struct yyjson_mut_val *root) {
    static const char *const STATES[] = { "show", "done", "refused", "expired", "failed" };
    const signing *s = of_bot(bot);
    if (!s) return;
    yyjson_mut_val *o = yyjson_mut_obj_add_obj(d, root, "sign");
    yyjson_mut_obj_add_str(d, o, "kind", s->k->id);
    yyjson_mut_obj_add_sint(d, o, "id", s->chan);
    yyjson_mut_obj_add_str(d, o, "state", s->state < 0 ? "starting" : STATES[s->state]);
    if (s->url) yyjson_mut_obj_add_strcpy(d, o, "url", s->url);
    if (s->why) yyjson_mut_obj_add_strcpy(d, o, "why", s->why);
}
