/* hold.h: a slow remote client's events, merged. */
#include "proto/hold.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

static size_t cost(const yc_msg *m) { return yc_msg_bytes(m) + m->nblob + 64; }

/* a kind that is an object's whole state as it is now: the newest replaces an older one of the same object */
static bool state_kind(int kind) {
    switch (kind) {
    case EV_THREAD: case EV_STATUS: case EV_SUMMARY: case EV_CONFIG: case EV_USAGE: case EV_COMMANDS: case EV_CHECKPOINTS:
    case EV_MARKS: case EV_QUEUE: case EV_WORKTREE: case EV_AGENT_NEXT: case EV_PROJECT: case EV_PROJECT_SUMMARY:
    case EV_SETTINGS: case EV_CLIENTS: case EV_BOT: case EV_SPACES: case EV_TREES: case EV_GROUP: case EV_LEAD:
        return true;
    default:
        return false;
    }
}

static bool same_object(const yc_msg *a, const yc_msg *b) {
    if (a->kind != b->kind) return false;
    switch (a->kind) {
    case EV_SETTINGS: case EV_CLIENTS: case EV_SPACES: return true;
    case EV_BOT: return a->ver == b->ver;
    case EV_PROJECT: case EV_PROJECT_SUMMARY: case EV_GROUP: case EV_LEAD: return a->project == b->project;
    default: return a->thread == b->thread;
    }
}

static bool same_key(const yc_msg *a, const yc_msg *b) {
    if (a->kind != EV_RES || b->kind != EV_RES || a->i1 != b->i1 || a->thread != b->thread || a->i2 != b->i2) return false;
    if (!a->s1 || !b->s1) return !a->s1 && !b->s1;
    return !strcmp(a->s1, b->s1);
}

static void unlink_msg(yc_hold *h, yc_msg *prev, yc_msg *m) {
    if (prev) prev->next = m->next; else h->head = m->next;
    if (h->tail == m) h->tail = prev;
    h->bytes -= cost(m);
    h->count--;
    h->merged++;
    yc_msg_free(m);
}

static void append(yc_hold *h, yc_msg *m) {
    m->next = NULL;
    if (h->tail) h->tail->next = m; else h->head = m;
    h->tail = m;
    h->bytes += cost(m);
    h->count++;
}

static void join_text(yc_msg *into, const char *more) {
    size_t a = into->s1 ? strlen(into->s1) : 0, b = more ? strlen(more) : 0;
    char *s = malloc(a + b + 1);
    if (!s) abort();
    if (a) memcpy(s, into->s1, a);
    if (b) memcpy(s + a, more, b);
    s[a + b] = 0;
    free(into->s1);
    into->s1 = s;
}

bool yc_hold_push(yc_hold *h, yc_msg *m) {
    m->next = NULL;
    if (m->kind == EV_APPEND) {   /* onto the last held event of its thread, when it is the same item's */
        yc_msg *last = NULL;
        for (yc_msg *x = h->head; x; x = x->next)
            if ((x->kind == EV_ITEM || x->kind == EV_APPEND || x->kind == EV_TRUNCATE) && x->thread == m->thread) last = x;
        if (last && (last->kind == EV_ITEM || last->kind == EV_APPEND) && last->seq == m->seq) {
            size_t before = cost(last);
            join_text(last, m->s1);
            last->ver = m->ver;
            h->bytes += cost(last) - before;
            h->merged++;
            yc_msg_free(m);
            return h->bytes <= YC_HOLD_MAX;
        }
    } else if (m->kind == EV_ITEM) {   /* the item's held steps since its thread's last truncation: superseded */
        yc_msg *cut = NULL;
        for (yc_msg *x = h->head; x; x = x->next) if (x->kind == EV_TRUNCATE && x->thread == m->thread) cut = x;
        yc_msg *prev = cut, *x = cut ? cut->next : h->head;
        while (x) {
            yc_msg *n = x->next;
            if ((x->kind == EV_ITEM || x->kind == EV_APPEND) && x->thread == m->thread && x->seq == m->seq) unlink_msg(h, prev, x);
            else prev = x;
            x = n;
        }
    } else if (m->kind == EV_RES && m->i3 == RES_SNAP) {   /* a snapshot: the key's held ones before it are old */
        yc_msg *prev = NULL, *x = h->head;
        while (x) {
            yc_msg *n = x->next;
            if (same_key(x, m)) unlink_msg(h, prev, x);
            else prev = x;
            x = n;
        }
    } else if (state_kind(m->kind)) {   /* replaced where it is */
        for (yc_msg *x = h->head, *prev = NULL; x; prev = x, x = x->next) {
            if (!same_object(x, m)) continue;
            m->next = x->next;
            if (prev) prev->next = m; else h->head = m;
            if (h->tail == x) h->tail = m;
            h->bytes = h->bytes - cost(x) + cost(m);
            h->merged++;
            yc_msg_free(x);
            return h->bytes <= YC_HOLD_MAX;
        }
    }
    append(h, m);
    return h->bytes <= YC_HOLD_MAX;
}

yc_msg *yc_hold_take(yc_hold *h) {
    yc_msg *m = h->head;
    if (!m) return NULL;
    h->head = m->next;
    if (!h->head) h->tail = NULL;
    m->next = NULL;
    h->bytes -= cost(m);
    h->count--;
    return m;
}

void yc_hold_free(yc_hold *h) {
    for (yc_msg *m; (m = yc_hold_take(h)); ) yc_msg_free(m);
    memset(h, 0, sizeof *h);
}
