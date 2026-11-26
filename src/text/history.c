/* Undo and redo by transactions. See text.h.
 *
 * As in Winc (https://github.com/DEEIX-AI/Winc, crates/winc-core/src/editing/edit.rs,
 * History and Transaction, Apache-2.0): one user action is one transaction,
 * and typing or deleting in a row merges into one undo step. Modified: C;
 * a merge window of one second; transactions carry their origin (the user or
 * an agent's thread) and never merge across origins. */
#include "text/text.h"
#include <stdlib.h>
#include <string.h>

#define MERGE_SECONDS 1.0

typedef struct {
    yc_edit *edits;
    size_t n, cap;
    size_t anchor0, caret0, anchor1, caret1;   /* the selection before and after */
    int kind;
    long long origin;
    double at;
} transaction;

struct yc_history {
    transaction *done, *undone;
    size_t ndone, capdone, nundone, capundone;
    transaction open;
    bool is_open;
    unsigned long version;
};

yc_history *yc_history_new(void) { return calloc(1, sizeof(yc_history)); }

static void tx_free(transaction *x) {
    for (size_t i = 0; i < x->n; i++) { free(x->edits[i].removed); free(x->edits[i].inserted); }
    free(x->edits);
    memset(x, 0, sizeof *x);
}

void yc_history_free(yc_history *h) {
    if (!h) return;
    for (size_t i = 0; i < h->ndone; i++) tx_free(&h->done[i]);
    for (size_t i = 0; i < h->nundone; i++) tx_free(&h->undone[i]);
    tx_free(&h->open);
    free(h->done);
    free(h->undone);
    free(h);
}

void yc_history_begin(yc_history *h, size_t anchor, size_t caret) {
    if (h->is_open) tx_free(&h->open);
    memset(&h->open, 0, sizeof h->open);
    h->open.anchor0 = anchor;
    h->open.caret0 = caret;
    h->is_open = true;
}

static char *copy(const char *s, size_t n) {
    char *d = malloc(n + 1);
    if (n) memcpy(d, s, n);
    d[n] = 0;
    return d;
}

void yc_history_replace(yc_history *h, yc_text *t, size_t at, size_t del, const char *ins, size_t n) {
    size_t len = yc_text_len(t);
    if (at > len) at = len;
    if (del > len - at) del = len - at;
    yc_edit e = { at, yc_text_dup(t, at, del), del, copy(ins, n), n };
    yc_text_replace(t, at, del, ins, n);
    transaction *x = &h->open;
    if (x->n == x->cap) { x->cap = x->cap ? x->cap * 2 : 4; x->edits = realloc(x->edits, sizeof *x->edits * x->cap); }
    x->edits[x->n++] = e;
}

static void push(transaction **list, size_t *n, size_t *cap, transaction *x) {
    if (*n == *cap) { *cap = *cap ? *cap * 2 : 32; *list = realloc(*list, sizeof **list * *cap); }
    (*list)[(*n)++] = *x;
}

void yc_history_commit(yc_history *h, size_t anchor, size_t caret, int kind, long long origin, double now) {
    if (!h->is_open) return;
    h->is_open = false;
    transaction x = h->open;
    memset(&h->open, 0, sizeof h->open);
    if (!x.n) { tx_free(&x); return; }
    x.anchor1 = anchor;
    x.caret1 = caret;
    x.kind = kind;
    x.origin = origin;
    x.at = now;
    for (size_t i = 0; i < h->nundone; i++) tx_free(&h->undone[i]);
    h->nundone = 0;
    h->version++;
    transaction *last = h->ndone ? &h->done[h->ndone - 1] : NULL;
    if (last && kind != YC_EDIT_OTHER && last->kind == kind && last->origin == origin && now - last->at < MERGE_SECONDS) {
        for (size_t i = 0; i < x.n; i++) {
            if (last->n == last->cap) { last->cap = last->cap ? last->cap * 2 : 4; last->edits = realloc(last->edits, sizeof *last->edits * last->cap); }
            last->edits[last->n++] = x.edits[i];
        }
        free(x.edits);
        last->anchor1 = anchor;
        last->caret1 = caret;
        last->at = now;
        return;
    }
    push(&h->done, &h->ndone, &h->capdone, &x);
}

bool yc_history_undo(yc_history *h, yc_text *t, size_t *anchor, size_t *caret, long long *origin) {
    if (!h->ndone) return false;
    transaction x = h->done[--h->ndone];
    for (size_t i = x.n; i-- > 0;) {
        yc_edit *e = &x.edits[i];
        yc_text_replace(t, e->at, e->ninserted, e->removed, e->nremoved);
    }
    if (anchor) *anchor = x.anchor0;
    if (caret) *caret = x.caret0;
    if (origin) *origin = x.origin;
    push(&h->undone, &h->nundone, &h->capundone, &x);
    h->version++;
    return true;
}

bool yc_history_redo(yc_history *h, yc_text *t, size_t *anchor, size_t *caret, long long *origin) {
    if (!h->nundone) return false;
    transaction x = h->undone[--h->nundone];
    for (size_t i = 0; i < x.n; i++) {
        yc_edit *e = &x.edits[i];
        yc_text_replace(t, e->at, e->nremoved, e->inserted, e->ninserted);
    }
    if (anchor) *anchor = x.anchor1;
    if (caret) *caret = x.caret1;
    if (origin) *origin = x.origin;
    x.at = 0;   /* a redone step does not take more typing */
    push(&h->done, &h->ndone, &h->capdone, &x);
    h->version++;
    return true;
}

bool yc_history_can_undo(const yc_history *h) { return h->ndone > 0; }
bool yc_history_can_redo(const yc_history *h) { return h->nundone > 0; }
unsigned long yc_history_version(const yc_history *h) { return h->version; }
