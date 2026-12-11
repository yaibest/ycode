/* EV_PROJECT_SUMMARY (batch 14 D1, docs/design/product/project-dock.md): what a project's threads are at, counted by the
 * core so the window never walks the threads to show it (the Dock, the thread list's project rows). A thread's change
 * marks its project; at the end of the loop's turn (a uv_check) each marked project is counted again, its threads walked
 * once, and sent only when something it says changed. */
#include "core/core_internal.h"
#include <stdlib.h>
#include <string.h>

static uv_check_t check;
static bool any_dirty;

static bool running(const yc_thread *t) { return t->status == TH_RUNNING || t->status == TH_STARTING || (t->bg && *t->bg); }

/* a thread of the person's own list: not a sub-agent's conversation, not one another thread drives */
static bool counted(const yc_thread *t) { return !t->parent && !t->driven; }

/* 12-11: "to review" (待验收) is a turn ended that the person has not looked at yet, with or without changes: looking at
 * it is accepting it (changes are accepted by default, a turn can be reverted). It took the place of "done, not seen". */
static bool to_review(const yc_thread *t) {
    return t->turn > 0 && t->turn > t->seen_turn && !running(t) && t->status != TH_ERROR && t->pending == 0;
}

static void count(yc_project *p) {
    int run = 0, wait = 0, review = 0, err = 0;
    const yc_thread *list[YC_DOCK_ASKS];
    int nlist = 0;
    /* (12-11) the stopped ones first, then the waiting ones, the oldest first (least recently updated), then the ones to
     * review: the order a switch to the project goes by (ui/actions.c ui_project_focus) */
    for (int pass = 0; pass < 3; pass++)
        for (const yc_thread *t = CORE.threads; t; t = t->next) {
            if (t->project != p->id || !counted(t)) continue;
            bool w = t->pending > 0, e = !w && t->status == TH_ERROR, r = to_review(t);
            if (pass == 0) {
                run += running(t) && !w;
                wait += w ? t->pending : 0;
                review += r;
                err += e;
            }
            if (!(pass == 0 ? e : pass == 1 ? w : r) || nlist == YC_DOCK_ASKS) continue;
            int at = nlist;   /* by updated, oldest first, among its pass's */
            while (at > 0 && pass == 1 && list[at - 1]->pending > 0 && list[at - 1]->updated > t->updated) { list[at] = list[at - 1]; at--; }
            list[at] = t;
            nlist++;
        }
    yc_buf b = { 0 };
    for (int i = 0; i < nlist; i++) {
        const char *title = list[i]->title ? list[i]->title : "";
        size_t n = yc_utf8_cut(title, strlen(title), YC_DOCK_TITLE);
        char head[48];
        char kind = list[i]->pending > 0 ? 'w' : list[i]->status == TH_ERROR ? 'e' : 'r';
        int hn = yc_snprintf(head, sizeof head, "%lld\t%c\t", (long long)list[i]->id, kind);
        yc_buf_append(&b, head, (size_t)hn);
        for (size_t k = 0; k < n; k++) {   /* one line: no tab or newline of its own */
            char c = title[k] == '\t' || title[k] == '\n' || title[k] == '\r' ? ' ' : title[k];
            yc_buf_append(&b, &c, 1);
        }
        yc_buf_append(&b, "\n", 1);
    }
    char *text = b.len ? yc_buf_take(&b) : (yc_buf_free(&b), NULL);
    bool same = p->sum_sent && run == p->sum_running && wait == p->sum_waiting && review == p->sum_review && err == p->sum_error &&
                ((!text && !p->sum_list) || (text && p->sum_list && !strcmp(text, p->sum_list)));
    if (same) { free(text); return; }
    p->sum_running = run; p->sum_waiting = wait; p->sum_review = review; p->sum_error = err;
    free(p->sum_list);
    p->sum_list = text;
    p->sum_ver++;
    p->sum_sent = true;
    yc_msg *m = yc_msg_new(EV_PROJECT_SUMMARY);
    m->project = p->id;
    m->i1 = run; m->i2 = wait; m->i3 = review;
    m->seq = err;
    m->ver = p->sum_ver;
    if (text) { m->blob = yc_strdup(text); m->nblob = strlen(text); }
    yc_emit(m);
}

static void flush(uv_check_t *h) {
    (void)h;
    if (!any_dirty) return;
    any_dirty = false;
    for (yc_project *p = CORE.projects; p; p = p->next)
        if (p->sum_dirty) { p->sum_dirty = false; count(p); }
}

void yc_projsum_init(uv_loop_t *loop) {
    uv_check_init(loop, &check);
    uv_check_start(&check, flush);
    uv_unref((uv_handle_t *)&check);
}

void yc_project_dirty(int64_t project) {
    for (yc_project *p = CORE.projects; p; p = p->next)
        if (p->id == project) { p->sum_dirty = any_dirty = true; return; }
}

void yc_projsum_all(void) {
    for (yc_project *p = CORE.projects; p; p = p->next) { p->sum_sent = false; p->sum_dirty = false; count(p); }
}

void yc_projsum_forget(yc_project *p) {
    free(p->sum_list);
    p->sum_list = NULL;
}
