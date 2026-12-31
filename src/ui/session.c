/* The window's state kept across runs, each root's own, and the way back.
 *
 * The window: the sidebar's width and whether it shows, and the root it is on. A root (a project's
 * folder or a worktree, research/ycode-界面形态.html 4.4): its tabs, which one is active, its panes and
 * the sidebar's view. Its threads share them, so selecting another thread on the same folder changes
 * nothing; the window coming to another root (a thread of another project or worktree selected, the
 * project menu) keeps the one left and brings back the one come to; a root never visited opens its
 * newest thread. The terminals are the root's too (termpanel.c).
 *
 * The UI writes it all as JSON and the core stores it (CMD_UI_STATE_SAVE) at most once a second
 * when it changed, and once more on quit; at start the core sends it back (EV_UI_STATE) after the
 * projects and threads, so the tabs can name them. Tabs of threads that are gone are dropped. The
 * live root's state sits at the top level; the others' are in "others", each as the JSON text of its
 * state with its folder's path (root ids are the core's, made again each run). Version 2 files kept
 * the others by project: each comes back as its project's folder.
 *
 * What was written in a composer and not sent is the window's too: a new conversation's by its project's folder ("drafts"),
 * a thread's by its id ("thread_drafts", 12-16).
 *
 * The folds (the thread list's groups, each project's, the bots' panel, the Git view's and the branch card's groups) are
 * the window's too: kept at the top level ("folds"), the projects' by their folders.
 *
 * Back and forward (⌃- / ⌃⇧- on macOS, Alt+← / Alt+→ elsewhere, the title bar's ‹ ›): the tabs
 * the window showed, in order, across roots; going back to one in another root brings that root's
 * state back first. Not kept across runs. */
#include "proto/link.h"
#include "ui/ui_internal.h"
#include "ui/desk/desk.h"
#include "client/res.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define MAX_KEPT 64      /* roots whose state is kept besides the live one; past it the oldest goes */
#define FOLDED_PROJECTS_MAX 256   /* folded projects kept by path; past it the rest open again next run */
#define FOLDS_MAX 16              /* one view's folds */
#define NAV_MAX 64       /* places back and forward remembers; past it the oldest goes */
#define THREAD_DRAFTS_MAX 64              /* threads' composers kept across runs ("thread_drafts"); past it those of the threads
                                           * worked on longest ago are not kept (they stay in this run's memory) */
#define THREAD_DRAFTS_BYTES (128u << 10)  /* their texts and quotes together (each text UI_DRAFT_CAP at most); past it likewise.
                                           * Bounds the once-a-second state_json: 16 KB of it about 0.5 ms (Debug, ASan) */

typedef struct { int kind; int64_t thread, root; char *path; } place;   /* a tab shown: a file's by root and path */

static struct {
    char *saved;          /* the JSON last sent */
    double sent_at;
    int64_t root;         /* the root whose state is live in M, 0 before the first frame */
    struct { char *path; char *json; } kept[MAX_KEPT];   /* the other roots' states, by folder */
    int nkept;
    place hist[NAV_MAX];  /* the tabs shown, oldest first; pos the one showing */
    int nhist, pos;
    bool going;           /* this frame's tab came from back or forward: not a new place */
    int64_t noted_page;   /* C: the thread page noted last (a page is a place as a tab is) */
    place seen;           /* C: the panel's tab last frame, and the root then: a tab another root brought is not a step */
    int64_t seen_root;
} S;
static bool held;   /* batch 9: another environment just current, its state not restored yet: nothing saved meanwhile (the
                     * empty window would be kept as its state) */

/* the folds kept across runs: each view's flags as an array of bools, the projects folded by their folders */
typedef int (*folds_fn)(bool **out, int cap);
static const struct { const char *key; folds_fn fn; } FOLD_VIEWS[] = {
    { "list", ui_thread_list_folds }, { "git", ui_git_folds }, { "branches", ui_branch_folds },
};

static void write_folds(yyjson_mut_doc *d, yyjson_mut_val *root) {
    yyjson_mut_val *folds = yyjson_mut_obj(d);
    for (size_t k = 0; k < sizeof FOLD_VIEWS / sizeof FOLD_VIEWS[0]; k++) {
        bool *f[FOLDS_MAX];
        int n = FOLD_VIEWS[k].fn(f, FOLDS_MAX);
        yyjson_mut_val *a = yyjson_mut_arr(d);
        for (int i = 0; i < n; i++) yyjson_mut_arr_add_bool(d, a, *f[i]);
        yyjson_mut_obj_add_val(d, folds, FOLD_VIEWS[k].key, a);
    }
    yyjson_mut_obj_add_bool(d, folds, "bots", M.bots_panel_closed);
    yyjson_mut_obj_add_bool(d, folds, "groups", M.groups_panel_closed);
    yyjson_mut_val *projects = yyjson_mut_arr(d);
    for (int i = 0, n = 0; i < M.nprojects && n < FOLDED_PROJECTS_MAX; i++)
        if (M.projects[i].collapsed && M.projects[i].path) { yyjson_mut_arr_add_strcpy(d, projects, M.projects[i].path); n++; }
    yyjson_mut_obj_add_val(d, folds, "projects", projects);
    yyjson_mut_obj_add_val(d, root, "folds", folds);
}

static void read_folds(yyjson_val *folds) {
    if (!yyjson_is_obj(folds)) return;
    for (size_t k = 0; k < sizeof FOLD_VIEWS / sizeof FOLD_VIEWS[0]; k++) {
        yyjson_val *a = yyjson_obj_get(folds, FOLD_VIEWS[k].key);
        bool *f[FOLDS_MAX];
        int n = FOLD_VIEWS[k].fn(f, FOLDS_MAX);
        for (int i = 0; i < n && yyjson_is_arr(a) && (size_t)i < yyjson_arr_size(a); i++) {
            yyjson_val *v = yyjson_arr_get(a, (size_t)i);
            if (yyjson_is_bool(v)) *f[i] = yyjson_get_bool(v);
        }
    }
    yyjson_val *v = yyjson_obj_get(folds, "bots"), *p;
    if (yyjson_is_bool(v)) M.bots_panel_closed = yyjson_get_bool(v);
    if (yyjson_is_bool(v = yyjson_obj_get(folds, "groups"))) M.groups_panel_closed = yyjson_get_bool(v);
    size_t idx, max;
    yyjson_arr_foreach(yyjson_obj_get(folds, "projects"), idx, max, p) {
        const char *path = yyjson_get_str(p);
        for (int i = 0; path && i < M.nprojects; i++)
            if (M.projects[i].path && yb_path_same(M.projects[i].path, path)) M.projects[i].collapsed = true;
    }
}

static int64_t tab_root(const ui_tab *t) {
    ui_thread *th = model_thread(t->thread);
    return th ? th->root : t->root;
}

/* plan 26: with a project group's folder in front, a tab of one of its members' files, or of its changes: the group's own */
static bool members_tab(const ui_tab *t, int64_t root) {
    const ui_project *g = model_root_project(root);
    return (t->kind == TAB_FILE || (t->kind == TAB_DIFF && !t->thread)) && g && g->group && g->root == root && ui_group_root(g, t->root);
}

/* the live state's fields, into obj */
static void write_state(yyjson_mut_doc *d, yyjson_mut_val *obj) {
    yyjson_mut_obj_add_int(d, obj, "view", M.sidebar_view);   /* "sidebar_view" until the session view left: 0 it, 1 files ... */
    yyjson_mut_obj_add_int(d, obj, "active_tab", M.active_tab);
    yyjson_mut_obj_add_int(d, obj, "selected", M.selected);   /* the thread on it the window had (a file's tab selects none) */
    yyjson_mut_obj_add_bool(d, obj, "panel", M.panel_open);        /* C's panel beside the page, as this root left it */
    yyjson_mut_obj_add_bool(d, obj, "panel_view", M.panel_view);
    yyjson_mut_obj_add_bool(d, obj, "panel_term", M.panel_term);
    yyjson_mut_obj_add_bool(d, obj, "panel_term_tab", M.panel_term_tab);
    const ui_project *g = model_root_project(S.root);   /* plan 26: a project group's: the member its views are on, "" its own folder */
    if (g && g->group && g->root == S.root && g->view_member) {
        const ui_project *p = g->view_member == UI_GROUP_OWN ? NULL : model_project(g->view_member);
        if (p || g->view_member == UI_GROUP_OWN) yyjson_mut_obj_add_strcpy(d, obj, "member", p && p->path ? p->path : "");
    }
    yyjson_mut_val *tabs = yyjson_mut_arr(d);
    for (int i = 0; i < M.ntabs; i++) {
        yyjson_mut_val *t = yyjson_mut_obj(d);
        yyjson_mut_obj_add_int(d, t, "kind", M.tabs[i].kind);
        if (M.tabs[i].kind != TAB_FILE) yyjson_mut_obj_add_int(d, t, "thread", M.tabs[i].thread);   /* a file is the root's (version 4) */
        const ui_tree *w = M.tabs[i].kind == TAB_FILE ? model_tree_root(M.tabs[i].root, NULL) : NULL;   /* plan 25: an attached worktree's file: whose */
        const char *at = w ? w->path : members_tab(&M.tabs[i], S.root) ? model_root_path(M.tabs[i].root) : NULL;   /* plan 26: a group's member's */
        if (at) yyjson_mut_obj_add_strcpy(d, t, "folder", at);
        if (M.tabs[i].path) yyjson_mut_obj_add_str(d, t, "path", M.tabs[i].path);
        yyjson_mut_obj_add_bool(d, t, "preview", M.tabs[i].preview);
        yyjson_mut_obj_add_int(d, t, "pane", M.tabs[i].pane);
        yyjson_mut_obj_add_bool(d, t, "shown", M.tabs[i].shown);
        yyjson_mut_arr_append(tabs, t);
    }
    yyjson_mut_obj_add_val(d, obj, "tabs", tabs);
    char panes[256];
    ui_panes_save(panes, sizeof panes);
    yyjson_mut_obj_add_strcpy(d, obj, "panes", panes);
}

static char *live_state_json(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    write_state(d, root);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return json;
}

/* 12-16: what was written in a thread's composer and not sent (its text, files and quotes), by thread id, so closing the
 * window (or its crash, within the second) loses none of it. The newest worked on first, THREAD_DRAFTS_* at most */
static bool thread_draft_written(const ui_thread *t) {
    if (t->id <= 0 || t->is_draft) return false;
    if (t->nattach || t->nquotes) return true;
    for (const char *s = ui_draft_text(t); *s; s++) if (*s != ' ' && *s != '\n' && *s != '\t' && *s != '\r') return true;
    return false;
}

static int newest_first(const void *a, const void *b) {
    const ui_thread *x = *(ui_thread *const *)a, *y = *(ui_thread *const *)b;
    if (x->updated != y->updated) return x->updated < y->updated ? 1 : -1;
    return x->id < y->id ? 1 : x->id > y->id ? -1 : 0;
}

static void write_thread_drafts(yyjson_mut_doc *d, yyjson_mut_val *root) {
    ui_thread *pick[THREAD_DRAFTS_MAX * 4];   /* the written ones (a few, as a rule): past this many the rest are not looked at */
    int n = 0;
    for (int i = 0; i < M.nthreads && n < (int)(sizeof pick / sizeof *pick); i++)
        if (thread_draft_written(M.threads[i])) pick[n++] = M.threads[i];
    if (!n) return;
    yb_qsort(pick, (size_t)n, sizeof *pick, newest_first);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    size_t bytes = 0;
    for (int i = 0, kept = 0; i < n && kept < THREAD_DRAFTS_MAX; i++) {
        ui_thread *t = pick[i];
        size_t size = strlen(ui_draft_text(t));
        for (int q = 0; q < t->nquotes; q++) size += strlen(t->quotes[q].text);
        if (bytes + size > THREAD_DRAFTS_BYTES) continue;   /* (a smaller one further on may still fit) */
        bytes += size;
        kept++;
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_int(d, o, "id", t->id);
        yyjson_mut_obj_add_strcpy(d, o, "text", ui_draft_text(t));
        char *files = ui_composer_files_json(t);
        if (files) yyjson_mut_obj_add_strcpy(d, o, "files", files);
        free(files);
        if (t->nquotes) {
            yyjson_mut_val *qs = yyjson_mut_arr(d);
            for (int q = 0; q < t->nquotes; q++) {
                yyjson_mut_val *qo = yyjson_mut_obj(d);
                yyjson_mut_obj_add_strcpy(d, qo, "text", t->quotes[q].text);
                yyjson_mut_obj_add_int(d, qo, "seq", t->quotes[q].seq);
                yyjson_mut_obj_add_int(d, qo, "turn", t->quotes[q].turn);
                yyjson_mut_arr_append(qs, qo);
            }
            yyjson_mut_obj_add_val(d, o, "quotes", qs);
        }
        yyjson_mut_arr_append(arr, o);
    }
    yyjson_mut_obj_add_val(d, root, "thread_drafts", arr);
}

/* those back, each in its thread when it is still there and its composer still empty (a file gone meanwhile: said when sent) */
static void read_thread_drafts(yyjson_val *arr) {
    size_t idx, max;
    yyjson_val *o;
    yyjson_arr_foreach(arr, idx, max, o) {
        int64_t id = yyjson_get_sint(yyjson_obj_get(o, "id"));
        ui_thread *t = id > 0 ? model_thread(id) : NULL;
        if (!t || t->is_draft || ui_draft_text(t)[0] || t->nattach || t->nquotes) continue;
        const char *text = yyjson_get_str(yyjson_obj_get(o, "text"));
        if (text) yb_snprintf(ui_draft(t), UI_DRAFT_CAP, "%s", text);
        ui_composer_attach_json(t, yyjson_get_str(yyjson_obj_get(o, "files")));   /* (after the text: a picture's placeholder is looked for in it) */
        bool focus = t->want_focus;
        size_t qi, qmax;
        yyjson_val *q;
        yyjson_arr_foreach(yyjson_obj_get(o, "quotes"), qi, qmax, q)
            ui_composer_add_quote(t, yyjson_get_str(yyjson_obj_get(q, "text")), (int)yyjson_get_int(yyjson_obj_get(q, "seq")),
                                  (int)yyjson_get_int(yyjson_obj_get(q, "turn")));
        t->want_focus = focus;   /* (a quote added asks for the keyboard; one put back does not) */
    }
}

static char *state_json(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_int(d, root, "version", 4);
    yyjson_mut_obj_add_bool(d, root, "sidebar_shown", M.sidebar_shown);
    yyjson_mut_obj_add_real(d, root, "sidebar_width", M.sidebar_width);
    yyjson_mut_obj_add_bool(d, root, "threads_open", M.threads_open);
    yyjson_mut_obj_add_real(d, root, "threads_height", M.threads_height);
    yyjson_mut_obj_add_real(d, root, "bench_threads_height", M.bench_threads_height);
    yyjson_mut_obj_add_real(d, root, "bots_height", M.bots_height);
    yyjson_mut_obj_add_real(d, root, "groups_height", M.groups_height);
    yyjson_mut_obj_add_real(d, root, "activity_height", M.activity_height);
    yyjson_mut_obj_add_real(d, root, "outline_height", M.outline_height);
    yyjson_mut_obj_add_real(d, root, "lead_width", M.lead_width);
    yyjson_mut_obj_add_real(d, root, "bot_width", M.bot_width);
    yyjson_mut_obj_add_real(d, root, "sub_width", M.sub_width);
    yyjson_mut_obj_add_real(d, root, "preview_share", M.preview_share);
    yyjson_mut_obj_add_real(d, root, "page_width", M.page_width);
    yyjson_mut_obj_add_real(d, root, "drawer_width", M.drawer_width);
    ui_project *p = model_root_project(S.root);
    yyjson_mut_obj_add_int(d, root, "project", p ? p->id : 0);   /* what version 2 read */
    const char *path = model_root_path(S.root);
    if (path) yyjson_mut_obj_add_strcpy(d, root, "root_path", path);
    write_state(d, root);
    yyjson_mut_val *others = yyjson_mut_arr(d);
    for (int i = 0; i < S.nkept; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, o, "path", S.kept[i].path);
        yyjson_mut_obj_add_str(d, o, "state", S.kept[i].json);
        yyjson_mut_arr_append(others, o);
    }
    yyjson_mut_obj_add_val(d, root, "others", others);
    yyjson_mut_val *drafts = yyjson_mut_arr(d);   /* the drafts written in, by their project's folder (a restart keeps them) */
    for (int i = 0; i < M.nprojects; i++) {
        ui_thread *dr = model_draft_written(M.projects[i].id) ? model_draft(M.projects[i].id, false) : NULL;
        if (!dr || !M.projects[i].path) continue;
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "path", M.projects[i].path);
        yyjson_mut_obj_add_strcpy(d, o, "text", ui_draft_text(dr));
        if (dr->agent) yyjson_mut_obj_add_strcpy(d, o, "agent", dr->agent);
        yyjson_mut_obj_add_bool(d, o, "worktree", dr->draft_worktree);
        if (dr->draft_worktree) {   /* its start and its carried changes (worktree step 4) */
            yyjson_mut_obj_add_int(d, o, "wt_base", dr->draft_wt_base);
            if (dr->draft_wt_ref[0]) yyjson_mut_obj_add_strcpy(d, o, "wt_ref", dr->draft_wt_ref);
            if (dr->draft_wt_carry) yyjson_mut_obj_add_bool(d, o, "wt_carry", true);
        }
        if (dr->draft_wt_at) yyjson_mut_obj_add_strcpy(d, o, "wt_at", dr->draft_wt_at);
        if (dr->draft_keeps) yyjson_mut_obj_add_bool(d, o, "keeps", true);
        yyjson_mut_arr_append(drafts, o);
    }
    yyjson_mut_obj_add_val(d, root, "drafts", drafts);
    write_thread_drafts(d, root);
    yyjson_mut_val *where = yyjson_mut_arr(d);   /* each project's last "where it runs" (a new worktree, from what) */
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *pr = &M.projects[i];
        if (!pr->path || (!pr->where_new && !pr->where_base)) continue;
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "path", pr->path);
        yyjson_mut_obj_add_bool(d, o, "new", pr->where_new);
        yyjson_mut_obj_add_int(d, o, "base", pr->where_base);
        if (pr->where_ref[0]) yyjson_mut_obj_add_strcpy(d, o, "ref", pr->where_ref);
        yyjson_mut_arr_append(where, o);
    }
    yyjson_mut_obj_add_val(d, root, "where", where);
    yyjson_mut_val *last = yyjson_mut_arr(d);   /* 12-11, the workbench: what each project last showed (0 its blank page) */
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *pr = &M.projects[i];
        if (!pr->path || !pr->last_known) continue;
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "path", pr->path);
        yyjson_mut_obj_add_int(d, o, "thread", pr->last_shown);
        yyjson_mut_arr_append(last, o);
    }
    yyjson_mut_obj_add_val(d, root, "last", last);
    write_folds(d, root);
    ui_notes_save(d, root);   /* F8: the diff notes */
    ui_spaces_save(d, root);   /* batch 23 */
    char *ok = ui_term_approvals();   /* the run configurations agreed to */
    if (ok && *ok) yyjson_mut_obj_add_strcpy(d, root, "run_approved", ok);
    free(ok);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return json;
}

/* the live tabs go, with nothing activated */
static void clear_tabs(void) {
    M.panel_open = M.panel_view = M.panel_term = M.panel_term_tab = false;
    for (int i = 0; i < M.ntabs; i++) free(M.tabs[i].path);
    M.ntabs = 0;
    M.active_tab = -1;
    ui_panes_load(NULL);
}

/* a state's fields into M (the tabs added to the live ones, which should be none): the state of `of`, a
 * root, whose files its file tabs are (version 3's kept the thread that opened one: not read) */
static void read_state(yyjson_val *root, int64_t of) {
    yyjson_val *v;
    if ((v = yyjson_obj_get(root, "view")) && yyjson_is_int(v)) {
        int view = (int)yyjson_get_int(v);
        if (view >= VIEW_FILES && view <= VIEW_GIT) M.sidebar_view = view;
    } else if ((v = yyjson_obj_get(root, "sidebar_view")) && yyjson_is_int(v)) {   /* before: the session view was 0 */
        int view = (int)yyjson_get_int(v) - 1;
        M.sidebar_view = view >= VIEW_FILES && view <= VIEW_GIT ? view : VIEW_FILES;
    }
    int active = -1;
    if ((v = yyjson_obj_get(root, "active_tab")) && yyjson_is_int(v)) active = (int)yyjson_get_int(v);
    M.panel_open = yyjson_get_bool(yyjson_obj_get(root, "panel"));
    M.panel_view = yyjson_get_bool(yyjson_obj_get(root, "panel_view"));
    M.panel_term = yyjson_get_bool(yyjson_obj_get(root, "panel_term"));
    M.panel_term_tab = M.panel_term || yyjson_get_bool(yyjson_obj_get(root, "panel_term_tab"));
    ui_project *g = model_root_project(of);
    const char *member = yyjson_get_str(yyjson_obj_get(root, "member"));
    if (g && g->group && g->root == of && member) {
        if (!*member) g->view_member = UI_GROUP_OWN;
        for (int i = 0; *member && i < M.nprojects; i++) if (M.projects[i].path && yb_path_same(M.projects[i].path, member)) g->view_member = M.projects[i].id;   /* (one that is no member any more: the first shows) */
    }
    yyjson_val *tabs = yyjson_obj_get(root, "tabs");
    int kept = 0, active_kept = -1;
    size_t idx, max;
    yyjson_val *t;
    yyjson_arr_foreach(tabs, idx, max, t) {
        int kind = (int)yyjson_get_int(yyjson_obj_get(t, "kind"));
        int64_t thread = yyjson_get_sint(yyjson_obj_get(t, "thread"));
        const char *path = yyjson_get_str(yyjson_obj_get(t, "path"));
        const char *folder = kind == TAB_FILE || (kind == TAB_DIFF && thread <= 0) ? yyjson_get_str(yyjson_obj_get(t, "folder")) : NULL;
        int64_t at = folder ? model_root_by_path(folder) : of;
        if (!at) continue;   /* (its worktree gone) */
        if (kind == TAB_FILE || (kind == TAB_DIFF && thread < 0)) thread = 0;   /* the root's (version 3: a project's browse thread's diff) */
        ui_thread *th = model_thread(thread);
        bool ok = kind == TAB_FILE ? path != NULL : kind == TAB_DIFF ? (!thread || (th && th->root == of)) : kind == TAB_DRAFT ? model_root_project(of) != NULL
                : kind == TAB_THREAD && th;
        if (!ok || !of || M.ntabs >= UI_MAX_TABS) continue;   /* the tab strip holds UI_MAX_TABS */
        int64_t troot = th ? th->root : at;
        int same = -1;   /* one there already (read twice: the start's early restore and its own): not a second */
        for (int k = 0; k < M.ntabs && same < 0; k++) {
            const ui_tab *e = &M.tabs[k];
            if (e->kind == kind && e->thread == thread && e->root == troot && ((!e->path && !path) || (e->path && path && !strcmp(e->path, path)))) same = k;
        }
        if (same >= 0) {
            if ((int)idx == active) active_kept = same;
            continue;
        }
        M.tabs = realloc(M.tabs, sizeof *M.tabs * (size_t)(M.ntabs + 1));
        M.tabs[M.ntabs] = (ui_tab){ kind, thread, troot, path ? yb_strdup(path) : NULL, yyjson_get_bool(yyjson_obj_get(t, "preview")) };
        if (kind == TAB_FILE && ui_file_markdown(path)) M.tabs[M.ntabs].mode = ui_pref(PREF_MD_MODE);   /* (the mode is not kept) */
        int pane = (int)yyjson_get_int(yyjson_obj_get(t, "pane"));
        M.tabs[M.ntabs].uid = ui_tab_uid();
        M.tabs[M.ntabs].pane = pane >= 0 && pane < YC_PANES ? pane : 0;
        M.tabs[M.ntabs].shown = yyjson_get_bool(yyjson_obj_get(t, "shown"));
        M.ntabs++;
        if ((int)idx == active) active_kept = M.ntabs - 1;   /* where it is in M.tabs (tabs may have been there before) */
        kept++;
    }
    ui_panes_load(yyjson_get_str(yyjson_obj_get(root, "panes")));   /* tabs of panes that are not there come to the first */
    if (kept || active_kept >= 0) ui_tab_activate(active_kept >= 0 ? active_kept : 0);
    /* the thread the window had on it, else (a file in front, or none kept) one on a worktree's root: the
     * window is on this root (a project's own folder may have none selected) */
    ui_thread *sel = model_thread(yyjson_get_sint(yyjson_obj_get(root, "selected")));
    ui_thread *now = model_thread(M.selected);
    if (sel && sel->root == of) M.selected = sel->id;
    else if (!now || now->root != of) {
        ui_project *p = model_root_project(of);
        M.selected = 0;
        if (!p || p->root != of)
            for (int i = 0; i < M.nthreads && !M.selected; i++) if (M.threads[i]->root == of) M.selected = M.threads[i]->id;
    }
}

static void keep(const char *path, char *json) {
    if (!path) { free(json); return; }
    for (int i = 0; i < S.nkept; i++)
        if (!strcmp(S.kept[i].path, path)) { free(S.kept[i].json); S.kept[i].json = json; return; }
    if (S.nkept == MAX_KEPT) {
        free(S.kept[0].path); free(S.kept[0].json);
        memmove(&S.kept[0], &S.kept[1], sizeof S.kept[0] * (MAX_KEPT - 1));
        S.nkept--;
    }
    S.kept[S.nkept].path = yb_strdup(path);
    S.kept[S.nkept++].json = json;
}

static char *take(const char *path) {
    for (int i = 0; path && i < S.nkept; i++)
        if (!strcmp(S.kept[i].path, path)) {
            char *json = S.kept[i].json;
            free(S.kept[i].path);
            S.kept[i] = S.kept[--S.nkept];
            return json;
        }
    return NULL;
}

/* The window came to another root: the one left keeps its tabs, the one come to gets its own back.
 * open_picked: the thread selected (which may have brought this about) gets its tab. */
static void switch_root(bool open_picked) {
    int64_t now = model_current_root();
    if (!S.root) { S.root = now; return; }
    if (now == S.root || !now) return;
    int64_t picked = M.selected;
    ui_project *proj = model_root_project(now);
    /* the live tabs of the root left; a stray tab of another folder (the thread just picked) is dropped */
    for (int i = M.ntabs - 1; i >= 0; i--)
        if (tab_root(&M.tabs[i]) != S.root && !members_tab(&M.tabs[i], S.root)) {
            free(M.tabs[i].path);
            memmove(&M.tabs[i], &M.tabs[i + 1], sizeof *M.tabs * (size_t)(M.ntabs - i - 1));
            M.ntabs--;
            if (M.active_tab >= i) M.active_tab--;
        }
    if (M.active_tab < 0 && M.ntabs) M.active_tab = 0;
    keep(model_root_path(S.root), live_state_json());
    clear_tabs();
    if (proj) M.current_project = proj->id;
    S.root = now;
    char *json = take(model_root_path(now));
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    if (d) read_state(yyjson_doc_get_root(d), now);
    yyjson_doc_free(d);
    free(json);
    ui_thread *pt = picked > 0 ? model_thread(picked) : NULL;
    if (open_picked && pt && pt->root == now) ui_tab_open_thread(picked);
    else if (!M.ntabs || ui_lay()->thread_page) {   /* never visited (C: no thread of it shown): its newest thread */
        int64_t newest = 0;
        for (int i = 0; i < M.nthreads && !newest; i++) if (M.threads[i]->root == now) newest = M.threads[i]->id;
        ui_thread *sel = model_thread(M.selected);
        if (ui_lay()->thread_page && sel && sel->root == now) {}   /* C: the page is already one of its threads */
        else if (newest) ui_tab_open_thread(newest);
        else { M.selected = 0; if (proj) M.current_project = proj->id; }
    }
}

int64_t ui_session_root(void) { return S.root; }

/* the window on the root the selection says now, at once (not at the frame's end): the draft goes into
 * its project's own tabs, not the ones of the root left */
void ui_session_follow(void) { switch_root(false); }

/* ---- back and forward ---- */

static void place_free(place *p) { free(p->path); p->path = NULL; }

static bool place_eq(const place *p, int kind, int64_t thread, int64_t root, const char *path) {
    return p->kind == kind && p->thread == thread && (thread || p->root == root) && (kind != TAB_FILE || (p->path && path && !strcmp(p->path, path)));
}
static bool place_is(const place *p, const ui_tab *t) { return place_eq(p, t->kind, t->thread, t->root, t->path); }

static void hist_drop(int i) {
    place_free(&S.hist[i]);
    memmove(&S.hist[i], &S.hist[i + 1], sizeof S.hist[0] * (size_t)(S.nhist - i - 1));
    S.nhist--;
    if (S.pos >= i && S.pos > 0) S.pos--;
}

/* the tab in front, once a frame: a new place unless back or forward brought it */
static void hist_note(void) {
    ui_tab *t = ui_tab_active();
    bool page = ui_lay()->thread_page;
    int kind;
    int64_t thread, root = S.root;
    const char *path = NULL;
    bool tab_new = t && !(page && t->kind == TAB_THREAD);
    if (page && tab_new) {   /* C: a tab is a step when it changed in the same root, not when a root's came back */
        /* the same root: the tab seen before was this root's too (the window's root can change in the frame its old tab is
         * still in front, so the root seen then says nothing of the tab) */
        bool changed = !place_is(&S.seen, t), same = S.seen_root == S.root && S.seen.root == t->root;
        place_free(&S.seen);
        S.seen = (place){ t->kind, t->thread, t->root, t->path ? yb_strdup(t->path) : NULL };
        tab_new = changed && same;
    }
    S.seen_root = S.root;
    if (page && M.selected > 0 && M.selected != S.noted_page) { kind = TAB_THREAD; thread = M.selected; }   /* C: the page changed */
    else if (tab_new) { kind = t->kind; thread = t->thread; root = t->root; path = t->path; }
    else { if (S.going) S.going = false; return; }
    if (page) S.noted_page = M.selected;
    if (S.going) { S.going = false; return; }
    if (S.nhist && place_eq(&S.hist[S.pos], kind, thread, root, path)) return;
    while (S.nhist > S.pos + 1) place_free(&S.hist[--S.nhist]);   /* what was forward is not any more */
    if (S.nhist == NAV_MAX) hist_drop(0);
    S.hist[S.nhist] = (place){ kind, thread, root, path ? yb_strdup(path) : NULL };
    S.pos = S.nhist++;
}

static bool place_alive(const place *p) {
    return p->thread > 0 ? model_thread(p->thread) != NULL : model_root_in_use(p->root);
}

/* shows a place: its root's state first when it is another root's, then its tab (opened again when closed) */
static void go_to(const place *p) {
    ui_desk_leave();
    if (p->thread > 0) M.selected = p->thread;
    else {   /* a folder's file or diff: a thread on it (the one selected, else its newest), or none on a project's own */
        ui_thread *sel = model_thread(M.selected);
        ui_project *pr = model_root_project(p->root);
        if (!sel || sel->root != p->root) {
            M.selected = 0;
            if (pr && pr->root == p->root) M.current_project = pr->id;
            else for (int i = 0; i < M.nthreads && !M.selected; i++) if (M.threads[i]->root == p->root) M.selected = M.threads[i]->id;
        }
    }
    switch_root(false);
    int at = -1;
    for (int i = 0; i < M.ntabs && at < 0 && !(ui_lay()->thread_page && p->kind == TAB_THREAD); i++) if (place_is(p, &M.tabs[i])) at = i;
    if (at >= 0) ui_tab_activate(at);
    else if (p->kind == TAB_THREAD) ui_tab_open_thread(p->thread);
    else if (p->kind == TAB_FILE) ui_tab_open_file(p->root, p->path, false);
    else ui_tab_open_diff(p->thread, p->root);
    S.going = true;
}

static bool nav_step(int dir) {
    for (int i = S.pos + dir; i >= 0 && i < S.nhist; i += dir) {
        if (!place_alive(&S.hist[i])) { hist_drop(i); if (dir > 0) i--; continue; }   /* its thread or project is gone */
        S.pos = i;
        go_to(&S.hist[i]);
        return true;
    }
    return false;
}

bool ui_nav_back(void) { return nav_step(-1); }
bool ui_nav_forward(void) { return nav_step(1); }
bool ui_nav_can_back(void) { return S.pos > 0; }
bool ui_nav_can_forward(void) { return S.pos + 1 < S.nhist; }

/* ---- saving ---- */

static void send(char *json) {
    if (M.env[0]) {   /* batch 9: a remote environment's window state is this computer's to keep */
        yc_msg *m = yc_msg_new(CMD_UI_STATE_SAVE);
        m->s1 = yb_strdup(json);
        m->s2 = yb_strdup(M.env);
        yc_home_send(m);
    } else ui_cmd(CMD_UI_STATE_SAVE, 0, 0, json, NULL, 0, 0);
    free(S.saved);
    S.saved = json;
}

/* 12-11, the workbench (ui_layout.focus_last): what the current project shows now, its last_shown: a thread of its own
 * list, or its blank page (none selected: the page is its draft). A sub-agent's conversation, a thread another drives, one
 * of another project still selected while the switch goes on: not noted */
static void note_shown(void) {
    ui_project *cur = model_current_project();
    if (!cur) return;
    int64_t v = 0;
    if (M.selected) {
        const ui_thread *t = model_thread(M.selected);
        if (!t || t->project != cur->id || t->parent || t->home != cur->id) return;
        v = t->id;
    }
    cur->last_shown = v;
    cur->last_known = true;
}

void ui_session_frame(cui_ctx *ui) {
    if (held) return;
    switch_root(true);
    ui_spaces_frame(ui);
    if (ui_lay()->focus_last) note_shown();
    hist_note();
    double now = cui_time(ui);
    if (now - S.sent_at < 1.0) return;
    char *json = state_json();
    if (!json) return;
    if (S.saved && !strcmp(S.saved, json)) { free(json); return; }
    S.sent_at = now;
    send(json);
}

void ui_session_flush(void) {
    if (held) return;
    char *json = state_json();
    if (json && (!S.saved || strcmp(S.saved, json))) send(json);
    else free(json);
}

/* Before the window is made (main.c): what the restored window shows first, asked for now, so the core's
 * answers come while the window is being made (a few hundred ms) and its first frame draws them. The keys
 * are the ones the views use (they ask again in their first frame): the agent catalog, the folder's git
 * state (the Git view's dot), the tree's root when the files view shows, the active tab's file or thread. */
void ui_session_prefetch(void) {
    ui_res_frame_begin();
    ui_res_use(ui_rkey(RK_AGENTS, 0), YC_PRIO_BACKGROUND);
    int64_t b = model_current_root();
    if (b) {
        ui_res_use(ui_rkey(RK_GITSTATUS, b), YC_PRIO_BACKGROUND);
        if (M.sidebar_shown && M.sidebar_view == VIEW_FILES) ui_res_use((yc_rkey){ RK_DIR, b, 0, "" }, YC_PRIO_VISIBLE);
    }
    ui_tab *tab = ui_tab_active();
    if (tab && tab->kind == TAB_FILE && tab->path) model_file(tab->root, tab->path, YC_PRIO_VISIBLE);
    else if (tab && tab->kind == TAB_THREAD && tab->thread > 0) ui_res_use(ui_rkey(RK_ITEMS, tab->thread), YC_PRIO_VISIBLE);
    ui_res_frame_end(0);   /* subscribed now; the first frame's clock starts after */
}

static bool restored;
void ui_session_unhold(void) { held = false; }
bool ui_session_held(void) { return held; }

/* batch 9: another environment current: its tabs closed, the next state restored is its own */
void ui_session_reset(void) {
    while (M.ntabs) ui_tab_close(M.ntabs - 1);
    M.active_tab = -1;
    restored = false;
    free(S.saved);
    S.saved = NULL;
    while (S.nhist) place_free(&S.hist[--S.nhist]);
    S.pos = 0;
    for (int i = 0; i < S.nkept; i++) { free(S.kept[i].path); free(S.kept[i].json); }   /* the other roots' states were the old one's */
    S.nkept = 0;
    S.root = 0;   /* the new one's first root becomes the live one (switch_root) */
    held = true;
    S.noted_page = S.seen_root = 0;
    place_free(&S.seen);
    memset(&S.seen, 0, sizeof S.seen);
    ui_spaces_reset();
}

void ui_session_restore(const char *json) {
    /* once a run: the core greets every connection with it (yc_greet), a reconnect too (a core restarted, a new
     * build's), and restoring again put the saved tabs beside the live ones, twice as many each time */
    if (restored) return;
    restored = true;
    held = false;
    yyjson_doc *d = json ? yyjson_read(json, strlen(json), 0) : NULL;
    yyjson_val *root = d ? yyjson_doc_get_root(d) : NULL;
    if (!yyjson_is_obj(root)) { yyjson_doc_free(d); return; }
    yyjson_val *v;
    if ((v = yyjson_obj_get(root, "sidebar_shown")) && yyjson_is_bool(v)) M.sidebar_shown = yyjson_get_bool(v);
    if ((v = yyjson_obj_get(root, "sidebar_width")) && yyjson_is_num(v)) M.sidebar_width = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "threads_open")) && yyjson_is_bool(v)) M.threads_open = yyjson_get_bool(v);
    if ((v = yyjson_obj_get(root, "threads_height")) && yyjson_is_num(v)) M.threads_height = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "bench_threads_height")) && yyjson_is_num(v)) M.bench_threads_height = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "bots_height")) && yyjson_is_num(v)) M.bots_height = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "groups_height")) && yyjson_is_num(v)) M.groups_height = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "activity_height")) && yyjson_is_num(v)) M.activity_height = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "outline_height")) && yyjson_is_num(v)) M.outline_height = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "lead_width")) && yyjson_is_num(v)) M.lead_width = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "bot_width")) && yyjson_is_num(v)) M.bot_width = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "sub_width")) && yyjson_is_num(v)) M.sub_width = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "preview_share")) && yyjson_is_num(v)) M.preview_share = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "page_width")) && yyjson_is_num(v)) M.page_width = (float)yyjson_get_num(v);
    if ((v = yyjson_obj_get(root, "drawer_width")) && yyjson_is_num(v)) M.drawer_width = (float)yyjson_get_num(v);
    ui_term_approvals_load(yyjson_get_str(yyjson_obj_get(root, "run_approved")));
    ui_notes_load(yyjson_obj_get(root, "notes"));   /* F8 */
    read_folds(yyjson_obj_get(root, "folds"));
    ui_spaces_load(root);
    int64_t project = yyjson_get_sint(yyjson_obj_get(root, "project"));
    const char *live = yyjson_get_str(yyjson_obj_get(root, "root_path"));
    if (!live && project > 0 && model_project(project)) live = model_project(project)->path;   /* version 2 */
    yyjson_val *others = yyjson_obj_get(root, "others"), *o;
    size_t idx, max;
    yyjson_arr_foreach(yyjson_obj_get(root, "drafts"), idx, max, o) {   /* the drafts left written in */
        int64_t r = model_root_by_path(yyjson_get_str(yyjson_obj_get(o, "path")));
        ui_project *p = model_root_project(r);
        ui_thread *dr = p && p->root == r ? model_draft(p->id, true) : NULL;
        const char *text = yyjson_get_str(yyjson_obj_get(o, "text"));
        if (!dr || !text) continue;
        yb_snprintf(ui_draft(dr), UI_DRAFT_CAP, "%s", text);
        yb_replace(&dr->agent, yyjson_get_str(yyjson_obj_get(o, "agent")));
        dr->draft_worktree = yyjson_get_bool(yyjson_obj_get(o, "worktree"));
        dr->draft_wt_base = (int)yyjson_get_int(yyjson_obj_get(o, "wt_base"));
        yb_snprintf(dr->draft_wt_ref, sizeof dr->draft_wt_ref, "%s", yyjson_get_str(yyjson_obj_get(o, "wt_ref")) ? yyjson_get_str(yyjson_obj_get(o, "wt_ref")) : "");
        dr->draft_wt_carry = yyjson_get_bool(yyjson_obj_get(o, "wt_carry"));
        yb_replace(&dr->draft_wt_at, yyjson_get_str(yyjson_obj_get(o, "wt_at")));
        dr->draft_keeps = yyjson_get_bool(yyjson_obj_get(o, "keeps"));
    }
    read_thread_drafts(yyjson_obj_get(root, "thread_drafts"));
    yyjson_val *where = yyjson_obj_get(root, "where");
    yyjson_arr_foreach(where, idx, max, o) {
        const char *path = yyjson_get_str(yyjson_obj_get(o, "path"));
        for (int i = 0; path && i < M.nprojects; i++) {
            ui_project *pr = &M.projects[i];
            if (!pr->path || !yb_path_same(pr->path, path)) continue;
            pr->where_new = yyjson_get_bool(yyjson_obj_get(o, "new"));
            pr->where_base = (int)yyjson_get_int(yyjson_obj_get(o, "base"));
            yb_snprintf(pr->where_ref, sizeof pr->where_ref, "%s", yyjson_get_str(yyjson_obj_get(o, "ref")) ? yyjson_get_str(yyjson_obj_get(o, "ref")) : "");
        }
    }
    yyjson_arr_foreach(yyjson_obj_get(root, "last"), idx, max, o) {   /* 12-11 */
        const char *path = yyjson_get_str(yyjson_obj_get(o, "path"));
        yyjson_val *th = yyjson_obj_get(o, "thread");
        for (int i = 0; path && yyjson_is_int(th) && i < M.nprojects; i++) {
            ui_project *pr = &M.projects[i];
            if (!pr->path || !yb_path_same(pr->path, path)) continue;
            pr->last_shown = yyjson_get_sint(th) > 0 ? yyjson_get_sint(th) : 0;
            pr->last_known = true;
        }
    }
    yyjson_arr_foreach(others, idx, max, o) {
        const char *path = yyjson_get_str(yyjson_obj_get(o, "path"));
        int64_t pid = yyjson_get_sint(yyjson_obj_get(o, "project"));   /* version 2: by project */
        if (!path && pid > 0 && model_project(pid)) path = model_project(pid)->path;
        const char *state = yyjson_get_str(yyjson_obj_get(o, "state"));
        if (path && state && model_root_by_path(path) && !(live && !strcmp(path, live))) keep(path, yb_strdup(state));
    }
    int64_t live_root = model_root_by_path(live);
    ui_project *lp = model_root_project(live_root);
    if (lp) M.current_project = lp->id;
    read_state(root, live_root);   /* and the thread it had on it: the window is on that root */
    S.root = model_current_root();
    yyjson_doc_free(d);
}
