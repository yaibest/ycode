/* A worktree the agent made, as a card in the conversation (plan 25, docs/design/worktree/agent-made.md AW5): its name and
 * branch, what it began from and how far it went, its changes, a terminal in it, a conversation on it, its work brought
 * back. The same card for one found (an IT_INFO whose input is {"wt": id}) and one made with ycode's tool (ownrow.c).
 * Deleted: a dim line. Then the Git view's menu of the folders a conversation has (its own, the attached ones). */
#include "ui/views/chat_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct { int cards, gone; char last[300]; } T;   /* self test */
void ui_tree_test_cards(int *cards, int *gone) { *cards = T.cards; *gone = T.gone; T.cards = T.gone = 0; }
const char *ui_tree_test_last(void) { return T.last; }
static struct { int64_t id; int what; } test_click;
void ui_tree_test_click(int64_t id, int what) { test_click.id = id; test_click.what = what; }   /* 1 changes, 2 terminal, 3 a thread in it, 4 apply, 5 not made after all */
static int test_menu;
void ui_tree_test_menu(bool open) { test_menu = open ? 1 : 2; }   /* the first card's menu */
static bool tested(int64_t id, int what) {
    if (test_click.id != id || test_click.what != what) return false;
    test_click.id = 0;
    return true;
}

typedef struct { bool dim, at; } mark_paint;
static void paint_mark(cui_ctx *ui, cui_rect r, void *user) {
    const mark_paint *m = user;
    const kit_palette *p = kit_pal();
    kit_icon_worktree(ui, r.x + r.w / 2, r.y + r.h / 2, kit_c(m->dim ? p->text_dim : m->at ? p->accent : p->text_muted));
}

static const ui_tree *tree_of(const ui_thread *t, int64_t id) {
    for (int i = 0; i < t->ntrees; i++) if (t->trees[i].id == id) return &t->trees[i];
    return NULL;
}

/* "ycode/markdown <- master . 12 files . 3 ahead": the numbers join once they are here */
static void about(const ui_tree *w, const ui_tree_now *now, char *out, size_t cap) {
    char files[64] = "", ahead[64] = "", behind[64] = "";
    if (now->files > 0) TRF(files, sizeof files, chat_card_files, TN("n", now->files));
    else if (now->files == 0 && now->ahead <= 0) yb_snprintf(files, sizeof files, "%s", TR(tree_no_changes));
    if (now->ahead > 0) TRF(ahead, sizeof ahead, tree_ahead, TN("n", now->ahead));
    if (now->behind > 0) TRF(behind, sizeof behind, tree_behind, TN("n", now->behind));
    const char *dot = " \xc2\xb7 ";
    yb_snprintf(out, cap, "%s%s%s%s%s%s%s%s%s", w->branch, *w->base ? " \xe2\x86\x90 " : "", w->base, files[0] ? dot : "", files, ahead[0] ? dot : "", ahead,
                behind[0] ? dot : "", behind);
}

void ui_tree_card_draw(cui_ctx *ui, ui_thread *t, const ui_tree *w) {
    char name[96], line[420];
    ui_tree_name(w, name, sizeof name);
    if (w->state == YC_WT_DELETED) {   /* its branch may be there still */
        TRF(line, sizeof line, tree_deleted, TS("name", name), TS("branch", w->branch));
        cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER, .pad_x = 6) {
            mark_paint m = { true, false };
            kit_painted(ui, "mark", CUI_PX(16), CUI_PX(KIT_TREE_ROW), paint_mark, &m, sizeof m);
            kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
        }
        T.gone++;
        yb_snprintf(T.last, sizeof T.last, "%s", line);
        return;
    }
    const bool idle = !ui_thread_busy(t), ready = w->state == YC_WT_READY, making = w->state == YC_WT_PREPARING;
    ui_tree_now now = { .files = -1, .dirty = -1, .ahead = -1, .behind = -1 };
    if (!making) ui_tree_read(w->id, YC_PRIO_VISIBLE, &now);
    if (making) yb_snprintf(line, sizeof line, "%s", TR(tree_making));
    else about(w, &now, line, sizeof line);
    const char *whose = making ? "" : w->at ? TR(tree_at) : w->how == YC_TREE_ENTERED ? "" : w->managed ? TR(tree_by_agent) : TR(tree_found);
    cui_column(ui, .width = CUI_FILL, .radius = 8, .pad_x = 6, .pad_y = 6, .gap = 2, .border = 1, .border_color = kit_c(kit_pal()->border)) {
        cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER, .pad_right = 6) {
            mark_paint m = { false, w->at };
            kit_painted(ui, "mark", CUI_PX(20), CUI_PX(KIT_TREE_ROW), paint_mark, &m, sizeof m);
            cui_box(ui, .id = "name", .width = CUI_FILL, .clip = true) { kit_text(ui, name, .nowrap = true); }
            kit_tooltip_rect(ui, w->path, UI_K_NONE, cui_get_rect(ui, cui_make_id(ui, "name")));
            if (making && w->how == YC_TREE_TOOL && (kit_icon_button(ui, CUI_ICON_X, TR(chat_worktree_cancel)) || tested(w->id, 5))) ui_tree_cmd(t, w->id, YC_WT_CANCEL, false);
            if (*whose) kit_text(ui, whose, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        }
        cui_row(ui, .width = CUI_FILL, .pad_left = 26, .pad_right = 6) { kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true); }
        if (w->state == YC_WT_MISSING) cui_row(ui, .width = CUI_FILL, .pad_left = 26) { kit_text(ui, TR(tree_missing), .small = true, .tone = KIT_TONE_WARNING, .fill = true); }
        if (w->merging) cui_row(ui, .width = CUI_FILL, .pad_left = 26) { kit_text(ui, TR(tree_merging), .small = true, .tone = KIT_TONE_WARNING, .fill = true); }
        if (ready) cui_row(ui, .width = CUI_FILL, .pad_left = 18, .pad_right = 2, .gap = 4, .align = CUI_ALIGN_CENTER, .wrap = true) {
            if (ui_icon_button(ui, "tree-changes", ICON_GIT, KIT_BUTTON_SMALL, TR(tree_changes)) || tested(w->id, 1)) ui_tree_changes(t, w);
            if (ui_icon_button(ui, "tree-term", ICON_TERMINAL, KIT_BUTTON_SMALL, TR(tree_terminal)) || tested(w->id, 2)) ui_tree_terminal(t, w);
            if (ui_icon_button(ui, "tree-thread", ICON_NEW_THREAD, KIT_BUTTON_SMALL, TR(tree_thread)) || tested(w->id, 3)) ui_new_thread_in(t->project, w->path);
            bool dirty_only = now.ahead <= 0 && now.dirty > 0;   /* (nothing committed: its files are what there is) */
            if (idle && !w->merging && (now.ahead > 0 || dirty_only) && (kit_link(ui, "tree-apply", dirty_only ? TR(composer_wt_apply_all) : TR(composer_wt_apply)) || tested(w->id, 4)))
                ui_tree_cmd(t, w->id, YC_WT_APPLY, dirty_only);
            if (test_menu) { if (test_menu == 1) cui_popover_open(ui, "tree-more-menu"); else cui_popover_close(ui, "tree-more-menu"); test_menu = 0; }
            kit_dropdown(ui, "tree-more", .icon = CUI_ICON_ELLIPSIS, .tip = TR(common_more), .width = 260) ui_tree_menu_items(ui, t, w, true);
        }
    }
    T.cards++;
    yb_snprintf(T.last, sizeof T.last, "%s|%s|%s", name, line, whose);
}

bool ui_tree_card(cui_ctx *ui, ui_thread *t, const ui_item *it) {
    long long id;
    if (!it->input || sscanf(it->input, "{\"wt\":%lld}", &id) != 1) return false;
    const ui_tree *w = tree_of(t, id);
    if (w) ui_tree_card_draw(ui, t, w);
    else kit_text(ui, it->text.p ? yc_tr_core_rot(it->text.p) : "", .small = true, .tone = KIT_TONE_DIM, .fill = true);   /* (its place taken by newer ones) */
    return true;
}
