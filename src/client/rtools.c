/* rtools.h */
#include "client/rtools.h"
#include "base/util.h"
#include "proto/route.h"
#include "proto/toolflow.h"
#include "yremote/proto/msg.h"
#include "yremote/session/node.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define PING_MS 50               /* while bytes go: the round trip asked this often ... */
#define PERIOD 0.25              /* ... the shortest of this long told to both ends' rates (libyremote's session/rate.h) */
#define REST 1.0                 /* nothing went for this long: no more pings */
#define PINGS 64                 /* their numbers' ring; an answer later than this many is not counted */

typedef struct {
    uint32_t seq;                /* the opening asked for */
    bool asked, open;
    yc_tflow f;
    bool full;                   /* the engine was told there is no room */
    uint64_t got, said;
    bool hold;                   /* the disk here is behind: nothing said to be taken */
} way;

struct yc_rtools {
    yc_rtools_cfg c;
    yr_tools *t;
    uv_mutex_t lock;             /* all below; held over c.send, never over a call into the engine */
    uv_cond_t wake;
    uv_thread_t th;
    bool ending, live;
    bool asleep;                 /* the pinger waits for bytes to go */
    way w[YC_TOOLCHS];
    double busy;                 /* when bytes last went */
    int npings;
    double sent_at[PINGS];
    double period, shortest;     /* s; shortest < 0: no answer in this one */
    yc_rtools_stats st;
};

static const uint8_t TAG[YC_TOOLCHS] = { YR_TAG_FILES, YR_TAG_FS, YR_TAG_FWD };
static int ch_of(int tag) { for (int i = 0; i < YC_TOOLCHS; i++) if (TAG[i] == tag) return i; return -1; }

static bool say(yc_rtools *t, int op, int ch, uint64_t ver, int i3, const void *b, size_t n) {   /* (locked) */
    yc_msg *m = yc_msg_new(CMD_TOOLS);
    m->i1 = op;
    m->i2 = ch;
    m->i3 = i3;
    m->seq = t->w[ch].seq;
    m->ver = ver;
    if (n) { m->blob = yb_malloc(n); memcpy(m->blob, b, n); m->nblob = n; }
    return t->c.send(t->c.u, m);
}

static void went(yc_rtools *t) {   /* (locked) bytes go: the pings with them */
    t->busy = yb_now();
    if (t->asleep) uv_cond_signal(&t->wake);
}

/* ---- the engine's hooks ---- */

static int e_send(void *u, int tag, const void *buf, size_t len) {
    yc_rtools *t = u;
    int ch = ch_of(tag), r = -1;
    if (ch < 0) return -1;
    uv_mutex_lock(&t->lock);
    way *w = &t->w[ch];
    if (t->live && w->open) {
        if (!yc_tflow_room(&w->f, len)) { w->full = true; r = 1; }
        else if (say(t, YC_TOOLS_BYTES, ch, 0, 0, buf, len)) {
            yc_tflow_sent(&w->f, len);
            t->st.out += len;
            went(t);
            r = 0;
        }
    }
    uv_mutex_unlock(&t->lock);
    return r;
}

static void e_want(void *u, int tag) {
    yc_rtools *t = u;
    int ch = ch_of(tag);
    if (ch < 0) return;
    uv_mutex_lock(&t->lock);
    if (t->live) {
        way *w = &t->w[ch];
        uint32_t seq = w->seq + 1;
        memset(w, 0, sizeof *w);
        w->seq = seq;
        w->asked = true;
        yc_tflow_init(&w->f, ch);
        yc_tflow_rtt(&w->f, t->st.rtt);
        say(t, YC_TOOLS_OPEN, ch, 0, 0, NULL, 0);
    }
    uv_mutex_unlock(&t->lock);
}

static void taken(yc_rtools *t, int ch) {   /* (locked) */
    way *w = &t->w[ch];
    if (!t->live || !w->open || w->hold || w->got - w->said < YC_TFLOW_SAY) return;
    w->said = w->got;
    say(t, YC_TOOLS_TAKEN, ch, w->said, 0, NULL, 0);
}

static void e_hold(void *u, int tag, bool on) {
    yc_rtools *t = u;
    int ch = ch_of(tag);
    if (ch < 0) return;
    uv_mutex_lock(&t->lock);
    t->w[ch].hold = on;
    taken(t, ch);
    uv_mutex_unlock(&t->lock);
}

static void e_fs(void *u, const yr_fs_reply *r) { yc_rtools *t = u; if (t->c.fs) t->c.fs(t->c.u, r); }
static void e_tasks(void *u) { yc_rtools *t = u; if (t->c.tasks) t->c.tasks(t->c.u); }
static void e_fwd(void *u) { yc_rtools *t = u; if (t->c.fwd) t->c.fwd(t->c.u); }

/* ---- the round trip ---- */

static void pinger(void *u) {
    yc_rtools *t = u;
    uv_mutex_lock(&t->lock);
    while (!t->ending) {
        double now = yb_now();
        bool open = t->w[0].open || t->w[1].open || t->w[2].open;
        if (!t->live || !open || now - t->busy > REST) { t->asleep = true; uv_cond_wait(&t->wake, &t->lock); t->asleep = false; t->period = yb_now(); t->shortest = -1; continue; }
        t->sent_at[t->npings % PINGS] = now;
        say(t, YC_TOOLS_PING, YC_TOOLCH_FS, 0, t->npings, NULL, 0);
        t->npings = (t->npings + 1) & 0x3fffffff;
        t->st.pings++;
        uv_cond_timedwait(&t->wake, &t->lock, (uint64_t)PING_MS * 1000000u);
        now = yb_now();
        if (now - t->period < PERIOD) continue;
        /* none answered in it: the oldest still out says how long it is at least (a way that stalled is told as slow) */
        double s = t->shortest;
        t->period = now;
        t->shortest = -1;
        if (s < 0) continue;
        int ms = (int)(s * 1000 + 0.5);
        if (ms < 1) ms = 1;
        t->st.rtt = ms;
        for (int i = 0; i < YC_TOOLCHS; i++) yc_tflow_rtt(&t->w[i].f, ms);
        say(t, YC_TOOLS_RTT, YC_TOOLCH_FS, 0, ms, NULL, 0);
        uv_mutex_unlock(&t->lock);
        yr_tools_rtt(t->t, ms);
        uv_mutex_lock(&t->lock);
    }
    uv_mutex_unlock(&t->lock);
}

/* ---- the program's ---- */

yc_rtools *yc_rtools_open(const yc_rtools_cfg *c) {
    yc_rtools *t = yb_calloc(1, sizeof *t);
    t->c = *c;
    t->shortest = -1;
    t->busy = -10 * REST;
    if (uv_mutex_init(&t->lock) || uv_cond_init(&t->wake)) abort();
    yr_tools_cfg tc = { .send = e_send, .want = e_want, .hold = e_hold, .fs = e_fs, .tasks = e_tasks, .fwd = e_fwd, .u = t };
    t->t = yr_tools_open(&tc);
    if (!t->t || uv_thread_create(&t->th, pinger, t)) abort();   /* (small and once an environment) */
    return t;
}

void yc_rtools_close(yc_rtools *t) {
    if (!t) return;
    uv_mutex_lock(&t->lock);
    for (int i = 0; i < YC_TOOLCHS; i++) if (t->live && t->w[i].asked) say(t, YC_TOOLS_CLOSE, i, 0, 0, NULL, 0);
    t->live = false;
    t->ending = true;
    uv_cond_signal(&t->wake);
    uv_mutex_unlock(&t->lock);
    uv_thread_join(&t->th);
    yr_tools_close(t->t);
    uv_cond_destroy(&t->wake);
    uv_mutex_destroy(&t->lock);
    free(t);
}

void yc_rtools_link(yc_rtools *t, bool live, bool can, int scope) {
    uint8_t no = !live ? 0 : !can ? YR_TOOL_UNAVAILABLE : scope < YC_SCOPE_FULL ? YR_TOOL_DENIED : 0;
    uv_mutex_lock(&t->lock);
    t->live = live;
    for (int i = 0; i < YC_TOOLCHS; i++) { uint32_t seq = t->w[i].seq; memset(&t->w[i], 0, sizeof t->w[i]); t->w[i].seq = seq; }
    t->st.rtt = 0;
    uv_mutex_unlock(&t->lock);
    yr_tools_link(t->t, live, no);
}

void yc_rtools_event(yc_rtools *t, const yc_msg *m) {
    int ch = m->i2;
    if (m->kind != EV_TOOLS || ch < 0 || ch >= YC_TOOLCHS) return;
    uv_mutex_lock(&t->lock);
    way *w = &t->w[ch];
    if (m->i1 == YC_TOOLS_PONG) {
        int age = t->npings - m->i3;
        if (m->i3 >= 0 && age > 0 && age <= PINGS) {
            double s = yb_now() - t->sent_at[m->i3 % PINGS];
            if (t->shortest < 0 || s < t->shortest) t->shortest = s;
        }
    }
    if (m->i1 == YC_TOOLS_PONG || !t->live || !w->asked || w->seq != (uint32_t)m->seq) { uv_mutex_unlock(&t->lock); return; }   /* (an earlier opening's) */
    bool opened = false, writable = false, closed = false, refused = false;
    switch (m->i1) {
    case YC_TOOLS_OPENED:
        if (!w->open) { w->open = opened = true; t->st.opened++; }
        break;
    case YC_TOOLS_REFUSED: w->asked = w->open = false; refused = true; t->st.refused++; break;
    case YC_TOOLS_CLOSE: w->asked = w->open = false; closed = true; break;
    case YC_TOOLS_TAKEN:
        if (!yc_tflow_taken(&w->f, m->ver, yb_now())) { say(t, YC_TOOLS_CLOSE, ch, 0, 0, NULL, 0); w->asked = w->open = false; closed = true; break; }
        t->st.win = t->w[YC_TOOLCH_FILES].f.win;
        if (w->full) { w->full = false; writable = true; }   /* (the engine tries; full again when it is) */
        break;
    default: break;
    }
    bool bytes = m->i1 == YC_TOOLS_BYTES && w->open && m->blob && m->nblob;
    if (bytes) { t->st.in += m->nblob; went(t); }
    uv_mutex_unlock(&t->lock);

    if (opened) yr_tools_opened(t->t, TAG[ch]);
    if (refused) yr_tools_refused(t->t, TAG[ch], m->i3 == YC_TOOLNO_SCOPE ? YR_TOOL_DENIED : m->i3 == YC_TOOLNO_CANNOT ? YR_TOOL_UNAVAILABLE : YR_TOOL_BUSY);
    if (closed) yr_tools_closed(t->t, TAG[ch]);
    if (writable) yr_tools_writable(t->t, TAG[ch]);
    if (!bytes) return;
    bool ok = yr_tools_bytes(t->t, TAG[ch], m->blob, m->nblob);
    uv_mutex_lock(&t->lock);
    if (w->seq == (uint32_t)m->seq && w->open) {
        w->got += m->nblob;
        if (ok) taken(t, ch);
        else { say(t, YC_TOOLS_CLOSE, ch, 0, 0, NULL, 0); w->asked = w->open = false; }
    }
    uv_mutex_unlock(&t->lock);
}

yr_tools *yc_rtools_engine(yc_rtools *t) { return t->t; }
void yc_rtools_get_stats(yc_rtools *t, yc_rtools_stats *s) { uv_mutex_lock(&t->lock); *s = t->st; uv_mutex_unlock(&t->lock); }
