#include "client/term.h"
#include "base/util.h"
#include "proto/msg.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

/* one terminal: a ring of the bytes received and not taken yet. received is the offset just past the last byte
 * received, taken the offset just past the last byte the app read; the ring holds [taken, received) */
typedef struct {
    bool on, exited, closed;   /* closed: by a window (EV_TERM_EXIT i2), not ended by itself: the app's tab of it goes */
    int64_t root, at;           /* at: the root its shell starts in instead, 0 root */
    int idx, gen, status;
    uint64_t received, taken, acked;
    char *ring;
    size_t cap, head;   /* head: where taken's byte is in the ring */
    char why[200];
    unsigned long dropped;
} term;

static struct {
    uv_mutex_t lock;    /* the terminals: the loop writes, the app reads (term.h) */
    bool made;
    term t[YCC_TERMS_MAX];
    int next_gen;
} T;

static void ensure(void) { if (!T.made) { uv_mutex_init(&T.lock); T.made = true; } }

static term *find(int64_t root, int idx) {
    for (int i = 0; i < YCC_TERMS_MAX; i++) if (T.t[i].on && T.t[i].root == root && T.t[i].idx == idx) return &T.t[i];
    return NULL;
}

void ycc_term_reset(void) {
    ensure();
    uv_mutex_lock(&T.lock);
    for (int i = 0; i < YCC_TERMS_MAX; i++) free(T.t[i].ring);
    memset(T.t, 0, sizeof T.t);
    uv_mutex_unlock(&T.lock);
}

int ycc_term_open_slot(int64_t root, int idx, int64_t at, uint64_t *holds) {
    ensure();
    if (idx < 0 || idx >= YC_TERMS) return -1;
    char *ring = NULL;
    uv_mutex_lock(&T.lock);
    term *x = find(root, idx);
    if (x && !x->exited) { *holds = x->received; int g = x->gen; uv_mutex_unlock(&T.lock); return g; }   /* open: attach again */
    if (!x) for (int i = 0; i < YCC_TERMS_MAX && !x; i++) if (!T.t[i].on) x = &T.t[i];
    if (!x) { uv_mutex_unlock(&T.lock); return -1; }
    uv_mutex_unlock(&T.lock);
    ring = malloc(YCC_TERM_KEEP);   /* (outside the lock: no large allocation under it) */
    if (!ring) abort();
    uv_mutex_lock(&T.lock);
    free(x->ring);
    memset(x, 0, sizeof *x);
    x->on = true;
    x->root = root;
    x->idx = idx;
    x->at = at;
    x->gen = ++T.next_gen;
    x->ring = ring;
    x->cap = YCC_TERM_KEEP;
    *holds = 0;
    int g = x->gen;
    uv_mutex_unlock(&T.lock);
    return g;
}

bool ycc_term_data(int64_t root, int idx, int gen, uint64_t at, const char *data, size_t n) {
    ensure();
    uv_mutex_lock(&T.lock);
    term *x = find(root, idx);
    if (!x || x->gen != gen) { uv_mutex_unlock(&T.lock); return false; }
    if (at < x->received) {   /* sent again after the link came back: what is here already is not kept twice */
        uint64_t skip = x->received - at;
        if (skip >= n) { uv_mutex_unlock(&T.lock); return true; }
        data += skip; n -= (size_t)skip; at += skip;
    }
    if (n > x->cap) { data += n - x->cap; at += n - x->cap; n = x->cap; }   /* more than it holds at once: only the
                                                                            * latest; the rest is a gap, below */
    if (at > x->received) {   /* a gap (the core's ring had moved past it): what was lost is skipped, and what was held
                               * before it goes too, so the ring stays one run of bytes from taken on; counted */
        x->dropped += (unsigned long)(at - x->taken);
        x->taken = x->received = at;
        x->head = 0;
    }
    size_t held = (size_t)(x->received - x->taken);
    if (held + n > x->cap) {   /* full (the app has not read a credit's worth): the oldest go */
        size_t drop = held + n - x->cap;
        x->head = (x->head + drop) % x->cap;
        x->taken += drop;
        x->dropped += (unsigned long)drop;
        held -= drop;
    }
    size_t tail = (x->head + held) % x->cap;
    size_t first = n < x->cap - tail ? n : x->cap - tail;
    memcpy(x->ring + tail, data, first);
    memcpy(x->ring, data + first, n - first);
    x->received += n;
    uv_mutex_unlock(&T.lock);
    return true;
}

void ycc_term_exit(int64_t root, int idx, int gen, int status, const char *why, bool closed) {
    ensure();
    uv_mutex_lock(&T.lock);
    term *x = find(root, idx);
    if (x && x->gen == gen) {
        x->exited = true;
        x->closed = closed;
        x->status = status;
        yb_snprintf(x->why, sizeof x->why, "%s", why ? why : "");
    }
    uv_mutex_unlock(&T.lock);
}

void ycc_term_close_slot(int64_t root, int idx) {
    ensure();
    char *ring = NULL;
    uv_mutex_lock(&T.lock);
    term *x = find(root, idx);
    if (x) { ring = x->ring; memset(x, 0, sizeof *x); }
    uv_mutex_unlock(&T.lock);
    free(ring);
}

int ycc_term_list(int64_t *roots, int *idxs, int64_t *ats, int *gens, uint64_t *holds, int cap) {
    ensure();
    int n = 0;
    uv_mutex_lock(&T.lock);
    for (int i = 0; i < YCC_TERMS_MAX && n < cap; i++)
        if (T.t[i].on && !T.t[i].exited) { roots[n] = T.t[i].root; idxs[n] = T.t[i].idx; ats[n] = T.t[i].at; gens[n] = T.t[i].gen; holds[n] = T.t[i].received; n++; }
    uv_mutex_unlock(&T.lock);
    return n;
}

size_t ycc_term_take(int64_t root, int idx, char *out, size_t cap, uint64_t *from, bool *exited, int *status, uint64_t *ack, int *gen) {
    ensure();
    *ack = 0;
    uv_mutex_lock(&T.lock);
    term *x = find(root, idx);
    if (!x) { uv_mutex_unlock(&T.lock); if (exited) *exited = true; if (status) *status = -1; return 0; }
    if (exited) *exited = x->exited;
    if (status) *status = x->status;
    if (gen) *gen = x->gen;
    size_t held = (size_t)(x->received - x->taken), n = held < cap ? held : cap;
    size_t first = n < x->cap - x->head ? n : x->cap - x->head;
    memcpy(out, x->ring + x->head, first);
    memcpy(out + first, x->ring, n - first);
    x->head = (x->head + n) % x->cap;
    x->taken += n;
    if (from) *from = x->taken;
    if (x->taken / YC_TERM_ACK_STEP_REMOTE != x->acked / YC_TERM_ACK_STEP_REMOTE || (n && x->taken == x->received && x->taken - x->acked >= 1024)) {
        *ack = x->taken;   /* (each step, and when caught up: the core goes on reading a shell that was held) */
        x->acked = x->taken;
    }
    uv_mutex_unlock(&T.lock);
    return n;
}

bool ycc_term_info_of(int64_t root, int idx, ycc_term_info *out) {
    ensure();
    memset(out, 0, sizeof *out);
    uv_mutex_lock(&T.lock);
    term *x = find(root, idx);
    if (x) {
        out->open = true;
        out->exited = x->exited;
        out->closed = x->closed;
        out->status = x->status;
        out->gen = x->gen;
        out->received = x->received;
        out->taken = x->taken;
        out->buffered = (size_t)(x->received - x->taken);
        out->dropped = x->dropped;
        memcpy(out->why, x->why, sizeof out->why);
    }
    uv_mutex_unlock(&T.lock);
    return x != NULL;
}

/* One reply a terminal emulator sends its program on its own, at s (n bytes): its length, 0 when it is not one. Replies
 * are what no key makes: device attributes (CSI ? / > ... c), a mode's report (CSI ... $ y), the keyboard flags (CSI ? ...
 * u), the status (CSI ... n), the cursor's position (CSI row ; col R, but not CSI 1 ; 2..16 R: F3 with a modifier),
 * window reports (CSI ... t), focus in and out (CSI I, CSI O), and every OSC (ended by BEL or ST) and DCS (ST). */
static size_t reply_len(const unsigned char *s, size_t n) {
    if (n < 3 || s[0] != 0x1b) return 0;
    if (s[1] == ']' || s[1] == 'P') {
        for (size_t i = 2; i < n; i++) {
            if (s[1] == ']' && s[i] == 0x07) return i + 1;
            if (s[i] == 0x1b) return i + 1 < n && s[i + 1] == '\\' ? i + 2 : 0;
        }
        return 0;   /* (not ended: not one whole) */
    }
    if (s[1] != '[') return 0;
    size_t i = 2;
    unsigned char lead = 0;
    if (s[i] == '?' || s[i] == '>' || s[i] == '=') lead = s[i++];
    size_t from = i;
    int semis = 0;
    while (i < n && ((s[i] >= '0' && s[i] <= '9') || s[i] == ';')) semis += s[i++] == ';';
    size_t params = i - from;
    bool dollar = i < n && s[i] == '$';
    if (dollar) i++;
    if (i >= n) return 0;
    switch (s[i]) {
    case 'c': return (lead == '?' || lead == '>') && !dollar ? i + 1 : 0;
    case 'y': return dollar ? i + 1 : 0;
    case 'u': return lead == '?' && !dollar ? i + 1 : 0;
    case 'n': case 't': return !lead && !dollar && params ? i + 1 : 0;
    case 'I': case 'O': return !lead && !dollar && !params ? i + 1 : 0;
    case 'R': {
        if (dollar || (lead && lead != '?') || semis < 1) return 0;
        if (!lead && semis == 1 && params >= 3 && s[from] == '1' && s[from + 1] == ';') {   /* row 1: F3 with a modifier, or a column past 16 */
            int col = atoi((const char *)s + from + 2);
            if (col >= 2 && col <= 16) return 0;
        }
        return i + 1;
    }
    default: return 0;
    }
}

bool ycc_term_looks_reply(const char *s, size_t n) {
    if (!s || !n) return false;
    for (size_t at = 0; at < n;) {
        size_t k = reply_len((const unsigned char *)s + at, n - at);
        if (!k) return false;
        at += k;
    }
    return true;
}
