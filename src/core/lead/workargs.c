/* What set_work is asked to do (lead.h, docs/design/lead/worklist.md WL4): read whole before anything is changed, against the
 * list as it is, so that a call is done or it is not, and every mistake of it is named at once: an agent corrects them all in
 * its next call. Pure. */
#include "core/lead/lead.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    const yc_change_ask *ask;
    yc_changes *out;
    yb_buf *no;
    const char *ref[YC_WORK_CHANGES];      /* the names the added ones have in this call */
    int nref;
    bool hand, paused;                     /* once this call is done, nothing new starts by itself; because the list is stopped */
    char at[64];                           /* what is being read: "add 2", "change #12" */
} reader;

static void wrong(reader *r, char *what) {   /* (taken) */
    char *line = yb_printf("%s%s: %s", r->no->len ? "\n" : "", r->at, what);
    yb_buf_puts(r->no, line);
    free(line);
    free(what);
}

/* the person says so: it is their own change, or their message is what is being answered */
static bool spoke(const reader *r) { return r->ask->person || r->ask->person_spoke; }

const char *yc_work_stays(const yc_work *w) {
    if (w->flags & YC_WORKF_LATER) return "the person put it off: it begins when they say so";
    if (w->flags & YC_WORKF_WAITS) return "the person had told its conversation to wait: it begins when they say so";
    return w->flags & YC_WORKF_HALT ? "the person stopped it: it goes on when they say so" : NULL;
}

/* only these keys ("a b c"): one that would be passed over in silence is said */
static void only(reader *r, yyjson_val *o, const char *keys) {
    size_t i, n;
    yyjson_val *k, *v;
    yyjson_obj_foreach(o, i, n, k, v) {
        const char *name = yyjson_get_str(k);
        size_t len = strlen(name);
        const char *p = keys;
        while (*p && (strncmp(p, name, len) || (p[len] && p[len] != ' '))) { p += strcspn(p, " "); p += *p == ' '; }
        if (!*p || !len) wrong(r, yb_printf("\"%.*s\" is not known; there are: %s", (int)yb_utf8_cut(name, len, 60), name, keys));
    }
}

/* a text given: true, and it (NULL for "" and null). Past `most` bytes: said, with what to do instead */
static bool text(reader *r, yyjson_val *o, const char *key, size_t most, const char *instead, const char **out) {
    yyjson_val *v = yyjson_obj_get(o, key);
    *out = NULL;
    if (!v) return false;
    if (yyjson_is_null(v)) return true;
    if (!yyjson_is_str(v)) { wrong(r, yb_printf("%s is a text", key)); return false; }
    const char *s = yyjson_get_str(v);
    if (most && strlen(s) > most) { wrong(r, yb_printf("%s is too long (%zu bytes, at most %zu): %s", key, strlen(s), most, instead)); return false; }
    if (s[strspn(s, " \t\r\n")]) *out = s;
    return true;
}

int64_t yc_work_number(yyjson_val *v) {
    if (yyjson_is_int(v)) { int64_t n = yyjson_get_sint(v); return n > 0 ? n : 0; }
    const char *s = yyjson_get_str(v);
    if (!s) return 0;
    s += *s == '#';
    int64_t n = 0;
    int k = 0;
    for (; s[k] >= '0' && s[k] <= '9' && k < 18; k++) n = n * 10 + (s[k] - '0');
    return k && !s[k] ? n : 0;
}

/* an unfinished item of the list by its number; NULL: said why not */
static yc_work *named(reader *r, int64_t id, yyjson_val *given) {
    if (!given) { wrong(r, yb_strdup("the item's number is needed (id)")); return NULL; }
    if (!id) { wrong(r, yb_strdup("id is an item's number")); return NULL; }
    yc_work *w = yc_lead_work(r->ask->lead, id);
    if (w) return w;
    int s = r->ask->over(r->ask->u, id);
    wrong(r, yb_printf(s < 0 ? "there is no #%lld in this list" : s == YC_WORK_DROPPED ? "#%lld was dropped: add a new item if it is wanted after all"
                       : "#%lld is finished and merged: when the person says more about it, change it with their words (said) and it goes on. If it does not hold (CI failed on it), return it with judge: that needs no words of theirs. Something else is a new item", (long long)id));
    return NULL;
}

static yc_change *more(reader *r, int kind, int64_t id) {   /* (its caller looked that there is room) */
    yc_change *c = &r->out->c[r->out->n++];
    *c = (yc_change){ .kind = kind, .id = id };
    return c;
}

static void read_after(reader *r, yyjson_val *o, yc_change *c) {
    yyjson_val *v = yyjson_obj_get(o, "after"), *x;
    size_t i, n;
    if (!v) return;
    c->has |= YC_WH_AFTER;
    if (yyjson_is_null(v)) return;
    if (!yyjson_is_arr(v)) { wrong(r, yb_strdup("after is a list of items' numbers")); return; }
    yyjson_arr_foreach(v, i, n, x) {
        int64_t id = 0;
        const char *s = yyjson_get_str(x);
        for (int k = 0; s && k < r->nref && !id; k++) if (r->ref[k] && !strcmp(r->ref[k], s)) id = -1 - k;
        if (!id) id = yc_work_number(x);
        if (!id) { wrong(r, yb_printf("after: \"%.*s\" is neither an item's number nor the ref of one added here", s ? (int)yb_utf8_cut(s, strlen(s), 60) : 1, s ? s : "?")); continue; }
        if (id > 0 && !yc_lead_work(r->ask->lead, id)) {
            int st = r->ask->over(r->ask->u, id);
            if (st == YC_WORK_MERGED) continue;   /* there already: nothing to wait for */
            wrong(r, yb_printf(st < 0 ? "after: there is no #%lld in this list" : "after: #%lld was dropped, it will not be there to build on", (long long)id));
            continue;
        }
        bool twice = false;
        for (int k = 0; k < c->nafter; k++) twice |= c->after[k] == id;
        if (twice) continue;
        if (c->nafter == YC_WORK_AFTER) { wrong(r, yb_printf("after: at most %d", YC_WORK_AFTER)); return; }
        c->after[c->nafter++] = id;
    }
}

static void read_touches(reader *r, yyjson_val *o, yc_change *c) {
    yyjson_val *v = yyjson_obj_get(o, "touches"), *x;
    size_t i, n;
    if (!v) return;
    c->has |= YC_WH_TOUCHES;
    if (yyjson_is_null(v)) return;
    if (!yyjson_is_arr(v)) { wrong(r, yb_strdup("touches is a list of paths")); return; }
    if (yyjson_arr_size(v) > YC_WORK_TOUCHES) { wrong(r, yb_printf("touches: at most %d paths: name the folder that holds them", YC_WORK_TOUCHES)); return; }
    yb_buf b = { 0 };
    yyjson_arr_foreach(v, i, n, x) {
        const char *s = yyjson_get_str(x);
        while (s && !strncmp(s, "./", 2)) s += 2;
        if (!s || !*s || strlen(s) > 1024 || strpbrk(s, "\r\n")) { wrong(r, yb_strdup("touches: each is a path in the repository")); continue; }
        if (yb_path_absolute(s) || *s == '~' || !strncmp(s, "..", 2)) { wrong(r, yb_printf("touches: \"%.*s\" is to be named from the repository's top", (int)yb_utf8_cut(s, strlen(s), 80), s)); continue; }
        if (b.len) yb_buf_puts(&b, "\n");
        yb_buf_puts(&b, s);
    }
    c->touches = b.len ? yb_buf_take(&b) : NULL;
}

#define ITEM_KEYS "title said done brief after touches who look later"

/* put off, or not any more (w: the item, NULL one that is added). What is so already is no mistake: agents fill in what a tool names, and say with
 * `run` for each what that does for all of them: false of one that is not put off; true where from now on each waits for the person's start */
static void read_later(reader *r, yyjson_val *o, yc_change *c, const yc_work *w) {
    yyjson_val *v = yyjson_obj_get(o, "later");
    if (!v || yyjson_is_null(v)) return;
    if (!yyjson_is_bool(v)) { wrong(r, yb_strdup("later is true or false")); return; }
    c->later = yyjson_get_bool(v);
    if (c->later ? r->out->run == YC_RUN_HAND : !(w && (w->flags & YC_WORKF_LATER))) { c->later = false; c->has |= YC_WH_SAME; return; }
    c->has |= YC_WH_LATER;
    if (!spoke(r)) wrong(r, c->later ? yb_strdup("later: only the person puts off what is to be done: what comes before what is said with after, or place") : yb_printf("later: %s", yc_work_stays(w)));
    else if (w && w->state != YC_WORK_IDEA && w->state != YC_WORK_QUEUED && !(w->flags & YC_WORKF_WAITS)) wrong(r, yb_strdup("later: it has been started"));
}

/* what ADD and CHANGE have in common */
static void read_item(reader *r, yyjson_val *o, yc_change *c, const yc_work *w) {
    if (text(r, o, "title", 0, NULL, &c->title)) c->has |= YC_WH_TITLE;
    if (text(r, o, "said", YC_WORK_SAID_MAX, "copy the part that asks for it", &c->said) && c->said) {
        c->has |= YC_WH_SAID;
        c->found = r->ask->person || r->ask->said(r->ask->u, c->said, &c->in_thread, &c->in_seq);
        if (!c->found && c->kind == YC_WC_CHANGE) wrong(r, yb_strdup("said: these words are not in what the person wrote: copy them exactly, or leave said out"));
    }
    if (text(r, o, "done", YC_WORK_DONE_MAX, "a line or two: what can be seen when it is finished", &c->done)) c->has |= YC_WH_DONE;
    if (text(r, o, "brief", YC_WORK_BRIEF_MAX, "write it to a file of the project and name the file here", &c->brief)) c->has |= YC_WH_BRIEF;
    if ((c->has & YC_WH_TITLE) && !c->title) wrong(r, yb_strdup("title is empty"));
    if ((c->has & YC_WH_DONE) && !c->done && !r->ask->person) wrong(r, yb_strdup("done is empty: what can be seen when it is finished?"));
    read_after(r, o, c);
    read_touches(r, o, c);
    yyjson_val *look = yyjson_obj_get(o, "look");
    if (look && !yyjson_is_null(look)) {
        if (!yyjson_is_bool(look)) wrong(r, yb_strdup("look is true or false"));
        else { c->has |= YC_WH_LOOK; c->look = yyjson_get_bool(look); }
    }
    read_later(r, o, c, w);
    const char *who = NULL;
    if (text(r, o, "who", 200, "the id of a role or an agent", &who)) {
        char *no = NULL;
        c->has |= YC_WH_WHO;
        if (who && !(c->who = r->ask->who(r->ask->u, who, &no))) wrong(r, no);
    }
}

static void read_add(reader *r, yyjson_val *o) {
    yc_change *c = more(r, YC_WC_ADD, 0);
    only(r, o, ITEM_KEYS " project ref");
    read_item(r, o, c, NULL);
    if (!(c->has & YC_WH_TITLE)) wrong(r, yb_strdup("a title is needed"));
    if (!(c->has & YC_WH_DONE) && !r->ask->person) wrong(r, yb_strdup("done is needed: what can be seen when it is finished"));   /* (theirs: the main conversation says it, or their words are all there is) */
    char *no = NULL;
    if (!(c->project = r->ask->where(r->ask->u, o, &no))) wrong(r, no);
    if (!r->ask->person) return;
    c->found = true;
    if (c->said || !c->title) return;   /* only a title: that is what they said, and stays so whatever the main conversation makes of the title */
    if (strlen(c->title) > YC_WORK_SAID_MAX) { wrong(r, yb_printf("title is too long (at most %u bytes)", YC_WORK_SAID_MAX)); return; }
    c->said = c->title;
    c->has |= YC_WH_SAID;
}

static void read_change(reader *r, yyjson_val *o, int64_t id) {
    yc_work *w = named(r, id, yyjson_obj_get(o, "id"));
    if (!w) return;
    yc_change *c = more(r, YC_WC_CHANGE, id);
    only(r, o, "id " ITEM_KEYS " place");
    read_item(r, o, c, w);
    if (w->state == YC_WORK_DONE || w->state == YC_WORK_MERGED) {   /* the person has more to say of it: whoever did it goes on with that */
        if (!c->found) wrong(r, yb_strdup("it is finished: it goes on when the person says more about it (said, their words). If it does not hold (CI failed on it), return it with judge: that needs no words of theirs. Something else is a new item"));
        else if (w->flags & YC_WORKF_TAKEN) wrong(r, yb_strdup("the person took its conversation over: it is theirs until they give it back"));
        if (w->nsaid == YC_WORK_SAIDS) wrong(r, yb_strdup("it has as many of the person's words as it may: what they want besides is a new item"));
        if (c->has & (YC_WH_AFTER | YC_WH_WHO | YC_WH_LATER)) wrong(r, yb_strdup("it is finished: after, who and later are for one that has not begun"));
        return;
    }
    const bool waiting = w->state == YC_WORK_IDEA || w->state == YC_WORK_QUEUED, halted = w->state == YC_WORK_DOING && (w->flags & YC_WORKF_HALT);
    if ((c->has & YC_WH_AFTER) && !waiting && w->state != YC_WORK_STUCK) wrong(r, yb_strdup("after: it has been started, it waits for no other"));
    if ((c->has & YC_WH_WHO) && !waiting) {   /* (another conversation takes it over: yc_changes_do) */
        if (w->flags & YC_WORKF_TAKEN) wrong(r, yb_strdup("who: the person took its conversation over: it is theirs until they give it back"));
        else if (w->state != YC_WORK_STUCK && !halted) wrong(r, yb_strdup("who: it has been started: that is for one that is held up"));
        else if (halted && !spoke(r)) wrong(r, yb_printf("who: %s", yc_work_stays(w)));
        else if (w->fails >= YC_WORK_FAILS && !spoke(r)) wrong(r, yb_printf("who: it was held up %d times: ask the person", w->fails));
    }
    yyjson_val *place = yyjson_obj_get(o, "place");
    if (place && !yyjson_is_null(place)) {
        int64_t p = yc_work_number(place);
        if (!p) wrong(r, yb_strdup("place is a number: 1 is next"));
        else if (w->state != YC_WORK_QUEUED && w->state != YC_WORK_IDEA) wrong(r, yb_strdup("it has been started: it has no place in what comes next"));
        else { c->has |= YC_WH_PLACE; c->place = p > YC_WORKS_MAX ? YC_WORKS_MAX : (int)p; }
    }
    if (w->nsaid == YC_WORK_SAIDS && (c->has & YC_WH_SAID)) wrong(r, yb_strdup("it has as many of the person's words as it may: what they want besides is a new item"));
    if (!c->has) wrong(r, yb_strdup("nothing to change is given"));
}

static void read_judge(reader *r, yyjson_val *o, int64_t id) {
    yc_work *w = named(r, id, yyjson_obj_get(o, "id"));
    if (!w) return;
    yc_change *c = more(r, YC_WC_JUDGE, id);
    only(r, o, "id verdict wrong watch");
    const char *v = yyjson_get_str(yyjson_obj_get(o, "verdict"));
    c->pass = v && !strcmp(v, "pass");
    const char *bad = NULL, *watch = NULL;
    text(r, o, "wrong", YC_WORK_BRIEF_MAX, "what is wrong, not how it came about", &bad);
    text(r, o, "watch", YC_WORK_DONE_MAX, "a line each", &watch);
    if (!c->pass && (!v || strcmp(v, "return"))) { wrong(r, yb_strdup("verdict is \"pass\" or \"return\"")); return; }
    c->why = c->pass ? watch : bad;
    if (w->flags & YC_WORKF_TAKEN) { wrong(r, yb_strdup("the person took its conversation over: it is theirs until they give it back")); return; }
    const bool over = w->state == YC_WORK_DONE || w->state == YC_WORK_MERGED;   /* (finished, and it does not hold after all: what CI says once it is pushed) */
    if (w->state != YC_WORK_BACK && (c->pass || (w->state != YC_WORK_STUCK && !over))) {
        wrong(r, yb_strdup(over ? "it was judged: it passed" : w->state == YC_WORK_STUCK ? "it is held up, not finished: return it with what to do, start it again, or drop it"
                           : "it is not back yet: ycode writes to you when it is"));
        return;
    }
    const bool loose = w->flags & YC_WORKF_LOOSE;
    if (c->pass) {   /* (looked at again after this: yc_lead_change) */
        if (loose) wrong(r, yb_strdup("nothing of it is committed, so nothing could be merged: return it to be committed (where that has been done since, judge it once more)"));
        return;
    }
    if (!bad) wrong(r, yb_strdup("say in wrong what is wrong, all of it"));
    c->another = !r->ask->person && !loose && w->state == YC_WORK_BACK && w->thread && (w->backs + 1) % (YC_WORK_BACKS + 1) == 0;   /* (the person says it to whom they like) */
    if (over) {   /* (its conversation gone: another one, yc_changes_do) */
        if (!r->ask->person && w->backs >= YC_WORK_BACKS_MOST)
            wrong(r, yb_printf("it was returned %d times already: ask the person. What they say of it goes in with change (said)", w->backs));
    }
    else if (!w->thread) wrong(r, yb_strdup("its conversation is gone: what is wrong goes into its brief (change), and start gives it to another"));
    else if (r->ask->person) return;   /* (as often as they like) */
    else if (w->state == YC_WORK_STUCK) {   /* (it was not wrong, so that is not counted; but told so often, telling it does not help) */
        if (w->fails >= YC_WORK_FAILS && !spoke(r)) wrong(r, yb_printf("it was held up %d times: ask the person", w->fails));
    }
    else if (w->backs >= YC_WORK_BACKS && loose) wrong(r, yb_printf("it was returned %d times already, and still nothing of it is committed: ask the person", w->backs));
    else if (w->backs >= YC_WORK_BACKS_MOST)
        wrong(r, yb_printf("it was returned %d times already, and two conversations did it. If what the person asked for is there, pass it, and put the rest in watch; if it is not, ask the person", w->backs));
}

static void read_drop(reader *r, yyjson_val *o, int64_t id) {
    yc_work *w = named(r, id, yyjson_obj_get(o, "id"));
    if (!w) return;
    yc_change *c = more(r, YC_WC_DROP, id);
    only(r, o, "id why");
    text(r, o, "why", YC_WORK_DONE_MAX, "a line", &c->why);
    if (!c->why && !r->ask->person) wrong(r, yb_strdup("say why (why)"));
    if (w->state == YC_WORK_DONE && !r->ask->person) wrong(r, yb_strdup("it is finished: undoing it is the person's to decide"));
    else if (w->source != YC_WORK_ADDED && !spoke(r)) wrong(r, yb_strdup("the person asked for it: it is dropped when they say so"));
    for (int i = 0; i < r->out->n; i++)
        for (int k = 0; k < r->out->c[i].nafter; k++) if (r->out->c[i].after[k] == id) { wrong(r, yb_strdup("this call has another item wait for it (after)")); return; }
}

static const yc_change *change_of(const yc_changes *c, int kind, int64_t id) {
    for (int i = 0; i < c->n; i++) if (c->c[i].kind == kind && c->c[i].id == id) return &c->c[i];
    return NULL;
}

/* the person says that it is to be merged. One that is judged in this same call: once it has passed */
static void read_merge(reader *r, yyjson_val *x) {
    const int64_t id = yc_work_number(x);
    if (id) yb_snprintf(r->at, sizeof r->at, "merge #%lld", (long long)id);
    yc_work *w = named(r, id, x);
    if (!w) return;
    const yc_change *judged = change_of(r->out, YC_WC_JUDGE, id), *changed = change_of(r->out, YC_WC_CHANGE, id);
    const bool dropped = change_of(r->out, YC_WC_DROP, id) != NULL, goes_on = changed && changed->found && w->state == YC_WORK_DONE;
    yc_change *c = more(r, YC_WC_MERGE, id);
    if (w->flags & YC_WORKF_TAKEN) wrong(r, yb_strdup("the person took its conversation over: it is theirs until they give it back"));
    else if (dropped) wrong(r, yb_strdup("this call drops it"));
    else if (judged && !judged->pass) wrong(r, yb_strdup("this call returns it"));
    else if (goes_on) wrong(r, yb_strdup("this call has it go on with more of their words, so it is not finished: either merge it as it is and add what is new as another item, or have it go on now and merge it when it has passed again"));
    else if (!(judged && judged->pass) && w->state != YC_WORK_DONE) wrong(r, yb_strdup(w->state == YC_WORK_BACK ? "it is back and not judged: only what passed is merged" : "it has not passed yet: only that is merged"));
    else if (!spoke(r)) wrong(r, yb_strdup("only when the person says so: ask them. (They can have the list merge by itself, in its settings)"));
    if ((w->flags & YC_WORKF_LAND) && !w->land) c->has = YC_WH_SAME;
}

static void read_decided(reader *r, yyjson_val *o) {
    yyjson_val *given = yyjson_obj_get(o, "id");
    int64_t id = given && !yyjson_is_null(given) ? yc_work_number(given) : 0;
    if (given && !yyjson_is_null(given) && !id) { wrong(r, yb_strdup("id is an item's number")); return; }
    if (id && !yc_lead_work(r->ask->lead, id) && r->ask->over(r->ask->u, id) < 0) { wrong(r, yb_printf("there is no #%lld in this list", (long long)id)); return; }
    yc_change *c = more(r, YC_WC_DECIDED, id);
    only(r, o, "id what why undo");
    text(r, o, "what", YC_WORK_DONE_MAX, "a line", &c->what);
    text(r, o, "why", YC_WORK_DONE_MAX, "a line", &c->why);
    text(r, o, "undo", YC_WORK_DONE_MAX, "a line", &c->undo);
    if (!c->what || !c->undo) wrong(r, yb_strdup("what you decided (what) and how it is changed back (undo) are needed"));
}

/* the one added that `id` (-1 - its number) names */
static const yc_change *added(const yc_changes *c, int64_t id) {
    for (int i = 0, k = 0; i < c->n; i++) if (c->c[i].kind == YC_WC_ADD && -1 - k++ == id) return &c->c[i];
    return NULL;
}

/* one to be started: an item's number, or the ref of one added in this call (those were read before) */
static void read_start(reader *r, yyjson_val *x) {
    const yc_change_ask *ask = r->ask;
    int64_t id = 0;
    const char *s = yyjson_get_str(x);
    for (int k = 0; s && k < r->nref && !id; k++) if (r->ref[k] && !strcmp(r->ref[k], s)) id = -1 - k;
    if (!id) id = yc_work_number(x);
    if (id > 0) yb_snprintf(r->at, sizeof r->at, "start #%lld", (long long)id);
    if (id && change_of(r->out, YC_WC_START, id)) return;   /* (twice: once) */
    bool idea = false, again = false;   /* again: it was held up, the person stopped it, or it is back and its conversation is gone */
    if (id < 0) {
        const yc_change *c = added(r->out, id);
        idea = c && !c->found;
    } else {
        const yc_work *w = named(r, id, x);
        if (!w) return;
        const yc_change *c = change_of(r->out, YC_WC_CHANGE, id);
        idea = w->state == YC_WORK_IDEA && !(c && c->found);
        again = w->state == YC_WORK_STUCK || (w->state == YC_WORK_DOING && (w->flags & YC_WORKF_HALT)) || (w->state == YC_WORK_BACK && !w->thread);
        if (w->flags & YC_WORKF_TAKEN) { wrong(r, yb_strdup("the person took its conversation over: it is theirs until they give it back")); return; }
        if (change_of(r->out, YC_WC_JUDGE, id)) { wrong(r, yb_strdup("this call judges it: returned, its conversation goes on by itself")); return; }
        if (w->state == YC_WORK_BACK && !again) { wrong(r, yb_strdup("it is back: judge it")); return; }
        if (!again && w->state != YC_WORK_IDEA && w->state != YC_WORK_QUEUED) { wrong(r, yb_strdup(w->state == YC_WORK_DONE ? "it is finished" : "it has been started")); return; }
        if (again && w->fails >= YC_WORK_FAILS && !spoke(r)) { wrong(r, yb_printf("it was held up %d times: ask the person", w->fails)); return; }
        if (yc_work_stays(w) && !spoke(r)) { wrong(r, yb_strdup(yc_work_stays(w))); return; }
    }
    if (idea && !ask->person) wrong(r, yb_strdup("nobody asked for it yet: give the person's own words for it (said), or it waits for their yes"));
    else if (!again && r->hand && !spoke(r)) wrong(r, yb_strdup(r->paused ? "the list is stopped: a new one starts when the person says so" : "this list is started by hand: only when the person says so"));
    more(r, YC_WC_START, id);
}

/* what `id` would wait for once all is done: the changes' own, else the list's */
static int waits_for(const yc_changes *c, const yc_lead *l, int64_t id, const int64_t **after) {
    const yc_change *x = id < 0 ? added(c, id) : change_of(c, YC_WC_CHANGE, id);
    if (x && (id < 0 || (x->has & YC_WH_AFTER))) { *after = x->after; return x->nafter; }
    const yc_work *w = id > 0 ? yc_lead_work(l, id) : NULL;
    *after = w ? w->after : NULL;
    return w ? w->nafter : 0;
}

/* following what each waits for from `id` leads back to it: neither would ever start */
static bool circles(const yc_changes *c, const yc_lead *l, int64_t id) {
    int64_t seen[YC_WORKS_MAX + YC_WORK_CHANGES + 1];
    int n = 0;
    seen[n++] = id;
    for (int at = 0; at < n; at++) {
        const int64_t *after;
        int k = waits_for(c, l, seen[at], &after);
        for (int i = 0; i < k; i++) {
            if (after[i] == id) return true;
            bool had = false;
            for (int j = 0; j < n; j++) had |= seen[j] == after[i];
            if (!had && n < (int)(sizeof seen / sizeof seen[0])) seen[n++] = after[i];
        }
    }
    return false;
}

/* how the list is to go on */
static void read_run(reader *r, yyjson_val *v) {
    static const char *const how[] = { [YC_RUN_STOP] = "stop", [YC_RUN_GO] = "go", [YC_RUN_HAND] = "hand", [YC_RUN_AUTO] = "auto" };
    if (!v || yyjson_is_null(v)) return;
    const char *s = yyjson_get_str(v);
    for (int k = YC_RUN_STOP; k <= YC_RUN_AUTO; k++) if (s && !strcmp(s, how[k])) r->out->run = k;
    yb_snprintf(r->at, sizeof r->at, "run");
    if (!r->out->run) wrong(r, yb_strdup("it is \"stop\", \"go\", \"auto\" or \"hand\""));
    else if (r->ask->only_add) wrong(r, yb_strdup("only the conversation that keeps this list may; you may add to it"));
    else if (r->out->run != YC_RUN_STOP && !spoke(r)) wrong(r, yb_strdup("only when the person says so; stopping it is the one that you may do by yourself"));
}

bool yc_changes_read(yyjson_val *args, const yc_change_ask *ask, yc_changes *out, yb_buf *no) {
    static const struct { const char *key; int kind; } lists[] = { { "add", YC_WC_ADD }, { "change", YC_WC_CHANGE }, { "judge", YC_WC_JUDGE },
                                                                  { "start", YC_WC_START }, { "drop", YC_WC_DROP }, { "decided", YC_WC_DECIDED }, { "merge", YC_WC_MERGE } };
    enum { LISTS = sizeof lists / sizeof lists[0] };
    reader *r = yb_calloc(1, sizeof *r);
    r->ask = ask; r->out = out; r->no = no;
    size_t total = 0, i, n;
    yyjson_val *x;
    memset(out, 0, sizeof *out);
    yb_snprintf(r->at, sizeof r->at, "set_work");
    if (yyjson_is_obj(args)) only(r, args, "add change judge start drop decided merge then run");
    read_run(r, yyjson_obj_get(args, "run"));
    const int run = out->run, mode = !ask->lead->thread ? YC_LEAD_HAND : run == YC_RUN_HAND ? YC_LEAD_HAND : run == YC_RUN_AUTO ? YC_LEAD_AUTO : ask->lead->mode;
    r->paused = mode != YC_LEAD_HAND && (run == YC_RUN_STOP || (!run && yc_lead_paused(ask->lead)));
    r->hand = mode == YC_LEAD_HAND || r->paused;
    for (int k = 0; k < LISTS; k++) {
        yyjson_val *v = yyjson_obj_get(args, lists[k].key);
        if (!v || yyjson_is_null(v)) continue;
        yb_snprintf(r->at, sizeof r->at, "%s", lists[k].key);
        if (!yyjson_is_arr(v)) wrong(r, yb_strdup("it is a list, one for each"));
        else if (ask->only_add && lists[k].kind != YC_WC_ADD && yyjson_arr_size(v)) wrong(r, yb_strdup("only the conversation that keeps this list may; you may add to it"));
        else total += yyjson_arr_size(v);
    }
    yb_snprintf(r->at, sizeof r->at, "set_work");
    if (total > YC_WORK_CHANGES) wrong(r, yb_printf("%zu changes in one call, at most %d: do it in several", total, YC_WORK_CHANGES));
    else if (!total && !run && !no->len) wrong(r, yb_strdup("nothing to do is given"));
    if (no->len) { free(r); return false; }

    yyjson_val *add = yyjson_obj_get(args, "add");
    yyjson_arr_foreach(add, i, n, x) r->ref[r->nref++] = yyjson_get_str(yyjson_obj_get(x, "ref"));   /* (known before the first is read: one may wait for a later one) */
    int unfinished = ask->lead->nworks + r->nref;
    if (unfinished > YC_WORKS_MAX) wrong(r, yb_printf("the list would have %d unfinished items, it holds %d: finish or drop some first", unfinished, YC_WORKS_MAX));
    for (int k = 0; k < LISTS; k++) {
        yyjson_arr_foreach(yyjson_obj_get(args, lists[k].key), i, n, x) {
            const int kind = lists[k].kind;
            yb_snprintf(r->at, sizeof r->at, "%s %d", lists[k].key, (int)i + 1);
            if (kind == YC_WC_START) { read_start(r, x); continue; }
            if (kind == YC_WC_MERGE) { read_merge(r, x); continue; }
            if (!yyjson_is_obj(x)) { wrong(r, yb_strdup("it is an object")); continue; }
            if (kind == YC_WC_ADD) { read_add(r, x); continue; }
            if (kind == YC_WC_DECIDED) { read_decided(r, x); continue; }
            const int64_t id = yc_work_number(yyjson_obj_get(x, "id"));
            if (id) yb_snprintf(r->at, sizeof r->at, "%s #%lld", lists[k].key, (long long)id);
            if (id && (change_of(out, YC_WC_CHANGE, id) || change_of(out, YC_WC_JUDGE, id) || change_of(out, YC_WC_DROP, id) || (kind == YC_WC_DROP && change_of(out, YC_WC_START, id)))) {
                wrong(r, yb_strdup("this call says something about it already: one thing for each item"));
                continue;
            }
            if (kind == YC_WC_CHANGE) read_change(r, x, id);
            else if (kind == YC_WC_JUDGE) read_judge(r, x, id);
            else read_drop(r, x, id);
        }
    }
    yb_snprintf(r->at, sizeof r->at, "then");
    text(r, args, "then", YC_WORK_DONE_MAX, "a line", &out->then);
    if (out->then && !yyjson_arr_size(yyjson_obj_get(args, "merge"))) wrong(r, yb_strdup("it goes with merge: what is to be done once that is in"));
    for (int k = 0, a = 0; k < out->n; k++) {
        const yc_change *c = &out->c[k];
        const int64_t id = c->kind == YC_WC_ADD ? -1 - a++ : c->id;
        if ((c->kind != YC_WC_ADD && c->kind != YC_WC_CHANGE) || !c->nafter || !circles(out, ask->lead, id)) continue;
        if (id < 0) yb_snprintf(r->at, sizeof r->at, "add %d", (int)-id); else yb_snprintf(r->at, sizeof r->at, "change #%lld", (long long)id);
        wrong(r, yb_strdup("after: it would wait for itself, through what it waits for"));
    }
    free(r);
    if (!no->len) return true;
    yc_changes_free(out);
    return false;
}

void yc_changes_free(yc_changes *c) {
    for (int i = 0; i < c->n; i++) { free(c->c[i].touches); free(c->c[i].who); }
    c->n = 0;
}
