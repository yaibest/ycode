/* A piece table in a treap. See text.h. */
#include "text/text.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PIECE_MAX (64u << 10)     /* original and inserted text in pieces of at most this many bytes */
#define BLOCK (256u << 10)        /* inserted text lives in blocks of this size, never moved */

typedef struct {
    int refs;
    char *owned;                  /* the original when it was copied */
    char **blocks;                /* inserted text */
    size_t nblocks, cap, used;    /* used: bytes of the last block */
} store;

typedef struct node {
    struct node *l, *r;
    uint32_t prio;
    const char *p;                /* the piece's bytes */
    size_t len, nl;               /* its length and line breaks */
    size_t sum_len, sum_nl;       /* of the subtree */
} node;

struct yc_text {
    store *s;
    node *root;
    uint32_t seed;
    yc_text_listener listener;
    void *listener_user;
};

void yc_text_listen(yc_text *t, yc_text_listener fn, void *user) { t->listener = fn; t->listener_user = user; }

static uint32_t rnd(yc_text *t) {
    t->seed ^= t->seed << 13;
    t->seed ^= t->seed >> 17;
    t->seed ^= t->seed << 5;
    return t->seed;
}

static size_t count_nl(const char *p, size_t n) {
    size_t k = 0;
    for (const char *e = p + n; (p = memchr(p, '\n', (size_t)(e - p))) != NULL; p++) k++;
    return k;
}

static void fix(node *x) {
    x->sum_len = x->len + (x->l ? x->l->sum_len : 0) + (x->r ? x->r->sum_len : 0);
    x->sum_nl = x->nl + (x->l ? x->l->sum_nl : 0) + (x->r ? x->r->sum_nl : 0);
}

static node *mk(yc_text *t, const char *p, size_t len) {
    node *x = calloc(1, sizeof *x);
    x->prio = rnd(t);
    x->p = p;
    x->len = len;
    x->nl = count_nl(p, len);
    fix(x);
    return x;
}

static node *merge(node *a, node *b) {
    if (!a) return b;
    if (!b) return a;
    if (a->prio > b->prio) { a->r = merge(a->r, b); fix(a); return a; }
    b->l = merge(a, b->l);
    fix(b);
    return b;
}

/* left gets the first `at` bytes, a piece cut in two if needed */
static void split(yc_text *t, node *x, size_t at, node **left, node **right) {
    if (!x) { *left = *right = NULL; return; }
    size_t ll = x->l ? x->l->sum_len : 0;
    if (at <= ll) {
        split(t, x->l, at, left, &x->l);
        fix(x);
        *right = x;
    } else if (at >= ll + x->len) {
        split(t, x->r, at - ll - x->len, &x->r, right);
        fix(x);
        *left = x;
    } else {
        size_t k = at - ll;
        /* x keeps its left subtree and the first k bytes; the tail takes the
         * rest and the right subtree, with x's priority so the heap order holds */
        node *tail = mk(t, x->p + k, x->len - k);
        tail->prio = x->prio;
        tail->r = x->r;
        fix(tail);
        x->r = NULL;
        x->len = k;
        x->nl = count_nl(x->p, k);
        fix(x);
        *left = x;
        *right = tail;
    }
}

static void free_tree(node *x) {
    if (!x) return;
    free_tree(x->l);
    free_tree(x->r);
    free(x);
}

static void release(store *s) {
    if (--s->refs) return;
    for (size_t i = 0; i < s->nblocks; i++) free(s->blocks[i]);
    free(s->blocks);
    free(s->owned);
    free(s);
}

/* a tree of pieces of at most PIECE_MAX bytes over p[0..n) */
static node *pieces(yc_text *t, const char *p, size_t n) {
    node *root = NULL;
    for (size_t at = 0; at < n;) {
        size_t k = n - at < PIECE_MAX ? n - at : PIECE_MAX;
        root = merge(root, mk(t, p + at, k));
        at += k;
    }
    return root;
}

yc_text *yc_text_new(const char *data, size_t len, bool borrow) {
    yc_text *t = calloc(1, sizeof *t);
    t->s = calloc(1, sizeof *t->s);
    t->s->refs = 1;
    t->seed = 2463534242u;
    const char *p = data;
    if (!borrow && len) {
        t->s->owned = malloc(len);
        memcpy(t->s->owned, data, len);
        p = t->s->owned;
    }
    t->root = pieces(t, p, len);
    return t;
}

static node *copy_tree(const node *x) {
    if (!x) return NULL;
    node *y = malloc(sizeof *y);
    *y = *x;
    y->l = copy_tree(x->l);
    y->r = copy_tree(x->r);
    return y;
}

yc_text *yc_text_clone(const yc_text *t) {
    yc_text *c = calloc(1, sizeof *c);
    c->s = t->s;
    c->s->refs++;
    c->seed = t->seed ^ 0x9E3779B9u;
    c->root = copy_tree(t->root);
    return c;
}

void yc_text_free(yc_text *t) {
    if (!t) return;
    free_tree(t->root);
    release(t->s);
    free(t);
}

size_t yc_text_len(const yc_text *t) { return t->root ? t->root->sum_len : 0; }
size_t yc_text_lines(const yc_text *t) { return (t->root ? t->root->sum_nl : 0) + 1; }

/* the byte offset just after the k-th line break (k from 1), or NONE */
static size_t after_break(const yc_text *t, size_t k) {
    const node *x = t->root;
    size_t base = 0;
    while (x) {
        size_t lnl = x->l ? x->l->sum_nl : 0;
        if (k <= lnl) { x = x->l; continue; }
        k -= lnl;
        size_t ll = x->l ? x->l->sum_len : 0;
        if (k <= x->nl) {
            const char *p = x->p;
            for (size_t i = 0; i < k; i++) p = (const char *)memchr(p, '\n', (size_t)(x->p + x->len - p)) + 1;
            return base + ll + (size_t)(p - x->p);
        }
        k -= x->nl;
        base += ll + x->len;
        x = x->r;
    }
    return (size_t)-1;
}

size_t yc_text_line_start(const yc_text *t, size_t line) {
    if (line == 0) return 0;
    if (line >= yc_text_lines(t)) return yc_text_len(t);
    return after_break(t, line);
}

size_t yc_text_line_end(const yc_text *t, size_t line) {
    if (line + 1 >= yc_text_lines(t)) return yc_text_len(t);
    return after_break(t, line + 1) - 1;
}

size_t yc_text_line_of(const yc_text *t, size_t offset) {
    const node *x = t->root;
    size_t line = 0;
    if (offset > yc_text_len(t)) offset = yc_text_len(t);
    while (x) {
        size_t ll = x->l ? x->l->sum_len : 0;
        if (offset < ll) { x = x->l; continue; }
        line += x->l ? x->l->sum_nl : 0;
        offset -= ll;
        if (offset < x->len) return line + count_nl(x->p, offset);
        line += x->nl;
        offset -= x->len;
        x = x->r;
    }
    return line;
}

typedef struct { size_t at, n; yc_text_piece_fn fn; void *user; bool stop; } walk;

static void each(const node *x, size_t base, walk *w) {
    if (!x || w->stop) return;
    size_t ll = x->l ? x->l->sum_len : 0;
    size_t end = w->at + w->n;
    if (w->at < base + ll) each(x->l, base, w);
    if (w->stop) return;
    size_t ps = base + ll, pe = ps + x->len;
    if (pe > w->at && ps < end) {
        size_t a = w->at > ps ? w->at - ps : 0, b = end < pe ? end - ps : x->len;
        if (!w->fn(w->user, x->p + a, b - a)) { w->stop = true; return; }
    }
    if (end > pe) each(x->r, pe, w);
}

void yc_text_each(const yc_text *t, size_t at, size_t n, yc_text_piece_fn fn, void *user) {
    size_t len = yc_text_len(t);
    if (at >= len || !n) return;
    if (n > len - at) n = len - at;
    walk w = { at, n, fn, user, false };
    each(t->root, 0, &w);
}

typedef struct { char *out; size_t n; } copy_to;
static bool copy_piece(void *user, const char *b, size_t n) {
    copy_to *c = user;
    memcpy(c->out + c->n, b, n);
    c->n += n;
    return true;
}

size_t yc_text_read(const yc_text *t, size_t at, size_t n, char *out) {
    copy_to c = { out, 0 };
    yc_text_each(t, at, n, copy_piece, &c);
    return c.n;
}

char *yc_text_dup(const yc_text *t, size_t at, size_t n) {
    size_t len = yc_text_len(t);
    if (at > len) at = len;
    if (n > len - at) n = len - at;
    char *s = malloc(n + 1);
    s[yc_text_read(t, at, n, s)] = 0;
    return s;
}

int yc_text_byte(const yc_text *t, size_t at) {
    char c;
    return yc_text_read(t, at, 1, &c) ? (unsigned char)c : -1;
}

/* the inserted bytes go to the end of the blocks; a block is never moved */
static const char *keep(yc_text *t, const char *ins, size_t n, size_t *got) {
    store *s = t->s;
    if (!s->nblocks || s->used == BLOCK) {
        if (s->nblocks == s->cap) { s->cap = s->cap ? s->cap * 2 : 8; s->blocks = realloc(s->blocks, sizeof *s->blocks * s->cap); }
        s->blocks[s->nblocks++] = malloc(BLOCK);
        s->used = 0;
    }
    size_t room = BLOCK - s->used, k = n < room ? n : room;
    char *p = s->blocks[s->nblocks - 1] + s->used;
    memcpy(p, ins, k);
    s->used += k;
    *got = k;
    return p;
}

void yc_text_replace(yc_text *t, size_t at, size_t del, const char *ins, size_t n) {
    size_t len = yc_text_len(t);
    if (at > len) at = len;
    if (del > len - at) del = len - at;
    if (t->listener) {
        size_t lines = 0;
        for (size_t i = 0; i < n; i++) lines += ins[i] == '\n';
        t->listener(t->listener_user, t, at, del, lines);
    }
    node *a, *b, *c;
    split(t, t->root, at, &a, &b);
    split(t, b, del, &b, &c);
    free_tree(b);
    node *mid = NULL;
    for (size_t done = 0; done < n;) {
        size_t got;
        const char *p = keep(t, ins + done, n - done, &got);
        for (size_t k = 0; k < got;) {   /* pieces of at most PIECE_MAX */
            size_t m = got - k < PIECE_MAX ? got - k : PIECE_MAX;
            mid = merge(mid, mk(t, p + k, m));
            k += m;
        }
        done += got;
    }
    t->root = merge(merge(a, mid), c);
}
