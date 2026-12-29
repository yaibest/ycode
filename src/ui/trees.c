/* trees.h: the attached worktrees in the read model, and their commands. (Their card: views/treecard.c.) */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include "proto/trees.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void model_trees_free(ui_thread *t) {
    for (int i = 0; i < t->ntrees; i++) { free(t->trees[i].path); free(t->trees[i].branch); free(t->trees[i].base); }
    free(t->trees);
    t->trees = NULL;
    t->ntrees = 0;
}

void model_trees_take(ui_thread *t, const char *blob, size_t n) {
    yc_tree_info in[YC_TREES_MAX];
    int k = yc_trees_read(blob, n, in, YC_TREES_MAX);
    model_trees_free(t);
    if (!k) return;
    t->trees = calloc((size_t)k, sizeof *t->trees);
    if (!t->trees) abort();
    for (int i = 0; i < k; i++)
        t->trees[i] = (ui_tree){ .id = in[i].id, .root = in[i].root, .state = in[i].state, .how = in[i].how, .managed = in[i].managed, .at = in[i].at,
                                 .merging = in[i].merging, .path = yb_strndup(in[i].path.s, in[i].path.n), .branch = yb_strndup(in[i].branch.s, in[i].branch.n),
                                 .base = yb_strndup(in[i].base.s, in[i].base.n) };
    t->ntrees = k;
}

const ui_tree *model_tree(int64_t id, ui_thread **on) {
    for (int i = 0; id > 0 && i < M.nthreads; i++)
        for (int k = 0; k < M.threads[i]->ntrees; k++)
            if (M.threads[i]->trees[k].id == id) { if (on) *on = M.threads[i]; return &M.threads[i]->trees[k]; }
    if (on) *on = NULL;
    return NULL;
}

const ui_tree *model_tree_root(int64_t root, ui_thread **on) {
    for (int i = 0; root > 0 && i < M.nthreads; i++)
        for (int k = 0; k < M.threads[i]->ntrees; k++)
            if (M.threads[i]->trees[k].root == root && M.threads[i]->trees[k].state != YC_WT_DELETED) { if (on) *on = M.threads[i]; return &M.threads[i]->trees[k]; }
    if (on) *on = NULL;
    return NULL;
}

int64_t model_tree_root_of_path(const char *path) {
    for (int i = 0; path && i < M.nthreads; i++)
        for (int k = 0; k < M.threads[i]->ntrees; k++) {
            const ui_tree *w = &M.threads[i]->trees[k];
            if (w->state != YC_WT_DELETED && yb_path_same(w->path, path)) return w->root;
        }
    return 0;
}

const ui_tree *model_tree_at(const ui_thread *t) {
    for (int i = 0; i < t->ntrees; i++) if (t->trees[i].at) return &t->trees[i];
    return NULL;
}

const ui_tree *model_tree_own(const ui_thread *t) {
    static ui_tree own;
    const char *path = t && t->wt_id && t->wt_state == YC_WT_READY ? model_root_path(t->root) : NULL;
    if (!path) return NULL;
    own = (ui_tree){ .id = t->wt_id, .root = t->root, .state = YC_WT_READY, .managed = true, .merging = t->wt_merging,
                     .path = (char *)path, .branch = t->branch ? t->branch : (char *)"", .base = (char *)"" };
    return &own;
}

int model_trees_there(const ui_thread *t) {
    int n = 0;
    for (int i = 0; i < t->ntrees; i++) n += t->trees[i].state != YC_WT_DELETED;
    return n;
}

void ui_tree_read(int64_t id, int prio, ui_tree_now *out) {
    *out = (ui_tree_now){ -1, -1, -1, -1, false };
    const ui_res *r = ui_res_use(ui_rkey(RK_TREE, id), prio);
    if (r->blob && sscanf(r->blob, "%d\t%d\t%d\t%d", &out->files, &out->dirty, &out->ahead, &out->behind) >= 1) out->known = true;
}

/* "t12-34", "wt5": a folder ycode numbered, no name to call it by */
static bool numbered(const char *s) {
    if (s[0] == 'w' && s[1] == 't') s += 2; else if (s[0] == 't') s++; else return false;
    if (!*s) return false;
    for (; *s; s++) if (!(*s >= '0' && *s <= '9') && *s != '-') return false;
    return true;
}

void ui_tree_name(const ui_tree *w, char *out, size_t cap) {
    const char *base = yb_basename(w->path);
    if (numbered(base) && *w->branch) base = !strncmp(w->branch, "ycode/", 6) && w->branch[6] ? w->branch + 6 : w->branch;
    yb_snprintf(out, cap, "%s", base);
}

void ui_tree_names(const ui_thread *t, char *out, size_t cap) {
    int n = 0;
    out[0] = 0;
    for (int i = 0; i < t->ntrees; i++) {
        if (t->trees[i].state == YC_WT_DELETED) continue;
        char name[96];
        ui_tree_name(&t->trees[i], name, sizeof name);
        size_t at = strlen(out);
        if (n == 4 || at + strlen(name) + 8 > cap) { yb_snprintf(out + at, cap - at, "\xe2\x80\xa6"); return; }
        yb_snprintf(out + at, cap - at, "%s%s", n++ ? ", " : "", name);
    }
}

/* ---- what is done with one ---- */

void ui_tree_cmd(const ui_thread *t, int64_t id, int what, bool more) {
    yc_msg *m = yc_msg_new(CMD_WORKTREE);
    m->thread = t ? t->id : 0;
    m->i1 = what;
    m->seq = more;
    m->ver = (uint64_t)id;
    yc_core_send(m);
}

void ui_tree_changes(ui_thread *t, const ui_tree *w) {
    if (w->state != YC_WT_READY) return;
    M.sidebar_view = VIEW_GIT;
    M.sidebar_shown = true;
    ui_load_tree_changes(t, w);
    ui_tab_open_diff(t->id, t->root);
}

void ui_tree_terminal(ui_thread *t, const ui_tree *w) {
    char name[96];
    ui_tree_name(w, name, sizeof name);
    if (w->state == YC_WT_READY) ui_term_open_at(t->root, w->root, name);
}

void ui_tree_menu_items(cui_ctx *ui, ui_thread *t, const ui_tree *w, bool on_card) {
    const bool idle = !ui_thread_busy(t), ready = w->state == YC_WT_READY;
    ui_tree_now now;
    ui_tree_read(w->id, YC_PRIO_VISIBLE, &now);
    if (ready && !on_card) {
        if (kit_menu_item(ui, TR(tree_changes))) ui_tree_changes(t, w);
        if (kit_menu_item(ui, TR(tree_terminal))) ui_tree_terminal(t, w);
        if (kit_menu_item(ui, TR(git_worktree_new_thread))) ui_new_thread_in(t->project, w->path);
        kit_menu_separator(ui);
    }
    if (ready && w->merging) {
        if (kit_menu_item(ui, TR(composer_wt_resolve), .disabled = !idle)) {
            char *say = yb_printf("%s\n\n%s", TR(composer_wt_resolve_prompt), w->path);   /* (it may be working in another folder) */
            ui_cmd(CMD_PROMPT, 0, t->id, say, NULL, 0, 0);
            free(say);
        }
        if (kit_menu_item(ui, TR(composer_wt_abort), .disabled = !idle)) ui_tree_cmd(t, w->id, YC_WT_MERGE_ABORT, false);
    } else if (ready) {
        if (!on_card && kit_menu_item(ui, TR(composer_wt_apply), .disabled = !idle || now.ahead == 0)) ui_tree_cmd(t, w->id, YC_WT_APPLY, false);
        if (now.dirty > 0 && kit_menu_item(ui, TR(composer_wt_apply_all), .disabled = !idle)) ui_tree_cmd(t, w->id, YC_WT_APPLY, true);
        if (kit_menu_item(ui, TR(composer_wt_update), .disabled = !idle || !*w->base)) ui_tree_cmd(t, w->id, YC_WT_UPDATE, false);
    }
    if (ready) kit_menu_separator(ui);
    if (ready && !M.core.remote && kit_menu_item(ui, TR(files_reveal))) ui_cmd(CMD_REVEAL, 0, 0, w->path, NULL, 0, 0);
    if (kit_menu_item(ui, TR(files_copy_path))) cui_set_clipboard_text(ui, w->path);
    if (!ready) return;
    kit_menu_separator(ui);
    if (!w->managed && kit_menu_item(ui, TR(tree_adopt), .shortcut = TR(tree_adopt_note))) ui_tree_cmd(t, w->id, YC_WT_ADOPT, false);
    if (w->managed && kit_menu_item(ui, TR(tree_delete), .danger = true, .disabled = !idle)) {
        char name[96];
        ui_tree_name(w, name, sizeof name);
        ui_tree_ask_delete(w->id, name, w->branch);
    }
}

/* ---- deleted: what goes with it, said first ---- */

bool ui_wt_takes_read(const char *blob, ui_wt_takes *out) {
    memset(out, 0, sizeof *out);
    if (!blob) return false;
    sscanf(blob, "deletable\t%d", &out->deletable);
    const char *c = strstr(blob, "\nchanged\t"), *a = strstr(blob, "\nahead\t"), *g = strstr(blob, "\nignored\t");
    if (c) out->changed = atoi(c + 9);
    if (a) out->ahead = atoi(a + 7);
    if (g) {
        sscanf(g + 9, "%d\t%lld", &out->ignored, &out->bytes);
        out->names = strchr(g + 1, '\n');
        if (out->names) out->names++;
    }
    return true;
}

void ui_wt_takes_list(cui_ctx *ui, const ui_wt_takes *k, const char *branch, bool *with_branch) {
    if (!k->changed && !k->ahead && !k->ignored) return;
    if (!branch) branch = "";
    cui_column(ui, .width = CUI_FILL, .gap = 4, .pad_left = KIT_CHILD_INDENT) {
        char line[240];
        if (k->changed) { TRF(line, sizeof line, threads_delete_changed, TN("n", k->changed)); kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true); }
        if (k->ahead) {
            TRF(line, sizeof line, threads_delete_ahead, TN("n", k->ahead), TS("branch", branch));
            kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            TRF(line, sizeof line, threads_delete_branch, TS("branch", branch), TN("n", k->ahead));   /* the only -D: said plainly */
            kit_checkbox(ui, "del-branch", line, with_branch);
        }
        if (!k->ignored) continue;
        char size[32];
        if (k->bytes >= (1 << 20)) yb_snprintf(size, sizeof size, "%.1f MB", k->bytes / 1048576.0); else yb_snprintf(size, sizeof size, "%lld KB", (k->bytes + 1023) / 1024);
        TRF(line, sizeof line, threads_delete_ignored, TN("n", k->ignored), TS("size", size));
        kit_text(ui, line, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        for (const char *q = k->names; q && *q;) {   /* the first few, as they are */
            const char *nl = strchr(q, '\n');
            size_t n = nl ? (size_t)(nl - q) : strlen(q);
            char name[160];
            yb_snprintf(name, sizeof name, "%.*s", (int)(n < sizeof name - 1 ? n : sizeof name - 1), q);
            kit_text(ui, name, .small = true, .mono = true, .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true);
            q = nl ? nl + 1 : q + n;
        }
    }
}

static struct { bool open, with_branch; int64_t id; char name[96], branch[200]; } DEL;
static int test_answer;   /* self test: 1 deleted, 2 with its branch, 3 not */

void ui_tree_ask_delete(int64_t id, const char *name, const char *branch) {
    DEL.open = true;
    DEL.with_branch = false;
    DEL.id = id;
    yb_snprintf(DEL.name, sizeof DEL.name, "%s", name);
    yb_snprintf(DEL.branch, sizeof DEL.branch, "%s", branch);
}
void ui_tree_test_answer(int what) { test_answer = what; }
bool ui_tree_test_asked(void) { return DEL.open; }

void ui_tree_delete_dialog(cui_ctx *ui) {
    if (!DEL.open) return;
    ui_thread *t = NULL;
    const ui_tree *w = model_tree(DEL.id, &t);
    if (w && w->state != YC_WT_READY) { DEL.open = false; return; }   /* (another window did it) */
    const ui_res *r = ui_res_use((yc_rkey){ RK_WTSUMMARY, DEL.id, YC_TURN_TREE, NULL }, YC_PRIO_VISIBLE);
    ui_wt_takes k;
    bool known = ui_wt_takes_read(r->blob, &k);
    char title[200];
    TRF(title, sizeof title, tree_delete_title, TS("name", DEL.name));
    kit_dialog(ui, title, &DEL.open, .width = 460, .description = TR(tree_delete_desc)) {
        if (!known && r->state != RS_ERROR) kit_skeleton(ui, "tree-del-loading", 3, 18, 0, r->loading_since);
        else if (!known) kit_text(ui, r->error ? r->error : "", .small = true, .tone = KIT_TONE_ERROR, .fill = true);
        else if (!k.deletable) kit_text(ui, TR(threads_delete_wt_shared), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        else ui_wt_takes_list(ui, &k, DEL.branch, &DEL.with_branch);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "tree-del-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true) || test_answer == 3) { DEL.open = false; test_answer = 0; }
            bool can = known && k.deletable;
            if (kit_button(ui, "tree-del-ok", TR(tree_delete_ok), KIT_BUTTON_DANGER, can) || (test_answer && can)) {
                if (test_answer) DEL.with_branch = test_answer == 2;
                test_answer = 0;
                ui_tree_cmd(t, DEL.id, YC_WT_DELETE, DEL.with_branch && k.ahead > 0);
                DEL.open = false;
            }
        }
    }
}
