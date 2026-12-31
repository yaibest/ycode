/* The UI's copies of resources (res.h). A few dozen keys: a list, scanned. */
#include "client/res.h"
#include "proto/link.h"
#include "proto/route.h"
#include <stdio.h>
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

static double grace = UI_RES_GRACE;   /* ui_res_set_grace */
void ui_res_set_grace(double seconds) { grace = seconds > 0 ? seconds : UI_RES_GRACE; }
static size_t cache_bytes = UI_RES_CACHE_BYTES;      /* ui_res_set_cache */
static double cache_seconds = UI_RES_CACHE_SECONDS;
void ui_res_set_cache(size_t bytes, double seconds) {
    cache_bytes = bytes ? bytes : UI_RES_CACHE_BYTES;
    cache_seconds = seconds > 0 ? seconds : UI_RES_CACHE_SECONDS;
}

static ui_res *list;
/* the words of a window (ui_res_text_hook): the core's reasons in its language, and "too many keys"; untranslated without */
static const char *text_core(const char *raw) { return raw; }
static const char *text_too_many(void) { return "res-too-many"; }
static const char *(*core_text)(const char *raw) = text_core;
static const char *(*too_many_text)(void) = text_too_many;
void ui_res_text_hook(const char *(*core)(const char *raw), const char *(*too_many)(void)) {
    core_text = core ? core : text_core;
    too_many_text = too_many ? too_many : text_too_many;
}
static int nkeys;
static unsigned long frame = 1;
static uint64_t epoch;
static ui_res_kind kinds[RK_KINDS];
static ui_res_stats st;
static void (*send_fn)(yc_msg *m);   /* ui_res_hooks: yc_core_send in the app */
static void (*home_fn)(yc_msg *m);   /* ui_res_home_hook: yc_home_send in the app (this computer's kinds: yc_res_home_kind) */
static bool (*remote_fn)(void);      /* ... yc_link_remote_on: a remote environment current */
static int keys_peak;   /* the most keys known at once (ui_res_get_stats) */
static double decode_max;   /* the longest decode (seconds; the bench reads it) */
#define RES_SLOTS 1024
#define RES_TOMBS 256
static ui_res *slots[RES_SLOTS];
static ui_res tomb;   /* a removed key's slot */
static int ntombs;
static ui_res overflow;   /* handed out when UI_RES_MAX keys are known: idle, never subscribed */

void ui_res_hooks(void (*send)(yc_msg *m)) { send_fn = send; }
void ui_res_home_hook(void (*send)(yc_msg *m), bool (*remote_on)(void)) { home_fn = send; remote_fn = remote_on; }

void ui_res_kind_set(int kind, const ui_res_kind *k) { if (kind > 0 && kind < RK_KINDS) kinds[kind] = *k; }

uint64_t ui_res_epoch(void) { return epoch; }

static void drop_data(ui_res *r) {
    if (r->data && kinds[r->key.kind].free_data) kinds[r->key.kind].free_data(r->data);
    r->data = NULL;
    free((char *)r->blob);
    r->blob = NULL;
    r->n = 0;
    r->ver = 0;
    r->taken = false;
}

static void res_free(ui_res *r) {
    drop_data(r);
    free((char *)r->error);
    free((char *)r->key.path);
    free(r);
}

void ui_res_test_reset(void) {
    for (ui_res *r = list, *n; r; r = n) { n = r->next; res_free(r); }
    list = NULL;
    nkeys = 0;
    memset(slots, 0, sizeof slots);
    ntombs = 0;
    frame = 1;
    epoch = 0;
    memset(&st, 0, sizeof st);
    keys_peak = 0;
    memset(kinds, 0, sizeof kinds);
}

/* U6: the keys by hash, open addressing (linear probing) over a table twice UI_RES_MAX; the list stays for the order of
 * letting go. A removed key leaves a tombstone; past RES_TOMBS of them the table is built again from the list */

static uint32_t key_hash(yc_rkey k) {
    uint32_t h = 2166136261u;
    h = (h ^ (uint32_t)k.kind) * 16777619u;
    h = (h ^ (uint32_t)k.id) * 16777619u;
    h = (h ^ (uint32_t)(k.id >> 32)) * 16777619u;
    h = (h ^ (uint32_t)k.n) * 16777619u;
    for (const char *p = k.path; p && *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    return h;
}

static ui_res *find(yc_rkey key) {
    for (uint32_t i = key_hash(key) & (RES_SLOTS - 1), probes = 0; slots[i] && probes < RES_SLOTS; i = (i + 1) & (RES_SLOTS - 1), probes++)
        if (slots[i] != &tomb && yc_rkey_eq(slots[i]->key, key)) return slots[i];
    return NULL;
}

static void slot_add(ui_res *r) {
    uint32_t i = key_hash(r->key) & (RES_SLOTS - 1);
    while (slots[i] && slots[i] != &tomb) i = (i + 1) & (RES_SLOTS - 1);   /* nkeys <= UI_RES_MAX < RES_SLOTS: a place is there */
    if (slots[i] == &tomb) ntombs--;
    slots[i] = r;
}

static void slots_rebuild(void) {
    memset(slots, 0, sizeof slots);
    ntombs = 0;
    for (ui_res *r = list; r; r = r->next) slot_add(r);
}

static void slot_del(ui_res *r) {
    for (uint32_t i = key_hash(r->key) & (RES_SLOTS - 1), probes = 0; slots[i] && probes < RES_SLOTS; i = (i + 1) & (RES_SLOTS - 1), probes++)
        if (slots[i] == r) { slots[i] = &tomb; ntombs++; break; }
    if (ntombs > RES_TOMBS) slots_rebuild();   /* the list no longer has r: built without it */
}

const ui_res *ui_res_peek(yc_rkey key) { return find(key); }

static int trace = -1, trace_left = YB_TRACE_LINES;
#define TRACE_FIRST 0.3

/* asks the core for the data (CMD_SUB): its answer is timed from the first ask (V3) */
static void send_key(int kind, const ui_res *r, int i3, uint64_t ver);
static double last_now;   /* the time ui_res_frame_end was given last */

static void ask(ui_res *r, int i3, uint64_t ver) {
    if (!r->asked_at) r->asked_at = yb_now();
    send_key(CMD_SUB, r, i3, ver);
}

/* the answer is in: counted as a first look (placeholders meanwhile) or a refresh (the old copy shown) */
static void answered(ui_res *r, bool shown, const char *how) {
    if (!r->asked_at) return;
    double took = yb_now() - r->asked_at;
    r->asked_at = 0;
    yb_hist_add(shown ? &st.refresh : &st.first, took);
    if (trace < 0) trace = yb_trace_on();
    if (trace && took >= TRACE_FIRST)
        yb_trace_line(&trace_left, "ui kind %d id %lld n %d %s: %s after %.0f ms (%s)", r->key.kind, (long long)r->key.id, r->key.n, r->key.path ? r->key.path : "", how,
                      took * 1000, shown ? "the old copy shown" : "nothing shown");
}

static void send_key(int kind, const ui_res *r, int i3, uint64_t ver) {
    yc_msg *m = yc_msg_new(kind);
    yc_msg_set_key(m, r->key);
    m->i3 = i3;
    m->ver = ver;
    void (*to)(yc_msg *) = yc_res_home_kind(r->key.kind) && home_fn ? home_fn : send_fn;
    if (to) to(m); else yc_msg_free(m);
}

/* B3: full: the unsubscribed key let go of longest ago goes (not one used this frame); false: all are in use */
static bool make_room(void) {
    ui_res **oldest = NULL;
    for (ui_res **pp = &list; *pp; pp = &(*pp)->next) {
        ui_res *r = *pp;
        if (r->subscribed || r->used_frame == frame) continue;
        if (!oldest || r->let_go_at < (*oldest)->let_go_at) oldest = pp;
    }
    if (!oldest) return false;
    ui_res *r = *oldest;
    *oldest = r->next;
    nkeys--;
    slot_del(r);
    if (kinds[r->key.kind].dropped) kinds[r->key.kind].dropped(r);
    res_free(r);
    return true;
}

const ui_res *ui_res_use(yc_rkey key, int prio) {
    ui_res *r = find(key);
    if (!r) {
        if (nkeys >= UI_RES_MAX && !make_room()) {   /* every one in use: said so, not a skeleton forever */
            memset(&overflow, 0, sizeof overflow);
            overflow.state = RS_ERROR;
            overflow.error = too_many_text();
            return &overflow;
        }
        r = calloc(1, sizeof *r);
        if (!r) abort();
        r->key = key;
        r->key.path = yb_strdup(key.path);
        r->sent_prio = -1;
        r->next = list;
        list = r;
        nkeys++;
        slot_add(r);
        if (nkeys > keys_peak) keys_peak = nkeys;
    }
    if (r->used_frame != frame) { r->used_frame = frame; r->prio = prio; }
    else if (prio < r->prio) r->prio = prio;
    return r;
}

void ui_res_refresh(yc_rkey key) {
    ui_res *r = find(key);
    if (!r) return;   /* not known: its first subscription computes it */
    if (!r->subscribed) { r->fresh_next = true; return; }   /* a streamed kind's held version would be taken as current */
    ask(r, r->sent_prio | RES_FRESH, r->ver);
    if (r->state == RS_READY) r->refreshing = true;
    else if (r->state == RS_ERROR && !r->blob) { r->state = RS_LOADING; r->loading_since = last_now; }   /* "try again": on its way, not still failed */
}

static void let_go(ui_res *r, double now) {
    r->subscribed = false;
    r->asked_at = 0;
    r->let_go_at = now;
    r->refreshing = false;
    if (r->state == RS_LOADING) r->state = RS_IDLE;
    send_key(CMD_UNSUB, r, 0, 0);
    st.unsubs++;
}

void ui_res_let_go(yc_rkey key) {
    ui_res *r = find(key);
    if (!r || !r->subscribed) return;
    let_go(r, last_now);
    if (r->used_frame == frame) r->used_frame = frame - 1;   /* used earlier this frame: not subscribed again at its end */
}

char *ui_res_take(yc_rkey key, size_t *n) {
    ui_res *r = find(key);
    if (!r || !r->blob || r->state == RS_IDLE) return NULL;
    char *b = (char *)r->blob;
    if (n) *n = r->n;
    r->blob = NULL;
    r->n = 0;
    r->taken = true;
    st.takes++;
    return b;
}

void ui_res_refetch(yc_rkey key) {
    ui_res *r = find(key);
    if (!r) return;
    if (!r->subscribed) { r->refetch_next = true; return; }
    ask(r, r->sent_prio | RES_FRESH, 0);   /* holding nothing: the core sends what it has */
}

void ui_res_resync(yc_rkey key) {
    ui_res *r = find(key);
    if (!r) return;
    r->ver = 0;   /* (a SNAP of the version held would be taken for one already here) */
    st.resyncs++;
    ui_res_refetch(key);
}

void ui_res_forget(yc_rkey key) {
    for (ui_res **pp = &list; *pp; pp = &(*pp)->next) {
        ui_res *r = *pp;
        if (!yc_rkey_eq(r->key, key)) continue;
        if (r->subscribed) { send_key(CMD_UNSUB, r, 0, 0); st.unsubs++; }
        *pp = r->next;
        nkeys--;
        slot_del(r);
        if (kinds[r->key.kind].dropped) kinds[r->key.kind].dropped(r);
        res_free(r);
        return;
    }
}

void ui_res_drop_copies(int kind) {
    for (ui_res *r = list; r; r = r->next) {
        if (r->key.kind != kind) continue;
        drop_data(r);
        if (r->state == RS_ERROR) continue;   /* (its reason stands until the answer) */
        r->state = RS_IDLE;
        r->refreshing = false;
    }
}

void ui_res_frame_begin(void) { frame++; }

/* the copies let go of: within cache_bytes and cache_seconds (UI_RES_CACHE_*, ui_res_set_cache), the oldest go first */
static void trim(double now) {
    for (;;) {
        size_t bytes = 0;
        ui_res **oldest = NULL;
        for (ui_res **pp = &list; *pp; pp = &(*pp)->next) {
            ui_res *r = *pp;
            if (r->subscribed || r->used_frame == frame) continue;
            bytes += r->n;
            if (now - r->let_go_at > cache_seconds) { oldest = pp; bytes = cache_bytes + 1; break; }
            if (!oldest || r->let_go_at < (*oldest)->let_go_at) oldest = pp;
        }
        st.cached_bytes = bytes;
        if (!oldest || bytes <= cache_bytes) return;
        ui_res *r = *oldest;
        *oldest = r->next;
        nkeys--;
        slot_del(r);
        if (kinds[r->key.kind].dropped) kinds[r->key.kind].dropped(r);
        res_free(r);
    }
}

double ui_res_frame_end(double now) {
    last_now = now;
    double soonest = -1;
    int subscribed = 0;
    for (ui_res *r = list; r; r = r->next) {
        if (r->used_frame == frame) {
            r->unused_since = 0;
            if (!r->subscribed) {   /* new, or used again: the core is told which version is here */
                r->subscribed = true;
                r->sent_prio = r->prio;
                ask(r, r->prio | (r->fresh_next || r->refetch_next ? RES_FRESH : 0), r->refetch_next ? 0 : r->ver);
                r->fresh_next = r->refetch_next = false;
                st.subs++;
                if (r->state == RS_READY) r->refreshing = true;
                else if (r->state != RS_LOADING) { r->state = RS_LOADING; r->loading_since = now; }
            } else if (r->prio != r->sent_prio) {
                r->sent_prio = r->prio;
                send_key(CMD_SUB, r, r->prio, r->ver);
            }
        } else if (r->subscribed) {
            if (!r->unused_since) r->unused_since = now;   /* the first built frame without it */
            if (now - r->unused_since >= grace) let_go(r, now);
            else {
                double left = grace - (now - r->unused_since);
                if (soonest < 0 || left < soonest) soonest = left;
            }
        }
        subscribed += r->subscribed;
    }
    st.subscribed = subscribed;
    st.keys = nkeys;
    trim(now);
    return soonest;
}

void ui_res_apply(const yc_msg *m) {
    if (m->kind == EV_HELLO) {   /* a new core (another epoch: it restarted): what is held is shown on, asked for again */
        if (epoch && m->ver != epoch) ui_res_reconnected(true);
        epoch = m->ver;
        return;
    }
    if (m->kind != EV_RES) return;
    if (yc_res_home_kind(yc_msg_key(m).kind) && remote_fn && remote_fn() && m->from != YC_FROM_HOME) return;   /* (a remote host's own: not this window's) */
    ui_res *r = find(yc_msg_key(m));
    if (!r) return;   /* let go of and dropped already */
    switch (m->i3) {
    case RES_SNAP:
        if (r->ver && (m->ver < r->ver || (m->ver == r->ver && !r->taken))) break;   /* an older one, late; a taken one comes again */
        answered(r, r->state == RS_READY || r->state == RS_ERROR, "data");
        drop_data(r);
        r->taken = false;
        r->blob = malloc(m->nblob + 1);
        if (!r->blob) abort();
        if (m->nblob) memcpy((char *)r->blob, m->blob, m->nblob);
        ((char *)r->blob)[m->nblob] = 0;
        r->n = m->nblob;
        r->ver = m->ver;
        r->state = RS_READY;
        r->refreshing = m->seq == 2;   /* V6: the core's kept copy, old: shown while it is computed again */
        st.olds += m->seq == 2;
        if (r->refreshing && !r->asked_at) r->asked_at = yb_now();   /* (its new answer timed as a refresh) */
        free((char *)r->error);
        r->error = NULL;
        if (kinds[r->key.kind].decode) {
            double t0 = yb_now();
            r->data = kinds[r->key.kind].decode(r);
            if (yb_now() - t0 > decode_max) decode_max = yb_now() - t0;
        }
        if (kinds[r->key.kind].changed) kinds[r->key.kind].changed(r);
        st.snaps++;
        break;
    case RES_DELTA: {   /* more of the version held (a search's next hits) */
        if (!r->blob || r->taken || r->state != RS_READY || m->base != r->ver) {   /* not what it follows: asked again from nothing */
            if (r->subscribed && m->ver > r->ver) { ask(r, r->sent_prio | RES_FRESH, 0); st.resyncs++; }
            break;
        }
        size_t from = r->n;
        char *b = realloc((char *)r->blob, from + m->nblob + 1);
        if (!b) abort();
        if (m->nblob) memcpy(b + from, m->blob, m->nblob);
        b[from + m->nblob] = 0;
        r->blob = b;
        r->n = from + m->nblob;
        r->ver = m->ver;
        const ui_res_kind *k = &kinds[r->key.kind];
        if (k->append && r->data) k->append(r, r->data, from);
        else if (k->decode) {
            if (r->data && k->free_data) k->free_data(r->data);
            r->data = k->decode(r);
        }
        if (k->changed) k->changed(r);
        st.deltas++;
        break;
    }
    case RES_SAME:   /* what is here is current */
        st.sames++;
        if (r->ver && m->ver == r->ver) { answered(r, r->state == RS_READY || r->state == RS_ERROR || r->blob, "same"); r->state = RS_READY; r->refreshing = false; break; }   /* taken: still that version */
        /* not what is here (the copy went meanwhile): asked again from nothing, the core sends the data */
        if (r->subscribed) ask(r, r->sent_prio | RES_FRESH, 0);
        break;
    case RES_ERROR:
        free((char *)r->error);
        {   /* the core's reasons come as ids: in this language */
            char *raw = yb_strndup(m->blob ? m->blob : "", m->nblob);
            r->error = yb_strdup(core_text(raw));
            free(raw);
        }

        answered(r, r->state == RS_READY || r->blob, "error");
        r->state = RS_ERROR;   /* what came before stays, shown with the reason */
        r->retrying = m->seq == 1;
        r->refreshing = false;
        break;
    case RES_GONE:   /* its folder or thread went */
        r->asked_at = 0;
        if (kinds[r->key.kind].dropped) kinds[r->key.kind].dropped(r);
        drop_data(r);
        r->state = RS_IDLE;
        r->refreshing = false;
        break;
    default: break;
    }
}

void ui_res_note_ver(yc_rkey key, uint64_t ver) {
    ui_res *r = find(key);
    if (r && ver > r->ver) r->ver = ver;
}

/* The link to the core came back (link.h), or a new core answered (new_epoch): every key in use is subscribed
 * again at the frame's end; with a new core the versions held mean nothing there (a thread's index counts from its
 * own), so none is claimed: each comes again whole. The copies stay and are shown meanwhile (no skeletons). */
void ui_res_reconnected(bool new_epoch) {
    for (ui_res *r = list; r; r = r->next) {
        r->subscribed = false;
        if (new_epoch) { r->ver = 0; r->fresh_next = true; }
    }
    st.reconnects++;
}

/* batch 9: another environment current: the old core told the keys are let go of (on the link still current), and every
 * copy dropped -- the same key is another thing on another core (a root's id) -- the keys kept, idle, to be asked for
 * again on the new link */
void ui_res_switch(void) {
    for (ui_res *r = list; r; r = r->next) {
        if (yc_res_home_kind(r->key.kind)) continue;   /* this computer's: on the home link, the same whatever is current */
        if (r->subscribed) send_key(CMD_UNSUB, r, 0, 0);
        if (r->blob && kinds[r->key.kind].dropped) kinds[r->key.kind].dropped(r);
        drop_data(r);
        free((char *)r->error);
        r->error = NULL;
        r->state = RS_IDLE;
        r->subscribed = r->refreshing = r->retrying = r->fresh_next = r->refetch_next = false;
        r->asked_at = r->loading_since = 0;
        r->sent_prio = 0;
    }
    epoch = 0;
}

int ui_res_hello_pid;   /* main.c: this process's id, for the tray's "Restart the window" (core/clients.c) */

void ui_res_hello(void) {
    yc_msg *m = yc_msg_new(CMD_HELLO);
    m->i1 = YC_PROTO_VERSION;
    m->i2 = ui_res_hello_pid;
    m->s2 = yb_strdup("local");   /* this computer's window: its state is kept as "window" (core/clients.c) */
    if (send_fn) send_fn(m); else yc_msg_free(m);
}

/* the keys the last frame used that wait for data (none yet, or asked again and not answered): a scene's shot waits
 * for 0 (src/ui/test/scenes.c), so nothing in it is a placeholder. A walk of the slots: a test's, not every frame's */
int ui_res_pending(bool tell) {
    int n = 0;
    for (int i = 0; i < RES_SLOTS; i++) {
        ui_res *r = slots[i];
        if (!r || r == &tomb || r->used_frame + 1 < frame) continue;
        if (r->state == RS_LOADING || (r->state == RS_IDLE && r->subscribed) || r->asked_at > 0) {
            n++;
            if (tell) fprintf(stderr, "res: waiting kind=%d id=%lld path=%s state=%d asked=%d\n", r->key.kind, (long long)r->key.id, r->key.path ? r->key.path : "-", r->state, r->asked_at > 0);
        }
    }
    return n;
}

void ui_res_get_stats(ui_res_stats *out) {
    *out = st;
    out->keys = nkeys;
    out->keys_peak = keys_peak;
    out->decode_max = decode_max;
}
