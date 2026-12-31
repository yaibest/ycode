/* chan.h */
#include "proto/chan.h"
#include "proto/wire.h"
#include <stdlib.h>
#include <string.h>

void yc_chan_head(char out[5], int channel, uint32_t len) {
    out[0] = (char)channel;
    for (int i = 0; i < 4; i++) out[1 + i] = (char)(len >> (8 * i));
}

bool yc_chan_read(yc_chan_reader *r, const char *data, size_t n, void (*on)(void *u, int channel, const char *p, size_t len), void *u) {
    if (n) {
        if (r->len + n > (size_t)YC_CH_RECORD_MAX + 5) return false;
        if (r->len + n > r->cap) {
            size_t cap = r->cap ? r->cap : 65536;
            while (cap < r->len + n) cap *= 2;
            char *p = realloc(r->p, cap);
            if (!p) return false;
            r->p = p;
            r->cap = cap;
        }
        memcpy(r->p + r->len, data, n);
        r->len += n;
    }
    size_t at = 0;
    while (r->len - at >= 5) {
        unsigned ch = (unsigned char)r->p[at];
        uint32_t len = 0;
        for (int i = 0; i < 4; i++) len |= (uint32_t)(unsigned char)r->p[at + 1 + i] << (8 * i);
        if ((ch >= YC_CH_COUNT && ch != YC_CH_CREDIT) || len > YC_CH_RECORD_MAX || (ch == YC_CH_CREDIT && len != 5)) return false;
        if (r->len - at - 5 < len) break;
        on(u, (int)ch, r->p + at + 5, len);
        at += 5 + (size_t)len;
    }
    if (at) { memmove(r->p, r->p + at, r->len - at); r->len -= at; }
    if (!r->len && r->cap > (1u << 20)) { free(r->p); r->p = NULL; r->cap = 0; }
    return true;
}

void yc_chan_reader_free(yc_chan_reader *r) { free(r->p); memset(r, 0, sizeof *r); }

static uint64_t mix(uint64_t h, uint64_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); return h; }

uint64_t yc_chan_key(const yc_msg *m) {
    switch (m->kind) {
    case EV_RES: {
        uint64_t h = mix(mix(mix(1, (uint64_t)m->i1), (uint64_t)m->thread), (uint64_t)m->i2);
        for (const char *p = m->s1; p && *p; p++) h = mix(h, (unsigned char)*p);
        if (m->i1 == RK_ITEMS) h = mix(2, (uint64_t)m->thread);   /* a thread's index and its items' changes: one stream */
        return h ? h : 1;
    }
    case EV_ITEM: case EV_APPEND: case EV_TRUNCATE: { uint64_t h = mix(2, (uint64_t)m->thread); return h ? h : 1; }
    default: return 0;
    }
}

int yc_chan_pick(const yc_chan_sticky *st, const yc_msg *m, size_t n) {
    if (m->kind == EV_TERM_DATA || m->kind == EV_TERM_EXIT) return YC_CH_TERM;
    if (m->kind == EV_TOOLS) {   /* one channel each, from its OPENED to its CLOSE: in order, and a client that has a file's OPENED has the bulk channel (client/link_npf.c) */
        bool way = m->i1 == YC_TOOLS_OPENED || m->i1 == YC_TOOLS_BYTES || m->i1 == YC_TOOLS_CLOSE;
        return !way ? YC_CH_MAIN : m->i2 == YC_TOOLCH_FILES ? YC_CH_BULK : m->i2 == YC_TOOLCH_FWD ? YC_CH_TERM : YC_CH_MAIN;
    }
    uint64_t key = yc_chan_key(m);
    bool bulk = n > YC_CH_BULK_FROM;
    if (!bulk && key) {
        if (st->overflow && st->handed < st->written) bulk = true;
        for (int i = 0; i < st->n && !bulk; i++) if (st->keys[i].key == key && st->keys[i].upto > st->handed) bulk = true;
    }
    return bulk ? YC_CH_BULK : YC_CH_MAIN;
}

void yc_chan_wrote(yc_chan_sticky *st, const yc_msg *m, size_t bytes) {
    st->written += bytes;
    uint64_t key = yc_chan_key(m);
    if (!key) return;
    int i = 0;   /* followed until its bytes are handed over */
    while (i < st->n && st->keys[i].key != key) i++;
    if (i < st->n) st->keys[i].upto = st->written;
    else if (st->n < YC_CH_STICKY) st->keys[st->n++] = (yc_chan_sticky_key){ key, st->written };
    else st->overflow = true;
}

void yc_chan_handed(yc_chan_sticky *st, uint64_t bytes) {
    st->handed += bytes;
    int k = 0;
    for (int i = 0; i < st->n; i++) if (st->keys[i].upto > st->handed) st->keys[k++] = st->keys[i];
    st->n = k;
    if (st->handed >= st->written) st->overflow = false;
}
