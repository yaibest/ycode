/* What each item waits for (lead.h, docs/design/lead/worklist.md WL3, WL5). One function says it to the person and decides
 * what is started: those that it calls "now" are, no other, so nothing says it starts at once and then does not. Pure. */
#include "core/lead/lead.h"
#include <string.h>

yc_work *yc_lead_work(const yc_lead *l, int64_t id) {
    for (int i = 0; id > 0 && i < l->nworks; i++) if (l->works[i]->id == id) return l->works[i];
    return NULL;
}

int yc_lead_mode(const yc_lead *l) { return l->thread ? l->mode : YC_LEAD_HAND; }
int yc_lead_paused(const yc_lead *l) { return l->paused ? YC_LEAD_PAUSED : l->nstuck == YC_LEAD_ROW ? YC_LEAD_BROKEN : YC_LEAD_GOES; }
bool yc_lead_by_hand(const yc_lead *l) { return yc_lead_mode(l) == YC_LEAD_HAND || yc_lead_paused(l); }

int yc_lead_together(const yc_lead *l) { return l->together < 1 ? 1 : l->together > YC_LEAD_TOGETHER ? YC_LEAD_TOGETHER : l->together; }

/* being done and going on by itself: one that waits for the person takes no place of the others' */
static bool running(const yc_work *w) { return (w->state == YC_WORK_DOING || w->state == YC_WORK_CHECK) && !w->permit && !(w->flags & (YC_WORKF_TAKEN | YC_WORKF_HALT)); }

int yc_lead_running(const yc_lead *l) {
    int n = 0;
    for (int i = 0; i < l->nworks; i++) n += running(l->works[i]);
    return n;
}

static bool path_in(const char *in, size_t nin, const char *p, size_t n) {   /* p is in, or is in it */
    while (nin && in[nin - 1] == '/') nin--;
    while (n && p[n - 1] == '/') n--;
    return !nin || (n >= nin && !strncmp(p, in, nin) && (n == nin || p[nin] == '/'));
}

/* they change the same: in one repository, unless both say what they touch and no path of one holds one of the other's */
static bool clash(const yc_work *a, const yc_work *b) {
    if (a->project != b->project) return false;
    if (a->plain || b->plain || !a->touches || !b->touches) return true;
    for (const char *p = a->touches; *p; p += strcspn(p, "\n"), p += *p == '\n')
        for (const char *q = b->touches; *q; q += strcspn(q, "\n"), q += *q == '\n') {
            size_t np = strcspn(p, "\n"), nq = strcspn(q, "\n");
            if (path_in(p, np, q, nq) || path_in(q, nq, p, np)) return true;
        }
    return false;
}

/* what is to be decided of it: by the main conversation; the person's when there is none, or it said nothing though it was told twice */
static int decides(const yc_lead *l, const yc_work *w) { return l->thread && !(w->flags & YC_WORKF_SILENT) ? YC_FOR_LEAD : YC_FOR_PERSON; }

/* It is to be merged. One of a project at a time, in their order, and none while another one's conversation looks at what came in with the main branch: that would move under it, and it
 * would have to look again */
static yc_wait to_merge(const yc_lead *l, const yc_work *w) {
    if (w->land == YC_LAND_BUSY) return (yc_wait){ YC_FOR_APP, YC_WAIT_BUSY, 0 };
    if (w->land) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_UNMERGED, 0 };
    bool before = true;
    for (int i = 0; i < l->nworks; i++) {
        const yc_work *x = l->works[i];
        if (x == w) { before = false; continue; }
        if (x->project != w->project || (x->flags & YC_WORKF_TAKEN) || x->permit) continue;
        if ((x->state == YC_WORK_DOING && (x->flags & YC_WORKF_CATCH) && running(x) && !x->until) || (before && x->state == YC_WORK_DONE && (x->flags & YC_WORKF_LAND) && !x->land))
            return (yc_wait){ YC_FOR_ITEM, YC_WAIT_LANDS, x->id };
    }
    return (yc_wait){ YC_FOR_APP, YC_WAIT_LAND, 0 };
}

/* What one that has not begun waits for whatever the others are at: the first that holds, in the order the person would have to undo them. why 0: nothing, its turn */
static yc_wait before_its_turn(const yc_lead *l, const yc_work *w) {
    if (w->flags & YC_WORKF_LATER) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_LATER, 0 };
    if (w->gone) return (yc_wait){ decides(l, w), YC_WAIT_GONE, w->gone };
    if (w->nafter) return (yc_wait){ YC_FOR_ITEM, YC_WAIT_AFTER, w->after[0] };
    const bool told = w->flags & YC_WORKF_GO, hand = yc_lead_mode(l) == YC_LEAD_HAND;
    if (!told && !hand && yc_lead_paused(l)) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_PAUSE, 0 };
    if (w->command) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_COMMAND, 0 };
    if (!told && hand) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_START, 0 };
    for (int i = 0; i < l->nworks; i++) {   /* one is about to be merged: this one begins from what is there then */
        const yc_work *x = l->works[i];
        if (x->project == w->project && x->state == YC_WORK_DONE && (x->flags & (YC_WORKF_LAND | YC_WORKF_TAKEN)) == YC_WORKF_LAND && !x->permit && to_merge(l, x).why == YC_WAIT_LAND) return (yc_wait){ YC_FOR_ITEM, YC_WAIT_LANDS, x->id };
    }
    return (yc_wait){ 0 };
}

/* its turn has come: there is a place for it, and none being done changes the same. Those before it that begin now take theirs first */
static yc_wait in_its_turn(const yc_lead *l, const yc_work *w) {
    const yc_work *at[YC_LEAD_TOGETHER];   /* being done; then those that begin now */
    const int room = yc_lead_together(l);
    int n = 0;
    for (int i = 0; i < l->nworks; i++) {
        if (!running(l->works[i])) continue;
        if (n == room) break;   /* (more than there is room for: they were let go on after others had begun) */
        at[n++] = l->works[i];
    }
    for (int i = 0; i < l->nworks; i++) {
        const yc_work *x = l->works[i];
        if (x != w && (x->state != YC_WORK_QUEUED || before_its_turn(l, x).why)) continue;
        if (l->crowded || n == room) break;
        const yc_work *same = NULL;
        for (int k = 0; k < n && !same; k++) if (clash(x, at[k])) same = at[k];
        if (x == w) return same ? (yc_wait){ YC_FOR_ITEM, YC_WAIT_CLASH, same->id } : (yc_wait){ YC_FOR_APP, YC_WAIT_NOW, 0 };
        if (!same) at[n++] = x;
    }
    return l->crowded && n < room ? (yc_wait){ YC_FOR_APP, YC_WAIT_CROWD, 0 } : (yc_wait){ YC_FOR_ITEM, YC_WAIT_ROOM, 0 };
}

yc_wait yc_work_waits(const yc_lead *l, const yc_work *w) {
    if (yc_work_over(w->state)) return (yc_wait){ YC_FOR_NOBODY, YC_WAIT_NOTHING, 0 };
    if (w->flags & YC_WORKF_TAKEN) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_TAKEN, 0 };
    if (w->permit) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_PERMIT, 0 };
    if (w->flags & YC_WORKF_HALT) return (yc_wait){ YC_FOR_PERSON, !(w->flags & YC_WORKF_WAITS) ? YC_WAIT_STOPPED : w->flags & YC_WORKF_LATER ? YC_WAIT_LATER : YC_WAIT_HELD, 0 };
    switch (w->state) {
    case YC_WORK_IDEA: return (yc_wait){ YC_FOR_PERSON, YC_WAIT_YES, 0 };
    case YC_WORK_QUEUED: {
        const yc_wait q = before_its_turn(l, w);
        if (q.why) return q;
        int back = 0, whose = YC_FOR_PERSON;   /* (one that the main conversation is to judge: so is the pile) */
        for (int i = 0; i < l->nworks; i++) {
            const yc_work *x = l->works[i];
            if (x->state != YC_WORK_BACK) continue;
            back++;
            if (!(x->flags & YC_WORKF_TAKEN) && decides(l, x) == YC_FOR_LEAD) whose = YC_FOR_LEAD;
        }
        if (back >= (yc_lead_together(l) > YC_WORK_PILE ? yc_lead_together(l) : YC_WORK_PILE)) return (yc_wait){ whose, YC_WAIT_PILE, 0 };
        return in_its_turn(l, w);
    }
    case YC_WORK_BACK: return (yc_wait){ decides(l, w), YC_WAIT_JUDGE, 0 };
    case YC_WORK_STUCK: return (yc_wait){ decides(l, w), YC_WAIT_STUCK, 0 };
    case YC_WORK_DONE: return w->flags & YC_WORKF_LAND ? to_merge(l, w) : (yc_wait){ YC_FOR_PERSON, (w->flags & YC_WORKF_LOOK) && !(w->flags & YC_WORKF_SEEN) ? YC_WAIT_LOOK : YC_WAIT_MERGE, 0 };
    default: return w->making ? (yc_wait){ YC_FOR_APP, YC_WAIT_TREE, 0 } : w->until ? (yc_wait){ YC_FOR_APP, w->net ? YC_WAIT_NET : YC_WAIT_LIMIT, 0 } : w->crowd ? (yc_wait){ YC_FOR_APP, YC_WAIT_CROWD, 0 } : (yc_wait){ YC_FOR_WORKER, w->flags & YC_WORKF_CATCH ? YC_WAIT_CATCH : YC_WAIT_WORK, 0 };
    }
}

yc_work *yc_lead_next(const yc_lead *l) {
    for (int i = 0; i < l->nworks; i++) if (yc_work_waits(l, l->works[i]).why == YC_WAIT_NOW) return l->works[i];
    return NULL;
}

/* What waits for the person here is what a list that goes by itself would do next. w passed: another one would begin, if only it were in the main branch
 * (all that one waits for has passed). w is an idea, or they have it themselves (taken over, stopped): another one is to come after it */
static bool holds_up(const yc_lead *l, const yc_work *w) {
    if (yc_lead_by_hand(l)) return false;
    for (int i = 0; i < l->nworks; i++) {
        const yc_work *x = l->works[i];
        if (x->state != YC_WORK_QUEUED || (x->flags & YC_WORKF_LATER) || x->gone) continue;
        bool on = false, passed = true;
        for (int k = 0; k < x->nafter; k++) {
            const yc_work *a = yc_lead_work(l, x->after[k]);
            on |= a == w;
            passed &= a && a->state == YC_WORK_DONE;
        }
        if (on && (passed || w->state != YC_WORK_DONE)) return true;
    }
    return false;
}

/* not the ideas, not what only waits to be started, looked at or merged: those have their places in the list (but where one holds
 * another up: nobody would tell the person why nothing goes on). Nor one that waits for the others to be judged: they are counted */
bool yc_work_asks(const yc_lead *l, const yc_work *w) {
    const yc_wait q = yc_work_waits(l, w);
    if (q.whom != YC_FOR_PERSON) return false;
    switch (q.why) {
    case YC_WAIT_LATER: case YC_WAIT_START: case YC_WAIT_PILE: case YC_WAIT_PAUSE: return false;
    case YC_WAIT_YES: case YC_WAIT_LOOK: case YC_WAIT_MERGE: return holds_up(l, w);
    default: return true;
    }
}

/* what they took over or stopped they know of: it stands with what asks in the list, and calls them from outside it only where another one waits for it */
int yc_lead_for_person(const yc_lead *l) {
    int n = 0;
    bool more = false;   /* some would have started */
    for (int i = 0; i < l->nworks; i++) {
        const yc_work *w = l->works[i];
        const int why = yc_work_waits(l, w).why;
        n += yc_work_asks(l, w) && ((why != YC_WAIT_TAKEN && why != YC_WAIT_STOPPED) || holds_up(l, w));
        more |= why == YC_WAIT_PAUSE;
    }
    return n + (more && yc_lead_paused(l) == YC_LEAD_BROKEN);
}

int yc_lead_asked(const yc_lead *l) {
    int n = 0;
    for (int i = 0; i < l->nworks; i++) n += yc_work_waits(l, l->works[i]).why == YC_WAIT_PERMIT;
    return n;
}

bool yc_lead_rests(const yc_lead *l) {
    for (int i = 0; i < l->nworks; i++) {
        const yc_wait q = yc_work_waits(l, l->works[i]);
        if (q.whom == YC_FOR_LEAD || q.whom == YC_FOR_WORKER || q.whom == YC_FOR_APP || q.why == YC_WAIT_ROOM || q.why == YC_WAIT_CLASH) return false;
    }
    return true;
}
