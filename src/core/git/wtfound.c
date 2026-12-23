/* The worktrees an agent makes or goes into itself (docs/design/worktree/agent-made.md AW3, AW4; wttrees.h).
 *
 * What there is comes from `git worktree list` alone: looked at as a turn begins and ends, and after a command about
 * worktrees ended. What the list has that it had not at the last look, and nobody registered, was just made; a detached
 * one, or one in the system's temporary folder, is somebody's scratch copy and is left alone. A command's words only say
 * whose it is: the conversation that ran `worktree add` with this folder's name, else the only one at work in this
 * repository; else nobody's (the Git view shows it as another's). One found is registered as not ycode's to clean up
 * (managed 0), attached, and shown in the conversation. */
#include "core/git/wttrees.h"
#include "core/git/wtparse.h"
#include "core/git/gitops.h"
#include "core/lanes.h"
#include "core/res.h"
#include "core/store.h"
#include "os/env.h"
#include "os/proc.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

#define PLACES_MAX 64        /* projects whose last list is remembered; past it the one looked at longest ago goes (its next look starts anew) */
#define RAN_MAX 32           /* commands about worktrees remembered; past it the oldest goes */
#define RAN_TEXT 4096        /* ... of each, its first bytes */
#define WORKED_MAX 16        /* conversations at work between two looks; past it nobody is "the only one" */
#define FOLDERS_MAX 8        /* "I work there now" waiting for a look; past it the oldest goes */
#define FOUND_MAX 32         /* made between two looks and registered at once; past it the next look's, as long as one of these was somebody's */
#define LOOK_SECONDS 30.0

/* a project's worktrees as git last listed them */
typedef struct {
    int64_t project;
    char *list, *main;                      /* their folders, a line each (NULL: not looked yet); the repository's own */
    double at;                              /* when that look was asked for */
    bool busy, again;
    struct { int64_t thread; double since; } worked[WORKED_MAX];   /* the conversations with a turn since then; since: known to be at it from here on */
    int nworked;
    bool crowd;                             /* more than WORKED_MAX of them */
    struct { int64_t thread; unsigned gen; char *path; } folders[FOLDERS_MAX];
    int nfolders;
    char *adopt;                            /* the person's "ycode's from now on" of one not registered */
    double used;
} place;

typedef struct { int64_t thread, project, from; int seq; double began, ended; char *text; } ran_row;   /* thread: the conversation, from: whose row it is (its own, or its sub-agent's); ended 0: it runs */

static place places[PLACES_MAX];
static int nplaces;
static ran_row ran[RAN_MAX];
static int nran;
static yc_wtfound_stats stats;

void yc_wtfound_get_stats(yc_wtfound_stats *out) { *out = stats; }

static void place_clear(place *p) {
    free(p->list);
    free(p->main);
    free(p->adopt);
    for (int i = 0; i < p->nfolders; i++) free(p->folders[i].path);
    memset(p, 0, sizeof *p);
}

static place *place_of(int64_t project) {
    int spare = -1;
    for (int i = 0; i < nplaces; i++) {
        if (places[i].project == project) { places[i].used = yb_now(); return &places[i]; }
        if (!places[i].busy && (spare < 0 || places[i].used < places[spare].used)) spare = i;
    }
    if (nplaces < PLACES_MAX) spare = nplaces++;
    else if (spare < 0) return NULL;   /* (64 looks at once: not one more) */
    else place_clear(&places[spare]);
    places[spare].project = project;
    places[spare].used = yb_now();
    return &places[spare];
}

/* ---- a look ---- */

typedef struct { char *path, *branch, *base_ref, *base_oid; int64_t id; int64_t thread; unsigned gen; bool own; } spot;   /* id: registered already; own: the thread's own folder */

typedef struct {
    int64_t project;
    char *repo, *before, *adopt;
    char *trees;                            /* the attached ones that should be there, "id \t path" a line */
    char *named;                            /* the commands' texts, ended by a NUL each: a first look's new ones are those they name */
    size_t named_n;
    double asked, took;
    struct { int64_t thread; unsigned gen; char *path, *cwd; } folders[FOLDERS_MAX];
    int nfolders;
    /* what it found */
    bool ok;
    char *list, *main;
    spot found[FOUND_MAX], at[FOLDERS_MAX], adopted;
    int nfound, nat;
    bool more;
    int64_t gone[YC_TREES_MAX * 2];
    int ngone;
} look_job;

static char *real_of(const char *path) {
    uv_fs_t rq;
    char *r = uv_fs_realpath(NULL, &rq, path, NULL) == 0 && rq.ptr ? yb_path_fwd_dup(rq.ptr) : NULL;
    uv_fs_req_cleanup(&rq);
    return r;
}

/* the system's temporary folders, resolved; one the repository itself is in does not count (a project kept there) */
#define TEMPS_MAX 6
static int temp_roots(const char *repo_real, char *out[TEMPS_MAX]) {
    const char *at[TEMPS_MAX] = { yb_env_get("TMPDIR"), yb_env_get("TEMP"), "/tmp", "/var/tmp", "/var/folders", NULL };
    int n = 0;
    for (int i = 0; i < TEMPS_MAX; i++) {
        char *r = at[i] && *at[i] ? real_of(at[i]) : NULL;
        if (r && (strlen(r) < 2 || yc_wt_within(repo_real, r))) { free(r); r = NULL; }
        if (r) out[n++] = r;
    }
    return n;
}

static bool line_of(const char *list, const char *path) {   /* one of the lines is path */
    size_t n = strlen(path);
    for (const char *l = list; l && *l;) {
        const char *nl = strchr(l, '\n');
        size_t len = nl ? (size_t)(nl - l) : strlen(l);
        if (len == n && !memcmp(l, path, n)) return true;
        l = nl ? nl + 1 : NULL;
    }
    return false;
}

/* where a worktree began, as far as git can say afterwards: the commit it has in common with the project's folder, and
 * that folder's branch */
static void began(const look_job *j, const yc_wt_listed *w, spot *s) {
    char *out = NULL, *ref = NULL;
    char *head = yc_git_head_oid(j->repo, &ref);
    char *argv[] = { "git", "merge-base", head ? head : "HEAD", (char *)(w->head ? w->head : w->branch), NULL };
    if (yb_run(j->repo, argv, NULL, &out, 128) == 0 && out) { out[strcspn(out, "\r\n")] = 0; if (*out) s->base_oid = yb_strdup(out); }
    if (ref && strcmp(ref, "HEAD") && (!w->branch || strcmp(ref, w->branch))) s->base_ref = yb_strdup(ref);
    free(out);
    free(head);
    free(ref);
}

/* a registered worktree's row for this folder, 0 none: known is yc_store_wt_known's lines */
static int64_t registered(const char *known, const char *real) {
    for (const char *l = known, *next; l && *l; l = next) {
        const char *nl = strchr(l, '\n');
        size_t len = nl ? (size_t)(nl - l) : strlen(l);
        next = nl ? nl + 1 : NULL;
        const char *path = l;
        for (int k = 0; k < 4 && path; k++) { path = memchr(path, '\t', (size_t)(l + len - path)); if (path) path++; }
        if (!path) continue;
        char *p = yb_strndup(path, (size_t)(l + len - path));
        bool same = !strcmp(p, real);
        if (!same && !strcmp(yb_basename(p), yb_basename(real))) {   /* (the names differ: not the same folder; no look at the disk) */
            char *r = real_of(p);
            same = r && !strcmp(r, real);
            free(r);
        }
        free(p);
        if (same) return atoll(l);
    }
    return 0;
}

/* under the project's folder as the person has it, not as git resolves it (macOS's /var, a link) */
static char *as_seen(const look_job *j, const char *repo_real, const char *path) {
    size_t n = repo_real ? strlen(repo_real) : 0;
    return n && yc_wt_within(path, repo_real) && path[n] ? yb_printf("%s%s", j->repo, path + n) : yb_strdup(path);
}

static bool named_in(const look_job *j, const char *name) {
    for (size_t at = 0; at < j->named_n; at += strlen(j->named + at) + 1)
        if (yc_wt_cmd_adds(j->named + at, strlen(j->named + at), name)) return true;
    return false;
}

static void look_work(void *u) {
    look_job *j = u;
    double t0 = yb_now();
    char *argv[] = { "git", "worktree", "list", "--porcelain", NULL }, *out = NULL;
    size_t n = 0;
    int rc = yb_run_bytes(j->repo, argv, &out, &n, YC_WT_LIST_MAX);
    if (rc != 0 || !out) {   /* not a repository; or over 1 MB: nothing compared */
        if (rc == 0) fprintf(stderr, "ycode core: %s: git's list of worktrees is over %u bytes: not looked at\n", j->repo, YC_WT_LIST_MAX);
        free(out);
        j->took = yb_now() - t0;
        return;
    }
    yc_wt_listed *e = malloc(sizeof *e * YC_WT_LISTED);
    if (!e) abort();
    int k = yc_wt_parse_list(out, n, e, YC_WT_LISTED);
    yb_buf list = { 0 };
    for (int i = 0; i < k; i++) { yb_buf_puts(&list, e[i].path); yb_buf_puts(&list, "\n"); }
    j->list = list.p ? yb_buf_take(&list) : yb_strdup("");
    j->main = yb_strdup(k ? e[0].path : "");
    j->ok = true;
    char *known = NULL, *repo_real = real_of(j->repo), *temps[TEMPS_MAX];
    int ntemps = -1;
    bool changed = !j->before || strcmp(j->before, j->list);
    for (int i = 1; i < k && (changed || j->adopt || j->nfolders); i++) {   /* (the first is the repository's own) */
        bool adopt = j->adopt && !j->adopted.path && !strcmp(yb_basename(j->adopt), yb_basename(e[i].path));
        if (adopt) { char *r = real_of(j->adopt); adopt = r && !strcmp(r, e[i].path); free(r); }
        bool made = !(j->before ? line_of(j->before, e[i].path) : !named_in(j, yb_basename(e[i].path)));
        if ((!made && !adopt) || e[i].bare || e[i].prunable || strchr(e[i].path, '\n')) continue;
        if (!adopt) {
            if (!e[i].branch) continue;
            if (ntemps < 0) ntemps = temp_roots(repo_real, temps);
            bool temp = false;
            for (int q = 0; q < ntemps && !temp; q++) temp = yc_wt_within(e[i].path, temps[q]);
            if (temp) continue;
        }
        if (!known) known = yc_store_wt_known();
        if (!known) { j->ok = false; break; }   /* (the database is busy: as if not looked) */
        spot s = { .id = registered(known, e[i].path) };
        if (s.id && !adopt) continue;           /* made by ycode, or found before */
        s.path = as_seen(j, repo_real, e[i].path);
        s.branch = yb_strdup(e[i].branch ? e[i].branch : "");
        began(j, &e[i], &s);
        if (adopt) j->adopted = s;
        else if (j->nfound < FOUND_MAX) j->found[j->nfound++] = s;
        else { free(s.path); free(s.branch); free(s.base_ref); free(s.base_oid); j->more = true; }
    }
    for (int f = 0; f < j->nfolders && j->ok; f++) {   /* where agents say they are: the innermost worktree the folder is in */
        spot s = { .thread = j->folders[f].thread, .gen = j->folders[f].gen };
        char *real = real_of(j->folders[f].path), *cwd = real_of(j->folders[f].cwd);
        int best = -1;
        for (int i = 0; i < k && real; i++)
            if (yc_wt_within(real, e[i].path) && (best < 0 || strlen(e[i].path) > strlen(e[best].path))) best = i;
        if (best < 0 || (cwd && !strcmp(cwd, e[best].path)) || best == 0) s.own = true;   /* (its own, the repository's, or none git knows) */
        else {
            if (!known) known = yc_store_wt_known();
            s.id = known ? registered(known, e[best].path) : 0;
            if (!s.id) {
                if (!e[best].branch) s.own = true;   /* a scratch copy: not registered, so not said */
                else { s.path = as_seen(j, repo_real, e[best].path); s.branch = yb_strdup(e[best].branch); began(j, &e[best], &s); }
            }
        }
        j->at[j->nat++] = s;
        free(real);
        free(cwd);
    }
    for (const char *l = j->trees, *next; l && *l && j->ngone < (int)(sizeof j->gone / sizeof j->gone[0]); l = next) {   /* the attached ones git lists no more */
        const char *nl = strchr(l, '\n'), *tab = strchr(l, '\t');
        next = nl ? nl + 1 : NULL;
        if (!nl || !tab || tab > nl) continue;
        char *path = yb_strndup(tab + 1, (size_t)(nl - tab - 1));
        bool listed = line_of(j->list, path);
        for (int i = 0; i < k && !listed; i++) {   /* its folder may be gone (it cannot be resolved): by where it was too */
            if (strcmp(yb_basename(path), yb_basename(e[i].path))) continue;
            char *r = real_of(path), *seen = r ? NULL : as_seen(j, repo_real, e[i].path);
            listed = r ? !strcmp(r, e[i].path) : !strcmp(seen, path);
            free(r);
            free(seen);
        }
        if (!listed) j->gone[j->ngone++] = atoll(l);
        free(path);
    }
    for (int q = 0; q < ntemps; q++) free(temps[q]);
    free(repo_real);
    free(known);
    free(e);
    free(out);
    j->took = yb_now() - t0;
}

static void spot_free(spot *s) { free(s->path); free(s->branch); free(s->base_ref); free(s->base_oid); }

static void look_free(look_job *j) {
    free(j->repo); free(j->before); free(j->adopt); free(j->trees); free(j->named); free(j->list); free(j->main);
    for (int i = 0; i < j->nfolders; i++) { free(j->folders[i].path); free(j->folders[i].cwd); }
    for (int i = 0; i < j->nfound; i++) spot_free(&j->found[i]);
    for (int i = 0; i < j->nat; i++) spot_free(&j->at[i]);
    spot_free(&j->adopted);
    free(j);
}

static yc_thread *top_of(yc_thread *t) {   /* a sub-agent's work is its conversation's */
    for (int i = 0; t && t->parent && i < 16; i++) t = yc_thread_get(t->parent);
    return t;
}

/* the same repository (it may be more than one project) */
static bool same_repo(const place *p, int64_t project) {
    if (project == p->project) return true;
    for (int i = 0; i < nplaces; i++) if (places[i].project == project) return places[i].main && p->main && *p->main && !strcmp(places[i].main, p->main);
    return false;
}

static void works(place *p, int64_t thread, double since) {
    for (int i = 0; i < p->nworked; i++) if (p->worked[i].thread == thread) return;
    if (p->nworked == WORKED_MAX) { p->crowd = true; return; }
    p->worked[p->nworked].thread = thread;
    p->worked[p->nworked++].since = since;
}

/* whose agent made it: who ran `worktree add` with its name (one still running, or ended since the last look), else the only
 * conversation at work in this repository since then, till this look was asked for (a turn may begin and end while git is
 * asked: what the look finds was there before it); NULL nobody for certain */
static yc_thread *whose(const place *p, const char *path, double asked) {
    const char *name = yb_basename(path);
    for (int i = nran - 1; i >= 0; i--)
        if ((!ran[i].ended || ran[i].ended >= p->at) && same_repo(p, ran[i].project) && yc_wt_cmd_adds(ran[i].text, strlen(ran[i].text), name)) return yc_thread_get(ran[i].thread);
    int64_t one = 0;
    for (int i = 0; i < nplaces; i++) {
        const place *q = &places[i];
        if (!same_repo(p, q->project)) continue;
        if (q->crowd) return NULL;
        for (int k = 0; k < q->nworked; k++) {
            if (q->worked[k].since > asked) continue;
            if (one && q->worked[k].thread != one) return NULL;
            one = q->worked[k].thread;
        }
    }
    return one ? yc_thread_get(one) : NULL;
}

/* registered (as not ycode's to clean up), attached to the conversation, told in it */
static int64_t take(yc_thread *t, int64_t project, const spot *s, int how) {
    if (t && !yc_tree_room(t)) { stats.refused++; return 0; }   /* (not registered either: nobody could reach it) */
    yc_tree *have = yc_tree_at_path(s->path);
    int64_t id = have && have->state != YC_WT_DELETED ? have->id : 0;
    if (!id) id = yc_store_wt_add_found(project, s->path, s->branch, s->base_ref, s->base_oid);
    if (!id) return 0;
    if (have) yc_tree_changed(id);
    if (!t) return id;
    bool fresh = !yc_tree_how(yc_tree_get(id), t->id);
    if (!yc_tree_attach(t, id, how)) return 0;
    if (fresh || have) {
        stats.found++;
        char *text = yc_t("core-wt-found", yb_basename(s->path), s->branch), *in = yb_printf("{\"wt\":%lld}", (long long)id);
        yc_add_note(t, IT_INFO, text);
        yc_item *it = &t->items[t->nitems - 1];
        yb_replace(&it->input, in);
        yc_item_emit(t, it);
        yc_item_save(t, it);
        free(text);
        free(in);
    }
    return id;
}

static void look_start(place *p);

static void look_after(void *u, bool did) {
    look_job *j = u;
    place *p = NULL;
    for (int i = 0; i < nplaces; i++) if (places[i].project == j->project) p = &places[i];
    if (!p) { look_free(j); return; }
    p->busy = false;
    if (j->took > stats.longest) stats.longest = j->took;
    if (did && j->ok && !CORE.quitting) {
        yb_replace(&p->main, j->main);
        int took = 0;
        for (int i = 0; i < j->nfound; i++) {
            yc_thread *t = whose(p, j->found[i].path, j->asked);
            if (!t) stats.unowned++;
            else if (take(t, j->project, &j->found[i], YC_TREE_FOUND)) took++;
        }
        bool rest = j->more && took;   /* (none taken, nobody's or its conversation full: the next look would find the same, for ever) */
        for (int i = 0; i < j->nat; i++) {
            const spot *s = &j->at[i];
            yc_thread *t = yc_thread_get(s->thread);
            if (!t || t->at_gen != s->gen) continue;   /* it went, or said something else since */
            int64_t id = s->own || (t->wt_id && s->id == t->wt_id) ? 0 : s->id;
            if (id) { if (!yc_tree_attach(t, id, YC_TREE_ENTERED)) id = 0; }
            else if (!s->own && s->path) id = take(t, j->project, s, p->list && line_of(p->list, s->path) ? YC_TREE_ENTERED : YC_TREE_FOUND);
            yc_tree_set_at(t, id);
        }
        for (int i = 0; i < j->ngone; i++) {
            const yc_tree *w = yc_tree_get(j->gone[i]);
            if (!w || w->state != YC_WT_READY || w->busy) continue;
            stats.gone++;
            yc_store_wt_set(j->gone[i], YC_WT_DELETED, 0, NULL, NULL);
            yc_tree_changed(j->gone[i]);
        }
        if (j->adopted.path) {
            int64_t id = j->adopted.id ? j->adopted.id : take(NULL, j->project, &j->adopted, 0);
            if (id) { yc_store_wt_set_managed(id, true); yc_tree_changed(id); }
        } else if (j->adopt) yc_toast(YC_T("core-wt-not-listed"), 2);
        bool changed = !p->list || strcmp(p->list, j->list);
        free(p->list);
        p->list = rest ? j->before : j->list;   /* (more than it registers at once: the rest look new again) */
        if (rest) { j->before = NULL; p->again = true; } else j->list = NULL;
        if (!rest) {   /* (the rest are of the same while: who was at work in it stays as it was) */
            p->at = j->asked;
            int late = 0;
            for (int i = 0; i < p->nworked; i++) if (p->worked[i].since > j->asked) p->worked[late++] = p->worked[i];   /* (at work after it: the next look's) */
            p->nworked = late;
            p->crowd &= late > 0;
        }
        for (yc_thread *t = CORE.threads; t && !rest; t = t->next)   /* those still at it worked since this look too */
            if (t->project == j->project && !t->parent && (t->status == TH_RUNNING || t->status == TH_STARTING)) works(p, t->id, j->asked);
        if (changed || j->adopt) {
            yc_project *pr = yc_project_get(j->project);
            if (pr) yc_res_invalidate_root(RK_REPOS, yc_root_of(pr->path));
            yc_res_invalidate((yc_rkey){ RK_STORAGE, 0, 0, NULL });
        }
        for (int i = 0; i < nran && !rest;) {   /* the commands of before this look: told apart no more */
            if (ran[i].project == j->project && ran[i].ended && ran[i].ended < j->asked) {
                free(ran[i].text);
                memmove(&ran[i], &ran[i + 1], sizeof ran[0] * (size_t)(nran - i - 1));
                nran--;
            } else i++;
        }
    }
    look_free(j);
    if (p->again && !CORE.quitting) { p->again = false; stats.again++; look_start(p); }
}

static void look_start(place *p) {
    yc_project *pr = yc_project_get(p->project);
    if (!pr || CORE.quitting) return;
    if (p->busy) { p->again = true; return; }
    look_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->project = p->project;
    j->repo = yb_strdup(pr->path);
    j->before = yb_strdup(p->list);
    j->adopt = p->adopt;
    p->adopt = NULL;
    j->asked = yb_now();
    yb_buf b = { 0 }, names = { 0 };
    for (yc_thread *t = CORE.threads; t; t = t->next) {
        yc_tree *w[YC_TREES_MAX];
        int n = t->project == p->project && !t->parent && yc_trees_any(t) ? yc_trees_of(t, w, YC_TREES_MAX) : 0;
        for (int i = 0; i < n; i++) {
            if (w[i]->state != YC_WT_READY || strchr(w[i]->path, '\n')) continue;
            bool owned = false;   /* a conversation's own: its "missing" says it (yc_wt_missing) */
            for (yc_thread *x = CORE.threads; x && !owned; x = x->next) owned = x->wt_id == w[i]->id;
            if (owned) continue;
            char *line = yb_printf("%lld\t%s\n", (long long)w[i]->id, w[i]->path);
            yb_buf_puts(&b, line);
            free(line);
        }
    }
    j->trees = b.p ? yb_buf_take(&b) : NULL;
    for (int i = 0; i < nran && !p->list; i++)
        if (ran[i].project == p->project) yb_buf_append(&names, ran[i].text, strlen(ran[i].text) + 1);
    j->named_n = names.len;
    j->named = names.p ? yb_buf_take(&names) : NULL;
    for (int i = 0; i < p->nfolders; i++) {
        yc_thread *t = yc_thread_get(p->folders[i].thread);
        if (!t) { free(p->folders[i].path); continue; }
        j->folders[j->nfolders].thread = t->id;
        j->folders[j->nfolders].gen = p->folders[i].gen;
        j->folders[j->nfolders].path = p->folders[i].path;
        j->folders[j->nfolders++].cwd = yb_strdup(yc_thread_cwd(t));
    }
    p->nfolders = 0;
    p->busy = true;
    stats.looks++;
    yb_sched(&(yb_task_opts){ .lane = YC_LANE_GIT, .prio = YC_PRIO_PREFETCH, .seconds = LOOK_SECONDS }, look_work, look_after, j);
}

/* ---- what asks for a look ---- */

void yc_wtfound_look(yc_thread *t, bool begins) {
    if (!t || t->parent || t->id <= 0) return;
    place *p = place_of(t->project);
    if (!p) return;
    /* a turn that begins: what is new by now is not its agent's (it counts as at work once this look is over, look_after) */
    if (!begins) works(p, t->id, yb_now());
    look_start(p);
}

void yc_wtfound_tool(yc_thread *t, const yc_item *it) {
    yc_thread *top = top_of(t);
    if (!top || top->id <= 0) return;
    bool over = it->status != TS_RUNNING && it->status != TS_PENDING;
    int at = -1;
    for (int i = 0; i < nran && at < 0; i++) if (ran[i].seq == it->seq && ran[i].from == t->id) at = i;
    if (at < 0) {
        size_t tn = it->title ? strnlen(it->title, RAN_TEXT) : 0, in = it->input ? strnlen(it->input, RAN_TEXT) : 0;
        if (!yc_wt_cmd_about(it->title, tn) && !yc_wt_cmd_about(it->input, in)) return;
        if (nran == RAN_MAX) { free(ran[0].text); memmove(&ran[0], &ran[1], sizeof ran[0] * (RAN_MAX - 1)); nran--; }
        at = nran++;
        ran[at] = (ran_row){ top->id, top->project, t->id, it->seq, yb_now(), 0, yb_printf("%.*s\n%.*s", (int)in, it->input ? it->input : "", (int)tn, it->title ? it->title : "") };
    }
    if (!over || ran[at].ended) return;
    ran[at].ended = yb_now();
    place *p = place_of(top->project);
    if (p) look_start(p);
}

void yc_wtfound_folder(yc_thread *t, const char *path) {
    if (!t || t->parent || t->id <= 0) return;
    t->at_gen++;
    const char *cwd = yc_thread_cwd(t);
    if (!path || !yb_path_absolute(path) || !strcmp(path, cwd)) { yc_tree_set_at(t, 0); return; }
    const yc_tree *w = yc_tree_at_path(path);
    if (w && yc_tree_how(w, t->id) && w->state == YC_WT_READY) { yc_tree_set_at(t, w->id); return; }
    /* git says which it is (a folder reached by a link has two paths). Till then not the one before, which it left: one made
     * now would start there. The same name: likely the same, said another way */
    const yc_tree *was = yc_tree_get(t->at_tree);
    if (was && strcmp(yb_basename(was->path), yb_basename(path))) yc_tree_set_at(t, 0);
    place *p = place_of(t->project);
    if (!p) return;
    int i = 0;
    while (i < p->nfolders && p->folders[i].thread != t->id) i++;   /* its word before: this one instead */
    if (i == p->nfolders && p->nfolders == FOLDERS_MAX) {
        free(p->folders[0].path);
        memmove(&p->folders[0], &p->folders[1], sizeof p->folders[0] * (FOLDERS_MAX - 1));
        i = --p->nfolders;
    }
    if (i == p->nfolders) { p->folders[p->nfolders].path = NULL; p->nfolders++; }
    p->folders[i].thread = t->id;
    p->folders[i].gen = t->at_gen;
    yb_replace(&p->folders[i].path, path);
    look_start(p);
}

void yc_wtfound_adopt(int64_t project, const char *path) {
    place *p = yb_path_absolute(path) ? place_of(project) : NULL;
    if (!p) return;
    yb_replace(&p->adopt, path);
    look_start(p);
}

void yc_wtfound_forget(int64_t thread) {
    for (int i = 0; i < nran;) {
        if (ran[i].thread == thread) { free(ran[i].text); memmove(&ran[i], &ran[i + 1], sizeof ran[0] * (size_t)(nran - i - 1)); nran--; }
        else i++;
    }
    for (int i = 0; i < nplaces; i++)
        for (int k = 0; k < places[i].nworked;) {
            if (places[i].worked[k].thread == thread) places[i].worked[k] = places[i].worked[--places[i].nworked];
            else k++;
        }
}
