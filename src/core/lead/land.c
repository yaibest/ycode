/* What passed and is to be merged goes into the main branch, which is what the project's folder is at (leads.h; docs/design/lead/merge.md MG0). Either that is a fast-forward to the
 * commit that was judged, or nothing is changed there: where the main branch has moved, it is merged into the item's worktree first, and whoever did the item is asked whether it still
 * holds. All of it on the pool, one thing at a time in a repository; what comes of it is found anew at the next look when the app went in the middle (push.c). */
#include "core/lead/leads.h"
#include "core/core_internal.h"
#include "core/git/gitops.h"
#include "core/lanes.h"
#include "os/fs.h"
#include "os/proc.h"
#include "os/sched.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define LAND_SECS 600             /* a git command of it, at most (as for a worktree) */
#define LIST_MOST (4u << 20)      /* bytes of a list of git's: past it the first of it */
#define SUBS_MOST 64              /* submodules at another commit, in one repository; more: not merged, said */
#define SUBS_DEEP 3               /* submodules in submodules */
#define NAMED 20                  /* files, commits named; the others are counted */
/* None of the repository's hooks: they are files that an agent may just have written (commit.c). What the person left there is not put aside and back, and its submodules are followed here */
#define PLAINLY "-c", "core.hooksPath=/dev/null", "-c", "merge.autoStash=false", "-c", "submodule.recurse=false", "-c", "core.commentChar=#"
#define LOCK_TRIES 5
#define LOCK_MS 500
#define LINE 160                  /* bytes of a commit's title */

enum { LANDED = 1, BROUGHT, ANEW, HELD };   /* it is in; the main branch is in its worktree now; its conversation is gone, and it needs one; it could not be (why, text) */

typedef struct {
    int64_t lead, work;
    unsigned job;
    char *root, *tree, *tip, *branch, *main;   /* the project's folder; the item's worktree, its commit as it was judged, its branch; the one it was begun from (NULL not known) */
    bool force, asks, last;                    /* asks: its conversation is there to be asked; last: the main branch was brought in often enough */
    int what, why;                             /* (from here on: what came of it) */
    char *text, *on, *left;                    /* on: what the folder is at; left: submodules that stayed where they were, a line each */
    yc_moved m;
    char *log, *both, *conflicts;
} landing;

static void landing_free(landing *j) {
    char *const all[] = { j->root, j->tree, j->tip, j->branch, j->main, j->text, j->on, j->left, j->log, j->both, j->conflicts };
    for (size_t i = 0; i < sizeof all / sizeof *all; i++) free(all[i]);
    free(j);
}

static void held(landing *j, int why, char *text) {   /* (taken) */
    j->what = HELD;
    j->why = why;
    free(j->text);
    j->text = text;
}

/* git's own words. Somebody else's git had the repository for a moment: over by itself */
static void failed(landing *j, const char *out) {
    char *said = yc_lead_clean(out ? out : "", out ? strlen(out) : 0, 600);
    size_t n = strlen(said);
    while (n && (said[n - 1] == '\n' || said[n - 1] == ' ')) said[--n] = 0;
    held(j, out && strstr(out, ".lock'") ? YC_LAND_STATE : YC_LAND_FAILED, yc_t("core-land-failed", said, NULL));
    free(said);
}

/* somebody else's git has it for a moment (the person's, an editor's): once more, a few times */
static bool in_turn(const char *repo, char **argv, char **out) {
    for (int i = 0;; i++) {
        free(*out);
        *out = NULL;
        if (yb_run_merged(repo, argv, out, 256u << 10) == 0) return true;
        if (i == LOCK_TRIES || !*out || !strstr(*out, ".lock'")) return false;
        uv_sleep(LOCK_MS);
    }
}

static char *in_line(char *list) {   /* (taken) */
    yb_buf b = { 0 };
    for (const char *p = list; p && *p; p++) { if (*p == '\n') yb_buf_puts(&b, ", "); else yb_buf_append(&b, p, 1); }
    free(list);
    return b.len ? yb_buf_take(&b) : NULL;
}

static bool within(const char *repo, const char *older, const char *newer) {
    char *in[] = { "git", "merge-base", "--is-ancestor", (char *)older, (char *)newer, NULL };
    return yb_run(repo, in, NULL, NULL, 0) == 0;
}

static char *line(const char *repo, char **argv) {   /* NULL nothing, or it failed */
    char *out = NULL;
    if (yb_run(repo, argv, NULL, &out, 4096) != 0 || !out || !*out) { free(out); return NULL; }
    out[strcspn(out, "\r\n")] = 0;
    return out;
}

static char *paths_of(const char *repo, char **argv, size_t *n) {   /* a NUL after each */
    char *out = NULL;
    bool cut = false;
    *n = 0;
    if (yb_run_bytes_head(repo, argv, &out, n, LIST_MOST, &cut) != 0) { free(out); *n = 0; return NULL; }
    return out;
}

static char *between(const char *repo, const char *a, const char *b, size_t *n) {
    char *df[] = { "git", "diff-tree", "-r", "--name-only", "--no-renames", "-z", (char *)a, (char *)b, NULL };
    return paths_of(repo, df, n);
}

/* ---- submodules ---- */

static bool has_commit(const char *repo, const char *oid) {
    char *spec = yb_printf("%s^{commit}", oid), *has[] = { "git", "cat-file", "-e", spec, NULL };
    const bool yes = yb_run(repo, has, NULL, NULL, 0) == 0;
    free(spec);
    return yes;
}

/* there is a checkout of its own there (without one git would answer for the repository around it) */
static bool is_out(const char *folder) {
    char *git = yb_printf("%s/.git", folder);
    const bool yes = yb_fs_exists(git);
    free(git);
    return yes;
}

static int raw_subs(const char *repo, const char *was, const char *is, char **raw, yc_sub_at *subs) {   /* is NULL: what is in the index */
    char *trees[] = { "git", "diff-tree", "-r", "--raw", "--no-renames", "-z", (char *)was, (char *)is, NULL }, *index[] = { "git", "diff-index", "--cached", "--raw", "--no-renames", "-z", (char *)was, NULL };
    size_t n;
    *raw = paths_of(repo, is ? trees : index, &n);
    return yc_lead_subs(*raw, n, subs, SUBS_MOST + 1);
}

/* The commits that from's submodules are at in `is` and not in `was`, brought to the same ones of to (ref: what keeps them there). A commit that is nowhere but in from's copy would be
 * lost with it. The path of the first that could not be, malloc'd; NULL all of them are there. must false: those that can be */
static char *bring_subs(const char *from, const char *to, const char *was, const char *is, const char *ref, bool must, int deep) {
    yc_sub_at subs[SUBS_MOST + 1];
    char *raw, *no = NULL;
    const int n = raw_subs(from, was, is, &raw, subs);
    if (n > SUBS_MOST && must) no = yb_strdup(subs[SUBS_MOST].path);
    for (int i = 0; i < n && i < SUBS_MOST && !no; i++) {
        const yc_sub_at *s = &subs[i];
        if (!s->is[0]) continue;
        char *a = yb_printf("%s/%s", from, s->path), *b = yb_printf("%s/%s", to, s->path);
        const bool there = is_out(b), here = is_out(a) && has_commit(a, s->is);
        if (there && !has_commit(b, s->is)) {
            char *spec = yb_printf("+%s:%s", s->is, ref), *fetch[] = { "git", "fetch", "-q", "--no-tags", "--no-recurse-submodules", a, spec, NULL };
            if (!here || yb_run(b, fetch, NULL, NULL, 0) != 0 || !has_commit(b, s->is)) no = yb_strdup(s->path);
            free(spec);
        } else if (!there && here) {   /* nobody has it out there: it is enough that its remote has the commit */
            char *has[] = { "git", "branch", "-r", "--contains", (char *)s->is, NULL }, *one = line(a, has);
            if (!one) no = yb_strdup(s->path);
            free(one);
        }
        if (!no && there && here && s->was[0] && deep < SUBS_DEEP && has_commit(a, s->was)) {
            char *in = bring_subs(a, b, s->was, s->is, ref, must, deep + 1);
            if (in) no = yb_printf("%s/%s", s->path, in);
            free(in);
        }
        if (!must) { free(no); no = NULL; }
        free(a); free(b);
    }
    free(raw);
    return no;
}

/* The folder's submodules go to where they are now (is NULL: as the index has them), each that stood where it was (was). A branch that is checked out there goes with it. One with changes
 * or commits of its own stays: into *left */
static void follow_subs(const char *folder, const char *was, const char *is, const char *in, yb_buf *left, int deep) {
    yc_sub_at subs[SUBS_MOST + 1];
    char *raw;
    const int n = raw_subs(folder, was, is, &raw, subs);
    for (int i = 0; i < n && i < SUBS_MOST; i++) {
        const yc_sub_at *s = &subs[i];
        char *at = yb_printf("%s/%s", folder, s->path), *name = yb_printf("%s%s", in, s->path), *now = s->is[0] && s->was[0] && is_out(at) ? yc_git_head_oid(at, NULL) : NULL;
        bool stays = now != NULL && strcmp(now, s->is);
        if (stays && !strcmp(now, s->was)) {
            char *st[] = { "git", "status", "--porcelain", "--untracked-files=no", NULL }, *dirty = line(at, st), *sy[] = { "git", "symbolic-ref", "-q", "HEAD", NULL }, *branch = line(at, sy);
            char *ff[] = { "git", PLAINLY, "merge", "-q", "--ff-only", "--no-overwrite-ignore", (char *)s->is, NULL }, *co[] = { "git", PLAINLY, "checkout", "--no-overwrite-ignore", "-q", "--detach", (char *)s->is, NULL };
            if (!dirty && yb_run(at, branch ? ff : co, NULL, NULL, 0) == 0) {
                stays = false;
                char *deeper = yb_printf("%s/", name);
                if (deep < SUBS_DEEP) follow_subs(at, s->was, s->is, deeper, left, deep + 1);
                free(deeper);
            }
            free(dirty); free(branch);
        }
        if (stays && left->len < 2000) { if (left->len) yb_buf_puts(left, "\n"); yb_buf_puts(left, name); }
        free(at); free(name); free(now);
    }
    free(raw);
}

/* ---- the two ways ---- */

/* what the person has there that is not committed and would be written over; NULL nothing */
static char *in_the_way(const char *root, const char *head, const char *to, int *n) {
    char *tracked[] = { "git", "diff-index", "--name-only", "--no-renames", "--ignore-submodules=dirty", "-z", "HEAD", NULL }, *fresh[] = { "git", "ls-files", "--others", "-z", NULL };
    size_t nd, nt, nf;
    char *d = between(root, head, to, &nd), *t = paths_of(root, tracked, &nt), *f = paths_of(root, fresh, &nf);
    char *both = yb_calloc(1, nt + nf + 1), *names;
    if (nt) memcpy(both, t, nt);
    if (nf) memcpy(both + nt, f, nf);
    names = yc_lead_in_both(both, nt + nf, d, nd, NAMED, n);
    free(d); free(t); free(f); free(both);
    return names;
}

static void forward(landing *j, const char *head, const char *to, const char *from) {   /* from: where its submodules' commits are */
    char *ref = yb_printf("refs/ycode/list/%lld", (long long)j->work), *no = bring_subs(from, j->root, head, to, ref, true, 0), *out = NULL;
    char *ff[] = { "git", PLAINLY, "merge", "--ff-only", "--no-overwrite-ignore", (char *)to, NULL };
    free(ref);
    if (no) held(j, YC_LAND_FAILED, yc_t("core-land-sub", no, NULL));
    else if (!in_turn(j->root, ff, &out)) {
        int n = 0;
        char *files = in_the_way(j->root, head, to, &n), count[16];
        yb_snprintf(count, sizeof count, "%d", n);
        files = in_line(files);
        if (files) held(j, YC_LAND_DIRTY, yc_t("core-land-dirty", count, files));
        else failed(j, out);
        free(files);
    } else {
        yb_buf left = { 0 };
        j->what = LANDED;
        follow_subs(j->root, head, to, "", &left, 0);
        j->left = left.len ? in_line(yb_buf_take(&left)) : NULL;
    }
    free(no);
    free(out);
}

/* what came into it between two commits, for the one who is asked; files: those that both sides changed since they parted (base) */
static void came_in(landing *j, const char *mine, const char *head) {
    char *mb[] = { "git", "merge-base", (char *)mine, (char *)head, NULL }, *base = line(j->tree, mb), *range = yb_printf("%s..%s", mine, head), most[24], *out = NULL;
    char *count[] = { "git", "rev-list", "--count", range, NULL }, *n = line(j->tree, count);
    yb_snprintf(most, sizeof most, "--max-count=%d", NAMED);
    char *log[] = { "git", "-c", "log.showSignature=false", "log", "--no-color", "--format=%h %s", most, range, "--", NULL };
    j->m.commits = n ? atoi(n) : 0;
    if (yb_run(j->tree, log, NULL, &out, 64u << 10) == 0 && out) {
        yb_buf b = { 0 };
        for (const char *p = out; *p;) {
            const size_t e = strcspn(p, "\n");
            char *one = yc_lead_path(p, yb_utf8_cut(p, e, LINE));
            if (one && *one) { if (b.len) yb_buf_puts(&b, "\n"); yb_buf_puts(&b, one); }
            free(one);
            p += e + (p[e] == '\n');
        }
        j->log = b.len ? yb_buf_take(&b) : NULL;
    }
    if (base) {
        size_t na, nb;
        char *a = between(j->tree, base, mine, &na), *b = between(j->tree, base, head, &nb);
        j->both = yc_lead_in_both(a, na, b, nb, NAMED, &j->m.nboth);
        free(a); free(b);
    }
    free(base); free(range); free(n); free(out);
}

static void in_conflict(landing *j) {
    char *ls[] = { "git", "diff", "--name-only", "--diff-filter=U", "-z", NULL };
    size_t n;
    char *names = paths_of(j->tree, ls, &n);
    j->conflicts = yc_lead_in_both(names, n, names, n, NAMED, &j->m.nconflicts);
    free(names);
}

/* the main branch into its worktree */
static void bring(landing *j, const char *head, const char *mine) {
    char *mb[] = { "git", "merge-base", (char *)mine, (char *)head, NULL }, *base = line(j->tree, mb);
    char *msg = yb_printf("Merge branch '%s' into %s", j->on, j->branch ? j->branch : "HEAD"), *out = NULL;
    char *merge[] = { "git", PLAINLY, "merge", "--no-verify", "--no-ff", "--no-edit", "-m", msg, (char *)head, NULL };
    if (base) bring_subs(j->root, j->tree, base, head, "refs/ycode/list/main", false, 0);
    came_in(j, mine, head);
    const bool clean = in_turn(j->tree, merge, &out);
    if (!clean) in_conflict(j);
    if (!clean && !j->conflicts) {   /* it refused to begin, or could not commit it: as it was */
        char *back[] = { "git", "merge", "--abort", NULL };
        if (yc_lead_half(j->tree)) yb_run(j->tree, back, NULL, NULL, 0);
        failed(j, out);
    } else {
        yb_buf left = { 0 };   /* (its own: a submodule it left changes in is told of when its turn is over) */
        follow_subs(j->tree, mine, NULL, "", &left, 0);
        yb_buf_free(&left);
        j->what = BROUGHT;
    }
    free(base); free(msg); free(out);
}

static void land_work(void *u) {
    landing *j = u;
    char *sy[] = { "git", "symbolic-ref", "--short", "-q", "HEAD", NULL };
    j->on = line(j->root, sy);
    char *head = yc_git_head_oid(j->root, NULL), *mine = j->tree && yb_fs_exists(j->tree) ? yc_git_head_oid(j->tree, NULL) : NULL;
    const char *it = mine ? mine : j->tip;
    if (!j->on || !head) held(j, YC_LAND_STATE, yb_strdup(YC_T("core-land-detached")));
    else if (within(j->root, it, head)) j->what = LANDED;   /* (whoever did it) */
    else if (j->main && strcmp(j->main, j->on) && !j->force) held(j, YC_LAND_BRANCH, yc_t("core-land-branch", j->on, j->main));
    else if (yc_lead_half(j->root)) held(j, YC_LAND_STATE, yb_strdup(YC_T("core-land-half")));
    else if (mine && (strcmp(mine, j->tip) || yc_lead_half(j->tree))) {   /* not what was judged: brought in before the app went, most likely, and nobody was told */
        in_conflict(j);
        if (!j->conflicts && yc_lead_half(j->tree)) held(j, YC_LAND_STATE, yb_strdup(YC_T("core-land-half-tree")));
        else j->what = j->asks ? BROUGHT : ANEW;
    } else if (within(j->root, head, it)) forward(j, head, it, mine ? j->tree : j->root);
    else if (!j->asks) j->what = ANEW;
    else if (!mine) held(j, YC_LAND_STATE, yb_strdup(YC_T("core-land-no-tree")));
    else if (j->last) held(j, YC_LAND_MOVING, yb_strdup(YC_T("core-land-moving")));
    else bring(j, head, mine);
    free(head);
    free(mine);
}

/* ---- on the loop ---- */

static void landed(yc_lead *l, yc_work *w, const landing *j) {
    if (!yc_work_on(l, w, YC_WE_MERGED)) return;
    w->ended = (int64_t)time(NULL);
    char *left = j->left ? yc_t("core-land-left", j->left, NULL) : NULL;
    yc_lead_log(l, w, YC_WL_MERGED, YC_BY_APP, 0, left);
    free(left);
    yc_leads_count.merged++;
    yc_leads_count.landed++;
    yc_lead_then(l, w);
}

static void brought(yc_lead *l, yc_work *w, landing *j) {
    yc_thread *t = yc_thread_get(w->thread);
    if (!t || !yc_work_on(l, w, YC_WE_CATCH)) return;   /* (the next look finds it so) */
    j->m.log = j->log;
    j->m.both = j->both;
    j->m.conflicts = j->conflicts;
    char *text = yc_work_moved(w, &j->m), n[16];
    yb_snprintf(n, sizeof n, "%d", j->m.nconflicts);
    yc_lead_log(l, w, YC_WL_BROUGHT, YC_BY_APP, j->m.commits, j->m.nconflicts ? n : NULL);
    yc_leads_count.brought++;
    yc_work_say(t, text, YC_CARD_MORE);   /* (before the item is written: killed between them, it is judged once more, not merged unasked) */
    free(text);
}

static void land_after(void *u, bool ran) {
    landing *j = u;
    yc_lead *l = yc_lead_by_id(j->lead);
    yc_work *w = l ? yc_lead_work(l, j->work) : NULL;
    char *root = ran && j->what != HELD ? yb_strdup(j->root) : NULL, *tree = root ? yb_strdup(j->tree) : NULL;
    if (w && w->job == j->job) {
        w->job = 0;
        if (ran && w->state == YC_WORK_DONE && (w->flags & YC_WORKF_LAND)) {
            if (j->what == LANDED) landed(l, w, j);
            else if (j->what == BROUGHT) brought(l, w, j);
            else if (j->what == ANEW) {   /* whoever takes it over brings the main branch in, and it is judged once more */
                if (w->thread) { w->was = w->thread; w->thread = 0; }
                if (yc_work_on(l, w, YC_WE_AGAIN)) { yb_replace(&w->report, YC_T("core-land-anew")); w->fails += !w->fails; yc_lead_log(l, w, YC_WL_AGAIN, YC_BY_APP, 0, NULL); }
            } else if (w->land != j->why || !w->unmerged || strcmp(w->unmerged, j->text)) {
                w->land = j->why;
                free(w->unmerged);
                w->unmerged = j->text;
                j->text = NULL;
                w->changed = true;
                yc_leads_count.unmerged++;
            }
            yc_lead_save(l);
            yc_lead_due(l);   /* (the next one) */
        }
    }
    landing_free(j);
    if (root) yc_git_changed_at(root);
    if (tree) yc_git_changed_at(tree);
    free(root);
    free(tree);
}

/* a conversation is at work in the project's folder itself: what it read would change under it, and its turn's changes would have these among them */
static bool busy(int64_t project) {
    for (const yc_thread *t = CORE.threads; t; t = t->next) if (t->project == project && !t->worktree && !t->parent && (t->status == TH_RUNNING || t->status == TH_STARTING)) return true;
    return false;
}

static void begin(yc_lead *l, yc_work *w) {
    const yc_project *p = yc_project_get(w->project);
    if (!p || !p->path || !w->tip) {   /* (nothing it could be known by) */
        w->land = YC_LAND_FAILED;
        yb_replace(&w->unmerged, !p || !p->path ? YC_T("core-work-no-project") : YC_T("core-land-no-tree"));
        w->changed = true;
        return;
    }
    const yc_thread *t = w->thread ? yc_thread_get(w->thread) : NULL;
    landing *j = yb_calloc(1, sizeof *j);
    j->lead = l->id;
    j->work = w->id;
    j->job = yc_lead_job(w);
    j->root = yb_strdup(p->path);
    j->tree = yb_strdup(w->tree);
    j->tip = yb_strdup(w->tip);
    j->branch = yb_strdup(w->branch);
    j->main = yb_strdup(w->main);
    j->force = w->force;
    j->asks = t != NULL;
    j->last = w->moved >= YC_LAND_TRIES;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_VISIBLE, .flags = YB_TASK_KEEP, .serial = j->root, .seconds = LAND_SECS }, land_work, land_after, j);
}

void yc_lead_land(yc_lead *l, bool anew) {
    if (CORE.quitting) return;
    if (l->lands && yc_lead_paused(l) == YC_LEAD_GOES)
        for (int i = 0; i < l->nworks; i++) if (yc_work_waits(l, l->works[i]).why == YC_WAIT_MERGE) yc_work_on(l, l->works[i], YC_WE_LAND);
    for (int i = 0; i < l->nworks; i++) {
        yc_work *w = l->works[i];
        if (w->state != YC_WORK_DONE || !(w->flags & YC_WORKF_LAND) || w->job) continue;
        if (!w->land || w->land == YC_LAND_BUSY) {
            const int land = !w->force && busy(w->project) ? YC_LAND_BUSY : 0;
            w->changed |= land != w->land;
            w->land = land;
        }
        const int land = w->land;
        if (anew && (land == YC_LAND_BRANCH || land == YC_LAND_DIRTY || land == YC_LAND_STATE) && (w->force || !busy(w->project))) w->land = 0;   /* (as if nothing were known: is it its turn?) */
        const bool turn = yc_work_waits(l, w).why == YC_WAIT_LAND;
        w->land = land;   /* (it says so until it is known to be over) */
        if (turn) begin(l, w);
    }
}
