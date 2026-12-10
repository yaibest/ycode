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

static bool unseen(const yc_thread *t) {
    return t->turn > 0 && t->turn > t->seen_turn && !running(t) && t->status != TH_ERROR && t->pending == 0;
}

static void count(yc_project *p) {
    int run = 0, wait = 0, review = 0, err = 0, fresh = 0;
    const yc_thread *list[YC_DOCK_ASKS];
    int nlist = 0;
    /* the waiting ones first, the oldest first (least recently updated), then the stopped ones, then (12-11) the ones
     * whose changes wait to be reviewed (a click on the tile goes to one of them first) */
    for (int pass = 0; pass < 3; pass++)
        for (const yc_thread *t = CORE.threads; t; t = t->next) {
            if (t->project != p->id || !counted(t)) continue;
            bool w = t->pending > 0, e = !w && t->status == TH_ERROR, r = !w && !e && t->review.turn > 0;
            if (pass == 0) {
                run += running(t) && !w;
                wait += w ? t->pending : 0;
                review += t->review.turn > 0;
                err += e;
                fresh += unseen(t);
            }
            if (!(pass == 0 ? w : pass == 1 ? e : r) || nlist == YC_DOCK_ASKS) continue;
            int at = nlist;   /* by updated, oldest first, among its pass's */
            while (at > 0 && pass == 0 && list[at - 1]->pending > 0 && list[at - 1]->updated > t->updated) { list[at] = list[at - 1]; at--; }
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
                fresh == p->sum_unseen && ((!text && !p->sum_list) || (text && p->sum_list && !strcmp(text, p->sum_list)));
    if (same) { free(text); return; }
    p->sum_running = run; p->sum_waiting = wait; p->sum_review = review; p->sum_error = err; p->sum_unseen = fresh;
    free(p->sum_list);
    p->sum_list = text;
    p->sum_ver++;
    p->sum_sent = true;
    yc_msg *m = yc_msg_new(EV_PROJECT_SUMMARY);
    m->project = p->id;
    m->i1 = run; m->i2 = wait; m->i3 = review;
    m->seq = err;
    m->base = (uint64_t)fresh;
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
