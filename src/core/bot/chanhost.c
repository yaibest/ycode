/* A bot's channels' host (docs/design/bot/channel-interface.md): an instance a channel that is on, its adapter
 * (channel.h, pure) fed inputs and its actions done: HTTP through core/net (the secret put into the URL or body here,
 * the path kept out of the logs), its state, what it keeps (SAVE: bot_channels.saved), its events and the sends'
 * outcomes to the bot's side (botchan.c). Backing off is here, once for every channel: an ERROR starts it again after
 * 1, 2, 4 ... 60 s (and some), BAD_CREDENTIALS waits for new ones. Everything on the loop.
 *
 * The secrets (a Telegram bot's token) are in <data>/bots.json (0600), read and written on the IO lane; never in the
 * database, a command line, a log or a message to a window (CMD_BOT_CHANNEL brings one in; nothing sends one out). */
#include "core/core_internal.h"
#include "core/bot/channel.h"
#include "core/net/net.h"
#include "core/res.h"
#include "core/sched.h"
#include "core/store.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif
#include <yyjson.h>

#define CHANS_MAX 16                /* channels at once (all bots); past it a new one is refused */
#define CH_HTTP_MAX 4               /* an instance's requests at once; past it they wait (CH_WAIT_MAX) */
#define CH_WAIT_MAX 32              /* requests waiting for a place; past it one is refused (counted) */
#define CH_BODY_MAX (1u << 20)      /* an answer's body; past it the request fails */
#define CH_TOTAL_MAX 120000         /* a request's deadline, ms, at most */
#define CH_SAVED_MAX 4096           /* what an adapter keeps, bytes; past it the save is refused */
#define CH_BACKOFF_MAX 60           /* seconds */
#define CH_SECRET_MAX 512
#define CH_REQUESTS_MAX 20          /* access asked for, kept a channel; past it the oldest goes */

typedef struct chan {
    int64_t id, bot;
    const yc_channel_kind *k;
    void *st;                       /* the adapter's; NULL not running */
    char *owner, *members;          /* who may ask: an id, a JSON array of ids */
    bool enabled;
    char *secret;                   /* NULL not read (or none) */
    char *saved;                    /* "key=value" lines */
    int state;                      /* YC_CH_* */
    struct { int64_t aid; uint64_t net; } http[CH_HTTP_MAX];
    struct { int64_t aid; char *method, *url, *body; const char *content_type; int total_ms, idle_ms; } wait[CH_WAIT_MAX];   /* (an answer's
                                       burst: replies, button answers and the next poll at once) */
    int nwait;
    uv_timer_t *backoff;            /* made when first needed; closed with the channel */
    int backoff_s;
    int64_t connected_at;
    unsigned long events, sent, restarts, refused;   /* counted (self tests) */
    char *pend_id, *pend_name;      /* with no owner yet: the first to write privately, for the owner to confirm (memory only) */
    struct { char *id, *name; int64_t at; } req[CH_REQUESTS_MAX];   /* people who asked for access (memory only) */
    int nreq;
    struct chan *next;
} chan;

static chan *chans;
static bool secrets_read;

static const yc_channel_kind *kind_of(const char *id) { return id && !strcmp(id, yc_ch_telegram.id) ? &yc_ch_telegram : NULL; }

static chan *chan_get(int64_t id) { for (chan *c = chans; c; c = c->next) if (c->id == id) return c; return NULL; }

static void feed(chan *c, const yc_ch_input *in);

static void changed(const chan *c) { yc_res_invalidate((yc_rkey){ RK_BOT_CHANNELS, c->bot, 0, NULL }); yc_bot_changed(c->bot); }

static void drop_request(chan *c, const char *id) {
    for (int i = 0; i < c->nreq; i++)
        if (!strcmp(c->req[i].id, id)) {
            free(c->req[i].id); free(c->req[i].name);
            memmove(&c->req[i], &c->req[i + 1], sizeof c->req[0] * (size_t)(c->nreq - i - 1));
            c->nreq--;
            return;
        }
}

/* botchan.c: with no owner yet, the first to write privately (said on the desktop, for the owner to confirm) */
void yc_chan_pairing(int64_t chan_id, const char *id, const char *name) {
    chan *c = chan_get(chan_id);
    if (!c || c->owner || (c->pend_id && !strcmp(c->pend_id, id))) return;
    yc_replace(&c->pend_id, id);
    yc_replace(&c->pend_name, name);
    changed(c);
}

/* botchan.c: someone not let in asked (the newest kept, CH_REQUESTS_MAX at most) */
void yc_chan_request(int64_t chan_id, const char *id, const char *name) {
    chan *c = chan_get(chan_id);
    if (!c) return;
    drop_request(c, id);
    if (c->nreq == CH_REQUESTS_MAX) drop_request(c, c->req[0].id);
    c->req[c->nreq].id = yc_strdup(id);
    c->req[c->nreq].name = yc_strdup(name);
    c->req[c->nreq].at = yc_bot_now();
    c->nreq++;
    changed(c);
}

/* ---- HTTP ---- */
static char *with_secret(const char *s, const char *secret) {   /* YC_CH_SECRET replaced (each) */
    if (!s) return NULL;
    yc_buf b = { 0 };
    size_t sl = strlen(YC_CH_SECRET);
    for (const char *p = s;;) {
        const char *q = strstr(p, YC_CH_SECRET);
        if (!q) { yc_buf_puts(&b, p); break; }
        yc_buf_append(&b, p, (size_t)(q - p));
        yc_buf_puts(&b, secret ? secret : "");
        p = q + sl;
    }
    char *out = b.len ? yc_buf_take(&b) : yc_strdup("");
    yc_buf_free(&b);
    return out;
}

typedef struct { int64_t chan; int64_t aid; } req_ref;

static void start_http(chan *c, int slot, int64_t aid, const char *method, const char *url0, const char *body0, const char *ctype, int total_ms, int idle_ms);

static void next_waiting(chan *c) {   /* a place free: the first that waits goes */
    for (int i = 0; i < CH_HTTP_MAX && c->nwait; i++) {
        if (c->http[i].net) continue;
        start_http(c, i, c->wait[0].aid, c->wait[0].method, c->wait[0].url, c->wait[0].body, c->wait[0].content_type, c->wait[0].total_ms, c->wait[0].idle_ms);
        free(c->wait[0].method); free(c->wait[0].url); free(c->wait[0].body);
        memmove(&c->wait[0], &c->wait[1], sizeof c->wait[0] * (size_t)(c->nwait - 1));
        c->nwait--;
    }
}

static void drop_waiting(chan *c) {
    for (int i = 0; i < c->nwait; i++) { free(c->wait[i].method); free(c->wait[i].url); free(c->wait[i].body); }
    c->nwait = 0;
}

static void http_done(void *u, uint64_t id, const yc_net_result *r) {
    req_ref *rr = u;
    chan *c = chan_get(rr->chan);
    if (c) for (int i = 0; i < CH_HTTP_MAX; i++) if (c->http[i].net == id) c->http[i].net = 0;
    if (c && c->st) next_waiting(c);
    if (c && c->st) {
        yc_ch_input in = { .kind = YC_CHI_HTTP_DONE, .now = yc_bot_now(), .id = rr->aid, .status = r->status,
                           .failed = r->err != YC_NET_OK, .body = r->body, .nbody = r->nbody };
        feed(c, &in);
    }
    free(rr);
}

static void start_http(chan *c, int slot, int64_t aid, const char *method, const char *url0, const char *body0, const char *ctype, int total_ms, int idle_ms) {
    char *url = with_secret(url0, c->secret), *body = with_secret(body0, c->secret);
    yc_http_header h[1];
    int nh = 0;
    if (ctype) h[nh++] = (yc_http_header){ .name = "Content-Type", .value = ctype };
    int total = total_ms > 0 && total_ms < CH_TOTAL_MAX ? total_ms : CH_TOTAL_MAX;
    yc_net_req q = { .method = method, .url = url, .headers = h, .nheaders = nh, .body = body, .nbody = body ? strlen(body) : 0,
                     .owner = (uint64_t)c->id, .total_ms = total, .idle_ms = idle_ms > 0 && idle_ms <= total ? idle_ms : total,
                     .max_body = CH_BODY_MAX, .collect = true, .secret_path = true };
    req_ref *rr = malloc(sizeof *rr);
    if (!rr) abort();
    rr->chan = c->id;
    rr->aid = aid;
    c->http[slot].aid = aid;
    c->http[slot].net = yc_net_start(&q, &(yc_net_cb){ .on_done = http_done }, rr);
    free(url);
    free(body);
}

static void do_http(chan *c, const yc_ch_action *a) {
    int slot = -1;
    for (int i = 0; i < CH_HTTP_MAX && slot < 0; i++) if (!c->http[i].net) slot = i;
    if (slot >= 0) { start_http(c, slot, a->id, a->method, a->url, a->body, a->content_type, a->total_ms, a->idle_ms); return; }
    if (c->nwait == CH_WAIT_MAX) { c->refused++; fprintf(stderr, "ycode bot: channel %lld: too many requests at once: one refused\n", (long long)c->id); return; }
    c->wait[c->nwait].aid = a->id;   /* (its secret put in when it goes, as the others') */
    c->wait[c->nwait].method = yc_strdup(a->method);
    c->wait[c->nwait].url = yc_strdup(a->url);
    c->wait[c->nwait].body = a->body ? yc_strdup(a->body) : NULL;
    c->wait[c->nwait].content_type = a->content_type;
    c->wait[c->nwait].total_ms = a->total_ms;
    c->wait[c->nwait].idle_ms = a->idle_ms;
    c->nwait++;
}

/* ---- the state, backing off ---- */
static void backoff_fire(uv_timer_t *h) {
    chan *c = chan_get((int64_t)(intptr_t)h->data);
    if (!c || !c->st) return;
    c->restarts++;
    yc_ch_input in = { .kind = YC_CHI_START, .now = yc_bot_now(), .saved = c->saved };
    feed(c, &in);
}

static void set_state(chan *c, int st, const char *why) {
    if (st == YC_CH_CONNECTED) { if (c->state != YC_CH_CONNECTED) c->connected_at = yc_bot_now(); }
    if (st == YC_CH_ERROR && c->st) {   /* start again after a while (60 s connected before it: from 1 s again) */
        if (c->connected_at && yc_bot_now() - c->connected_at >= 60) c->backoff_s = 0;
        c->backoff_s = c->backoff_s ? (c->backoff_s * 2 > CH_BACKOFF_MAX ? CH_BACKOFF_MAX : c->backoff_s * 2) : 1;
        if (!c->backoff) {
            c->backoff = malloc(sizeof *c->backoff);
            if (!c->backoff) abort();
            uv_timer_init(&CORE.loop, c->backoff);
            c->backoff->data = (void *)(intptr_t)c->id;
        }
        uint64_t ms = (uint64_t)c->backoff_s * 1000 + (uint64_t)(rand() % 1000);
        uv_timer_start(c->backoff, backoff_fire, ms, 0);
        if (why) fprintf(stderr, "ycode bot: channel %lld: %s (again in %d s)\n", (long long)c->id, why, c->backoff_s);
    }
    if (st == YC_CH_BAD_CREDENTIALS) fprintf(stderr, "ycode bot: channel %lld: its credentials are refused%s%s\n", (long long)c->id, why ? ": " : "", why ? why : "");
    if (st != c->state) { c->state = st; changed(c); }
}

static void save_kv(chan *c, const char *key, const char *value) {   /* key=value, replaced */
    yc_buf b = { 0 };
    size_t kl = strlen(key);
    for (const char *p = c->saved; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (!(len > kl && !strncmp(p, key, kl) && p[kl] == '=')) { yc_buf_append(&b, p, len); yc_buf_puts(&b, "\n"); }
        p += len + (nl ? 1 : 0);
    }
    char *line = yc_printf("%s=%s\n", key, value);
    yc_buf_puts(&b, line);
    free(line);
    if (b.len > CH_SAVED_MAX || strpbrk(key, "=\n") || strchr(value, '\n')) { yc_buf_free(&b); c->refused++; return; }
    free(c->saved);
    c->saved = yc_buf_take(&b);
    yc_buf_free(&b);
    yc_store_chan_saved(c->id, c->saved);
}

static void stop_instance(chan *c) {
    if (!c->st) return;
    yc_ch_input in = { .kind = YC_CHI_STOP, .now = yc_bot_now() };
    yc_ch_out out = { 0 };
    c->k->input(c->st, &in, &out);
    yc_ch_out_free(&out);
    yc_net_cancel_owner((uint64_t)c->id);
    memset(c->http, 0, sizeof c->http);
    drop_waiting(c);
    if (c->backoff) uv_timer_stop(c->backoff);
    c->k->close(c->st);
    c->st = NULL;
}

/* an input to its adapter, its actions done */
static void feed(chan *c, const yc_ch_input *in) {
    yc_ch_out *out = calloc(1, sizeof *out);   /* (64 actions: not on the stack) */
    if (!out) abort();
    c->k->input(c->st, in, out);
    bool bad = out->overflow;
    for (int i = 0; i < out->n && !bad; i++) {
        const yc_ch_action *a = &out->a[i];
        switch (a->kind) {
        case YC_CHA_HTTP: do_http(c, a); break;
        case YC_CHA_EVENT: c->events++; yc_botchan_event(c->id, c->bot, c->k->id, c->owner, c->members, &a->ev); break;
        case YC_CHA_ANSWER: yc_botchan_answer(c->id, a->id, a->choice, a->from_id, c->owner); break;
        case YC_CHA_SENT: if (a->sent == YC_CH_SENT_OK) c->sent++; yc_botchan_sent(a->id, a->sent, a->why); break;
        case YC_CHA_STATE: set_state(c, a->state, a->why); break;
        case YC_CHA_SAVE: if (a->key && a->value) save_kv(c, a->key, a->value); break;
        default: c->refused++; break;   /* (TIMER: not asked for by any channel yet) */
        }
        if (!c->st) break;   /* (stopped by what it did) */
    }
    yc_ch_out_free(out);
    free(out);
    if (bad && c->st) { fprintf(stderr, "ycode bot: channel %lld: its adapter asked for too much: stopped\n", (long long)c->id); stop_instance(c); set_state(c, YC_CH_ERROR, NULL); }
}

static void start_instance(chan *c) {
    if (c->st || !c->enabled || !c->secret || !secrets_read || yc_bot_project(c->bot) <= 0 || !yc_bots_on() || yc_bot_paused(c->bot)) return;
    c->st = c->k->open();
    c->backoff_s = 0;
    yc_ch_input in = { .kind = YC_CHI_START, .now = yc_bot_now(), .saved = c->saved };
    feed(c, &in);
}

/* ---- the secrets file ---- */
typedef struct { char *path, *text; size_t n; bool write; } secrets_job;

static void secrets_work(void *u) {
    secrets_job *j = u;
    if (!j->write) { j->text = yc_read_file(j->path, 1 << 20, &j->n); return; }
    char *tmp = yc_printf("%s.tmp", j->path);
    FILE *f = fopen(tmp, "wb");
    bool ok = f != NULL;
    if (f) {
#ifndef _WIN32
        chmod(tmp, 0600);
#endif
        ok = fwrite(j->text, 1, j->n, f) == j->n;
        ok = fclose(f) == 0 && ok;
    }
    if (!ok || !yc_rename(tmp, j->path)) remove(tmp);
    free(tmp);
}

static void secrets_after(void *u, bool ran) {
    secrets_job *j = u;
    if (!j->write) {
        yyjson_doc *d = ran && j->text ? yyjson_read(j->text, j->n, 0) : NULL;
        yyjson_val *cs = yyjson_obj_get(yyjson_doc_get_root(d), "channels");
        for (chan *c = chans; c; c = c->next) {
            char key[24];
            yc_snprintf(key, sizeof key, "%lld", (long long)c->id);
            const char *s = yyjson_get_str(yyjson_obj_get(cs, key));
            if (s && *s && strlen(s) <= CH_SECRET_MAX && !c->secret) c->secret = yc_strdup(s);
        }
        yyjson_doc_free(d);
        secrets_read = true;
        for (chan *c = chans; c; c = c->next) start_instance(c);
    }
    free(j->path); free(j->text); free(j);
}

static void secrets_job_run(secrets_job *j) {
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = "bots.json" }, secrets_work, secrets_after, j);
}

static void secrets_save(void) {   /* the whole file again (each channel's secret), on the IO lane */
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *cs = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    for (chan *c = chans; c; c = c->next)
        if (c->secret) { char key[24]; yc_snprintf(key, sizeof key, "%lld", (long long)c->id); yyjson_mut_obj_add_strcpy(d, cs, key, c->secret); }
    yyjson_mut_obj_add_val(d, o, "channels", cs);
    secrets_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = yc_printf("%s/bots.json", CORE.data_dir);
    j->text = yyjson_mut_write(d, YYJSON_WRITE_PRETTY, &j->n);
    j->write = true;
    yyjson_mut_doc_free(d);
    secrets_job_run(j);
}

/* ---- the core's ---- */
static void on_row(void *u, int64_t id, int64_t bot, const char *kind, bool enabled, const char *owner, const char *members, const char *saved) {
    (void)u;
    const yc_channel_kind *k = kind_of(kind);
    if (!k) return;
    chan *c = calloc(1, sizeof *c);
    if (!c) abort();
    c->id = id; c->bot = bot; c->k = k; c->enabled = enabled;
    c->owner = yc_strdup(owner); c->members = yc_strdup(members); c->saved = yc_strdup(saved);
    c->next = chans;
    chans = c;
}

void yc_chans_load(void) {
    yc_store_load_chans(on_row, NULL);
    secrets_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = yc_printf("%s/bots.json", CORE.data_dir);
    secrets_job_run(j);
}

static void backoff_closed(uv_handle_t *h) { free(h); }

static void chan_free(chan *c) {
    stop_instance(c);
    if (c->backoff) uv_close((uv_handle_t *)c->backoff, backoff_closed);
    free(c->owner); free(c->members); free(c->secret); free(c->saved); free(c->pend_id); free(c->pend_name);
    for (int i = 0; i < c->nreq; i++) { free(c->req[i].id); free(c->req[i].name); }
    free(c);
}

void yc_chans_shutdown(void) {
    while (chans) { chan *c = chans; chans = c->next; chan_free(c); }
}

/* a bot's home gone, or bots off: its channels stop (kept: back with it) */
void yc_chans_bot_changed(int64_t bot) {
    for (chan *c = chans; c; c = c->next) {
        if (bot && c->bot != bot) continue;
        bool should = c->enabled && yc_bot_project(c->bot) > 0 && yc_bots_on() && !yc_bot_paused(c->bot);
        if (!should) stop_instance(c);
        else start_instance(c);
    }
}

void yc_chans_bot_gone(int64_t bot) {
    for (chan **pp = &chans; *pp;) {
        chan *c = *pp;
        if (c->bot != bot) { pp = &c->next; continue; }
        *pp = c->next;
        yc_store_chan_delete(c->id);
        chan_free(c);
    }
    secrets_save();
}

static bool is_listed(const char *members, const char *id) {
    yyjson_doc *d = members ? yyjson_read(members, strlen(members), 0) : NULL;
    size_t i, n;
    yyjson_val *x;
    bool in = false;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x) if (yyjson_is_str(x) && id && !strcmp(yyjson_get_str(x), id)) in = true;
    yyjson_doc_free(d);
    return in;
}

/* CMD_BOT_CHANNEL: ver the bot; s1 JSON {id (0 new), kind, token (only to set it: never sent back), owner, members [ids],
 * enabled, drop_request (an id), drop_pending}; i1 1 deletes the one of id */
void yc_chan_command(int64_t bot, int op, const char *json) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    int64_t id = yyjson_get_sint(yyjson_obj_get(o, "id"));
    chan *c = id ? chan_get(id) : NULL;
    if (op == 1) {
        for (chan **pp = &chans; c && *pp; pp = &(*pp)->next)
            if (*pp == c) { *pp = c->next; yc_store_chan_delete(c->id); int64_t b = c->bot; chan_free(c); secrets_save(); yc_bot_changed(b); break; }
        yyjson_doc_free(d);
        return;
    }
    const char *kind = yyjson_get_str(yyjson_obj_get(o, "kind")), *token = yyjson_get_str(yyjson_obj_get(o, "token"));
    const char *owner = yyjson_get_str(yyjson_obj_get(o, "owner"));
    const yc_channel_kind *k = c ? c->k : kind_of(kind);
    int n = 0;
    for (chan *x = chans; x; x = x->next) n++;
    if (!k || yc_bot_project(bot) <= 0 || (id && !c) || (!c && n >= CHANS_MAX) || (token && strlen(token) > CH_SECRET_MAX) ||
        (owner && strlen(owner) > YC_CH_NAME_MAX)) {
        yc_toast(YC_T("core-chan-bad"), 2);
        yyjson_doc_free(d);
        return;
    }
    yc_buf mb = { 0 };   /* members: ids, a JSON array (at most 64 of YC_CH_NAME_MAX) */
    yyjson_mut_doc *md = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(md);
    yyjson_mut_doc_set_root(md, arr);
    size_t i, cnt;
    yyjson_val *x;
    int nm = 0;
    yyjson_arr_foreach(yyjson_obj_get(o, "members"), i, cnt, x)
        if (yyjson_is_str(x) && yyjson_get_len(x) && yyjson_get_len(x) <= YC_CH_NAME_MAX && nm++ < 64) yyjson_mut_arr_add_strcpy(md, arr, yyjson_get_str(x));
    char *members = yyjson_mut_write(md, 0, NULL);
    yyjson_mut_doc_free(md);
    yc_buf_free(&mb);
    bool restart = false;
    if (!c) {
        c = calloc(1, sizeof *c);
        if (!c) abort();
        c->k = k;
        c->bot = bot;
        c->enabled = true;
        c->next = chans;
        chans = c;
    }
    const char *dr = yyjson_get_str(yyjson_obj_get(o, "drop_request"));   /* "ignore": an access request let go */
    if (dr) drop_request(c, dr);
    if (yyjson_get_bool(yyjson_obj_get(o, "drop_pending")) || (owner && *owner)) { yc_replace(&c->pend_id, NULL); yc_replace(&c->pend_name, NULL); }
    for (int r = c->nreq - 1; r >= 0; r--) if (is_listed(members, c->req[r].id)) drop_request(c, c->req[r].id);   /* (added: asked no more) */
    yyjson_val *en = yyjson_obj_get(o, "enabled");
    if (yyjson_is_bool(en)) { restart |= c->enabled != yyjson_get_bool(en); c->enabled = yyjson_get_bool(en); }
    yc_replace(&c->owner, owner && *owner ? owner : NULL);
    free(c->members);
    c->members = members;
    if (token && *token && (!c->secret || strcmp(c->secret, token))) { yc_replace(&c->secret, token); restart = true; }
    c->id = yc_store_chan_save(c->id, c->bot, c->k->id, c->enabled, c->owner, c->members);
    if (token && *token) secrets_save();
    if (restart) stop_instance(c);
    yc_chans_bot_changed(c->bot);
    changed(c);
    yyjson_doc_free(d);
}

/* an answer or a question to send (botchan.c's outbox): false when its channel cannot now (not running: tried again later) */
bool yc_chan_send(int64_t chan_id, int64_t id, const char *ref, const char *text, const char *const *options, int noptions) {
    chan *c = chan_get(chan_id);
    if (!c || !c->st || c->state != YC_CH_CONNECTED) return false;
    yc_ch_input in = { .kind = noptions ? YC_CHI_SEND_PROMPT : YC_CHI_SEND_REPLY, .now = yc_bot_now(), .id = id, .ref = ref, .text = text,
                       .options = options, .noptions = noptions };
    feed(c, &in);
    return true;
}

const char *yc_chan_kind(int64_t chan_id) { chan *c = chan_get(chan_id); return c ? c->k->id : NULL; }
const char *yc_chan_owner(int64_t chan_id) { chan *c = chan_get(chan_id); return c ? c->owner : NULL; }

/* self tests: a bot's channel's counts and state ("state events sent restarts refused"), NULL none */
char *yc_chan_test_line(int64_t bot) {
    for (chan *c = chans; c; c = c->next)
        if (c->bot == bot) return yc_printf("%d %lu %lu %lu %lu", c->state, c->events, c->sent, c->restarts, c->refused);
    return NULL;
}

/* RK_BOT_CHANNELS: a bot's channels as its settings show them (never a token: only whether it is set) */
char *yc_res_bot_channels_now(yc_rkey key, size_t *n, char **err) {
    (void)err;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, arr);
    for (chan *c = chans; c; c = c->next) {
        if (c->bot != key.id) continue;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, o, "id", c->id);
        yyjson_mut_obj_add_str(d, o, "kind", c->k->id);
        yyjson_mut_obj_add_int(d, o, "state", c->st ? c->state : -1);   /* -1: not running (off, no token, paused) */
        yyjson_mut_obj_add_bool(d, o, "enabled", c->enabled);
        yyjson_mut_obj_add_bool(d, o, "token", c->secret != NULL);
        if (c->owner) yyjson_mut_obj_add_strcpy(d, o, "owner", c->owner);
        yyjson_doc *md = c->members ? yyjson_read(c->members, strlen(c->members), 0) : NULL;
        yyjson_mut_obj_add_val(d, o, "members", md ? yyjson_val_mut_copy(d, yyjson_doc_get_root(md)) : yyjson_mut_arr(d));
        yyjson_doc_free(md);
        if (c->pend_id) {
            yyjson_mut_val *p = yyjson_mut_obj(d);
            yyjson_mut_obj_add_strcpy(d, p, "id", c->pend_id);
            yyjson_mut_obj_add_strcpy(d, p, "name", c->pend_name ? c->pend_name : "");
            yyjson_mut_obj_add_val(d, o, "pending", p);
        }
        yyjson_mut_val *rq = yyjson_mut_arr(d);
        for (int i = c->nreq - 1; i >= 0; i--) {   /* (newest first) */
            yyjson_mut_val *r = yyjson_mut_arr_add_obj(d, rq);
            yyjson_mut_obj_add_strcpy(d, r, "id", c->req[i].id);
            yyjson_mut_obj_add_strcpy(d, r, "name", c->req[i].name ? c->req[i].name : "");
            yyjson_mut_obj_add_int(d, r, "at", c->req[i].at);
        }
        yyjson_mut_obj_add_val(d, o, "requests", rq);
        yyjson_mut_obj_add_uint(d, o, "events", c->events);
        yyjson_mut_obj_add_uint(d, o, "sent", c->sent);
    }
    char *s = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return s;
}

