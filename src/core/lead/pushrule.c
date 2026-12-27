/* What each item waits for (lead.h, docs/design/lead/worklist.md WL3, WL5). One function says it to the person and decides
 * what is started: only the item it calls "now" is, so nothing says it starts at once and then does not. Pure. */
#include "core/lead/lead.h"
#include <string.h>

yc_work *yc_lead_work(const yc_lead *l, int64_t id) {
    for (int i = 0; id > 0 && i < l->nworks; i++) if (l->works[i]->id == id) return l->works[i];
    return NULL;
}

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

yc_wait yc_work_waits(const yc_lead *l, const yc_work *w) {
    if (yc_work_over(w->state)) return (yc_wait){ YC_FOR_NOBODY, YC_WAIT_NOTHING, 0 };
    if (w->flags & YC_WORKF_TAKEN) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_TAKEN, 0 };
    if (w->permit) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_PERMIT, 0 };
    if (w->flags & YC_WORKF_HALT) return (yc_wait){ YC_FOR_PERSON, !(w->flags & YC_WORKF_WAITS) ? YC_WAIT_STOPPED : w->flags & YC_WORKF_LATER ? YC_WAIT_LATER : YC_WAIT_HELD, 0 };
    switch (w->state) {
    case YC_WORK_IDEA: return (yc_wait){ YC_FOR_PERSON, YC_WAIT_YES, 0 };
    case YC_WORK_QUEUED: {   /* the first that holds, in the order the person would have to undo them */
        if (w->flags & YC_WORKF_LATER) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_LATER, 0 };
        if (w->gone) return (yc_wait){ decides(l, w), YC_WAIT_GONE, w->gone };
        if (w->nafter) return (yc_wait){ YC_FOR_ITEM, YC_WAIT_AFTER, w->after[0] };
        if (w->command) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_COMMAND, 0 };
        if (l->mode == YC_LEAD_HAND && !(w->flags & YC_WORKF_GO)) return (yc_wait){ YC_FOR_PERSON, YC_WAIT_START, 0 };
        int back = 0, whose = YC_FOR_PERSON;   /* (one that the main conversation is to judge: so is the pile) */
        for (int i = 0; i < l->nworks; i++) {
            const yc_work *x = l->works[i];
            if (x->state != YC_WORK_BACK) continue;
            back++;
            if (!(x->flags & YC_WORKF_TAKEN) && decides(l, x) == YC_FOR_LEAD) whose = YC_FOR_LEAD;
        }
        if (back >= YC_WORK_PILE) return (yc_wait){ whose, YC_WAIT_PILE, 0 };
        if (l->crowded || yc_lead_running(l) >= (l->together > 0 ? l->together : 1)) return (yc_wait){ YC_FOR_ITEM, YC_WAIT_ROOM, 0 };
        for (int i = 0; i < l->nworks; i++) if (running(l->works[i]) && clash(w, l->works[i])) return (yc_wait){ YC_FOR_ITEM, YC_WAIT_CLASH, l->works[i]->id };
        return (yc_wait){ YC_FOR_APP, YC_WAIT_NOW, 0 };
    }
    case YC_WORK_BACK: return (yc_wait){ decides(l, w), YC_WAIT_JUDGE, 0 };
    case YC_WORK_STUCK: return (yc_wait){ decides(l, w), YC_WAIT_STUCK, 0 };
    case YC_WORK_DONE: return (yc_wait){ YC_FOR_PERSON, (w->flags & YC_WORKF_LOOK) && !(w->flags & YC_WORKF_SEEN) ? YC_WAIT_LOOK : YC_WAIT_MERGE, 0 };
    default: return w->making ? (yc_wait){ YC_FOR_APP, YC_WAIT_TREE, 0 } : w->until ? (yc_wait){ YC_FOR_APP, YC_WAIT_LIMIT, 0 } : (yc_wait){ YC_FOR_WORKER, YC_WAIT_WORK, 0 };
    }
}

yc_work *yc_lead_next(const yc_lead *l) {
    for (int i = 0; i < l->nworks; i++) if (yc_work_waits(l, l->works[i]).why == YC_WAIT_NOW) return l->works[i];
    return NULL;
}

/* not the ideas, not what only waits to be started, looked at or merged: those have their places in the list, and hold nothing up.
 * Nor one that waits for the others to be judged: they are counted */
bool yc_work_asks(const yc_lead *l, const yc_work *w) {
    const yc_wait q = yc_work_waits(l, w);
    if (q.whom != YC_FOR_PERSON) return false;
    switch (q.why) {
    case YC_WAIT_YES: case YC_WAIT_LATER: case YC_WAIT_START: case YC_WAIT_PILE: case YC_WAIT_LOOK: case YC_WAIT_MERGE: return false;
    default: return true;
    }
}

int yc_lead_for_person(const yc_lead *l) {
    int n = 0;
    for (int i = 0; i < l->nworks; i++) n += yc_work_asks(l, l->works[i]);
    return n;
}
