/* What a turn changed in the folders its conversation works in besides its own (plan 26 step 3b, docs/design/group/
 * turn-folders.md TF4, TF5): RK_TURNFOLDERS read, the field over a turn's files that says which folder's they are, what going
 * back would do there (the dialog), and the note after it with its undo. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *slice(cui_ctx *ui, const char *s, size_t n) {   /* a copy until the frame ends */
    char *c = cui_frame_alloc(ui, n + 1);
    memcpy(c, s, n);
    c[n] = 0;
    return c;
}

static const char *left_path(cui_ctx *ui, const char *folder, size_t a, const char *file, size_t b) {
    char *c = cui_frame_alloc(ui, a + b + 2);
    memcpy(c, folder, a);
    c[a] = '/';
    memcpy(c + a + 1, file, b);
    c[a + 1 + b] = 0;
    return c;
}

/* ---- the rows ---- */

typedef struct { ui_turn_folder *f; int n; } rows;

static void *rows_decode(const ui_res *r) {
    rows *d = calloc(1, sizeof *d);
    if (!d) abort();
    int cap = 0;
    for (char *p = (char *)r->blob; p && *p;) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        long long row = 0, project = 0, tree = 0;
        int turn = 0, files = 0, added = 0, removed = 0, missed = 0, at = 0;
        if (sscanf(p, "%lld\t%d\t%lld\t%lld\t%d\t%d\t%d\t%d\t%n", &row, &turn, &project, &tree, &files, &added, &removed, &missed, &at) == 8 && at) {
            if (d->n == cap) { cap = cap ? 2 * cap : 16; d->f = realloc(d->f, sizeof *d->f * (size_t)cap); if (!d->f) abort(); }
            d->f[d->n++] = (ui_turn_folder){ row, turn, project, tree, files, added, removed, missed != 0, p + at };
        }
        p = nl ? nl + 1 : NULL;
    }
    return d;
}

static void rows_free(void *data) { rows *d = data; free(d->f); free(d); }

void ui_turns_init(void) { ui_res_kind_set(RK_TURNFOLDERS, &(ui_res_kind){ .decode = rows_decode, .free_data = rows_free }); }

const ui_turn_folder *model_turn_folders(int64_t thread, int prio, int *n, bool *known) {
    const ui_res *r = thread > 0 ? ui_res_use(ui_rkey(RK_TURNFOLDERS, thread), prio) : NULL;
    const rows *d = r ? r->data : NULL;
    if (known) *known = d || (r && r->state == RS_ERROR);
    *n = d ? d->n : 0;
    return d ? d->f : NULL;
}

int64_t ui_turn_root(const ui_turn_folder *f) {
    const ui_project *p = f->worktree ? NULL : model_project(f->project);
    const ui_tree *w = f->worktree ? model_tree(f->worktree, NULL) : NULL;
    return p ? p->root : w && w->state == YC_WT_READY ? w->root : 0;
}

static void name_of(int64_t project, int64_t worktree, const char *path, char *out, size_t cap) {
    const ui_tree *w = worktree ? model_tree(worktree, NULL) : NULL;
    const ui_project *p = worktree ? NULL : model_project(project);
    if (w) ui_tree_name(w, out, cap);
    else yb_snprintf(out, cap, "%s", p && p->name ? p->name : yb_basename(path));
}

int ui_turn_elsewhere(const ui_thread *t, int turn, int *files) {
    int n = 0, k = 0;
    const ui_turn_folder *f = t && !t->parent ? model_turn_folders(t->id, YC_PRIO_VISIBLE, &n, NULL) : NULL;
    *files = 0;
    for (int i = 0; i < n; i++) if (f[i].turn == turn && f[i].files > 0) { k++; *files += f[i].files; }
    return k;
}

static const ui_turn_folder *shown(const ui_thread *t) {
    int n = 0;
    const ui_turn_folder *f = M.diff_folder ? model_turn_folders(t->id, YC_PRIO_VISIBLE, &n, NULL) : NULL;
    for (int i = 0; i < n; i++) if (f[i].row == M.diff_folder) return &f[i];
    return NULL;
}

bool ui_turn_shown(const ui_thread *t) { return t && M.diff_turn > 0 && M.diff_thread == t->id; }

int64_t ui_turn_shown_root(const ui_thread *t) {
    const ui_turn_folder *f = ui_turn_shown(t) ? shown(t) : NULL;
    return f ? ui_turn_root(f) : 0;
}

void ui_turn_shown_name(const ui_thread *t, char *out, size_t cap) {
    const ui_turn_folder *f = ui_turn_shown(t) ? shown(t) : NULL;
    out[0] = 0;
    if (f) name_of(f->project, f->worktree, f->path, out, cap);
}

/* the turn asked for, not a folder of it: where it changed something, its own folder first */
void ui_turn_pick(ui_thread *t) {
    if (!M.diff_first || !ui_turn_shown(t) || M.diff_folder) return;
    int n = 0;
    bool known = false;
    const ui_turn_folder *f = model_turn_folders(t->id, YC_PRIO_VISIBLE, &n, &known);
    if (M.diff_loading || !known) return;
    if (M.ndiff) M.diff_first = false;   /* (nothing yet: its counts may still be on their way) */
    for (int i = 0; i < n && !M.ndiff; i++) if (f[i].turn == M.diff_turn && f[i].files > 0) { ui_load_turn_folder(t, M.diff_turn, f[i].row); return; }
}

/* the turn shown is gone (the conversation went back before it): there is nothing to wait for */
bool ui_turn_gone(const ui_thread *t) {
    if (!ui_turn_shown(t) || ui_thread_busy(t)) return false;
    if (M.diff_turn > t->turns) return true;
    int n = 0;
    bool known = false;
    if (M.diff_folder) model_turn_folders(t->id, YC_PRIO_VISIBLE, &n, &known);
    return known && !shown(t);
}

static int said_folders, said_missed;   /* self test: as built since it last asked */
int ui_turn_test_where(int *missed) { int n = said_folders; *missed = said_missed; said_folders = said_missed = 0; return n; }

void ui_turn_where(cui_ctx *ui, ui_thread *t) {
    int n = 0, others = 0;
    const ui_turn_folder *f = model_turn_folders(t->id, YC_PRIO_VISIBLE, &n, NULL);
    char missed[300] = "", name[160];
    size_t at = 0;
    said_folders = said_missed = 0;
    for (int i = 0; i < n; i++) {
        if (f[i].turn != M.diff_turn) continue;
        others += f[i].files > 0;
        if (!f[i].missed) continue;
        said_missed++;
        name_of(f[i].project, f[i].worktree, f[i].path, name, sizeof name);
        at += (size_t)yb_snprintf(missed + at, sizeof missed - at, "%s%s", at ? ", " : "", name);
        if (at >= sizeof missed) at = sizeof missed - 1;
    }
    said_folders = others;
    if (others) {
        const ui_project *p = model_project(t->project);
        const char *own = p && p->group ? TR(group_own_folder) : TR(turn_own_folder);
        const ui_turn_folder *now = shown(t);
        if (now) name_of(now->project, now->worktree, now->path, name, sizeof name); else yb_snprintf(name, sizeof name, "%s", own);
        cui_box(ui, .width = CUI_FILL, .pad_x = 8, .pad_bottom = 6) kit_select_field(ui, "turn-where", name) {
            for (int i = 0; i < n; i++) {
                if (f[i].turn != M.diff_turn || f[i].files <= 0) continue;
                char count[24];
                yb_snprintf(count, sizeof count, "%d", f[i].files);
                name_of(f[i].project, f[i].worktree, f[i].path, name, sizeof name);
                cui_push_id_int(ui, (int)f[i].row);
                if (kit_menu_item(ui, name, .checked = f[i].row == M.diff_folder, .shortcut = count)) ui_load_turn_folder(t, M.diff_turn, f[i].row);
                cui_pop_id(ui);
            }
            kit_menu_separator(ui);
            if (kit_menu_item(ui, own, .checked = !M.diff_folder)) { ui_load_turn_folder(t, M.diff_turn, 0); }
        }
    }
    if (said_missed) cui_box(ui, .width = CUI_FILL, .pad_x = 12, .pad_bottom = 6) kit_text(ui, TRS(turn_missed, TS("names", missed)), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
}

/* ---- going back: what it would do in the other folders ---- */

static int said_back, said_left, said_busy;   /* self test: files, those left, folders someone works in, as the dialog has them; -1 not known yet */
void ui_turn_test_back(int *back, int *left, int *busy) { *back = said_back; *left = said_left; *busy = said_busy; }
static bool back_fresh;       /* what is held was computed since the dialog opened */
static int64_t open_names;   /* the folder whose files left are listed: its project or (negative) its worktree */

void ui_turns_back_asked(ui_thread *t, int turn) {
    open_names = 0;
    said_back = said_left = -1;
    back_fresh = false;
    if (t) ui_res_forget((yc_rkey){ RK_TURNBACK, t->id, turn, NULL });   /* (the folders as they are now: the last look's numbers would mislead, the core's kept copy too: back_fresh) */
}

static bool worked_in(const ui_thread *t, int64_t project, int64_t worktree) {   /* as the core's (turnfolders.c taken) */
    const ui_project *p = worktree ? NULL : model_project(project);
    const ui_tree *w = worktree ? model_tree(worktree, NULL) : NULL;
    int64_t root = p ? p->root : w ? w->root : 0;
    for (int i = 0; i < M.nthreads; i++) {
        const ui_thread *x = M.threads[i];
        if (x == t || x->parent == t->id || !ui_thread_busy(x)) continue;
        if (root && x->root == root) return true;
        const ui_project *g = x->worktree ? NULL : model_project(x->project);
        if (p && g && g->group && ui_group_has(g, p->id)) return true;
        for (int k = 0; w && k < x->ntrees; k++) if (x->trees[k].id == worktree) return true;
    }
    return false;
}

void ui_turns_back_list(cui_ctx *ui, ui_thread *t, int turn) {
    int n = 0, rows_there = 0;
    bool known = false;
    const ui_turn_folder *f = model_turn_folders(t->id, YC_PRIO_VISIBLE, &n, &known);
    for (int i = 0; i < n; i++) rows_there += f[i].turn > turn && f[i].files > 0;
    const ui_res *r = ui_res_use((yc_rkey){ RK_TURNBACK, t->id, turn, NULL }, YC_PRIO_VISIBLE);
    static double since;
    back_fresh |= r->blob && !r->refreshing;
    if (!back_fresh && r->state != RS_ERROR && (rows_there || !known)) {
        if (!since) since = cui_time(ui);
        kit_skeleton(ui, "turn-back-wait", rows_there ? rows_there : 1, KIT_TREE_ROW, 0, KIT_AT_ONCE(since));
        return;
    }
    since = 0;
    said_back = said_left = said_busy = 0;
    if (r->state == RS_ERROR && r->error) kit_text(ui, r->error, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
    for (int i = 0; i < n; i++) {   /* what a turn changed there is not known (by folder once; the rows are by turn) */
        bool before = false;
        for (int j = 0; j < i; j++) before |= f[j].turn > turn && f[j].missed && f[j].project == f[i].project && f[j].worktree == f[i].worktree;
        if (f[i].turn <= turn || !f[i].missed || before) continue;
        char name[160];
        name_of(f[i].project, f[i].worktree, f[i].path, name, sizeof name);
        kit_text(ui, TRS(turn_back_unknown, TS("name", name)), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
    }
    bool names = false;
    int k = 0;
    if (back_fresh && r->blob) cui_column(ui, .width = CUI_FILL, .gap = 4) for (const char *p = r->blob; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
        size_t len = strcspn(p, "\n");
        if (!strncmp(p, "L\t", 2)) {
            if (names) cui_box(ui, .width = CUI_FILL, .pad_left = KIT_CHILD_INDENT) kit_text(ui, slice(ui, p + 2, len - 2), .small = true, .mono = true, .tone = KIT_TONE_DIM, .fill = true);
            continue;
        }
        long long project = 0, tree = 0;
        int back = 0, left = 0, commits = 0, many = 0, at = 0;
        names = false;
        if (sscanf(p, "F\t%lld\t%lld\t%d\t%d\t%d\t%d\t%n", &project, &tree, &back, &left, &commits, &many, &at) != 6 || !at) continue;
        char name[160], line[480];
        const char *path = "";
        for (int i = 0; i < n; i++) if (f[i].project == project && f[i].worktree == tree) path = f[i].path;
        name_of(project, tree, path, name, sizeof name);
        const char *why = (size_t)at < len ? slice(ui, p + at, len - (size_t)at) : NULL;
        int64_t me = tree ? -tree : project;
        cui_push_id_int(ui, k++);
        if (worked_in(t, project, tree)) {
            said_busy++;
            TRF(line, sizeof line, turn_back_busy, TS("name", name));
            kit_text(ui, line, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        } else if (why || many) {
            TRF(line, sizeof line, turn_back_cannot, TS("name", name), TS("why", many ? TR(turn_back_many) : yc_tr_core_rot(why)));
            kit_text(ui, line, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        } else {
            said_back += back;
            said_left += left;
            TRF(line, sizeof line, turn_back_files, TS("name", name), TN("n", back));
            kit_text(ui, line, .small = true, .fill = true);
            if (left) cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_left = KIT_CHILD_INDENT) {
                TRF(line, sizeof line, turn_back_left, TN("n", left));
                kit_text(ui, line, .small = true, .tone = KIT_TONE_WARNING);
                if (kit_link(ui, "which", open_names == me ? TR(turn_back_hide) : TR(turn_back_which))) open_names = open_names == me ? 0 : me;
                names = open_names == me;
            }
            if (commits) cui_box(ui, .width = CUI_FILL, .pad_left = KIT_CHILD_INDENT) {
                TRF(line, sizeof line, turn_back_commits, TN("n", commits));
                kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            }
        }
        cui_pop_id(ui);
    }
    const ui_project *g = !t->worktree ? model_project(t->project) : NULL;
    if (g && g->group) kit_text(ui, TR(group_reverted_how), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
}

/* ---- the note after it ---- */

static int64_t undo_seen;   /* self test: the thread whose note had "undo" last frame */
bool ui_turn_test_undo(int64_t thread) { bool is = undo_seen == thread; undo_seen = 0; return is; }
void ui_turn_undo(const ui_thread *t) { ui_cmd(CMD_REVERT, 0, t->id, NULL, NULL, 0, 4); }

static bool newest(const ui_thread *t, const ui_item *it) {   /* the last going back's note, nothing undone after it */
    for (int i = t->nitems - 1; i >= 0; i--) {
        const ui_item *x = &t->items[i];
        if (x->seq == it->seq) return true;
        if (x->kind == IT_INFO && x->title && !strncmp(x->title, "turns-", 6)) return false;
    }
    return false;
}

bool ui_turn_note(cui_ctx *ui, ui_thread *t, ui_item *it, const char *text) {
    if (!it->title || (strcmp(it->title, "turns-back") && strcmp(it->title, "turns-undone"))) return false;
    int n = 0, left = 0;
    const ui_turn_folder *f = NULL;
    bool undo = false;
    if (!strcmp(it->title, "turns-back") && newest(t, it)) {
        f = model_turn_folders(t->id, YC_PRIO_VISIBLE, &n, NULL);
        for (int i = 0; i < n && !undo; i++) undo = f[i].turn == 0;
    }
    if (undo) undo_seen = t->id;
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .wrap = true) {
        kit_text(ui, yc_tr_core_rot(text), .small = true, .tone = KIT_TONE_DIM);
        if (undo && !ui_thread_busy(t) && kit_link(ui, "turns-undo", TR(turn_undo))) ui_turn_undo(t);
    }
    /* "L \t folder \t file", "M \t folder \t n", "B \t folder", "U \t folder", "C \t folder \t n", "E \t folder \t why" */
    for (const char *p = it->input; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
        size_t len = strcspn(p, "\n"), nl = len > 2 ? strcspn(p + 2, "\t\n") : 0;
        if (len < 3) continue;
        const char *name = slice(ui, p + 2, nl), *rest = 2 + nl < len ? slice(ui, p + 3 + nl, len - 3 - nl) : "";
        char line[480];
        if (*p == 'L') { left++; continue; }
        if (*p == 'M') { left += atoi(rest); continue; }
        if (*p == 'B') TRF(line, sizeof line, turn_back_busy, TS("name", name));
        else if (*p == 'U') TRF(line, sizeof line, turn_back_unknown, TS("name", name));
        else if (*p == 'C') TRF(line, sizeof line, turn_note_commits, TS("name", name), TN("n", atoi(rest)));
        else if (*p == 'E') TRF(line, sizeof line, turn_back_cannot, TS("name", name), TS("why", yc_tr_core_rot(rest)));
        else continue;
        kit_text(ui, line, .small = true, .tone = *p == 'C' ? KIT_TONE_DIM : KIT_TONE_WARNING, .fill = true);
    }
    if (!left) return true;
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .wrap = true) {
        kit_text(ui, TRS(turn_note_left, TN("n", left)), .small = true, .tone = KIT_TONE_WARNING);
        if (kit_link(ui, "turns-which", it->open ? TR(turn_back_hide) : TR(turn_back_which))) it->open = !it->open;
    }
    if (!it->open) return true;
    cui_scroll_info si = cui_scroll_get(ui, "turns-left");
    float h = si.content_h > 0 && si.content_h < 200 ? si.content_h : 200;
    cui_scroll(ui, .id = "turns-left", .width = CUI_FILL, .height = CUI_PX(h)) cui_selectable(ui, "turns-left-sel") {
        for (const char *p = it->input; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
            size_t len = strcspn(p, "\n"), nl = len > 2 ? strcspn(p + 2, "\t\n") : 0;
            if (*p != 'L' || 2 + nl >= len) continue;
            kit_text(ui, left_path(ui, p + 2, nl, p + 3 + nl, len - 3 - nl), .small = true, .mono = true, .tone = KIT_TONE_DIM, .fill = true);
        }
    }
    return true;
}
