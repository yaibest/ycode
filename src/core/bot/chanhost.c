/* A bot's channels' host (docs/design/bot/channel-interface.md): an instance a channel that is on, its adapter
 * (channel.h, pure) fed inputs and its actions done: HTTP and a WebSocket through os/net and os/ws (the secret put into the
 * URL or body here, the path kept out of the logs), its timers, its state, what it keeps (SAVE: bot_channels.saved), its events and the sends'
 * outcomes to the bot's side (botchan.c). Backing off is here, once for every channel: an ERROR starts it again after
 * 1, 2, 4 ... 60 s (and some), BAD_CREDENTIALS waits for new ones. Everything on the loop.
 *
 * What a channel wants set are its kind's fields (channel.h). The secrets among them (a Telegram bot's token) are in
 * <data>/bots.json (0600), by name, read and written on the IO lane; never in the database, a command line, a log or a
 * message to a window (CMD_BOT_CHANNEL brings one in; nothing sends one out). The others are in the database.
 *
 * A file (plan 29 BR4) is known to the adapter by its id only: where one got goes, where one sent is, are kept here (xfer).
 * One sent is put together with the rest of its form in <data>/bot-files on the IO lane (looked at again first: not the
 * file it was, not sent) and goes up from there, never whole in memory. */
#include "core/core_internal.h"
#include "core/bot/channel.h"
#include "core/bot/chanfiles.h"
#include "os/net.h"
#include "os/ws.h"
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
#define CH_UP_TOTAL_MAX 600000      /* one that sends a file */
#define CH_FILES_MAX 2              /* of those at once, the ones with a file: replies and the poll keep a place */
#define CH_XFERS_MAX 40             /* files on their way, both ways, waiting ones too; past it: refused */
#define CH_COPY (256u << 10)        /* a file copied into its form, a piece */
#define CH_SAVED_MAX 4096           /* what an adapter keeps, bytes; past it the save is refused */
#define CH_BACKOFF_MAX 60           /* seconds */
#define CH_REQUESTS_MAX 20          /* access asked for, kept a channel; past it the oldest goes */

typedef struct { uv_timer_t h; int64_t chan; int id; } ch_timer;   /* (h first) */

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
    char *why;                      /* an ERROR's or a BAD_CREDENTIALS', the outside words; NULL none */
    uint64_t ws;                    /* its WebSocket, 0 none */
    ch_timer *timer[YC_CH_TIMERS_MAX];   /* each made when first asked for; closed with the channel */
    int64_t inst;                   /* which start of it this is: what an earlier one's work brings is let go */
    struct { int64_t aid; uint64_t net; bool busy; bool file; char *form; } http[CH_HTTP_MAX];   /* busy: its form being put together; form: that file */
    yc_ch_action wait[CH_WAIT_MAX]; /* (an answer's burst: replies, button answers and the next poll at once) */
    struct { int64_t id, size, mtime; bool send; char *path; } xfer[CH_XFERS_MAX];   /* id 0: free */
    int nwait;
    uv_timer_t *backoff;            /* made when first needed; closed with the channel */
    int backoff_s;
    int64_t connected_at;
    unsigned long events, sent, restarts, refused;   /* counted (self tests) */
    char *scan_id;                  /* who set it up by scanning (memory only): theirs to own, once they write */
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

/* botchan.c: with no owner yet, whoever scanned the code that made it needs no confirming on the desktop: that was it. True: theirs now */
bool yc_chan_claim(int64_t chan_id, const char *id, const char *addr) {
    chan *c = chan_get(chan_id);
    if (!c || c->owner || !c->scan_id || !id || strcmp(c->scan_id, id)) return false;
    yb_replace(&c->owner, id);
    yb_replace(&c->owner_addr, addr);
    yb_replace(&c->pend_id, NULL); yb_replace(&c->pend_name, NULL); yb_replace(&c->pend_addr, NULL);
    save_row(c);
    changed(c);
    return true;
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

static void start_http(chan *c, int slot, yc_ch_action *a);

static int slot_for(const chan *c, const yc_ch_action *a) {   /* a place it can have now, -1 none */
    int slot = -1, files = 0;
    for (int i = 0; i < CH_HTTP_MAX; i++) {
        if (c->http[i].net || c->http[i].busy) files += c->http[i].file;
        else if (slot < 0) slot = i;
    }
    return a->file && files >= CH_FILES_MAX ? -1 : slot;
}

static void next_waiting(chan *c) {   /* a place free: the first that waits and may have it goes */
    for (int i = 0; i < c->nwait;) {
        int slot = slot_for(c, &c->wait[i]);
        if (slot < 0) { i++; continue; }
        yc_ch_action a = c->wait[i];
        memmove(&c->wait[i], &c->wait[i + 1], sizeof c->wait[0] * (size_t)(c->nwait - i - 1));
        c->nwait--;
        start_http(c, slot, &a);
        yc_ch_action_free(&a);
    }
}

/* ---- files on their way ---- */
static int xfer_at(const chan *c, int64_t id, bool send) {
    for (int i = 0; id && i < CH_XFERS_MAX; i++) if (c->xfer[i].id == id && c->xfer[i].send == send) return i;
    return -1;
}

static void xfer_drop(chan *c, int64_t id, bool send) {
    int i = xfer_at(c, id, send);
    if (i < 0) return;
    free(c->xfer[i].path);
    memset(&c->xfer[i], 0, sizeof c->xfer[i]);
}

static int xfer_add(chan *c, int64_t id, bool send, const char *path) {   /* -1: no place */
    for (int i = 0; i < CH_XFERS_MAX; i++)
        if (!c->xfer[i].id) { c->xfer[i].id = id; c->xfer[i].send = send; c->xfer[i].path = yb_strdup(path); return i; }
    return -1;
}

static void remove_work(void *u) { yb_fs_remove(u, NULL); }
static void remove_after(void *u, bool ran) { (void)ran; free(u); }
static void remove_soon(char *path) {   /* a file of ours in <data>/bot-files, on the IO lane; taken */
    if (path) yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND, .flags = YB_TASK_KEEP }, remove_work, remove_after, path);
}

static void drop_going(chan *c) {   /* its requests are cancelled (stop_instance): what they had goes too */
    for (int i = 0; i < CH_HTTP_MAX; i++) remove_soon(c->http[i].form);
    memset(c->http, 0, sizeof c->http);
    for (int i = 0; i < c->nwait; i++) yc_ch_action_free(&c->wait[i]);
    c->nwait = 0;
    for (int i = 0; i < CH_XFERS_MAX; i++) free(c->xfer[i].path);
    memset(c->xfer, 0, sizeof c->xfer);
}

static void http_done(void *u, uint64_t id, const yb_net_result *r) {
    req_ref *rr = u;
    chan *c = chan_get(rr->chan);
    if (c) for (int i = 0; i < CH_HTTP_MAX; i++) if (c->http[i].net == id) { remove_soon(c->http[i].form); memset(&c->http[i], 0, sizeof c->http[i]); }
    if (c && c->st) next_waiting(c);
    if (c && c->st) {
        yc_ch_input in = { .kind = YC_CHI_HTTP_DONE, .now = yc_bot_now(), .id = rr->aid, .status = r->status,
                           .failed = r->err != YB_NET_OK, .body = r->body, .nbody = r->nbody };
        feed(c, &in);
    }
    free(rr);
}

/* a file and the rest of its form in one file, on the IO lane */
typedef struct { int64_t chan, inst; int slot; yc_ch_action a; char *from, *to; int64_t size, mtime; const char *why; } form_job;

static bool put_all(int fd, const char *p, size_t n) {
    while (n) {
        uv_fs_t q;
        uv_buf_t b = uv_buf_init((char *)p, (unsigned)n);
        int k = (int)uv_fs_write(NULL, &q, fd, &b, 1, -1, NULL);
        uv_fs_req_cleanup(&q);
        if (k <= 0) return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

static void form_work(void *u) {
    form_job *j = u;
    int64_t size = 0, mtime = 0;
    char *real = yc_chanfile_stat(j->from, &size, &mtime);
    bool same = real && !strcmp(real, j->from) && size == j->size && mtime == j->mtime;
    free(real);
    if (!same) { j->why = "the file changed, or is gone, since it was given to be sent"; return; }
    uv_fs_t q;
    int in = uv_fs_open(NULL, &q, j->from, UV_FS_O_RDONLY, 0, NULL);
    uv_fs_req_cleanup(&q);
    int out = uv_fs_open(NULL, &q, j->to, UV_FS_O_WRONLY | UV_FS_O_CREAT | UV_FS_O_TRUNC, YB_FS_FILE_PRIVATE, NULL);
    uv_fs_req_cleanup(&q);
    char *buf = malloc(CH_COPY);
    bool ok = in >= 0 && out >= 0 && buf && put_all(out, j->a.body, j->a.nbody);
    int64_t left = j->size;
    while (ok && left > 0) {
        uv_buf_t b = uv_buf_init(buf, left < (int64_t)CH_COPY ? (unsigned)left : CH_COPY);
        int k = (int)uv_fs_read(NULL, &q, in, &b, 1, -1, NULL);
        uv_fs_req_cleanup(&q);
        ok = k > 0 && put_all(out, buf, (size_t)k);
        left -= k;
    }
    ok = ok && put_all(out, j->a.tail ? j->a.tail : "", j->a.tail ? strlen(j->a.tail) : 0);
    if (in >= 0) { uv_fs_close(NULL, &q, in, NULL); uv_fs_req_cleanup(&q); }
    if (out >= 0) { uv_fs_close(NULL, &q, out, NULL); uv_fs_req_cleanup(&q); }
    free(buf);
    if (!ok) { j->why = "the file could not be read, or there is no room on the disk"; yb_fs_remove(j->to, NULL); }
}

static void go(chan *c, int slot, const yc_ch_action *a, const char *to_file, const char *from_file);

static void form_after(void *u, bool ran) {
    form_job *j = u;
    chan *c = chan_get(j->chan);
    if (!c || !c->st || c->inst != j->inst) { if (ran && !j->why) remove_soon(yb_strdup(j->to)); }   /* (stopped meanwhile) */
    else if (!ran || j->why) {   /* the adapter is told: it says NEVER */
        memset(&c->http[j->slot], 0, sizeof c->http[j->slot]);
        next_waiting(c);
        yc_ch_input in = { .kind = YC_CHI_HTTP_DONE, .now = yc_bot_now(), .id = j->a.id, .failed = true, .unsent = j->why ? j->why : "it could not be read" };
        feed(c, &in);
    } else {
        c->http[j->slot].busy = false;
        c->http[j->slot].form = yb_strdup(j->to);
        go(c, j->slot, &j->a, NULL, j->to);
    }
    yc_ch_action_free(&j->a);
    free(j->from);
    free(j->to);
    free(j);
}

/* (a is taken when it is put together with a file first: empty after) */
static void start_http(chan *c, int slot, yc_ch_action *a) {
    static int64_t forms;
    c->http[slot].aid = a->id;
    c->http[slot].file = a->file != 0;
    int x = a->file ? xfer_at(c, a->file, a->boundary != NULL) : -1;
    if (!a->boundary) { go(c, slot, a, x >= 0 ? c->xfer[x].path : NULL, NULL); return; }
    form_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->chan = c->id;
    j->inst = c->inst;
    j->slot = slot;
    if (x >= 0) { j->from = yb_strdup(c->xfer[x].path); j->size = c->xfer[x].size; j->mtime = c->xfer[x].mtime; }
    else j->from = yb_strdup("");
    j->to = yb_printf("%s/bot-files/form-%lld", CORE.data_dir, (long long)++forms);
    j->a = *a;
    memset(a, 0, sizeof *a);
    c->http[slot].busy = true;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP }, form_work, form_after, j);
}

static void go(chan *c, int slot, const yc_ch_action *a, const char *to_file, const char *from_file) {   /* (the secrets put in here: nowhere before) */
    char *url = yc_ch_fill(c->k, c->val, a->url, YC_CH_IN_URL), *auth = yc_ch_fill(c->k, c->val, a->auth, YC_CH_IN_HEADER);
    char *body = from_file ? NULL : a->body_secret ? yc_ch_fill(c->k, c->val, a->body, YC_CH_IN_JSON) : yb_strdup(a->body);
    char *form = a->boundary ? yb_printf("multipart/form-data; boundary=%s", a->boundary) : NULL;
    yb_http_header h[2];
    int nh = 0;
    if (form || a->content_type) h[nh++] = (yb_http_header){ .name = "Content-Type", .value = form ? form : a->content_type };
    if (auth) h[nh++] = (yb_http_header){ .name = "Authorization", .value = auth };
    int most = from_file ? CH_UP_TOTAL_MAX : CH_TOTAL_MAX, total = a->total_ms > 0 && a->total_ms < most ? a->total_ms : most;
    yb_net_req q = { .method = a->method, .url = url, .headers = h, .nheaders = nh, .body = body, .nbody = body ? strlen(body) : 0,
                     .owner = (uint64_t)c->id, .total_ms = total, .idle_ms = a->idle_ms > 0 && a->idle_ms <= total ? a->idle_ms : total,
                     .max_body = to_file ? c->k->take_max : CH_BODY_MAX, .collect = !to_file, .to_file = to_file, .from_file = from_file, .secret_path = true };
    req_ref *rr = malloc(sizeof *rr);
    if (!rr) abort();
    rr->chan = c->id;
    rr->aid = a->id;
    c->http[slot].net = yb_net_start(&q, &(yb_net_cb){ .on_done = http_done }, rr);
    free(form);
    free(url);
    free(auth);
    free(body);
}

static void do_http(chan *c, yc_ch_action *a) {   /* a: taken when it waits, or has a file to send */
    int slot = slot_for(c, a);
    if (slot >= 0) { start_http(c, slot, a); return; }
    if (c->nwait == CH_WAIT_MAX) {
        c->refused++;
        fprintf(stderr, "ycode bot: channel %lld: too many requests at once: one refused\n", (long long)c->id);
        if (a->file) xfer_drop(c, a->file, a->boundary != NULL);   /* (sent again when its row is due; one got: its message goes without it in time) */
        return;
    }
    c->wait[c->nwait++] = *a;   /* (its secret put in when it goes, as the others') */
    memset(a, 0, sizeof *a);
}

/* ---- its WebSocket, its timers ---- */
static void ws_open(void *u, uint64_t id) {
    chan *c = chan_get((int64_t)(intptr_t)u);
    if (c && c->st && c->ws == id) feed(c, &(yc_ch_input){ .kind = YC_CHI_WS_OPEN, .now = yc_bot_now() });
}

static void ws_message(void *u, uint64_t id, const char *p, size_t n, bool binary) {
    (void)binary;
    chan *c = chan_get((int64_t)(intptr_t)u);
    if (c && c->st && c->ws == id) feed(c, &(yc_ch_input){ .kind = YC_CHI_WS_MESSAGE, .now = yc_bot_now(), .body = p, .nbody = n });
}

static void ws_closed(void *u, uint64_t id, const yb_ws_end *e) {
    chan *c = chan_get((int64_t)(intptr_t)u);
    if (!c || !c->st || c->ws != id) return;
    c->ws = 0;
    char *why = e->reason && *e->reason ? yb_printf("the connection ended (%d: %.*s)", e->code, (int)yb_utf8_cut(e->reason, strlen(e->reason), 200), e->reason)
                                        : yb_printf("the connection ended (%s)", yb_net_err_name(e->err));
    feed(c, &(yc_ch_input){ .kind = YC_CHI_WS_CLOSED, .now = yc_bot_now(), .status = e->code, .why = why });
    free(why);
}

static void ws_drop(chan *c) {   /* (nothing more is heard of it) */
    uint64_t id = c->ws;
    c->ws = 0;
    if (id) yb_ws_cancel(id);
}

static void ws_start(chan *c, const yc_ch_action *a) {
    ws_drop(c);
    c->ws = yb_ws_open(&(yb_ws_req){ .url = a->url, .idle_ms = a->idle_ms }, &(yb_ws_cb){ ws_open, ws_message, ws_closed }, (void *)(intptr_t)c->id);
}

static void timer_fire(uv_timer_t *h) {
    ch_timer *t = (ch_timer *)h;
    chan *c = chan_get(t->chan);
    if (c && c->st) feed(c, &(yc_ch_input){ .kind = YC_CHI_TIMER, .now = yc_bot_now(), .id = t->id });
}

static void timer_set(chan *c, int64_t id, int64_t ms) {
    if (id < 0 || id >= YC_CH_TIMERS_MAX) { c->refused++; return; }
    ch_timer *t = c->timer[id];
    if (!t) {
        t = c->timer[id] = calloc(1, sizeof *t);
        if (!t) abort();
        t->chan = c->id;
        t->id = (int)id;
        uv_timer_init(&CORE.loop, &t->h);
    }
    if (ms > 0) uv_timer_start(&t->h, timer_fire, (uint64_t)ms, 0);
    else uv_timer_stop(&t->h);
}

static void live_drop(chan *c) {
    ws_drop(c);
    for (int i = 0; i < YC_CH_TIMERS_MAX; i++) if (c->timer[i]) uv_timer_stop(&c->timer[i]->h);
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
    if (st == YC_CH_CONNECTED && c->state != st) yc_botchan_connected(c->id);
    bool bad = st == YC_CH_ERROR || st == YC_CH_BAD_CREDENTIALS, news = st != c->state || (bad && strcmp(why ? why : "", c->why ? c->why : ""));
    if (bad) live_drop(c);
    yb_replace(&c->why, bad ? why : NULL);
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
    c->state = st;
    if (news) changed(c);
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
    drop_going(c);
    live_drop(c);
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
        yc_ch_action *a = &out->a[i];
        switch (a->kind) {
        case YC_CHA_HTTP: do_http(c, a); break;
        case YC_CHA_EVENT: c->events++; yc_botchan_event(c->id, c->bot, c->k->id, c->owner, c->members, &a->ev); break;
        case YC_CHA_ANSWER: yc_botchan_answer(c->id, a->id, a->choice, a->from_id, a->reply_to, c->owner); break;
        case YC_CHA_FETCHED: xfer_drop(c, a->id, false); yc_chanfile_fetched(c->id, a->id, a->ok, a->why); break;
        case YC_CHA_SENT: xfer_drop(c, a->id, true); if (a->sent == YC_CH_SENT_OK) c->sent++; yc_botchan_sent(c->id, a->id, a->sent, a->why, a->msg); break;
        case YC_CHA_STATE: set_state(c, a->state, a->why); break;
        case YC_CHA_SAVE: if (a->key && a->value) save_kv(c, a->key, a->value); break;
        case YC_CHA_TIMER: timer_set(c, a->id, a->ms); break;
        case YC_CHA_WS_OPEN: ws_start(c, a); break;
        case YC_CHA_WS_SEND: if (c->ws && !yb_ws_send(c->ws, a->body, a->nbody, true)) yb_ws_close(c->ws, 1000, NULL); break;   /* (its end comes to ws_closed) */
        case YC_CHA_WS_CLOSE: ws_drop(c); break;
        default: c->refused++; break;
        }
        if (!c->st) break;   /* (stopped by what it did) */
    }
    yc_ch_out_free(out);
    free(out);
    if (bad && c->st) { fprintf(stderr, "ycode bot: channel %lld: its adapter asked for too much: stopped\n", (long long)c->id); stop_instance(c); set_state(c, YC_CH_ERROR, NULL); }
}

static bool may_run(const chan *c) {
    return c->enabled && !(c->k->ws && !yb_ws_available()) && yc_bot_project(c->bot) > 0 && yc_bots_on() && !yc_bot_paused(c->bot);
}

/* (one whose credentials are refused is not waited for: nothing comes there till the person sets it again) */
bool yc_chans_resident(void) {
    for (chan *c = chans; c; c = c->next) if (may_run(c) && (!secrets_read || (c->st && c->state != YC_CH_BAD_CREDENTIALS))) return true;
    return false;
}

static void start_instance(chan *c) {
    if (CORE.quitting || c->st || !secrets_read || !may_run(c) || !yc_ch_complete(c->k, c->val)) return;
    static int64_t starts;
    c->inst = ++starts;
    c->st = c->k->open();
    c->backoff_s = 0;
    start_input(c);
}

/* ---- the secrets file ---- */
typedef struct { char *path, *text, *fresh; size_t n; bool write; } secrets_job;   /* fresh: the data folder, at start */

static void secrets_work(void *u) {
    secrets_job *j = u;
    if (j->fresh) yc_chanfiles_fresh(j->fresh);   /* (before any channel starts: they do once this is read) */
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
    free(j->path); free(j->text); free(j->fresh); free(j);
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
    j->fresh = yb_strdup(CORE.data_dir);
    secrets_job_run(j);
}

static void handle_closed(uv_handle_t *h) { free(h); }

static void timers_close(chan *c) {
    if (c->backoff) uv_close((uv_handle_t *)c->backoff, handle_closed);
    c->backoff = NULL;
    for (int i = 0; i < YC_CH_TIMERS_MAX; i++) {
        if (c->timer[i]) uv_close((uv_handle_t *)&c->timer[i]->h, handle_closed);
        c->timer[i] = NULL;
    }
}
static void chan_free(chan *c) {
    stop_instance(c);
    timers_close(c);
    free(c->why); free(c->scan_id);
    free(c->owner); free(c->owner_addr); free(c->members); free(c->saved); free(c->pend_id); free(c->pend_name); free(c->pend_addr);
    for (int i = 0; i < YC_CH_FIELDS_MAX; i++) free(c->val[i]);
    for (int i = 0; i < c->nreq; i++) { free(c->req[i].id); free(c->req[i].name); }
    free(c);
}

void yc_chans_stop(void) {   /* (a timer of theirs would keep the loop: a token is renewed in two hours) */
    yc_chansign_shutdown();
    for (chan *c = chans; c; c = c->next) { stop_instance(c); timers_close(c); }
}
void yc_chans_shutdown(void) {
    yc_chanfiles_shutdown();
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
    yc_chansign_bot_gone(bot);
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
 * back), owner, members [ids], enabled, owner_low, drop_request (an id), drop_pending}; i1 1 deletes the one of id; 2, 3:
 * signing up for one (chansign.c) */
void yc_chan_command(int64_t bot, int op, const char *json) {
    if (op == 2 || op == 3) { yc_chansign_command(bot, op == 2, json); return; }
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

/* chansign.c: signed up: the channel with these settings, made or changed as the form would, on. Its people stay when it is the
 * same app as before; another's know them by other ids. who: whoever did it (NULL not told): its owner once they write, and
 * written to at once, so the bot is found there */
void yc_chan_signed(int64_t bot, int64_t id, const char *kind, const char *const *keys, const char *const *values, int n, const char *who) {
    chan *c = NULL;
    for (chan *x = chans; x; x = x->next) if (x->bot == bot && !strcmp(x->k->id, kind) && (!c || x->id == id)) c = x;
    bool same = c != NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *f = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    if (c) yyjson_mut_obj_add_sint(d, o, "id", c->id);
    yyjson_mut_obj_add_strcpy(d, o, "kind", kind);
    yyjson_mut_obj_add_bool(d, o, "enabled", true);
    const yc_channel_kind *k = yc_ch_kind(kind);
    for (int i = 0; k && i < n; i++) {
        int at = yc_ch_field_at(k, keys[i]);
        if (at < 0) continue;
        yyjson_mut_val *key = yyjson_mut_strcpy(d, keys[i]);
        yyjson_mut_obj_add(f, key, k->fields[at].kind == YC_CHF_SWITCH ? yyjson_mut_bool(d, !strcmp(values[i], "1")) : yyjson_mut_strcpy(d, values[i]));
        if (c && k->fields[at].kind == YC_CHF_TEXT && (!c->val[at] || strcmp(c->val[at], values[i]))) same = false;
    }
    yyjson_mut_obj_add_val(d, o, "fields", f);
    if (same) {
        if (c->owner) yyjson_mut_obj_add_strcpy(d, o, "owner", c->owner);
        yyjson_doc *md = c->members ? yyjson_read(c->members, strlen(c->members), 0) : NULL;
        if (md) yyjson_mut_obj_add_val(d, o, "members", yyjson_val_mut_copy(d, yyjson_doc_get_root(md)));
        yyjson_doc_free(md);
    }
    int64_t before = c ? c->id : 0;
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_chan_command(bot, 0, json);
    free(json);
    for (c = chans; c && !(c->bot == bot && !strcmp(c->k->id, kind) && (!before || c->id == before)); c = c->next) { }
    if (!c || !who || c->owner) return;
    yb_replace(&c->scan_id, who);
    char *ref = c->k->person_ref ? c->k->person_ref(who) : NULL;
    if (ref) yc_botchan_greet(c->id, ref);
    free(ref);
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

/* a file got (chanfiles.c): what its message's ref gives, into path; yc_chanfile_fetched says when, unless the channel stops */
bool yc_chan_fetch(int64_t chan_id, int64_t id, const char *ref, const char *path) {
    chan *c = chan_get(chan_id);
    if (!c || !c->st || c->state != YC_CH_CONNECTED || xfer_add(c, id, false, path) < 0) return false;
    yc_ch_input in = { .kind = YC_CHI_FETCH, .now = yc_bot_now(), .id = id, .ref = ref };
    feed(c, &in);
    return true;
}

/* a file sent (the outbox's row id): the one it was when it was given (size, mtime), else its adapter says NEVER */
bool yc_chan_send_file(int64_t chan_id, int64_t id, const char *ref, const char *path, const char *name, int64_t size, int64_t mtime, bool picture) {
    chan *c = chan_get(chan_id);
    int x = c && c->st && c->state == YC_CH_CONNECTED ? xfer_add(c, id, true, path) : -1;
    if (x < 0) return false;
    c->xfer[x].size = size;
    c->xfer[x].mtime = mtime;
    unsigned char r[16];
    char boundary[48] = "ycode-";
    if (uv_random(NULL, NULL, r, sizeof r, 0, NULL) != 0) { xfer_drop(c, id, true); return false; }
    for (int i = 0; i < 16; i++) yb_snprintf(boundary + 6 + i * 2, 3, "%02x", r[i]);
    yc_ch_input in = { .kind = YC_CHI_SEND_FILE, .now = yc_bot_now(), .id = id, .ref = ref, .name = name, .size = (size_t)size, .picture = picture, .boundary = boundary };
    feed(c, &in);
    return true;
}

bool yc_chan_sending(int64_t chan_id, int64_t id) { chan *c = chan_get(chan_id); return c && xfer_at(c, id, true) >= 0; }
size_t yc_chan_take_max(int64_t chan_id) { chan *c = chan_get(chan_id); return c ? c->k->take_max : 0; }
void yc_chan_file_max(int64_t chan_id, size_t *file, size_t *picture) {
    chan *c = chan_get(chan_id);
    *file = c ? c->k->file_max : 0;
    *picture = c ? c->k->picture_max : 0;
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
        yyjson_mut_obj_add_str(d, o, "name", k->label ? k->label : k->name);
        yyjson_mut_obj_add_bool(d, o, "available", !k->ws || yb_ws_available());
        if (k->signup) { yyjson_mut_obj_add_str(d, o, "signup", k->signup->label); yyjson_mut_obj_add_str(d, o, "signup_note", k->signup->note); }
        yyjson_mut_obj_add_str(d, o, "note", k->note);
        yyjson_mut_obj_add_str(d, o, "person", k->person);
        for (int j = 0; j < k->nfields; j++) put_field(d, f, &k->fields[j]);
        yyjson_mut_obj_add_val(d, o, "fields", f);
    }
    yyjson_mut_obj_add_val(d, root, "kinds", kinds);
    yyjson_mut_obj_add_val(d, root, "channels", arr);
    yc_chansign_put(key.id, d, root);
    for (chan *c = chans; c; c = c->next) {
        if (c->bot != key.id) continue;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, o, "id", c->id);
        yyjson_mut_obj_add_str(d, o, "kind", c->k->id);
        yyjson_mut_obj_add_int(d, o, "state", c->st ? c->state : -1);   /* -1: not running (off, no token, paused) */
        if (c->st && c->why) yyjson_mut_obj_add_strcpy(d, o, "why", c->why);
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

