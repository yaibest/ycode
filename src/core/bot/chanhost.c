/* A bot's channels' host (docs/design/bot/channel-interface.md): an instance a channel that is on, its adapter
 * (channel.h, pure) fed inputs and its actions done: HTTP through core/net (the secret put into the URL or body here,
 * the path kept out of the logs), its state, what it keeps (SAVE: bot_channels.saved), its events and the sends'
 * outcomes to the bot's side (botchan.c). Backing off is here, once for every channel: an ERROR starts it again after
 * 1, 2, 4 ... 60 s (and some), BAD_CREDENTIALS waits for new ones. Everything on the loop.
 *
 * What a channel wants set are its kind's fields (channel.h). The secrets among them (a Telegram bot's token) are in
 * <data>/bots.json (0600), by name, read and written on the IO lane; never in the database, a command line, a log or a
 * message to a window (CMD_BOT_CHANNEL brings one in; nothing sends one out). The others are in the database. */
#include "core/core_internal.h"
#include "core/bot/channel.h"
#include "os/net.h"
#include "core/res.h"
#include "core/lanes.h"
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
#define CH_REQUESTS_MAX 20          /* access asked for, kept a channel; past it the oldest goes */

typedef struct chan {
    int64_t id, bot;
    const yc_channel_kind *k;
    void *st;                       /* the adapter's; NULL not running */
    char *owner, *members;          /* who may ask: an id, a JSON array of ids */
    char *owner_addr;               /* where to write to its owner (their private chat), NULL not known yet: nothing is sent there */
    bool enabled;
    bool owner_low;                 /* BT3: what the owner says there runs a tier lower too (off: as at the window) */
    char *val[YC_CH_FIELDS_MAX];    /* its settings, as k->fields; NULL not set (a secret: or not read yet) */
    char *saved;                    /* "key=value" lines */
    int state;                      /* YC_CH_* */
    struct { int64_t aid; uint64_t net; } http[CH_HTTP_MAX];
    struct { int64_t aid; char *method, *url, *body, *auth; bool body_secret; const char *content_type; int total_ms, idle_ms; } wait[CH_WAIT_MAX];   /* (an answer's
                                       burst: replies, button answers and the next poll at once) */
    int nwait;
    uv_timer_t *backoff;            /* made when first needed; closed with the channel */
    int backoff_s;
    int64_t connected_at;
    unsigned long events, sent, restarts, refused;   /* counted (self tests) */
    char *pend_id, *pend_name, *pend_addr;      /* with no owner yet: the first to write privately, for the owner to confirm (memory only) */
    struct { char *id, *name; int64_t at; } req[CH_REQUESTS_MAX];   /* people who asked for access (memory only) */
    int nreq;
    struct chan *next;
} chan;

static chan *chans;
static bool secrets_read, save_wanted;   /* save_wanted: asked for before bots.json was read (written after: else what is in it is lost) */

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
void yc_chan_pairing(int64_t chan_id, const char *id, const char *name, const char *addr) {
    chan *c = chan_get(chan_id);
    if (!c || c->owner || (c->pend_id && !strcmp(c->pend_id, id))) return;
    yb_replace(&c->pend_id, id);
    yb_replace(&c->pend_name, name);
    yb_replace(&c->pend_addr, addr);
    changed(c);
}

static void save_row(chan *c) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    for (int i = 0; i < c->k->nfields; i++)
        if (c->k->fields[i].kind != YC_CHF_SECRET && c->val[i]) yyjson_mut_obj_add_strcpy(d, o, c->k->fields[i].key, c->val[i]);
    char *config = yyjson_mut_obj_size(o) ? yyjson_mut_write(d, 0, NULL) : NULL;
    yyjson_mut_doc_free(d);
    c->id = yc_store_chan_save(&(yc_chan_row){ .id = c->id, .bot = c->bot, .kind = c->k->id, .enabled = c->enabled, .owner = c->owner, .owner_addr = c->owner_addr,
                                               .members = c->members, .owner_low = c->owner_low, .config = config });
    free(config);
}

/* botchan.c: its owner wrote, or pressed a button: where to write to them from now on */
void yc_chan_owner_at(int64_t chan_id, const char *addr) {
    chan *c = chan_get(chan_id);
    if (!c || !c->owner || !addr || !*addr || (c->owner_addr && !strcmp(c->owner_addr, addr))) return;
    yb_replace(&c->owner_addr, addr);
    save_row(c);
}

/* botchan.c: someone not let in asked (the newest kept, CH_REQUESTS_MAX at most) */
void yc_chan_request(int64_t chan_id, const char *id, const char *name) {
    chan *c = chan_get(chan_id);
    if (!c) return;
    drop_request(c, id);
    if (c->nreq == CH_REQUESTS_MAX) drop_request(c, c->req[0].id);
    c->req[c->nreq].id = yb_strdup(id);
    c->req[c->nreq].name = yb_strdup(name);
    c->req[c->nreq].at = yc_bot_now();
    c->nreq++;
    changed(c);
}

/* ---- HTTP ---- */
typedef struct { int64_t chan; int64_t aid; } req_ref;

static void start_http(chan *c, int slot, const yc_ch_action *a);

static void next_waiting(chan *c) {   /* a place free: the first that waits goes */
    for (int i = 0; i < CH_HTTP_MAX && c->nwait; i++) {
        if (c->http[i].net) continue;
        start_http(c, i, &(yc_ch_action){ .id = c->wait[0].aid, .method = c->wait[0].method, .url = c->wait[0].url, .body = c->wait[0].body, .auth = c->wait[0].auth,
                                          .body_secret = c->wait[0].body_secret, .content_type = c->wait[0].content_type, .total_ms = c->wait[0].total_ms, .idle_ms = c->wait[0].idle_ms });
        free(c->wait[0].method); free(c->wait[0].url); free(c->wait[0].body); free(c->wait[0].auth);
        memmove(&c->wait[0], &c->wait[1], sizeof c->wait[0] * (size_t)(c->nwait - 1));
        c->nwait--;
    }
}

static void drop_waiting(chan *c) {
    for (int i = 0; i < c->nwait; i++) { free(c->wait[i].method); free(c->wait[i].url); free(c->wait[i].body); free(c->wait[i].auth); }
    c->nwait = 0;
}

static void http_done(void *u, uint64_t id, const yb_net_result *r) {
    req_ref *rr = u;
    chan *c = chan_get(rr->chan);
    if (c) for (int i = 0; i < CH_HTTP_MAX; i++) if (c->http[i].net == id) c->http[i].net = 0;
    if (c && c->st) next_waiting(c);
    if (c && c->st) {
        yc_ch_input in = { .kind = YC_CHI_HTTP_DONE, .now = yc_bot_now(), .id = rr->aid, .status = r->status,
                           .failed = r->err != YB_NET_OK, .body = r->body, .nbody = r->nbody };
        feed(c, &in);
    }
    free(rr);
}

static void start_http(chan *c, int slot, const yc_ch_action *a) {   /* (the secrets put in here: nowhere before) */
    char *url = yc_ch_fill(c->k, c->val, a->url, YC_CH_IN_URL), *auth = yc_ch_fill(c->k, c->val, a->auth, YC_CH_IN_HEADER);
    char *body = a->body_secret ? yc_ch_fill(c->k, c->val, a->body, YC_CH_IN_JSON) : yb_strdup(a->body);
    yb_http_header h[2];
    int nh = 0;
    if (a->content_type) h[nh++] = (yb_http_header){ .name = "Content-Type", .value = a->content_type };
    if (auth) h[nh++] = (yb_http_header){ .name = "Authorization", .value = auth };
    int total = a->total_ms > 0 && a->total_ms < CH_TOTAL_MAX ? a->total_ms : CH_TOTAL_MAX;
    yb_net_req q = { .method = a->method, .url = url, .headers = h, .nheaders = nh, .body = body, .nbody = body ? strlen(body) : 0,
                     .owner = (uint64_t)c->id, .total_ms = total, .idle_ms = a->idle_ms > 0 && a->idle_ms <= total ? a->idle_ms : total,
                     .max_body = CH_BODY_MAX, .collect = true, .secret_path = true };
    req_ref *rr = malloc(sizeof *rr);
    if (!rr) abort();
    rr->chan = c->id;
    rr->aid = a->id;
    c->http[slot].aid = a->id;
    c->http[slot].net = yb_net_start(&q, &(yb_net_cb){ .on_done = http_done }, rr);
    free(url);
    free(auth);
    free(body);
}

static void do_http(chan *c, const yc_ch_action *a) {
    int slot = -1;
    for (int i = 0; i < CH_HTTP_MAX && slot < 0; i++) if (!c->http[i].net) slot = i;
    if (slot >= 0) { start_http(c, slot, a); return; }
    if (c->nwait == CH_WAIT_MAX) { c->refused++; fprintf(stderr, "ycode bot: channel %lld: too many requests at once: one refused\n", (long long)c->id); return; }
    c->wait[c->nwait].aid = a->id;   /* (its secret put in when it goes, as the others') */
    c->wait[c->nwait].method = yb_strdup(a->method);
    c->wait[c->nwait].url = yb_strdup(a->url);
    c->wait[c->nwait].body = a->body ? yb_strdup(a->body) : NULL;
    c->wait[c->nwait].auth = a->auth ? yb_strdup(a->auth) : NULL;
    c->wait[c->nwait].body_secret = a->body_secret;
    c->wait[c->nwait].content_type = a->content_type;
    c->wait[c->nwait].total_ms = a->total_ms;
    c->wait[c->nwait].idle_ms = a->idle_ms;
    c->nwait++;
}

/* ---- the state, backing off ---- */
static void start_input(chan *c) {
    char *config = yc_ch_config(c->k, c->val);
    yc_ch_input in = { .kind = YC_CHI_START, .now = yc_bot_now(), .saved = c->saved, .config = config };
    feed(c, &in);
    free(config);
}

static void backoff_fire(uv_timer_t *h) {
    chan *c = chan_get((int64_t)(intptr_t)h->data);
    if (!c || !c->st) return;
    c->restarts++;
    start_input(c);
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
    yb_buf b = { 0 };
    size_t kl = strlen(key);
    for (const char *p = c->saved; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (!(len > kl && !strncmp(p, key, kl) && p[kl] == '=')) { yb_buf_append(&b, p, len); yb_buf_puts(&b, "\n"); }
        p += len + (nl ? 1 : 0);
    }
    char *line = yb_printf("%s=%s\n", key, value);
    yb_buf_puts(&b, line);
    free(line);
    if (b.len > CH_SAVED_MAX || strpbrk(key, "=\n") || strchr(value, '\n')) { yb_buf_free(&b); c->refused++; return; }
    free(c->saved);
    c->saved = yb_buf_take(&b);
    yb_buf_free(&b);
    yc_store_chan_saved(c->id, c->saved);
}

static void stop_instance(chan *c) {
    if (!c->st) return;
    yc_ch_input in = { .kind = YC_CHI_STOP, .now = yc_bot_now() };
    yc_ch_out out = { 0 };
    c->k->input(c->st, &in, &out);
    yc_ch_out_free(&out);
    yb_net_cancel_owner((uint64_t)c->id);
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
        case YC_CHA_ANSWER: yc_botchan_answer(c->id, a->id, a->choice, a->from_id, a->reply_to, c->owner); break;
        case YC_CHA_SENT: if (a->sent == YC_CH_SENT_OK) c->sent++; yc_botchan_sent(c->id, a->id, a->sent, a->why, a->msg); break;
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
    if (c->st || !c->enabled || !secrets_read || !yc_ch_complete(c->k, c->val) || yc_bot_project(c->bot) <= 0 || !yc_bots_on() || yc_bot_paused(c->bot)) return;
    c->st = c->k->open();
    c->backoff_s = 0;
    start_input(c);
}

/* ---- the secrets file ---- */
typedef struct { char *path, *text; size_t n; bool write; } secrets_job;

static void secrets_work(void *u) {
    secrets_job *j = u;
    if (!j->write) { j->text = yb_fs_read(j->path, 1 << 20, &j->n); return; }
    yb_fs_write_atomic(j->path, j->text, j->n, YB_FS_FILE_PRIVATE, NULL);   /* secrets: only its owner, from the start */
}

static void secrets_save(void);

static void secrets_after(void *u, bool ran) {
    secrets_job *j = u;
    if (!j->write) {
        yyjson_doc *d = ran && j->text ? yyjson_read(j->text, j->n, 0) : NULL;
        yyjson_val *cs = yyjson_obj_get(yyjson_doc_get_root(d), "channels");
        for (chan *c = chans; c; c = c->next) {
            char key[24];
            yb_snprintf(key, sizeof key, "%lld", (long long)c->id);
            yc_ch_secrets_read(c->k, yyjson_obj_get(cs, key), c->val);
        }
        yyjson_doc_free(d);
        secrets_read = true;
        if (save_wanted) secrets_save();
        for (chan *c = chans; c; c = c->next) start_instance(c);
    }
    free(j->path); free(j->text); free(j);
}

static void secrets_job_run(secrets_job *j) {
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = "bots.json" }, secrets_work, secrets_after, j);
}

static void secrets_save(void) {   /* the whole file again (each channel's secrets, by name), on the IO lane */
    save_wanted = !secrets_read;
    if (save_wanted) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *cs = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    for (chan *c = chans; c; c = c->next) {
        char key[24];
        yb_snprintf(key, sizeof key, "%lld", (long long)c->id);
        yyjson_mut_val *mine = yyjson_mut_obj(d);
        for (int i = 0; i < c->k->nfields; i++)
            if (c->k->fields[i].kind == YC_CHF_SECRET && c->val[i]) yyjson_mut_obj_add_strcpy(d, mine, c->k->fields[i].key, c->val[i]);
        if (yyjson_mut_obj_size(mine)) yyjson_mut_obj_add(cs, yyjson_mut_strcpy(d, key), mine);
    }
    yyjson_mut_obj_add_val(d, o, "channels", cs);
    secrets_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = yb_printf("%s/bots.json", CORE.data_dir);
    j->text = yyjson_mut_write(d, YYJSON_WRITE_PRETTY, &j->n);
    j->write = true;
    yyjson_mut_doc_free(d);
    secrets_job_run(j);
}

/* ---- the core's ---- */
static void on_row(void *u, const yc_chan_row *r) {
    (void)u;
    const yc_channel_kind *k = yc_ch_kind(r->kind);
    if (!k) return;
    chan *c = calloc(1, sizeof *c);
    if (!c) abort();
    c->id = r->id; c->bot = r->bot; c->k = k; c->enabled = r->enabled;
    c->owner = yb_strdup(r->owner); c->members = yb_strdup(r->members); c->saved = yb_strdup(r->saved); c->owner_low = r->owner_low; c->owner_addr = yb_strdup(r->owner_addr);
    yyjson_doc *d = r->config ? yyjson_read(r->config, strlen(r->config), 0) : NULL;
    for (int i = 0; i < k->nfields; i++)
        if (k->fields[i].kind != YC_CHF_SECRET) c->val[i] = yb_strdup(yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), k->fields[i].key)));
    yyjson_doc_free(d);
    c->next = chans;
    chans = c;
}

void yc_chans_load(void) {
    yc_store_outbox_tidy(yc_bot_now());   /* (the answers given up long ago) */
    yc_store_load_chans(on_row, NULL);
    secrets_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = yb_printf("%s/bots.json", CORE.data_dir);
    secrets_job_run(j);
}

static void backoff_closed(uv_handle_t *h) { free(h); }

static void chan_free(chan *c) {
    stop_instance(c);
    if (c->backoff) uv_close((uv_handle_t *)c->backoff, backoff_closed);
    free(c->owner); free(c->owner_addr); free(c->members); free(c->saved); free(c->pend_id); free(c->pend_name); free(c->pend_addr);
    for (int i = 0; i < YC_CH_FIELDS_MAX; i++) free(c->val[i]);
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

static bool fields_ok(const yc_channel_kind *k, yyjson_val *f) {   /* only its own, each a value it can take */
    size_t i, n;
    yyjson_val *key, *v;
    if (yyjson_is_obj(f)) yyjson_obj_foreach(f, i, n, key, v) {
        int at = yc_ch_field_at(k, yyjson_get_str(key));
        if (at < 0) return false;
        if (k->fields[at].kind == YC_CHF_SWITCH ? !yyjson_is_bool(v) : !(yyjson_is_str(v) && strlen(yyjson_get_str(v)) == yyjson_get_len(v) && yc_ch_value_ok(yyjson_get_str(v)))) return false;
    }
    return true;
}

/* what is given put in (a secret left empty: as it was); *secret set when one of those changed. True: something did */
static bool fields_put(chan *c, yyjson_val *f, bool *secret) {
    bool any = false;
    for (int i = 0; i < c->k->nfields; i++) {
        const yc_ch_field *d = &c->k->fields[i];
        yyjson_val *v = yyjson_obj_get(f, d->key);
        if (!v) continue;
        const char *s = d->kind == YC_CHF_SWITCH ? (yyjson_get_bool(v) ? "1" : "0") : yyjson_get_str(v);
        if ((d->kind == YC_CHF_SECRET && !*s) || (c->val[i] && !strcmp(c->val[i], s))) continue;
        yb_replace(&c->val[i], *s ? s : NULL);
        any = true;
        if (d->kind == YC_CHF_SECRET) *secret = true;
    }
    return any;
}

/* CMD_BOT_CHANNEL: ver the bot; s1 JSON {id (0 new), kind, fields {key: text or bool} (those to set; a secret is never sent
 * back), owner, members [ids], enabled, owner_low, drop_request (an id), drop_pending}; i1 1 deletes the one of id */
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
    const char *kind = yyjson_get_str(yyjson_obj_get(o, "kind"));
    yyjson_val *fields = yyjson_obj_get(o, "fields");
    const char *owner = yyjson_get_str(yyjson_obj_get(o, "owner"));
    const yc_channel_kind *k = c ? c->k : yc_ch_kind(kind);
    int n = 0;
    for (chan *x = chans; x; x = x->next) n++;
    if (!k || yc_bot_project(bot) <= 0 || (id && !c) || (!c && n >= CHANS_MAX) || !fields_ok(k, fields) ||
        (owner && strlen(owner) > YC_CH_NAME_MAX)) {
        yc_toast(YC_T("core-chan-bad"), 2);
        yyjson_doc_free(d);
        return;
    }
    /* members: ids, a JSON array (at most 64 of YC_CH_NAME_MAX) */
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
    if (!c->owner || !owner || strcmp(c->owner, owner)) {   /* another owner: written to where they wrote from, once they have */
        yb_replace(&c->owner_addr, owner && c->pend_id && !strcmp(owner, c->pend_id) ? c->pend_addr : NULL);
        yb_replace(&c->owner, owner && *owner ? owner : NULL);
    }
    if (yyjson_get_bool(yyjson_obj_get(o, "drop_pending")) || c->owner) { yb_replace(&c->pend_id, NULL); yb_replace(&c->pend_name, NULL); yb_replace(&c->pend_addr, NULL); }
    for (int r = c->nreq - 1; r >= 0; r--) if (is_listed(members, c->req[r].id)) drop_request(c, c->req[r].id);   /* (added: asked no more) */
    yyjson_val *en = yyjson_obj_get(o, "enabled");
    if (yyjson_is_bool(en)) { restart |= c->enabled != yyjson_get_bool(en); c->enabled = yyjson_get_bool(en); }
    free(c->members);
    c->members = members;
    bool secret = false;
    restart |= fields_put(c, fields, &secret);
    yyjson_val *ol = yyjson_obj_get(o, "owner_low");
    if (yyjson_is_bool(ol)) c->owner_low = yyjson_get_bool(ol);
    save_row(c);
    if (secret) secrets_save();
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

void yc_chans_each(int64_t bot, void (*row)(void *u, int64_t chan), void *u) {
    for (chan *c = chans, *next; c; c = next) { next = c->next; if (c->bot == bot && c->st) row(u, c->id); }
}

const char *yc_chan_kind(int64_t chan_id) { chan *c = chan_get(chan_id); return c ? c->k->id : NULL; }
bool yc_chan_owner_low(int64_t chan_id) { chan *c = chan_get(chan_id); return !c || c->owner_low; }
const char *yc_chan_owner_addr(int64_t chan_id) { chan *c = chan_get(chan_id); return c && c->owner ? c->owner_addr : NULL; }

/* self tests: a bot's channel's counts and state ("state events sent restarts refused"), NULL none */
char *yc_chan_test_line(int64_t bot) {
    for (chan *c = chans; c; c = c->next)
        if (c->bot == bot) return yb_printf("%d %lu %lu %lu %lu", c->state, c->events, c->sent, c->restarts, c->refused);
    return NULL;
}

static void put_field(yyjson_mut_doc *d, yyjson_mut_val *arr, const yc_ch_field *f) {
    static const char *const KINDS[] = { "text", "secret", "switch" };
    yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
    yyjson_mut_obj_add_str(d, o, "key", f->key);
    yyjson_mut_obj_add_str(d, o, "label", f->label);
    if (f->hint) yyjson_mut_obj_add_str(d, o, "hint", f->hint);
    yyjson_mut_obj_add_str(d, o, "kind", KINDS[f->kind]);
    yyjson_mut_obj_add_bool(d, o, "required", f->required);
}

/* RK_BOT_CHANNELS: the channels there are (their settings described: the window draws the form from that), and a bot's
 * own as its settings show them (a secret: only whether it is set) */
char *yc_res_bot_channels_now(yc_rkey key, size_t *n, char **err) {
    (void)err;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *arr = yyjson_mut_arr(d), *kinds = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, root);
    for (int i = 0; i < yc_nchannel_kinds; i++) {
        const yc_channel_kind *k = yc_ch_kind(yc_channel_kinds[i]->id);
        if (!k) continue;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, kinds), *f = yyjson_mut_arr(d);
        yyjson_mut_obj_add_str(d, o, "id", k->id);
        yyjson_mut_obj_add_str(d, o, "name", k->name);
        yyjson_mut_obj_add_str(d, o, "note", k->note);
        yyjson_mut_obj_add_str(d, o, "person", k->person);
        for (int j = 0; j < k->nfields; j++) put_field(d, f, &k->fields[j]);
        yyjson_mut_obj_add_val(d, o, "fields", f);
    }
    yyjson_mut_obj_add_val(d, root, "kinds", kinds);
    yyjson_mut_obj_add_val(d, root, "channels", arr);
    for (chan *c = chans; c; c = c->next) {
        if (c->bot != key.id) continue;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, o, "id", c->id);
        yyjson_mut_obj_add_str(d, o, "kind", c->k->id);
        yyjson_mut_obj_add_int(d, o, "state", c->st ? c->state : -1);   /* -1: not running (off, no token, paused) */
        yyjson_mut_obj_add_bool(d, o, "enabled", c->enabled);
        yyjson_mut_obj_add_bool(d, o, "complete", yc_ch_complete(c->k, c->val));
        yyjson_mut_val *vals = yyjson_mut_obj(d);
        for (int i = 0; i < c->k->nfields; i++) {
            const yc_ch_field *f = &c->k->fields[i];
            if (f->kind == YC_CHF_TEXT) yyjson_mut_obj_add_strcpy(d, vals, f->key, c->val[i] ? c->val[i] : "");
            else yyjson_mut_obj_add_bool(d, vals, f->key, f->kind == YC_CHF_SECRET ? c->val[i] != NULL : c->val[i] && !strcmp(c->val[i], "1"));
        }
        yyjson_mut_obj_add_val(d, o, "fields", vals);
        if (c->owner) yyjson_mut_obj_add_strcpy(d, o, "owner", c->owner);
        yyjson_mut_obj_add_bool(d, o, "owner_low", c->owner_low);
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

