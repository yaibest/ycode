/* turnfolders.h. A turn with other folders is a `live` from its message to its counts: each folder's look before it, the wait
 * for them, each one's look after it. The folder's tasks are KEEP tasks on GITW with its path as their serial key, so a turn's
 * looks, a going back and the next turn's looks happen there in the order they were asked for. */
#include "core/git/turnfolders.h"
#include "core/git/gitops.h"
#include "core/git/turnback.h"
#include "core/git/wttrees.h"
#include "core/group/group.h"
#include "core/lanes.h"
#include "core/res.h"
#include "core/store.h"
#include "os/env.h"
#include "os/fs.h"
#include "os/proc.h"
#include "text/linediff.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MOST (YC_TURN_MEMBERS + YC_TURN_TREES)
#define LOOK_SECONDS 120.0         /* each git of a look (a checkpoint's own) */

enum { F_NONE = 0, F_LOOKING, F_LOOKED, F_MISSED };
typedef struct { int64_t row, project, worktree; char *path; int state; char tree[YC_GIT_OID]; } folder;   /* tree: as the turn found it */

typedef struct live {
    unsigned no;
    int64_t thread;
    int turn;
    char *prefix;
    folder f[MOST];
    int n;
    bool waiting, own_ready, dead;     /* before: the message waits; its own checkpoint is there. dead: nothing of it is told or kept */
    double t0;
    void (*then)(int64_t thread, void *u);
    void *u;
    bool ended, own_counted;           /* after: the folders still counted; its own folder's counts */
    int left;
    yc_review sum;
    char *list;
    struct live *next;
} live;

static live *lives;
static unsigned numbers;
static yc_turns_stats ST;
static uv_timer_t timer;
static bool timer_on;

void yc_turns_get_stats(yc_turns_stats *out) { *out = ST; }

static char *prefix_of(const yc_thread *t) {
    return t->refs_ns ? yb_printf("refs/ycode/%s/turns/%lld", t->refs_ns, (long long)t->id) : yb_printf("refs/ycode/turns/%lld", (long long)t->id);
}

static live *live_no(unsigned no) {
    for (live *l = lives; l; l = l->next) if (l->no == no) return l;
    return NULL;
}

static void live_free(live *l) {
    for (live **p = &lives; *p; p = &(*p)->next) if (*p == l) { *p = l->next; break; }
    for (int i = 0; i < l->n; i++) free(l->f[i].path);
    free(l->prefix);
    free(l->list);
    free(l);
}

static live *live_new(yc_thread *t, int turn) {
    live *l = calloc(1, sizeof *l);
    if (!l) abort();
    l->no = ++numbers;
    l->thread = t->id;
    l->turn = turn;
    l->prefix = prefix_of(t);
    l->next = lives;
    return lives = l;
}

static void changed(int64_t thread) { yc_res_invalidate((yc_rkey){ RK_TURNFOLDERS, thread, 0, NULL }); }

/* ---- the tasks ---- */

enum { T_BEFORE, T_AFTER, T_DROP, T_BACK, T_OWN };
typedef struct task {
    int kind;
    unsigned no;                   /* its live's, or its going back's; 0 none */
    int64_t thread, row;
    int turn;
    char *path, *alt;              /* alt: another folder of the same repository, for the refs when it is gone (a worktree's project); NULL */
    char *prefix, *base;           /* base: the commit an attached worktree began at, its "before" (AFTER) */
    char tree[YC_GIT_OID];
    bool orphan;                   /* AFTER: a turn the last run was cut off in: nobody waits for it */
    char *drop;                    /* DROP: the refs' folder. BACK: the turns' refs, a folder a line */
    /* BACK, OWN */
    yc_turn_pair *pairs;
    int npairs;
    int64_t undo;                  /* the row whose pair undoes it, 0 none (it is itself an undo) */
    char *own_ref;                 /* OWN: the checkpoint it goes back to */
    char *name;                    /* what the folder is called in what is said of it */
    /* found */
    char *err;
    bool no_repo;
    int files, added, removed, left, commits;
    char *named;                   /* the files left, a line each */
} task;

static void task_free(task *k) {
    free(k->path); free(k->alt); free(k->prefix); free(k->base); free(k->drop); free(k->pairs); free(k->own_ref); free(k->name); free(k->err); free(k->named);
    free(k);
}

static task *task_new(int kind, const char *path, const char *prefix) {
    task *k = calloc(1, sizeof *k);
    if (!k) abort();
    k->kind = kind;
    k->path = yb_strdup(path);
    k->prefix = yb_strdup(prefix);
    return k;
}

static char *temp_of(const task *k, const char *what) {
    static const char *const kinds[] = { "before", "after", "drop", "back", "own" };
    return yb_printf("%s/turn-%s-%s-%lld-%lld.tmp", CORE.data_dir, kinds[k->kind], what, (long long)k->thread, (long long)k->row);
}

static void drop_folder(const task *k, const char *prefix) {
    char *tmp = temp_of(k, "refs");
    const char *at = yb_fs_exists(k->path) ? k->path : k->alt;
    if (at && yb_fs_exists(at)) yc_refs_drop(at, prefix, tmp);
    free(tmp);
}

static char *look(const task *k, const char *ref, char tree[YC_GIT_OID]) {
    char *idx = yc_checkpoint_index(k->path);
    char *err = yc_git_tree_now(k->path, idx, true, tree, YC_GIT_OID);
    if (!err && ref) err = yc_git_ref_tree(k->path, ref, tree, yc_git_ref_exists(k->path, "HEAD") ? "HEAD" : NULL);
    free(idx);
    return err;
}

static void before_work(task *k) {
    if (!yb_fs_exists(k->path)) { k->no_repo = true; return; }
    if (!yc_git_is_repo(k->path)) { k->no_repo = true; return; }
    char *ref = yc_turn_ref(k->prefix, k->turn, k->row, "a");
    k->err = look(k, ref, k->tree);
    free(ref);
    if (k->err) {   /* (a folder another repository ignores, which has none of its own: git adds nothing of it) */
        char *ignored[] = { "git", "check-ignore", "-q", ".", NULL };
        k->no_repo = yb_run(k->path, ignored, NULL, NULL, 0) == 0;
    }
}

#define COUNT_HUNKS 4096   /* as jobs.c counts a turn's */
static void count(void *u, const char *path, char status, const char *old_text, const char *new_text, const char *index_text) {
    (void)path; (void)status; (void)index_text;
    task *k = u;
    k->files++;
    if (!strcmp(old_text, "(binary file)") || !strcmp(new_text, "(binary file)")) return;
    yb_hunk *h = malloc(sizeof *h * COUNT_HUNKS);
    if (!h) abort();
    int n = yb_line_diff(old_text, strlen(old_text), new_text, strlen(new_text), true, h, COUNT_HUNKS);
    for (int i = 0; i < n && i < COUNT_HUNKS; i++) { k->added += h[i].new_count; k->removed += h[i].old_count; }
    free(h);
}

/* the look after a turn; the same as before it: both refs go. files, added, removed */
static void after_work(task *k) {
    char *a = yc_turn_ref(k->prefix, k->turn, k->row, "a"), *b = yc_turn_ref(k->prefix, k->turn, k->row, "b"), *both = yc_turn_ref(k->prefix, k->turn, k->row, NULL);
    char now[YC_GIT_OID] = "";
    if (!yb_fs_exists(k->path)) k->no_repo = true;
    else if (k->base) {   /* a worktree made in this turn: it was as its first commit has it */
        char *tree = yb_printf("%s^{tree}", k->base);
        k->err = yc_git_ref_tree(k->path, a, tree, k->base);
        free(tree);
    } else if (k->orphan && !yc_git_ref_exists(k->path, a)) k->no_repo = true;
    if (!k->no_repo && !k->err) k->err = look(k, b, now);
    if (!k->no_repo && !k->err && strcmp(now, k->tree)) k->err = yc_git_changes_between(k->path, a, b, count, k);
    if (!k->files) drop_folder(k, both);
    free(a); free(b); free(both);
}

static void named(yb_buf *b, const yc_back_plan *p) {
    for (int i = 0; i < p->nleft && i < YC_BACK_NAMED; i++) {
        const char *s = p->left[i].path;
        for (; *s; s++) yb_buf_append(b, (unsigned char)*s < 0x20 ? "?" : s, 1);
        yb_buf_append(b, "\n", 1);
    }
}

static void back_work(task *k) {
    char *tmp = temp_of(k, "pairs"), *undo_a = NULL, *undo_b = NULL;
    char now[YC_GIT_OID], then[YC_GIT_OID];
    if (k->undo) { undo_a = yc_turn_ref(k->prefix, 0, k->undo, "a"); undo_b = yc_turn_ref(k->prefix, 0, k->undo, "b"); }
    if (!yb_fs_exists(k->path)) k->no_repo = true;
    else if (!(k->err = look(k, undo_a, now))) {
        yc_back_plan p = { 0 };
        if (k->kind == T_OWN) k->err = yc_git_restore(k->path, k->own_ref);
        else if (!(k->err = yc_back_plan_make(k->path, k->prefix, k->pairs, k->npairs, now, tmp, &p))) {
            if (p.many) k->err = yb_strdup(YC_T("core-turns-many"));
            else k->err = yc_back_apply(k->path, k->prefix, k->pairs, &p, &k->files);
            k->left = p.nleft;
            k->commits = p.commits;
            yb_buf b = { 0 };
            named(&b, &p);
            k->named = b.len ? yb_buf_take(&b) : NULL;
        }
        yc_back_plan_free(&p);
        if (undo_b) {   /* what it did is what an undo takes back, also when it stopped halfway */
            char *e = look(k, undo_b, then);
            if (k->kind == T_OWN && !e && strcmp(now, then)) { char *e2 = yc_git_changes_between(k->path, undo_a, undo_b, count, k); free(e2); }
            if (!k->err) k->err = e; else free(e);
        }
    }
    /* the turns gone back over are gone: their pairs too (after an undo: the undo's) */
    for (char *s = k->drop, *nl; s && *s; s = nl ? nl + 1 : NULL) {
        nl = strchr(s, '\n');
        if (nl) *nl = 0;
        if (*s && !(k->err && !k->undo)) drop_folder(k, s);
    }
    free(tmp); free(undo_a); free(undo_b);
}

static void task_work(void *u) {
    task *k = u;
    if (k->kind == T_BEFORE) before_work(k);
    else if (k->kind == T_AFTER) after_work(k);
    else if (k->kind == T_DROP) for (char *s = k->drop, *nl; s && *s; s = nl ? nl + 1 : NULL) { nl = strchr(s, '\n'); if (nl) *nl = 0; if (*s) drop_folder(k, s); }
    else back_work(k);
}

static void before_done(task *k, bool ran);
static void after_done(task *k, bool ran);
static void back_done(task *k, bool ran);

static void task_after(void *u, bool ran) {
    task *k = u;
    if (k->kind == T_BEFORE) before_done(k, ran);
    else if (k->kind == T_AFTER) after_done(k, ran);
    else if (k->kind != T_DROP) back_done(k, ran);
    task_free(k);
}

static void start(task *k, int prio) {
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = prio, .flags = YB_TASK_KEEP, .serial = k->path, .seconds = LOOK_SECONDS }, task_work, task_after, k);
}

/* a worktree's refs are its repository's: reached through its project when its folder is gone */
static char *alt_of(int64_t worktree, int64_t project) {
    const yc_project *p = worktree ? yc_project_get(project) : NULL;
    return p ? yb_strdup(p->path) : NULL;
}

static void drop_refs(const char *path, char *alt, const char *prefix, char *folders, int64_t thread, int64_t row) {   /* alt, folders taken */
    task *k = task_new(T_DROP, path, prefix);
    k->alt = alt;
    k->drop = folders;
    k->thread = thread;
    k->row = row;
    start(k, YC_PRIO_BACKGROUND);
}

/* ---- before a turn ---- */

static void add(live *l, const char *own, int64_t project, int64_t worktree, const char *path) {
    if (!path || !*path || !strcmp(path, own)) return;
    for (int i = 0; i < l->n; i++) if (!strcmp(l->f[i].path, path)) return;
    if (l->n == MOST) { ST.left_out++; return; }
    l->f[l->n++] = (folder){ .project = project, .worktree = worktree, .path = yb_strdup(path) };
}

static void collect(live *l, yc_thread *t) {
    const char *own = yc_thread_cwd(t);
    if (!t->worktree && yc_group_is(t->project)) {
        int64_t m[YC_GROUP_MEMBERS];
        int n = yc_group_members(t->project, m);
        for (int i = 0; i < n; i++) { const yc_project *p = yc_project_get(m[i]); if (p) add(l, own, p->id, 0, p->path); }
    }
    yc_tree *w[YC_TREES_MAX];
    int n = yc_trees_of(t, w, YC_TREES_MAX), had = 0;
    for (int i = 0; i < n; i++) {
        if (w[i]->state != YC_WT_READY) continue;
        if (++had > YC_TURN_TREES) { ST.left_out++; continue; }
        add(l, own, w[i]->project, w[i]->id, w[i]->path);
    }
}

static double wait_most(void) {
    static double s = -1;
    if (s < 0) { const char *e = getenv("YCODE_TURN_WAIT"); s = e ? strtod(e, NULL) : YC_TURN_WAIT; }
    return s;
}

/* the looks are in, or the message waited long enough: it goes. l may be freed */
static void check(live *l) {
    if (!l->waiting || !l->own_ready) return;
    double took = yb_now() - l->t0;
    int looking = 0;
    for (int i = 0; i < l->n; i++) looking += l->f[i].state == F_LOOKING;
    if (looking && took < wait_most() && !l->dead && !l->ended) return;
    if (took > ST.longest) ST.longest = took;
    for (int i = 0; i < l->n; i++) {
        folder *f = &l->f[i];
        if (f->state != F_LOOKING) continue;
        f->state = F_MISSED;   /* (its look, when it comes, is dropped: the agent may have changed something by then) */
        if (l->dead || l->ended) continue;
        ST.missed++;
        yc_store_turn_end(f->row, 0, 0, 0, true);
    }
    l->waiting = false;
    void (*then)(int64_t, void *) = l->then;
    void *u = l->u;
    int64_t thread = l->thread;
    if (l->dead || l->ended) live_free(l);
    then(thread, u);
}

static void tick(uv_timer_t *h) {
    (void)h;
    bool any = false;
    for (live *l = lives; l; l = l->next) {
        if (l->waiting && l->own_ready && yb_now() - l->t0 >= wait_most()) { check(l); return; }   /* (the list may be another now: the rest at the next one) */
        any |= l->waiting;
    }
    if (!any) uv_timer_stop(&timer);
}

static void own_ready(int64_t thread, void *u) {
    (void)thread;
    live *l = live_no((unsigned)(uintptr_t)u);
    if (!l) return;
    l->own_ready = true;
    check(l);
}

void yc_turns_before(yc_thread *t, void (*then)(int64_t thread, void *u), void *u) {
    live *l = t->parent ? NULL : live_new(t, t->turn);
    if (l) collect(l, t);
    if (!l || !l->n) { if (l) live_free(l); yc_job_checkpoint(t, t->turn - 1, then, u); return; }
    l->waiting = true;
    l->then = then;
    l->u = u;
    l->t0 = yb_now();
    yc_job_checkpoint(t, t->turn - 1, own_ready, (void *)(uintptr_t)l->no);
    yc_store_begin();
    for (int i = 0; i < l->n; i++) l->f[i].row = yc_store_turn_add(l->thread, l->turn, l->f[i].project, l->f[i].worktree, l->f[i].path);
    yc_store_commit();
    for (int i = 0; i < l->n; i++) {
        if (!l->f[i].row) continue;   /* (not written: as if it were not one of them) */
        l->f[i].state = F_LOOKING;
        ST.looks++;
        task *k = task_new(T_BEFORE, l->f[i].path, l->prefix);
        k->no = l->no;
        k->thread = l->thread;
        k->turn = l->turn;
        k->row = l->f[i].row;
        k->alt = alt_of(l->f[i].worktree, l->f[i].project);
        start(k, YC_PRIO_VISIBLE);
    }
    if (!timer_on) { uv_timer_init(&CORE.loop, &timer); uv_unref((uv_handle_t *)&timer); timer_on = true; }
    if (!uv_is_active((uv_handle_t *)&timer)) uv_timer_start(&timer, tick, 50, 50);
}

static folder *folder_row(live *l, int64_t row) {
    for (int i = 0; l && i < l->n; i++) if (l->f[i].row == row) return &l->f[i];
    return NULL;
}

static void before_done(task *k, bool ran) {
    live *l = live_no(k->no);
    folder *f = folder_row(l, k->row);
    if (!f || f->state != F_LOOKING) {   /* too late, or the turn is over */
        if (!k->no_repo) drop_refs(k->path, yb_strdup(k->alt), k->prefix, yc_turn_ref(k->prefix, k->turn, k->row, NULL), k->thread, k->row);
        return;
    }
    if (ran && !k->no_repo && !k->err) { f->state = F_LOOKED; memcpy(f->tree, k->tree, sizeof f->tree); }
    else if (ran && k->no_repo) { f->state = F_NONE; yc_store_turn_delete(f->row); }   /* (not a repository: nothing can be put back there, said where the members are chosen) */
    else { f->state = F_MISSED; ST.missed++; yc_store_turn_end(f->row, 0, 0, 0, true); }
    check(l);
}

/* ---- after it ---- */

static void prune(int64_t thread, int turn);

static void finish(live *l) {   /* everything is counted: told as one */
    if (l->left || l->waiting || !(l->own_counted || l->dead)) return;
    if (!l->dead) {
        yc_job_review(l->thread, l->turn, l->sum.files, l->sum.added, l->sum.removed, l->sum.problems, l->list);
        prune(l->thread, l->turn);
        changed(l->thread);
    }
    live_free(l);
}

static void end_now(live *l) {   /* nothing of it is told or kept: gone with the last of its looks */
    l->dead = true;
    if (l->waiting) check(l); else finish(l);
}

static void look_after(live *l, folder *f, const char *base) {
    task *k = task_new(T_AFTER, f->path, l->prefix);
    k->no = l->no;
    k->thread = l->thread;
    k->turn = l->turn;
    k->row = f->row;
    k->alt = alt_of(f->worktree, f->project);
    k->base = yb_strdup(base);
    memcpy(k->tree, f->tree, sizeof k->tree);
    l->left++;
    start(k, YC_PRIO_BACKGROUND);
}

void yc_turns_after(yc_thread *t, int turn) {
    live *l = lives;
    while (l && (l->thread != t->id || l->turn != turn || l->dead || l->ended)) l = l->next;
    if (l && l->waiting) {   /* stopped before its agent had the message: nothing was done. Its message's own end frees it */
        l->ended = true;
        for (int i = 0; i < l->n; i++) {
            folder *f = &l->f[i];
            if (f->state == F_NONE) continue;
            yc_store_turn_delete(f->row);
            if (f->state == F_LOOKED) drop_refs(f->path, alt_of(f->worktree, f->project), l->prefix, yc_turn_ref(l->prefix, turn, f->row, NULL), l->thread, f->row);
            f->state = F_NONE;
        }
        check(l);
        return;
    }
    int had = l ? l->n : 0;
    if (!l) l = live_new(t, turn);
    for (int i = 0; i < had; i++) if (l->f[i].state == F_LOOKED) look_after(l, &l->f[i], NULL);
    /* the worktrees its agent made in this turn: they were as the commit they began at */
    yc_tree *w[YC_TREES_MAX];
    int n = yc_trees_of(t, w, YC_TREES_MAX), trees = 0;
    for (int i = 0; i < had; i++) trees += l->f[i].worktree != 0;
    for (int i = 0; i < n; i++) {
        int how = yc_tree_how(w[i], t->id), before = l->n;
        if (w[i]->state != YC_WT_READY || !w[i]->base_oid || (how != YC_TREE_TOOL && how != YC_TREE_FOUND) || yc_tree_turn(w[i], t->id) != turn) continue;
        if (trees == YC_TURN_TREES) { ST.left_out++; continue; }
        add(l, yc_thread_cwd(t), w[i]->project, w[i]->id, w[i]->path);
        if (l->n == before) continue;
        folder *f = &l->f[before];
        f->row = yc_store_turn_add(l->thread, turn, f->project, f->worktree, f->path);
        if (!f->row) continue;
        trees++;
        f->state = F_LOOKED;
        look_after(l, f, w[i]->base_oid);
    }
    l->ended = true;
    if (!l->n) live_free(l);
}

bool yc_turns_own(int64_t thread, int turn, int files, int added, int removed, int problems, const char *list) {
    live *l = lives;
    while (l && (l->thread != thread || l->turn != turn || l->dead || !l->ended || l->waiting || l->own_counted)) l = l->next;
    if (!l) return false;
    l->sum.files += files;
    l->sum.added += added;
    l->sum.removed += removed;
    l->sum.problems += problems;
    l->list = yb_strdup(list);
    l->own_counted = true;
    finish(l);
    return true;
}

static void after_done(task *k, bool ran) {
    live *l = live_no(k->no);
    bool keep = ran && k->files > 0 && !k->err;
    if (k->orphan || (l && !l->dead)) {
        if (keep) yc_store_turn_end(k->row, k->files, k->added, k->removed, false);
        else if (ran && k->err) { yc_store_turn_end(k->row, 0, 0, 0, true); ST.missed++; }
        else if (ran) yc_store_turn_delete(k->row);   /* (not run, quitting: the row says the turn was cut off, the next start finishes it) */
        if (k->orphan) changed(k->thread);
    }
    if (!l) return;
    if (keep) { l->sum.files += k->files; l->sum.added += k->added; l->sum.removed += k->removed; }
    l->left--;
    finish(l);
}

/* the refs' folders of rows on one path, a line each */
static char *folders_of(const char *prefix, const yc_turn_row *r, int n) {
    yb_buf b = { 0 };
    for (int i = 0; i < n; i++) {
        char *one = yc_turn_ref(prefix, r[i].turn, r[i].id, NULL);
        yb_buf_puts(&b, one);
        yb_buf_append(&b, "\n", 1);
        free(one);
    }
    return b.len ? yb_buf_take(&b) : NULL;
}

/* the folder a row is of, as it is now */
static char *folder_now(const yc_turn_row *r) {
    if (r->worktree) { const char *at = yc_tree_folder(r->worktree); return yb_strdup(at ? at : r->path); }
    const yc_project *p = r->project ? yc_project_get(r->project) : NULL;
    return yb_strdup(p ? p->path : r->path);
}

static void drop_rows(const char *prefix, const yc_turn_row *r, int n, bool rows_too) {   /* (by path) */
    if (rows_too && n) yc_store_begin();
    for (int i = 0, j; i < n; i = j) {
        for (j = i; j < n && !strcmp(r[j].path, r[i].path); j++) if (rows_too) yc_store_turn_delete(r[j].id);
        char *path = folder_now(&r[i]);
        drop_refs(path, alt_of(r[i].worktree, r[i].project), prefix, folders_of(prefix, r + i, j - i), r[i].thread, r[i].id);
        free(path);
    }
    if (rows_too && n) yc_store_commit();
}

static void prune(int64_t thread, int turn) {
    yc_thread *t = turn > YC_TURNS_KEPT ? yc_thread_get(thread) : NULL;
    if (!t) return;
    yc_turn_row *r;
    int n = yc_store_turns(thread, 1, turn - YC_TURNS_KEPT, &r);
    char *prefix = prefix_of(t);
    drop_rows(prefix, r, n, true);
    free(prefix);
    yc_turn_rows_free(r, n);
}

/* ---- going back ---- */

typedef struct back {
    unsigned no;
    int64_t thread;
    bool undo;
    int left_tasks, files, folders, left;
    yb_buf said;                   /* the note's input: "L \t folder \t file" left as it is, "B \t folder" someone works in it, "C \t folder \t n"
                                    * commits that stay, "U \t folder" what a turn changed there is not known, "E \t folder \t why", "M \t folder \t n" more files left than are named */
    struct back *next;
} back;
static back *backs;

/* what a folder is called: its project's name; an attached worktree's folder's */
static const char *name_of(int64_t project, int64_t worktree, const char *path) {
    const yc_project *p = worktree ? NULL : yc_project_get(project);
    return p && p->name && *p->name ? p->name : yb_basename(path);
}

static void say(back *b, char what, const char *name, const char *more) {
    char head[4] = { what, '\t', 0 };
    yb_buf_puts(&b->said, head);
    for (const char *s = name; *s; s++) yb_buf_append(&b->said, (unsigned char)*s < 0x20 ? " " : s, 1);
    if (more) { yb_buf_append(&b->said, "\t", 1); yb_buf_append(&b->said, more, strcspn(more, "\n")); }
    yb_buf_append(&b->said, "\n", 1);
}

static void back_end(back *b) {
    if (b->left_tasks) return;
    for (back **p = &backs; *p; p = &(*p)->next) if (*p == b) { *p = b->next; break; }
    yc_thread *t = yc_thread_get(b->thread);
    if (b->undo) ST.undone += (unsigned long)b->files; else ST.back += (unsigned long)b->files;
    ST.left += (unsigned long)b->left;
    if (t && !b->files && !b->said.len) { if (!b->undo) yc_toast(YC_T("core-restored"), 1); }   /* (nothing had changed) */
    else if (t && t->loaded) {
        char files[16], folders[16];
        yb_snprintf(files, sizeof files, "%d", b->files);
        yb_snprintf(folders, sizeof folders, "%d", b->folders);
        char *text = yc_t(!b->files ? "core-turns-none" : b->undo ? "core-turns-undone" : "core-turns-back", files, folders);
        yc_add_note_titled(t, IT_INFO, b->undo ? "turns-undone" : "turns-back", text);
        free(text);
        if (b->said.len) {
            yc_item *it = &t->items[t->nitems - 1];
            yb_replace(&it->input, b->said.p);
            yc_item_emit(t, it);
            yc_item_save(t, it);
        }
    }
    changed(b->thread);
    yb_buf_free(&b->said);
    free(b);
}

static void back_done(task *k, bool ran) {
    back *b = backs;
    while (b && b->no != k->no) b = b->next;
    if (k->undo) {
        if (ran && k->files && !k->no_repo) yc_store_turn_end(k->undo, k->files, 0, 0, false);
        else {
            yc_store_turn_delete(k->undo);
            if (ran && !k->no_repo) drop_refs(k->path, yb_strdup(k->alt), k->prefix, yc_turn_ref(k->prefix, 0, k->undo, NULL), k->thread, k->undo);
        }
    } else if (ran && !k->err) yc_store_turn_delete(k->row);
    yc_git_changed_at(k->path);
    if (!b) return;
    const char *name = k->name;
    if (k->files) b->folders++;
    b->files += k->files;
    b->left += k->left;
    if (!ran || k->err) say(b, 'E', name, k->err ? k->err : YC_T("core-res-failed"));
    if (k->no_repo) say(b, 'E', name, YC_T("core-folder-gone"));
    if (k->commits) { char n[16]; yb_snprintf(n, sizeof n, "%d", k->commits); say(b, 'C', name, n); }
    for (const char *s = k->named; s && *s; s = strchr(s, '\n') + 1) say(b, 'L', name, s);
    if (k->left > YC_BACK_NAMED) { char n[16]; yb_snprintf(n, sizeof n, "%d", k->left - YC_BACK_NAMED); say(b, 'M', name, n); }
    b->left_tasks--;
    back_end(b);
}

/* someone else's agent works in that folder now: in it as its own, or it is a member of the group that conversation is in */
static bool taken(const yc_thread *t, const yc_turn_row *r, const char *path) {
    for (yc_thread *x = CORE.threads; x; x = x->next) {
        if (x == t || x->parent == t->id || (x->status != TH_RUNNING && x->status != TH_STARTING)) continue;
        const char *cwd = yc_thread_cwd(x);
        if (cwd && !strcmp(cwd, path)) return true;
        if (!r->worktree && !x->worktree && yc_group_has(x->project, r->project)) return true;
        yc_tree *w = r->worktree ? yc_tree_get(r->worktree) : NULL;
        if (w && yc_tree_how(w, x->id)) return true;
    }
    return false;
}

static back *back_new(yc_thread *t, bool undo) {
    back *b = calloc(1, sizeof *b);
    if (!b) abort();
    b->no = ++numbers;
    b->thread = t->id;
    b->undo = undo;
    b->left_tasks = 1;   /* (this function's caller's: until all are asked for) */
    b->next = backs;
    return backs = b;
}

static task *back_task(back *b, int kind, const char *path, const char *name, const char *prefix, const yc_turn_row *r, int n) {
    task *k = task_new(kind, path, prefix);
    k->name = yb_strdup(name);
    k->no = b->no;
    k->thread = b->thread;
    k->row = n ? r[0].id : 0;
    if (n) {
        k->alt = alt_of(r[0].worktree, r[0].project);
        k->drop = folders_of(prefix, r, n);
        k->pairs = calloc((size_t)n, sizeof *k->pairs);
        if (!k->pairs) abort();
        for (int i = 0; i < n; i++) k->pairs[k->npairs++] = (yc_turn_pair){ r[i].turn, r[i].id };
    }
    b->left_tasks++;
    return k;
}

bool yc_turns_back(yc_thread *t, int turn, bool keep_files) {
    for (live *l = lives, *nx; l; l = nx) { nx = l->next; if (l->thread == t->id && l->turn > turn && !l->waiting) end_now(l); }   /* (their looks still come, before the tasks below) */
    yc_turn_row *r;
    int n = yc_store_turns(t->id, turn + 1, INT32_MAX, &r);
    if (!n) { free(r); return false; }
    char *prefix = prefix_of(t);
    if (keep_files) {
        drop_rows(prefix, r, n, true);
        free(prefix);
        yc_turn_rows_free(r, n);
        changed(t->id);
        return true;
    }
    yc_turn_row *was;   /* the going back before this one cannot be undone any more */
    int nwas = yc_store_turns(t->id, 0, 0, &was);
    drop_rows(prefix, was, nwas, true);
    yc_turn_rows_free(was, nwas);
    back *b = back_new(t, false);
    yc_store_begin();
    for (int i = 0, j; i < n; i = j) {
        int known = i;   /* (the turns with no look at it first: those that have go to the front) */
        for (j = i; j < n && !strcmp(r[j].path, r[i].path); j++) {
            yc_store_turn_delete(r[j].id);
            if (r[j].missed) continue;
            yc_turn_row one = r[j];
            memmove(r + known + 1, r + known, sizeof *r * (size_t)(j - known));
            r[known++] = one;
        }
        char *path = folder_now(&r[i]);
        if (known < j) {   /* (one whose look after it failed has the first of its pair) */
            say(b, 'U', name_of(r[i].project, r[i].worktree, path), NULL);
            drop_refs(path, alt_of(r[i].worktree, r[i].project), prefix, folders_of(prefix, r + known, j - known), t->id, r[known].id);
        }
        if (known == i) { free(path); continue; }
        if (taken(t, &r[i], path)) {
            say(b, 'B', name_of(r[i].project, r[i].worktree, path), NULL);
            drop_refs(path, alt_of(r[i].worktree, r[i].project), prefix, folders_of(prefix, r + i, known - i), t->id, r[i].id);
        } else {
            task *k = back_task(b, T_BACK, path, name_of(r[i].project, r[i].worktree, path), prefix, r + i, known - i);
            k->undo = yc_store_turn_add(t->id, 0, r[i].project, r[i].worktree, path);
            start(k, YC_PRIO_VISIBLE);
        }
        free(path);
    }
    task *own = back_task(b, T_OWN, yc_thread_cwd(t), name_of(t->project, t->worktree != NULL, yc_thread_cwd(t)), prefix, NULL, 0);
    own->undo = yc_store_turn_add(t->id, 0, t->worktree ? 0 : t->project, 0, own->path);
    own->own_ref = yc_checkpoint_ref(t, turn);
    start(own, YC_PRIO_VISIBLE);
    yc_store_commit();
    free(prefix);
    yc_turn_rows_free(r, n);
    b->left_tasks--;
    back_end(b);
    return true;
}

void yc_turns_undo(yc_thread *t) {
    if (t->status == TH_RUNNING || t->status == TH_STARTING) { yc_toast(YC_T("core-stop-first"), 0); return; }
    for (const back *b = backs; b; b = b->next) if (b->thread == t->id) { yc_toast(YC_T("core-agent-busy"), 0); return; }
    yc_turn_row *r;
    int n = yc_store_turns(t->id, 0, 0, &r);
    if (n) {
        char *prefix = prefix_of(t);
        back *b = back_new(t, true);
        for (int i = 0; i < n; i++) {
            char *path = folder_now(&r[i]);
            if (taken(t, &r[i], path)) say(b, 'B', name_of(r[i].project, r[i].worktree, path), NULL);   /* (it can still be undone there) */
            else start(back_task(b, T_BACK, path, name_of(r[i].project, r[i].worktree, path), prefix, r + i, 1), YC_PRIO_VISIBLE);
            free(path);
        }
        free(prefix);
        b->left_tasks--;
        back_end(b);
    }
    yc_turn_rows_free(r, n);
}

/* ---- threads that go, the start ---- */

void yc_turns_drop(yc_thread *t) {
    yc_turn_row *r;
    int n = yc_store_turns(t->id, 0, INT32_MAX, &r);
    char *prefix = prefix_of(t);
    if (n) drop_rows(prefix, r, n, false);   /* (its rows go with it) */
    free(prefix);
    yc_turn_rows_free(r, n);
}

void yc_turns_gone(int64_t thread) {
    for (live *l = lives, *nx; l; l = nx) {
        nx = l->next;
        if (l->thread == thread) end_now(l);
    }
}

void yc_turns_start(void) {
    static bool once;
    if (once) return;
    once = true;
    yc_turn_row *r;
    int n = yc_store_turns_left((int64_t)time(NULL) - YC_UNDO_DAYS * 86400, &r);
    for (int i = 0; i < n; i++) {
        yc_thread *t = yc_thread_get(r[i].thread);
        if (!t) continue;   /* (its project is off the list: when it is back, at the next start) */
        bool running = false;
        for (const live *l = lives; l; l = l->next) running |= l->thread == t->id;
        if (running) continue;
        char *prefix = prefix_of(t), *path = folder_now(&r[i]);
        if (!r[i].turn) {
            yc_store_turn_delete(r[i].id);
            drop_refs(path, alt_of(r[i].worktree, r[i].project), prefix, yc_turn_ref(prefix, 0, r[i].id, NULL), t->id, r[i].id);
        } else {
            task *k = task_new(T_AFTER, path, prefix);
            k->orphan = true;
            k->thread = t->id;
            k->turn = r[i].turn;
            k->row = r[i].id;
            k->alt = alt_of(r[i].worktree, r[i].project);
            start(k, YC_PRIO_BACKGROUND);
        }
        free(prefix);
        free(path);
    }
    yc_turn_rows_free(r, n);
}

void yc_turns_free(void) {
    while (lives) live_free(lives);
    while (backs) { back *b = backs; backs = b->next; yb_buf_free(&b->said); free(b); }
}

/* ---- what the clients see ---- */

const char *yc_turn_folder(int64_t row) {
    yc_turn_row r;
    if (row <= 0 || !yc_store_turn(row, &r)) return NULL;
    char *path = folder_now(&r);
    free(r.path);
    const char *at = yc_root_path(yc_root_of(path));
    free(path);
    return at;
}

char *yc_turn_refs(int64_t row) {
    yc_turn_row r;
    if (row <= 0 || !yc_store_turn(row, &r)) return NULL;
    free(r.path);
    yc_thread *t = yc_thread_get(r.thread);
    if (!t) return NULL;
    char *prefix = prefix_of(t), *a = yc_turn_ref(prefix, r.turn, r.id, "a"), *b = yc_turn_ref(prefix, r.turn, r.id, "b");
    char *both = yb_printf("%s\t%s", a, b);
    free(prefix); free(a); free(b);
    return both;
}

char *yc_res_turnfolders(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)extra;
    char *s = yc_store_turns_text(key.id);
    if (!s) { *err = yb_strdup(YC_T("core-res-failed")); return NULL; }
    *n = strlen(s);
    return s;
}

/* RK_TURNBACK's: the refs' prefix, then a line a folder ("P \t project \t worktree \t path") and a line a turn of it ("T \t turn \t row") */
char *yc_turnback_extra(int64_t thread, int turn) {
    yc_thread *t = yc_thread_get(thread);
    yc_turn_row *r = NULL;
    int all = t ? yc_store_turns(thread, turn + 1, INT32_MAX, &r) : 0, n = 0;
    for (int i = 0; i < all; i++) { yc_turn_row one = r[i]; if (r[i].missed) continue; r[i] = r[n]; r[n++] = one; }   /* (a turn with no look at a folder: the window says so itself) */
    yb_buf b = { 0 };
    char *prefix = t ? prefix_of(t) : yb_strdup("");
    yb_buf_puts(&b, prefix);
    yb_buf_puts(&b, "\n");
    free(prefix);
    for (int i = 0; i < n; i++) {
        if (!i || strcmp(r[i].path, r[i - 1].path)) {
            char *path = folder_now(&r[i]), *line = yb_printf("P\t%lld\t%lld\t%s\n", (long long)r[i].project, (long long)r[i].worktree, strchr(path, '\n') ? "" : path);
            yb_buf_puts(&b, line);
            free(line);
            free(path);
        }
        char line[64];
        yb_snprintf(line, sizeof line, "T\t%d\t%lld\n", r[i].turn, (long long)r[i].id);
        yb_buf_puts(&b, line);
    }
    yc_turn_rows_free(r, all);
    return yb_buf_take(&b);
}

/* the folder's files as a tree, looked at beside its long-lived index: on a copy, as a turn's look may run now */
static char *tree_aside(const char *path, const char *what, int64_t thread, int n, char now[YC_GIT_OID]) {
    if (!path || !*path || !yb_fs_exists(path)) return yb_strdup(YC_T("core-folder-gone"));
    char *kept = yc_checkpoint_index(path), *idx = yb_printf("%s/%s-%lld-%d.index", CORE.data_dir, what, (long long)thread, n);
    size_t len = 0;
    char *data = yb_fs_read(kept, 512u << 20, &len);
    if (data) yb_fs_write_file(idx, data, len, YB_FS_FILE_PRIVATE, NULL);
    free(data);
    char *err = yc_git_tree_now(path, idx, true, now, YC_GIT_OID);
    yb_fs_remove(idx, NULL);
    free(kept);
    free(idx);
    return err;
}

static void preview(yb_buf *out, int64_t thread, const char *prefix, const char *ids, const char *path, const yc_turn_pair *pairs, int n) {
    if (!n) return;
    char *tmp = yb_printf("%s/look-%lld.tmp", CORE.data_dir, (long long)thread), now[YC_GIT_OID];
    yc_back_plan p = { 0 };
    char *err = tree_aside(path, "look", thread, 0, now);
    if (!err) err = yc_back_plan_make(path, prefix, pairs, n, now, tmp, &p);
    if (err || p.many || p.nback || p.nleft || p.commits) {
        char head[160];
        yb_snprintf(head, sizeof head, "F\t%s\t%d\t%d\t%d\t%d\t", ids, p.nback, p.nleft, p.commits, p.many);
        yb_buf_puts(out, head);
        if (err) yb_buf_append(out, err, strcspn(err, "\n"));
        yb_buf_puts(out, "\n");
        yb_buf b = { 0 };
        named(&b, &p);
        for (char *s = b.p, *nl; s && *s; s = nl + 1) { nl = strchr(s, '\n'); yb_buf_puts(out, "L\t"); yb_buf_append(out, s, (size_t)(nl - s) + 1); }
        yb_buf_free(&b);
    }
    yc_back_plan_free(&p);
    free(err);
    free(tmp);
}

char *yc_res_turnback(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)err;
    yb_buf out = { 0 };
    char *all = yb_strdup(extra ? extra : ""), *path = NULL, ids[64] = "";
    char *nl = strchr(all, '\n');
    if (nl) *nl = 0;
    int cap = 0, k = 0;
    yc_turn_pair *pairs = NULL;
    for (char *s = nl ? nl + 1 : NULL, *next; s && *s; s = next) {
        next = strchr(s, '\n');
        if (next) *next++ = 0;
        long long a = 0, b = 0;
        int at = 0;
        if (sscanf(s, "P\t%lld\t%lld\t%n", &a, &b, &at) == 2 && at) {
            if (path) preview(&out, key.id, all, ids, path, pairs, k);
            yb_snprintf(ids, sizeof ids, "%lld\t%lld", a, b);
            path = s + at;
            k = 0;
        } else if (sscanf(s, "T\t%lld\t%lld", &a, &b) == 2) {
            if (k == cap) { cap = cap ? 2 * cap : 16; pairs = realloc(pairs, sizeof *pairs * (size_t)cap); if (!pairs) abort(); }
            pairs[k++] = (yc_turn_pair){ (int)a, b };
        }
    }
    if (path) preview(&out, key.id, all, ids, path, pairs, k);
    free(pairs);
    free(all);
    *n = out.len;
    return out.len ? yb_buf_take(&out) : yb_strdup("");
}

/* RK_TURNMINE's: the refs' prefix and the member's folder, a line each, then its turns, "turn \t row" a line */
char *yc_turnmine_extra(int64_t thread, int64_t project) {
    yc_thread *t = yc_thread_get(thread);
    const yc_project *p = yc_project_get(project);
    yc_turn_row *r = NULL;
    int n = t && p ? yc_store_turns(thread, 1, INT32_MAX, &r) : 0;
    char *prefix = t ? prefix_of(t) : yb_strdup("");
    yb_buf b = { 0 };
    yb_buf_puts(&b, prefix);
    yb_buf_puts(&b, "\n");
    yb_buf_puts(&b, p && !strchr(p->path, '\n') ? p->path : "");
    yb_buf_puts(&b, "\n");
    free(prefix);
    for (int i = 0; i < n; i++) {
        if (r[i].project != project || r[i].worktree || r[i].missed) continue;
        char line[64];
        yb_snprintf(line, sizeof line, "%d\t%lld\n", r[i].turn, (long long)r[i].id);
        yb_buf_puts(&b, line);
    }
    yc_turn_rows_free(r, n);
    return yb_buf_take(&b);
}

char *yc_res_turnmine(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root;
    char *all = yb_strdup(extra ? extra : ""), *path = strchr(all, '\n'), *s = NULL;
    if (path) { *path++ = 0; s = strchr(path, '\n'); }
    if (s) *s++ = 0;
    yb_buf out = { 0 };
    int k = 0, cap = 0;
    yc_turn_pair *pairs = NULL;
    for (long long row; s && *s; s = strchr(s, '\n') ? strchr(s, '\n') + 1 : NULL) {
        int turn = 0;
        if (sscanf(s, "%d\t%lld", &turn, &row) != 2) continue;
        if (k == cap) { cap = cap ? 2 * cap : 16; pairs = realloc(pairs, sizeof *pairs * (size_t)cap); if (!pairs) abort(); }
        pairs[k++] = (yc_turn_pair){ turn, row };
    }
    if (k) {
        char *tmp = yb_printf("%s/mine-%lld-%d.tmp", CORE.data_dir, (long long)key.id, key.n), now[YC_GIT_OID];
        *err = tree_aside(path, "mine", key.id, key.n, now);
        if (!*err) *err = yc_turns_mine(path, all, pairs, k, now, tmp, &out);
        free(tmp);
    }
    free(pairs);
    free(all);
    if (*err) { yb_buf_free(&out); return NULL; }
    *n = out.len;
    return out.len ? yb_buf_take(&out) : yb_strdup("");
}
