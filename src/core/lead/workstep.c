/* What becomes of an item (lead.h, docs/design/lead/worklist.md WL3, WL8, WL11): all that changes where one stands goes through
 * yc_work_on, and what set_work or the person asked for through yc_changes_do. The core writes what they marked and does what
 * follows from it; test_lead.c plays them at random against pushrule.c. Pure. */
#include "core/lead/lead.h"
#include <stdlib.h>
#include <string.h>

void yc_work_free(yc_work *w) {
    if (!w) return;
    char *const text[] = { w->title, w->done, w->brief, w->touches, w->who, w->gone_title, w->report, w->watch, w->files, w->steps, w->branch, w->tree, w->base, w->tip, w->main, w->begun, w->head, w->unmerged, w->command, w->then };
    for (size_t i = 0; i < sizeof text / sizeof text[0]; i++) free(text[i]);
    for (int i = 0; i < w->nsaid; i++) free(w->said[i].text);
    free(w);
}

yc_work *yc_lead_add(yc_lead *l, int64_t id) {
    if (l->nworks == YC_WORKS_MAX) return NULL;
    yc_work *w = yb_calloc(1, sizeof *w);
    w->id = id;
    w->source = YC_WORK_ADDED;
    w->place = l->nworks ? l->works[l->nworks - 1]->place + 1 : 1;
    w->changed = true;
    return l->works[l->nworks++] = w;
}

/* to the place-th of those that come next (1: the next; ideas and those put off are not counted); past the last: behind it */
static void move(yc_lead *l, yc_work *w, int place) {
    int from = 0, to = -1, seen = 0;
    while (l->works[from] != w) from++;
    memmove(&l->works[from], &l->works[from + 1], (size_t)(l->nworks - from - 1) * sizeof l->works[0]);
    for (int i = 0; i < l->nworks - 1 && seen < place; i++) {
        if (l->works[i]->state != YC_WORK_QUEUED || (l->works[i]->flags & YC_WORKF_LATER)) continue;
        to = ++seen == place ? i : i + 1;
    }
    if (to < 0) to = from;   /* (it is the only one) */
    memmove(&l->works[to + 1], &l->works[to], (size_t)(l->nworks - 1 - to) * sizeof l->works[0]);
    l->works[to] = w;
}

yc_work *yc_lead_hand(yc_lead *l, int64_t id, int64_t thread, bool stays) {
    yc_work *w = yc_lead_add(l, id);
    if (!w) return NULL;
    w->source = YC_WORK_HANDED;
    w->flags = YC_WORKF_TELL;
    *(stays ? &w->thread : &w->was) = thread;
    yc_work_on(l, w, stays ? YC_WE_HANDED : YC_WE_GO);
    if (!stays && yc_lead_mode(l) != YC_LEAD_HAND) { move(l, w, 1); yc_lead_places(l); }   /* (it was in the middle of it: before those not begun yet) */
    return w;
}

void yc_work_name(yc_work *w, const char *title) {
    free(w->title);
    w->title = yb_strndup(title, yb_utf8_cut(title, strlen(title), YC_WORK_TITLE));
    for (char *p = w->title; *p; p++) if ((unsigned char)*p < 0x20) *p = ' ';
}

void yc_lead_places(yc_lead *l) {
    int last = 0;
    for (int i = 0; i < l->nworks; i++) {
        yc_work *w = l->works[i];
        if (w->place <= last) { w->place = last + 1; w->changed = true; }
        last = w->place;
    }
}

void yc_lead_sweep(yc_lead *l) {
    int n = 0;
    for (int i = 0; i < l->nworks; i++) {
        if (yc_work_over(l->works[i]->state)) yc_work_free(l->works[i]);
        else l->works[n++] = l->works[i];
    }
    l->nworks = n;
}

void yc_lead_free(yc_lead *l) {
    if (!l) return;
    for (int i = 0; i < l->nworks; i++) yc_work_free(l->works[i]);
    free(l->who);
    free(l);
}

/* it stands otherwise than it did: what is to be decided of it now, nobody was asked yet */
static void ask_anew(yc_work *w) { w->flags &= ~(unsigned)(YC_WORKF_NUDGED | YC_WORKF_SILENT); w->left = 0; }

void yc_lead_ask_anew(yc_lead *l) {
    for (int i = 0; i < l->nworks; i++) {
        yc_work *w = l->works[i];
        w->changed |= (w->flags & (YC_WORKF_NUDGED | YC_WORKF_SILENT)) != 0;
        ask_anew(w);
    }
}

/* ---- how the list goes on ---- */

static bool stop_told(yc_lead *l) {   /* those told to start that have not */
    bool any = false;
    for (int i = 0; i < l->nworks; i++) {
        yc_work *w = l->works[i];
        if (w->state != YC_WORK_QUEUED || !(w->flags & YC_WORKF_GO)) continue;
        w->flags &= ~(unsigned)YC_WORKF_GO;
        w->changed = any = true;
    }
    return any;
}

bool yc_lead_go_by(yc_lead *l, int mode) {
    if (l->mode == mode && !yc_lead_paused(l)) return false;
    l->mode = mode;
    l->paused = false;
    l->nstuck = 0;
    l->changed = true;
    if (mode == YC_LEAD_HAND) stop_told(l);
    else {   /* those that were told to start come first, as they stand */
        yc_work *told[YC_WORKS_MAX];
        int n = 0;
        for (int i = 0; i < l->nworks; i++) if (l->works[i]->state == YC_WORK_QUEUED && (l->works[i]->flags & YC_WORKF_GO)) told[n++] = l->works[i];
        for (int i = 0; i < n; i++) move(l, told[i], i + 1);
        yc_lead_places(l);
    }
    return true;
}

bool yc_lead_pause(yc_lead *l, bool stop) {
    const bool told = stop && stop_told(l), paused = stop && l->mode != YC_LEAD_HAND;   /* (by hand nothing starts by itself: there is only what was told to) */
    if (l->paused == paused && (stop || l->nstuck < YC_LEAD_ROW)) return told;
    l->paused = paused;
    if (!stop) l->nstuck = 0;
    l->changed = true;
    return true;
}

/* One of a list that goes by itself is held up. Another one, and none was back in between: what holds them up is not theirs alone (its agent is not logged in, the network is gone, the
 * setup is broken), and the next would end so too. The same one again counts once (YC_WORK_FAILS); one that the main conversation stopped is not held up by anything */
static void in_a_row(yc_lead *l, const yc_work *w) {
    if (w->stopping || yc_lead_mode(l) == YC_LEAD_HAND || l->nstuck == YC_LEAD_ROW) return;
    for (int i = 0; i < l->nstuck; i++) if (l->stuck[i] == w->id) return;
    l->stuck[l->nstuck++] = w->id;
    l->changed = true;
}

/* the others need not wait for it any more: it is merged; or it will not be there, and what they were to do on it is to be thought over */
static void let_go(yc_lead *l, const yc_work *of, bool gone) {
    for (int i = 0; i < l->nworks; i++) {
        yc_work *w = l->works[i];
        int n = 0;
        for (int k = 0; k < w->nafter; k++) if (w->after[k] != of->id) w->after[n++] = w->after[k];
        if (n == w->nafter) continue;
        w->nafter = n;
        w->changed = true;
        if (gone) { w->gone = of->id; yb_replace(&w->gone_title, of->title); ask_anew(w); }
        else if (w->non < YC_WORK_AFTER) w->on[w->non++] = of->id;   /* (past them: the first ones are named to who does it) */
    }
}

static void unknown(yc_work *w) { w->land = 0; free(w->unmerged); w->unmerged = NULL; }   /* whether it can be merged: to be found out */

static void now_is(yc_work *w, int state) { w->state = state; w->making = w->permit = w->crowd = false; w->until = 0; unknown(w); ask_anew(w); }

static void not_landing(yc_work *w) { w->flags &= ~(unsigned)(YC_WORKF_LAND | YC_WORKF_CATCH); w->force = false; w->moved = 0; unknown(w); }
static void not_to_land(yc_work *w) { not_landing(w); yb_replace(&w->then, NULL); }   /* ... and what was to follow does not */

/* the person has one begin that they had put off, or told to wait: what they said there of waiting is over (nobody else can: yc_work_stays) */
static void said_go(yc_work *w) { if (w->source == YC_WORK_HANDED && (w->flags & (YC_WORKF_LATER | YC_WORKF_WAITS))) w->flags |= YC_WORKF_GOAHEAD; }

/* it was finished, and goes on: whoever did it; that one gone, another does */
static void reopened(yc_work *w) {
    w->again = w->state == YC_WORK_MERGED ? 2 : 1;
    if (w->state == YC_WORK_MERGED) {   /* what it did is there: what comes now is what is its own from here */
        if (w->tip) { free(w->base); w->base = w->tip; w->tip = NULL; }
        w->ended = 0;
    }
    not_to_land(w);
    yb_replace(&w->head, NULL);
    now_is(w, w->thread ? YC_WORK_DOING : YC_WORK_QUEUED);
    w->flags = (w->thread ? w->flags : w->flags | YC_WORKF_GO) & ~(unsigned)(YC_WORKF_SEEN | YC_WORKF_EMPTY | YC_WORKF_LOOSE | YC_WORKF_URGED);
}

/* nobody is left who knows of it: what is wrong stands before what it was begun from, for the one who takes it over */
static void brief_wrong(yc_work *w, const char *wrong) {
    char *s = yb_printf("%s What is wrong with it, and is to be mended:\n%s%s%s", w->again == 2 ? "It was done once, and is in the main branch." : "It was done once.", wrong ? wrong : "", w->brief ? "\n\nWhat it was begun from:\n" : "", w->brief ? w->brief : "");
    s[yb_utf8_cut(s, strlen(s), YC_WORK_BRIEF_MAX)] = 0;
    free(w->brief);
    w->brief = s;
}

bool yc_work_on(yc_lead *l, yc_work *w, int event) {
    const int s = w->state;
    const bool begun = s == YC_WORK_DOING || s == YC_WORK_CHECK || s == YC_WORK_BACK || s == YC_WORK_STUCK || s == YC_WORK_DONE;
    const bool taken = w->flags & YC_WORKF_TAKEN, halted = w->flags & YC_WORKF_HALT, untold = w->flags & YC_WORKF_TELL, waits = w->flags & YC_WORKF_WAITS;
    switch (event) {
    case YC_WE_YES:
    case YC_WE_GO:
        if (s != YC_WORK_IDEA && (event == YC_WE_YES || s != YC_WORK_QUEUED)) return false;
        if (w->source == YC_WORK_ADDED) w->source = YC_WORK_AGREED;
        w->state = YC_WORK_QUEUED;
        if (event == YC_WE_GO) { said_go(w); w->flags = (w->flags | YC_WORKF_GO) & ~(unsigned)YC_WORKF_LATER; }
        break;
    case YC_WE_LATER:   /* (one that waits for their word: they know, and it is not to be asked about) */
        if (s != YC_WORK_QUEUED && !(waits && halted)) return false;
        w->flags = (w->flags | YC_WORKF_LATER) & ~(unsigned)YC_WORKF_GO;
        break;
    case YC_WE_READY:
        if (s == YC_WORK_QUEUED ? !(w->flags & YC_WORKF_LATER) : !(waits && halted)) return false;
        said_go(w);
        if (s == YC_WORK_QUEUED && w->source == YC_WORK_HANDED) w->flags |= YC_WORKF_GO;   /* (as it was when they handed it over) */
        w->flags &= ~(unsigned)(YC_WORKF_LATER | YC_WORKF_HALT | YC_WORKF_WAITS);
        break;
    case YC_WE_WAIT:
        if (s != YC_WORK_DOING || w->source != YC_WORK_HANDED || w->making || taken || halted) return false;
        now_is(w, YC_WORK_DOING);
        not_to_land(w);
        w->flags |= YC_WORKF_HALT | YC_WORKF_WAITS;
        break;
    case YC_WE_OPEN:
        if (yc_work_waits(l, w).why != YC_WAIT_NOW) return false;
        now_is(w, YC_WORK_DOING);
        w->making = true;
        break;
    case YC_WE_HELD:   /* (what the person started stays started: it goes on once they agree) */
        if (s != YC_WORK_DOING || !w->making || !w->command) return false;
        now_is(w, YC_WORK_QUEUED);
        break;
    case YC_WE_OPENED:
        if (s != YC_WORK_DOING || !w->making || !w->thread) return false;
        w->making = false;
        w->flags &= ~(unsigned)YC_WORKF_GO;
        break;
    case YC_WE_TURN:   /* (passed: what was passed is changed now, so it comes back) */
        if (!begun || !w->thread || w->making) return false;
        now_is(w, YC_WORK_DOING);
        w->flags &= ~(unsigned)(YC_WORKF_HALT | YC_WORKF_WAITS | YC_WORKF_LATER | YC_WORKF_SEEN | YC_WORKF_EMPTY);
        break;
    case YC_WE_END:
        if (s != YC_WORK_DOING || w->making || taken || halted || untold) return false;
        now_is(w, YC_WORK_BACK);
        w->flags &= ~(unsigned)(YC_WORKF_LOOSE | YC_WORKF_URGED | YC_WORKF_CATCH);   /* (LOOSE: whoever looked at it says so anew) */
        l->changed |= l->nstuck != 0;
        l->nstuck = 0;
        break;
    case YC_WE_URGE:
        if (s != YC_WORK_DOING || w->making || taken || halted || untold || (w->flags & (YC_WORKF_LOOSE | YC_WORKF_URGED))) return false;
        w->flags |= YC_WORKF_URGED;
        break;
    case YC_WE_FAIL:
        if (s != YC_WORK_DOING || taken || halted) return false;
        now_is(w, YC_WORK_STUCK);
        w->flags &= ~(unsigned)(YC_WORKF_URGED | YC_WORKF_CATCH);
        w->fails++;
        in_a_row(l, w);
        break;
    case YC_WE_HALT:
        if (s != YC_WORK_DOING || w->making || taken || halted) return false;
        now_is(w, YC_WORK_DOING);
        not_to_land(w);
        w->flags |= YC_WORKF_HALT;
        break;
    case YC_WE_TAKE:
        if (!begun || !w->thread || w->making || taken) return false;
        not_to_land(w);
        w->flags = (w->flags | YC_WORKF_TAKEN) & ~(unsigned)YC_WORKF_HALT;
        break;
    case YC_WE_GIVE:   /* (nobody works on it and no turn is to end: it is back. Not told what it is to do: it is now. Waiting for their word, and they said nothing in it: as before) */
        if (!taken) return false;
        if (s == YC_WORK_DOING && !untold && !waits) now_is(w, YC_WORK_BACK);
        w->flags &= ~(unsigned)(YC_WORKF_TAKEN | YC_WORKF_URGED);
        if (waits) w->flags |= YC_WORKF_HALT;
        ask_anew(w);
        break;
    case YC_WE_GIVE_BUSY:
        if (!taken || s != YC_WORK_DOING) return false;
        w->flags &= ~(unsigned)YC_WORKF_TAKEN;
        if (waits) w->flags |= YC_WORKF_HALT;
        break;
    case YC_WE_PASS:   /* (nothing changed and nothing to look at: there is nothing left to do) */
        if (s != YC_WORK_BACK || taken || (w->flags & YC_WORKF_LOOSE)) return false;
        now_is(w, (w->flags & YC_WORKF_EMPTY) && !(w->flags & YC_WORKF_LOOK) ? YC_WORK_MERGED : YC_WORK_DONE);
        w->fails = 0;
        break;
    case YC_WE_RETURN:   /* (one that is finished: it does not hold after all, CI says so) */
        if (taken) return false;
        if (s == YC_WORK_DONE || s == YC_WORK_MERGED) { reopened(w); w->backs++; break; }
        if ((s != YC_WORK_BACK && s != YC_WORK_STUCK) || !w->thread) return false;
        now_is(w, YC_WORK_DOING);
        w->backs += s == YC_WORK_BACK;   /* (one held up was not wrong: it is told how to go on, that is not counted) */
        break;
    case YC_WE_MORE:
        if ((s != YC_WORK_DONE && s != YC_WORK_MERGED) || taken) return false;
        reopened(w);
        w->fails = w->backs = 0;
        break;
    case YC_WE_AGAIN:
        if (taken || (s != YC_WORK_STUCK && !(s == YC_WORK_DOING && halted) && !((s == YC_WORK_BACK || s == YC_WORK_DONE) && !w->thread))) return false;
        now_is(w, YC_WORK_QUEUED);
        if (w->thread && !(untold && w->was)) w->was = w->thread;   /* (it was never told: what there is of it is in the one before) */
        w->thread = 0;
        w->flags = (w->flags | (waits ? YC_WORKF_LATER : YC_WORKF_GO)) & ~(unsigned)(YC_WORKF_HALT | YC_WORKF_WAITS | YC_WORKF_LOOSE | YC_WORKF_URGED | YC_WORKF_CATCH);   /* (that somebody else is to do it is not yet their word that it begins) */
        break;
    case YC_WE_LOOKED:
        if (s != YC_WORK_DONE || taken) return false;
        w->flags |= YC_WORKF_SEEN;
        if (w->flags & YC_WORKF_EMPTY) w->state = YC_WORK_MERGED;
        break;
    case YC_WE_MERGED:   /* (also one that nobody passed: the person merged it themselves; not one that is being changed) */
        if (!begun || (s == YC_WORK_DOING && !taken && !halted)) return false;
        now_is(w, YC_WORK_MERGED);
        break;
    case YC_WE_DROP:
        if (yc_work_over(s)) return false;
        now_is(w, YC_WORK_DROPPED);
        break;
    case YC_WE_LOST:   /* (one that is back can be judged without it, one that passed merged) */
        if (!w->thread || yc_work_over(s)) return false;
        if (untold && !w->was) w->was = w->thread;   /* (handed over and gone: whoever does it now begins from what is known of it) */
        w->thread = 0;
        if (waits) { now_is(w, YC_WORK_QUEUED); w->flags = (w->flags | YC_WORKF_LATER) & ~(unsigned)YC_WORKF_LOOSE; }   /* (nothing is held up by that: another one does it, once they say so) */
        else if (s == YC_WORK_DOING || s == YC_WORK_CHECK) now_is(w, YC_WORK_STUCK);
        w->flags &= ~(unsigned)(YC_WORKF_TAKEN | YC_WORKF_HALT | YC_WORKF_WAITS | YC_WORKF_URGED | YC_WORKF_CATCH);
        break;
    case YC_WE_REDO:
        if (s != YC_WORK_DOING || (w->thread && !w->making)) return false;
        now_is(w, YC_WORK_QUEUED);
        w->thread = 0;
        w->flags |= YC_WORKF_GO;
        break;
    case YC_WE_HANDED:
        if (s != YC_WORK_IDEA || !w->thread) return false;
        now_is(w, YC_WORK_DOING);
        break;
    case YC_WE_TOLD:
        if (s != YC_WORK_DOING || w->making || !untold) return false;
        w->flags &= ~(unsigned)YC_WORKF_TELL;
        break;
    case YC_WE_NUDGE:
    case YC_WE_SILENT: {   /* (one that waits for the others to be judged: they are what is to be decided) */
        const yc_wait q = yc_work_waits(l, w);
        if (q.whom != YC_FOR_LEAD || q.why == YC_WAIT_PILE || (event == YC_WE_NUDGE && (w->flags & YC_WORKF_NUDGED))) return false;
        w->flags = (w->flags & ~(unsigned)YC_WORKF_NUDGED) | (event == YC_WE_NUDGE ? YC_WORKF_NUDGED : YC_WORKF_SILENT);
        break;
    }
    case YC_WE_LAND:
        if (s != YC_WORK_DONE || taken || ((w->flags & YC_WORKF_LAND) && !w->land)) return false;
        not_landing(w);   /* (it could not be merged, and is tried again: what was to follow still is) */
        w->flags |= YC_WORKF_LAND | YC_WORKF_SEEN;
        if (w->flags & YC_WORKF_EMPTY) now_is(w, YC_WORK_MERGED);
        break;
    case YC_WE_UNLAND:
        if (!(w->flags & YC_WORKF_LAND)) return false;
        not_to_land(w);
        break;
    case YC_WE_CATCH:
        if (s != YC_WORK_DONE || taken || !(w->flags & YC_WORKF_LAND) || !w->thread) return false;
        now_is(w, YC_WORK_DOING);
        w->flags |= YC_WORKF_CATCH;
        w->moved++;
        break;
    case YC_WE_HOLDS:
        if (s != YC_WORK_DOING || w->making || taken || halted || !(w->flags & YC_WORKF_CATCH)) return false;
        now_is(w, YC_WORK_DONE);
        w->flags &= ~(unsigned)(YC_WORKF_CATCH | YC_WORKF_LOOSE | YC_WORKF_URGED);
        l->changed |= l->nstuck != 0;
        l->nstuck = 0;
        break;
    default: return false;
    }
    if (yc_work_over(w->state)) {
        not_landing(w);
        if (w->state == YC_WORK_DROPPED) yb_replace(&w->then, NULL);   /* (merged: whoever saw to it tells of what is to follow, yc_lead_then) */
        w->flags &= ~(unsigned)(YC_WORKF_TAKEN | YC_WORKF_HALT | YC_WORKF_WAITS | YC_WORKF_GO | YC_WORKF_LATER | YC_WORKF_TELL | YC_WORKF_LOOSE | YC_WORKF_URGED);
        let_go(l, w, w->state == YC_WORK_DROPPED);
    }
    w->changed = true;
    return true;
}

/* returned, and it had been told twice before: it does not see what is wrong. Another one does it, in the same worktree */
static void to_another(yc_work *w) {
    now_is(w, YC_WORK_QUEUED);
    w->was = w->thread;
    w->thread = 0;
    w->flags = (w->flags | YC_WORKF_GO) & ~(unsigned)(YC_WORKF_LOOSE | YC_WORKF_URGED);
}

/* ---- what was asked for, done ---- */

static void put_said(yc_work *w, const yc_change *c) {
    if (!c->said || !c->found || w->nsaid == YC_WORK_SAIDS) return;
    w->said[w->nsaid++] = (yc_said){ yb_strdup(c->said), c->in_thread, c->in_seq };
    w->untold |= YC_WH_SAID;
}

static void given(yc_work *w, yc_change *c) {   /* what ADD and CHANGE have in common (after, later: its caller's) */
    if (c->has & YC_WH_TITLE) yc_work_name(w, c->title);
    if (c->has & YC_WH_DONE) yb_replace(&w->done, c->done);
    if (c->has & YC_WH_BRIEF) yb_replace(&w->brief, c->brief);
    if (c->has & YC_WH_TOUCHES) { free(w->touches); w->touches = c->touches; c->touches = NULL; }
    if (c->has & YC_WH_WHO) { free(w->who); w->who = c->who; c->who = NULL; }
    if (c->has & YC_WH_LOOK) w->flags = c->look ? w->flags | YC_WORKF_LOOK : w->flags & ~(unsigned)YC_WORKF_LOOK;
    w->untold |= c->has & (YC_WH_TITLE | YC_WH_DONE | YC_WH_BRIEF);
    put_said(w, c);
}

void yc_changes_do(yc_lead *l, yc_changes *c, int64_t *last, int64_t now) {
    int64_t added[YC_WORK_CHANGES];
    int nadded = 0, first = 0;   /* first: of those it starts */
    if (c->run == YC_RUN_HAND || c->run == YC_RUN_AUTO) yc_lead_go_by(l, c->run == YC_RUN_AUTO ? YC_LEAD_AUTO : YC_LEAD_HAND);
    else if (c->run) yc_lead_pause(l, c->run == YC_RUN_STOP);
    for (int i = 0; i < c->n; i++) {   /* (all of them first: one may wait for a later one) */
        yc_change *x = &c->c[i];
        if (x->kind != YC_WC_ADD) continue;
        yc_work *w = yc_lead_add(l, ++*last);
        if (!w) { added[nadded++] = 0; continue; }   /* (yc_changes_read refused it) */
        x->id = added[nadded++] = w->id;
        w->project = x->project;
        w->created = now;
        given(w, x);
        if (x->found) { w->source = YC_WORK_SAID; w->state = YC_WORK_QUEUED; }
        if (x->later) yc_work_on(l, w, YC_WE_LATER);   /* (an idea waits for them as it is) */
    }
    for (int i = 0; i < c->n; i++) {
        yc_change *x = &c->c[i];
        if (x->id < 0) x->id = added[-1 - x->id];
        for (int k = 0; k < x->nafter; k++) if (x->after[k] < 0) x->after[k] = added[-1 - x->after[k]];
        yc_work *w = yc_lead_work(l, x->id);
        if (!w) continue;
        switch (x->kind) {
        case YC_WC_CHANGE:
            given(w, x);
            if (x->found) yc_work_on(l, w, YC_WE_MORE);   /* (one that is finished) */
            if (x->found && (w->source == YC_WORK_ADDED || w->source == YC_WORK_AGREED)) w->source = YC_WORK_SAID;
            if (x->found) yc_work_on(l, w, YC_WE_YES);
            if (x->has & YC_WH_WHO) yc_work_on(l, w, YC_WE_AGAIN);
            if (x->has & YC_WH_LATER) yc_work_on(l, w, x->later ? YC_WE_LATER : YC_WE_READY);
            if (x->has & YC_WH_PLACE) move(l, w, x->place);
            /* fall through */
        case YC_WC_ADD:
            if (x->has == YC_WH_SAME) break;
            w->changed = true;
            if (!(x->has & YC_WH_AFTER)) break;
            memcpy(w->after, x->after, sizeof w->after);
            w->nafter = x->nafter;
            if (w->gone) ask_anew(w);
            w->gone = 0;
            yb_replace(&w->gone_title, NULL);
            break;
        case YC_WC_JUDGE:
            if (x->pass) yb_replace(&w->watch, x->why);
            if (!yc_work_on(l, w, x->pass ? YC_WE_PASS : YC_WE_RETURN)) break;
            if (!x->pass && w->again && !w->thread) brief_wrong(w, x->why);
            if (yc_work_over(w->state)) w->ended = now;
            if (x->another) to_another(w);
            break;
        case YC_WC_START:
            if (!yc_work_on(l, w, YC_WE_GO) && !yc_work_on(l, w, YC_WE_READY)) yc_work_on(l, w, YC_WE_AGAIN);   /* (READY: one that waits for their word goes on itself) */
            if (w->state == YC_WORK_QUEUED && yc_lead_mode(l) != YC_LEAD_HAND) move(l, w, ++first);   /* (all of them start there: told to, it is the next) */
            break;
        case YC_WC_DROP: if (yc_work_on(l, w, YC_WE_DROP)) w->ended = now; break;
        case YC_WC_MERGE:   /* (judged before it, where one call says both) */
            if (yc_work_on(l, w, YC_WE_LAND) && yc_work_over(w->state)) w->ended = now;
            if (c->then && !yc_work_over(w->state)) { yb_replace(&w->then, c->then); w->changed = true; }
            break;
        default: break;
        }
    }
    yc_lead_places(l);
}
