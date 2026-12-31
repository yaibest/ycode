/* What of an item is kept as JSON, in the columns of its row (lead.h, core/storelead.c): the person's words, what it waits
 * for, what came back, its worktree; and an item as the clients get it. Read back whatever is there: a row of another
 * version, one cut short. Pure. */
#include "core/lead/lead.h"
#include <stdlib.h>
#include <string.h>

static void add(yyjson_mut_doc *d, yyjson_mut_val *o, const char *key, const char *text) { if (text && *text) yyjson_mut_obj_add_str(d, o, key, text); }

static void ids(yyjson_mut_doc *d, yyjson_mut_val *o, const char *key, const int64_t *id, int n) {
    yyjson_mut_val *a = n ? yyjson_mut_obj_add_arr(d, o, key) : NULL;
    for (int i = 0; i < n; i++) yyjson_mut_arr_add_int(d, a, id[i]);
}

char *yc_work_json(const yc_work *w, int part) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = part == YC_WJ_SAID ? yyjson_mut_arr(d) : yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    switch (part) {
    case YC_WJ_SAID:
        for (int i = 0; i < w->nsaid; i++) {
            yyjson_mut_val *s = yyjson_mut_arr_add_obj(d, o);
            yyjson_mut_obj_add_str(d, s, "text", w->said[i].text ? w->said[i].text : "");
            if (!w->said[i].thread) continue;
            yyjson_mut_obj_add_int(d, s, "thread", w->said[i].thread);
            yyjson_mut_obj_add_int(d, s, "seq", w->said[i].seq);
        }
        break;
    case YC_WJ_WAITS:
        ids(d, o, "after", w->after, w->nafter);
        ids(d, o, "on", w->on, w->non);
        if (w->gone) { yyjson_mut_obj_add_int(d, o, "gone", w->gone); add(d, o, "gone_title", w->gone_title); }
        break;
    case YC_WJ_RESULT: add(d, o, "report", w->report); add(d, o, "watch", w->watch); add(d, o, "files", w->files); add(d, o, "steps", w->steps); add(d, o, "then", w->then); break;
    case YC_WJ_GIT:
        add(d, o, "branch", w->branch); add(d, o, "tree", w->tree); add(d, o, "base", w->base); add(d, o, "tip", w->tip); add(d, o, "main", w->main); add(d, o, "begun", w->begun);
        if (w->was) yyjson_mut_obj_add_int(d, o, "was", w->was);
        break;
    }
    const bool none = part == YC_WJ_SAID ? !yyjson_mut_arr_size(o) : !yyjson_mut_obj_size(o);
    char *json = none ? NULL : yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return json;
}

static void take(char **to, yyjson_val *o, const char *key) { yb_replace(to, yyjson_get_str(yyjson_obj_get(o, key))); }
static int64_t above(yyjson_val *v) { const int64_t n = yyjson_is_int(v) ? yyjson_get_sint(v) : 0; return n > 0 ? n : 0; }

static int take_ids(yyjson_val *o, const char *key, int64_t *id, int max, int64_t but) {
    size_t i, n;
    yyjson_val *x;
    int k = 0;
    yyjson_arr_foreach(yyjson_obj_get(o, key), i, n, x) if (above(x) && above(x) != but && k < max) id[k++] = above(x);
    return k;
}

void yc_work_from_json(yc_work *w, int part, const char *json) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d), *x;
    size_t i, n;
    switch (part) {
    case YC_WJ_SAID:
        while (w->nsaid) free(w->said[--w->nsaid].text);
        yyjson_arr_foreach(o, i, n, x) {
            const char *text = yyjson_get_str(yyjson_obj_get(x, "text"));
            if (!text || w->nsaid == YC_WORK_SAIDS) continue;
            w->said[w->nsaid++] = (yc_said){ yb_strdup(text), above(yyjson_obj_get(x, "thread")), yyjson_get_int(yyjson_obj_get(x, "seq")) };
        }
        break;
    case YC_WJ_WAITS:
        w->nafter = take_ids(o, "after", w->after, YC_WORK_AFTER, w->id);
        w->non = take_ids(o, "on", w->on, YC_WORK_AFTER, w->id);
        w->gone = above(yyjson_obj_get(o, "gone"));
        take(&w->gone_title, o, "gone_title");
        break;
    case YC_WJ_RESULT: take(&w->report, o, "report"); take(&w->watch, o, "watch"); take(&w->files, o, "files"); take(&w->steps, o, "steps"); take(&w->then, o, "then"); break;
    case YC_WJ_GIT:
        take(&w->branch, o, "branch"); take(&w->tree, o, "tree"); take(&w->base, o, "base"); take(&w->tip, o, "tip"); take(&w->main, o, "main"); take(&w->begun, o, "begun");
        w->was = above(yyjson_obj_get(o, "was"));
        break;
    }
    yyjson_doc_free(d);
}

/* ---- its conversation's plan ---- */

char *yc_work_steps(const char *plan) {
    yyjson_doc *d = plan ? yyjson_read(plan, strlen(plan), 0) : NULL;
    yb_buf b = { 0 };
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, x) {
        if (i == YC_WORK_STEPS) break;
        const char *is = yyjson_get_str(yyjson_obj_get(x, "status")), *text = yyjson_get_str(yyjson_obj_get(x, "content"));
        if (!text) continue;
        const char *end = text + strcspn(text, "\r\n");
        const size_t k = yb_utf8_cut(text, (size_t)(end - text), YC_WORK_STEP);
        if (!k) continue;
        const char mark = is && !strcmp(is, "completed") ? YC_STEP_DONE : is && !strcmp(is, "in_progress") ? YC_STEP_NOW : YC_STEP_NEXT;
        if (b.len) yb_buf_puts(&b, "\n");
        yb_buf_append(&b, &mark, 1);
        yb_buf_append(&b, text, k);
    }
    yyjson_doc_free(d);
    return b.len ? yb_buf_take(&b) : NULL;
}

bool yc_work_step_at(const char *steps, int *done, int *of, const char **now, size_t *n) {
    const char *next = NULL;
    *done = *of = 0;
    *now = NULL;
    for (const char *s = steps; s && *s;) {
        const size_t k = strcspn(s, "\n");
        ++*of;
        *done += *s == YC_STEP_DONE;
        if (*s == YC_STEP_NOW && !*now) *now = s;
        if (*s == YC_STEP_NEXT && !next) next = s;
        s += k + (s[k] != 0);
    }
    if (!*now) *now = next;   /* (none is said to be going on: the first that is left) */
    *n = *now ? strcspn(++*now, "\n") : 0;
    return *of > 0;
}

/* ---- a list's own ---- */

/* who does an item (yc_work.who): only an object says so */
static char *who_of(yyjson_val *v) { return yyjson_is_obj(v) && yyjson_obj_size(v) ? yyjson_val_write(v, 0, NULL) : NULL; }

/* s, JSON, as a value of the document; false: it is none */
static bool put_json(yyjson_mut_doc *d, yyjson_mut_val *o, const char *key, const char *s) {
    yyjson_doc *x = s ? yyjson_read(s, strlen(s), 0) : NULL;
    if (x) yyjson_mut_obj_add_val(d, o, key, yyjson_val_mut_copy(d, yyjson_doc_get_root(x)));
    yyjson_doc_free(x);
    return x != NULL;
}

char *yc_lead_json(const yc_lead *l) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    if (l->together > 0) yyjson_mut_obj_add_int(d, o, "together", l->together);   /* (none kept: a list of before 2026-12-31 that nobody set, one at a time) */
    if (l->lands) yyjson_mut_obj_add_bool(d, o, "lands", true);
    put_json(d, o, "who", l->who);
    ids(d, o, "stuck", l->stuck, l->nstuck);
    char *json = yyjson_mut_obj_size(o) ? yyjson_mut_write(d, 0, NULL) : NULL;
    yyjson_mut_doc_free(d);
    return json;
}

void yc_lead_from_json(yc_lead *l, const char *json) {
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    const int n = yyjson_get_int(yyjson_obj_get(o, "together"));
    l->together = n < 1 ? 1 : n > YC_LEAD_TOGETHER ? YC_LEAD_TOGETHER : n;
    free(l->who);
    l->who = who_of(yyjson_obj_get(o, "who"));
    l->lands = yyjson_is_true(yyjson_obj_get(o, "lands"));
    l->nstuck = take_ids(o, "stuck", l->stuck, YC_LEAD_ROW, 0);
    yyjson_doc_free(d);
}

/* ---- as the clients get it ---- */

#define SHORT_REPORT 400   /* bytes of one's own account beside it in the list; the item itself has it whole */

static void num(yyjson_mut_doc *d, yyjson_mut_val *o, const char *key, int64_t n) { if (n) yyjson_mut_obj_add_int(d, o, key, n); }

void yc_work_show(yyjson_mut_doc *d, yyjson_mut_val *o, const yc_work *w, bool whole) {
    yyjson_mut_obj_add_int(d, o, "id", w->id);
    yyjson_mut_obj_add_int(d, o, "state", w->state);
    yyjson_mut_obj_add_str(d, o, "title", w->title ? w->title : "");
    num(d, o, "project", w->project);
    num(d, o, "source", w->source);
    num(d, o, "flags", w->flags);
    num(d, o, "thread", w->thread);
    num(d, o, "was", w->was);
    num(d, o, "fails", w->fails);
    num(d, o, "backs", w->backs);
    num(d, o, "tokens", w->tokens);
    num(d, o, "created", w->created);
    num(d, o, "started", w->started);
    num(d, o, "ended", w->ended);
    num(d, o, "asked", w->asked);
    ids(d, o, "after", w->after, w->nafter);
    if (w->gone) { yyjson_mut_obj_add_int(d, o, "gone", w->gone); add(d, o, "gone_title", w->gone_title); }
    add(d, o, "command", w->command);
    num(d, o, "land", w->land);
    add(d, o, "unmerged", w->unmerged);
    if (w->who) put_json(d, o, "who", w->who);
    if (w->report) {
        const size_t n = strlen(w->report);
        yyjson_mut_obj_add_strn(d, o, "report", w->report, whole ? n : yb_utf8_cut(w->report, n, SHORT_REPORT));
    }
    if (whole) add(d, o, "steps", w->steps);
    else {   /* how far it is, and at what */
        int done, of;
        const char *now;
        size_t n;
        if (yc_work_step_at(w->steps, &done, &of, &now, &n)) {
            yyjson_mut_obj_add_int(d, o, "steps", of);
            num(d, o, "at", done);
            if (n) yyjson_mut_obj_add_strn(d, o, "step", now, n);
        }
    }
    if (!whole) return;
    ids(d, o, "on", w->on, w->non);
    add(d, o, "done", w->done);
    add(d, o, "brief", w->brief);
    add(d, o, "touches", w->touches);
    add(d, o, "watch", w->watch);
    add(d, o, "files", w->files);
    add(d, o, "branch", w->branch);
    add(d, o, "tree", w->tree);
    add(d, o, "base", w->base);
    if (!w->nsaid) return;
    yyjson_mut_val *said = yyjson_mut_obj_add_arr(d, o, "said");
    for (int i = 0; i < w->nsaid; i++) {
        yyjson_mut_val *s = yyjson_mut_arr_add_obj(d, said);
        yyjson_mut_obj_add_str(d, s, "text", w->said[i].text ? w->said[i].text : "");
        num(d, s, "thread", w->said[i].thread);
        num(d, s, "seq", w->said[i].seq);
    }
}
