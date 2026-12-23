/* wttrees.h: the attached worktrees, kept in memory as their rows are written (storewt.c). */
#include "core/git/wttrees.h"
#include "core/git/gitops.h"
#include "core/res.h"
#include "core/store.h"
#include "os/proc.h"
#include <stdlib.h>
#include <string.h>

static yc_tree *trees;
static unsigned orders;
static unsigned long refused;

unsigned long yc_trees_refused(void) { return refused; }

yc_tree *yc_tree_get(int64_t id) {
    for (yc_tree *w = trees; w && id > 0; w = w->next) if (w->id == id) return w;
    return NULL;
}

yc_tree *yc_tree_at_path(const char *path) {
    for (yc_tree *w = trees; w && path; w = w->next) if (!strcmp(w->path, path)) return w;
    return NULL;
}

static yc_tree_link *link_of(const yc_tree *w, int64_t thread) {
    for (int i = 0; i < w->nlinks; i++) if (w->links[i].thread == thread) return &w->links[i];
    return NULL;
}

int yc_tree_how(const yc_tree *w, int64_t thread) {
    const yc_tree_link *l = w ? link_of(w, thread) : NULL;
    return l ? l->how : 0;
}

int yc_tree_turn(const yc_tree *w, int64_t thread) {
    const yc_tree_link *l = w ? link_of(w, thread) : NULL;
    return l ? l->turn : 0;
}

static void take_row(yc_tree *w, const yc_wt_row *r) {
    w->project = r->project;
    yb_replace(&w->path, r->path);
    yb_replace(&w->branch, r->branch);
    yb_replace(&w->base_ref, r->base_ref);
    yb_replace(&w->base_oid, r->base_oid);
    w->managed = r->managed;
    w->state = r->state;
}

static yc_tree *tree_of(const yc_wt_row *r) {
    yc_tree *w = yc_tree_get(r->id);
    if (!w) {
        w = calloc(1, sizeof *w);
        if (!w) abort();
        w->id = r->id;
        w->next = trees;
        trees = w;
    }
    take_row(w, r);
    return w;
}

static void link_put(yc_tree *w, int64_t thread, int how, int turn) {
    if (link_of(w, thread)) return;
    w->links = realloc(w->links, sizeof *w->links * (size_t)(w->nlinks + 1));
    if (!w->links) abort();
    w->links[w->nlinks++] = (yc_tree_link){ thread, how, ++orders, turn };
}

/* a conversation's link gone; the last one: the tree out of memory (its row stays) */
static void link_drop(yc_tree *w, int64_t thread) {
    for (int i = 0; i < w->nlinks; i++)
        if (w->links[i].thread == thread) { memmove(&w->links[i], &w->links[i + 1], sizeof *w->links * (size_t)(w->nlinks - i - 1)); w->nlinks--; break; }
    if (w->nlinks) return;
    for (yc_tree **pp = &trees; *pp; pp = &(*pp)->next)
        if (*pp == w) { *pp = w->next; break; }
    free(w->path); free(w->branch); free(w->base_ref); free(w->base_oid); free(w->links);
    free(w);
}

static void load_row(void *u, int64_t thread, int how, const yc_wt_row *r) {
    (void)u;
    if (yc_thread_get(thread)) link_put(tree_of(r), thread, how, 0);
}

void yc_trees_load(int64_t project) {
    yc_store_load_trees(project, load_row, NULL);
    for (yc_thread *t = CORE.threads; t; t = t->next) {   /* its agent's session is not open: where it is, it says when it is */
        if (project && t->project != project) continue;
        yc_tree *w = yc_tree_get(t->at_tree);
        if (t->at_tree && (!w || !link_of(w, t->id) || w->state != YC_WT_READY)) t->at_tree = 0;
    }
}

int yc_trees_of(const yc_thread *t, yc_tree **out, int max) {
    unsigned at[YC_TREES_MAX];
    int n = 0;
    if (max > YC_TREES_MAX) max = YC_TREES_MAX;
    for (yc_tree *w = trees; w; w = w->next) {
        const yc_tree_link *l = link_of(w, t->id);
        if (!l || n == max) continue;
        int i = n++;
        for (; i > 0 && at[i - 1] > l->order; i--) { at[i] = at[i - 1]; out[i] = out[i - 1]; }
        at[i] = l->order;
        out[i] = w;
    }
    return n;
}

bool yc_trees_any(const yc_thread *t) {
    for (yc_tree *w = trees; w; w = w->next) if (link_of(w, t->id)) return true;
    return false;
}

static yc_tree_text text_of(const char *s) { return (yc_tree_text){ s ? s : "", s ? strlen(s) : 0 }; }

void yc_trees_emit(yc_thread *t) {
    yc_tree *w[YC_TREES_MAX];
    int n = yc_trees_of(t, w, YC_TREES_MAX);
    yb_buf b = { 0 };
    for (int i = 0; i < n; i++)
        yc_trees_put(&b, &(yc_tree_info){ .id = w[i]->id, .root = (int)yc_root_of(w[i]->path), .state = w[i]->state, .how = yc_tree_how(w[i], t->id),
                                          .managed = w[i]->managed, .at = t->at_tree == w[i]->id, .merging = w[i]->merging,
                                          .branch = text_of(w[i]->branch), .base = text_of(w[i]->base_ref), .path = text_of(w[i]->path) });
    yc_msg *m = yc_msg_new(EV_TREES);
    m->thread = t->id;
    m->nblob = b.len;
    m->blob = b.len ? yb_buf_take(&b) : NULL;
    yb_buf_free(&b);
    yc_emit(m);
}

bool yc_tree_room(const yc_thread *t) {
    yc_tree *have[YC_TREES_MAX];
    int n = yc_trees_of(t, have, YC_TREES_MAX);
    for (int i = 0; i < n; i++) if (have[i]->state == YC_WT_DELETED) return true;
    return n < YC_TREES_MAX;
}

bool yc_tree_attach(yc_thread *t, int64_t id, int how) {
    yc_tree *w = yc_tree_get(id);
    if (w && link_of(w, t->id)) return true;
    yc_tree *have[YC_TREES_MAX];
    int n = yc_trees_of(t, have, YC_TREES_MAX);
    if (n == YC_TREES_MAX) {   /* full: the oldest deleted one makes room; none: refused */
        int i = 0;
        while (i < n && have[i]->state != YC_WT_DELETED) i++;
        if (i == n) { refused++; return false; }
        yc_store_tree_unlink(t->id, have[i]->id);
        link_drop(have[i], t->id);
    }
    yc_wt_row r;
    if (!yc_store_wt_get(id, &r)) return false;
    link_put(tree_of(&r), t->id, how, t->turn);
    yc_wt_row_free(&r);
    yc_store_tree_link(t->id, id, how);
    yc_trees_emit(t);
    return true;
}

void yc_tree_unmade(int64_t id) {
    for (yc_tree *w; (w = yc_tree_get(id)) && w->nlinks;) {
        int64_t thread = w->links[0].thread;
        yc_store_tree_unlink(thread, id);
        link_drop(w, thread);   /* (its last: w is gone) */
        yc_thread *t = yc_thread_get(thread);
        if (t) yc_trees_emit(t);
    }
}

void yc_tree_changed(int64_t id) {
    yc_tree *w = yc_tree_get(id);
    yc_wt_row r;
    if (!w || !yc_store_wt_get(id, &r)) return;
    take_row(w, &r);
    yc_wt_row_free(&r);
    for (int i = 0; i < w->nlinks; i++) {
        yc_thread *t = yc_thread_get(w->links[i].thread);
        if (!t) continue;
        if (t->at_tree == id && w->state != YC_WT_READY) { t->at_tree = 0; yc_store_set_at(t->id, 0); }
        yc_trees_emit(t);
    }
    yc_res_invalidate((yc_rkey){ RK_TREE, id, 0, NULL });
}

void yc_tree_set_at(yc_thread *t, int64_t id) {
    yc_tree *w = yc_tree_get(id);
    if (id && (!w || !link_of(w, t->id) || w->state != YC_WT_READY)) id = 0;
    if (id) w->fresh = false;
    if (t->at_tree == id) return;
    t->at_tree = id;
    yc_store_set_at(t->id, id);
    yc_trees_emit(t);
}

void yc_trees_forget(yc_thread *t) {
    for (yc_tree *w = trees, *nx; w; w = nx) {
        nx = w->next;
        if (link_of(w, t->id)) link_drop(w, t->id);
    }
}

/* ---- RK_TREE: an attached worktree against where it began ---- */

const char *yc_tree_folder(int64_t id) {
    const yc_tree *w = yc_tree_get(id);
    if (w) return w->state == YC_WT_READY ? w->path : NULL;
    yc_wt_row r;   /* attached to none (adopted from the Git view, its conversation deleted): not in memory */
    if (id <= 0 || !yc_store_wt_get(id, &r)) return NULL;
    const char *folder = r.state == YC_WT_READY && r.path ? yc_root_path(yc_root_of(r.path)) : NULL;
    yc_wt_row_free(&r);
    return folder;
}

char *yc_tree_extra(int64_t id) {
    const yc_tree *w = yc_tree_get(id);
    if (w) return yb_printf("%s\t%s", w->base_oid ? w->base_oid : "", w->base_ref ? w->base_ref : "");
    yc_wt_row r;
    if (id <= 0 || !yc_store_wt_get(id, &r)) return NULL;
    char *x = yb_printf("%s\t%s", r.base_oid ? r.base_oid : "", r.base_ref ? r.base_ref : "");
    yc_wt_row_free(&r);
    return x;
}

static int count_of(const char *dir, const char *range) {   /* a range's commits; -1 not known */
    char *argv[] = { "git", "rev-list", "--count", (char *)range, NULL }, *out = NULL;
    int n = yb_run(dir, argv, NULL, &out, 64) == 0 && out ? atoi(out) : -1;
    free(out);
    return n;
}

char *yc_res_tree(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)key;
    const char *tab = extra ? strchr(extra, '\t') : NULL;
    char base[80] = "", ref[256] = "";
    if (tab) { yb_snprintf(base, sizeof base, "%.*s", (int)(tab - extra), extra); yb_snprintf(ref, sizeof ref, "%s", tab + 1); }
    int dirty = 0, files = 0;
    char *e = yc_git_count_since(root, base[0] ? base : NULL, &files, &dirty);
    if (e) { *err = e; return NULL; }
    int ahead = -1, behind = -1;
    if (base[0]) { char *r = yb_printf("%s..HEAD", base); ahead = count_of(root, r); free(r); }
    if (ref[0]) { char *r = yb_printf("HEAD..%s", ref); behind = count_of(root, r); free(r); }
    char *s = yb_printf("%d\t%d\t%d\t%d", files, dirty, ahead, behind);
    *n = strlen(s);
    return s;
}
