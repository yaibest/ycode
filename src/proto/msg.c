#include "proto/msg.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

yc_msg *yc_msg_new(int kind) {
    yc_msg *m = calloc(1, sizeof *m);
    if (!m) abort();   /* a small allocation: failing is fatal (CLAUDE.md) */
    m->kind = kind;
    return m;
}

void yc_msg_free(yc_msg *m) {
    if (!m) return;
    free(m->s1); free(m->s2); free(m->s3); free(m->s4);
    free(m->blob);
    free(m);
}

static char *dup_n(const char *s, size_t n) {
    if (!s) return NULL;
    char *c = malloc(n + 1);
    if (!c) abort();
    memcpy(c, s, n);
    c[n] = 0;
    return c;
}

yc_msg *yc_msg_clone(const yc_msg *m) {
    yc_msg *c = yc_msg_new(m->kind);
    *c = *m;
    c->next = NULL;
    int sized = m->kind == EV_TERM_DATA || m->kind == CMD_TERM_INPUT ? 0 : m->kind == CMD_SAVE_FILE ? 1 : -1;
    char *const *src[4] = { &m->s1, &m->s2, &m->s3, &m->s4 };
    char **dst[4] = { &c->s1, &c->s2, &c->s3, &c->s4 };
    for (int i = 0; i < 4; i++) *dst[i] = dup_n(*src[i], i == sized ? (size_t)(m->i1 > 0 ? m->i1 : 0) : *src[i] ? strlen(*src[i]) : 0);
    c->blob = dup_n(m->blob, m->nblob);
    return c;
}

void yc_msg_set_key(yc_msg *m, yc_rkey k) {
    m->i1 = k.kind;
    m->thread = k.id;
    m->i2 = k.n;
    free(m->s1);
    m->s1 = NULL;
    if (k.path) {
        size_t n = strlen(k.path);
        m->s1 = malloc(n + 1);
        if (!m->s1) abort();
        memcpy(m->s1, k.path, n + 1);
    }
}

yc_rkey yc_msg_key(const yc_msg *m) { return (yc_rkey){ m->i1, m->thread, m->i2, m->s1 }; }

bool yc_rkey_eq(yc_rkey a, yc_rkey b) {
    if (a.kind != b.kind || a.id != b.id || a.n != b.n) return false;
    if (!a.path || !b.path) return a.path == b.path;
    return !strcmp(a.path, b.path);
}

size_t yc_msg_bytes(const yc_msg *m) {
    /* the string that holds i1 bytes, which may have NULs in it: -1 none */
    int sized = m->kind == EV_TERM_DATA || m->kind == CMD_TERM_INPUT ? 0 : m->kind == CMD_SAVE_FILE ? 1 : -1;
    const char *s[4] = { m->s1, m->s2, m->s3, m->s4 };
    size_t n = sizeof *m + m->nblob;
    for (int i = 0; i < 4; i++) {
        if (i == sized) n += m->i1 > 0 ? (size_t)m->i1 : 0;
        else if (s[i]) n += strlen(s[i]);
    }
    return n;
}

struct yc_queue {
    uv_mutex_t lock;
    yc_msg *head, *tail;
    yc_queue_stats st;
};

yc_queue *yc_queue_new(void) {
    yc_queue *q = calloc(1, sizeof *q);
    if (!q) abort();
    uv_mutex_init(&q->lock);
    return q;
}

bool yc_queue_push(yc_queue *q, yc_msg *m) {
    m->next = NULL;
    size_t bytes = yc_msg_bytes(m);   /* outside the lock: the strings are the producer's until pushed */
    uv_mutex_lock(&q->lock);
    bool was_empty = q->head == NULL;
    if (q->tail) q->tail->next = m; else q->head = m;
    q->tail = m;
    q->st.count++;
    q->st.bytes += bytes;
    q->st.total++;
    if (q->st.count > q->st.peak_count) q->st.peak_count = q->st.count;
    if (q->st.bytes > q->st.peak_bytes) q->st.peak_bytes = q->st.bytes;
    uv_mutex_unlock(&q->lock);
    return was_empty;
}

yc_msg *yc_queue_take_all(yc_queue *q) {
    uv_mutex_lock(&q->lock);
    yc_msg *h = q->head;
    q->head = q->tail = NULL;
    q->st.count = q->st.bytes = 0;
    uv_mutex_unlock(&q->lock);
    return h;
}

void yc_queue_free(yc_queue *q) {
    if (!q) return;
    for (yc_msg *m = yc_queue_take_all(q), *n; m; m = n) { n = m->next; yc_msg_free(m); }
    uv_mutex_destroy(&q->lock);
    free(q);
}

void yc_queue_get_stats(yc_queue *q, yc_queue_stats *out) {
    uv_mutex_lock(&q->lock);
    *out = q->st;
    uv_mutex_unlock(&q->lock);
}

char *yc_t(const char *id, const char *a, const char *b) {
    if (b) return yb_printf("\x01%s\x1f%s\x1f%s", id, a ? a : "", b);
    if (a) return yb_printf("\x01%s\x1f%s", id, a);
    return yb_printf("\x01%s", id);
}

void yc_seltr_path(char *out, size_t cap, const char *lang, const char *text, size_t n) {
    if (n > YC_SELTR_IN) n = yb_utf8_cut(text, n, YC_SELTR_IN);
    uint64_t h = 1469598103934665603ull;   /* FNV-1a 64 */
    for (size_t i = 0; i < n; i++) { h ^= (unsigned char)text[i]; h *= 1099511628211ull; }
    yb_snprintf(out, cap, "%s:%016llx", lang ? lang : "", (unsigned long long)h);
}
