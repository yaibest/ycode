/* The status bar's branch card, after Winc's branch picker (crates/winc-app/src/view/git/picker.rs,
 * app/git/branch/picker.rs, layout/overlays.rs PickerParts::menu, Apache-2.0): over the branch item,
 * a field that finds a branch (or names a new one), then Pull, Push, Fetch, New branch and New
 * worktree, then the branches by kind: Local (open), Remote and Tags (closed), each with its count.
 * The branch checked out has a tick. A click checks a branch out (a remote one: a local branch
 * that tracks it; a tag: detached); with a name typed that no branch has, Enter makes that branch.
 *
 * The list is the folder's RK_BRANCHES (ui/res.h, gitops.c yc_git_branches): used while the card is
 * open (asked again each time it opens), and in the background for a thread whose branch is not
 * known yet (a project's browse thread). */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "text/fuzzy.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CARD_W 300.0f
#define ROW 24.0f       /* Winc's card: rows 24, flush */
#define GROUPS 3


static cui_rect test_card, test_list;   /* self test: where the card and its list were last frame */

static struct {
    char query[128];
    bool focus;
    bool open_at_press;       /* the card was open when the press on the item began: the click closes, not reopens */
    bool closed[GROUPS];      /* Remote and Tags start closed */
    bool inited;
    bool focused;             /* the field had the keyboard last frame */
} BC;

static const char kinds[GROUPS] = { 'l', 'r', 't' };
#define BRANCH_VIRTUAL_AT 200   /* rows past which the list builds only those in view (and folds without motion) */
#define BRANCH_ROWS_MAX 65536   /* rows of that list; more are left out */
static const int group_names[GROUPS] = { TR_branch_local, TR_branch_remote, TR_branch_tags };

static void defaults(void) { if (!BC.inited) { BC.inited = true; BC.closed[1] = BC.closed[2] = true; } }

/* the groups folded, kept across runs (session.c "folds") */
int ui_branch_folds(bool **out, int cap) {
    defaults();
    int n = 0;
    for (int i = 0; i < GROUPS && n < cap; i++) out[n++] = &BC.closed[i];
    return n;
}

bool ui_branch_card_open(cui_ctx *ui) { return cui_popover_is_open(ui, "branches"); }

static bool matches(const char *name) {
    if (!BC.query[0]) return true;
    char needle[128];
    size_t nq = yc_fuzzy_normalize(BC.query, needle, sizeof needle);
    return !nq || yc_fuzzy_score(needle, nq, name, NULL) >= 0;
}

/* an action row: its icon, its name (Winc's picker actions) */
enum { ACT_PULL, ACT_PUSH, ACT_FETCH, ACT_NEW_BRANCH, ACT_NEW_WORKTREE, ACT_CREATE, ACT_HISTORY };
typedef struct { int act; char label[160]; bool hovered; } action_paint;

static void paint_action(cui_ctx *ui, cui_rect r, void *user) {
    const action_paint *a = user;
    const kit_palette *p = kit_pal();
    if (a->hovered) cui_draw_rect(ui, (cui_rect){ r.x, r.y + 1, r.w, r.h - 2 }, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
    float cx = r.x + 14, cy = r.y + r.h / 2;
    cui_color c = kit_c(p->text_muted);
    switch (a->act) {
    case ACT_PULL: {   /* an arrow to the bottom left */
        kit_stroke s[3] = { { KIT_STROKE_LINE, { cx + 4, cy - 4, cx - 4, cy + 4, 0 } }, { KIT_STROKE_LINE, { cx - 4, cy + 4, cx - 4, cy - 1, 0 } },
                           { KIT_STROKE_LINE, { cx - 4, cy + 4, cx + 1, cy + 4, 0 } } };
        kit_stroke_draw(ui, s, 3, KIT_STROKE_W, c);
        break;
    }
    case ACT_PUSH: {   /* an arrow to the top right */
        kit_stroke s[3] = { { KIT_STROKE_LINE, { cx - 4, cy + 4, cx + 4, cy - 4, 0 } }, { KIT_STROKE_LINE, { cx + 4, cy - 4, cx - 1, cy - 4, 0 } },
                           { KIT_STROKE_LINE, { cx + 4, cy - 4, cx + 4, cy + 1, 0 } } };
        kit_stroke_draw(ui, s, 3, KIT_STROKE_W, c);
        break;
    }
    case ACT_FETCH: kit_icon_refresh(ui, cx, cy, 0, c); break;
    case ACT_NEW_BRANCH: case ACT_CREATE: kit_icon_plus(ui, cx, cy, 9, c); break;
    case ACT_NEW_WORKTREE: kit_icon_git(ui, cx, cy, 0.8f, c); break;
    case ACT_HISTORY: {   /* a clock */
        kit_stroke s[3] = { { KIT_STROKE_CIRCLE, { cx, cy, 5.5f, 0, 0 } }, { KIT_STROKE_LINE, { cx, cy - 3, cx, cy, 0 } }, { KIT_STROKE_LINE, { cx, cy, cx + 2.5f, cy + 1.5f, 0 } } };
        kit_stroke_draw(ui, s, 3, KIT_STROKE_W, c);
        break;
    }
    }
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ r.x + 30, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text), a->label, -1);
}

static bool action(cui_ctx *ui, const char *id, int act, const char *label) {
    action_paint a;
    memset(&a, 0, sizeof a);
    a.act = act;
    yc_snprintf(a.label, sizeof a.label, "%s", label);
    a.hovered = kit_hovering(ui, id);
    if (a.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    return kit_painted(ui, id, CUI_FILL, CUI_PX(ROW), paint_action, &a, sizeof a).clicked;
}

/* a branch: a tick on the one checked out, its name */
typedef struct { char name[200]; bool current, hovered; } branch_paint;

static void paint_branch(cui_ctx *ui, cui_rect r, void *user) {
    const branch_paint *b = user;
    const kit_palette *p = kit_pal();
    /* a row of its group: its band where the group header's is, its tick and name a level in */
    kit_row_band(ui, r, b->current, false, b->hovered);
    float cy = r.y + r.h / 2, in = KIT_CHILD_INDENT;
    if (b->current) kit_icon_check(ui, r.x + 24 + in, cy, 10, kit_c(p->text));
    char shown[200];
    float nx = r.x + 38 + in;
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, b->name, r.x + r.w - 16 - nx, true, shown, sizeof shown);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ nx, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text), shown, -1);
}

static void close_card(cui_ctx *ui) { cui_popover_close(ui, "branches"); }

static void switch_to(cui_ctx *ui, int64_t root, const struct ui_branch *b) {
    int how = b->kind == 'r' ? YC_SWITCH_TRACK : b->kind == 't' ? YC_SWITCH_DETACH : YC_SWITCH_PLAIN;
    if (!b->current) { M.git_busy = true; ui_cmd(CMD_GIT_SWITCH, 0, root, b->name, NULL, how, 0); }
    close_card(ui);
}

/* the card's field: a magnifier, the text; a one-pixel border inside its box, in the accent while
 * it has the keyboard (drawn as a border, not a filled box under another, so its corners are clean) */
typedef struct { bool focused; } field_paint;
static void paint_field(cui_ctx *ui, cui_rect r, void *user) {
    const field_paint *f = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect_border(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->editor_bg), f->focused ? kit_c(p->accent) : kit_over(p->editor_bg, p->border), 1);
    float cx = r.x + 14, cy = r.y + r.h / 2;
    kit_stroke s[2] = { { KIT_STROKE_CIRCLE, { cx - 1.5f, cy - 1.5f, 4.75f, 0, 0 } }, { KIT_STROKE_LINE, { cx + 2.6f, cy + 2.6f, cx + 6, cy + 6, 0 } } };
    kit_stroke_draw(ui, s, 2, 1.5f, kit_c(p->text_dim));
}

void ui_branch_card(cui_ctx *ui, int64_t root, cui_rect anchor, bool clicked) {
    if (!root) return;
    defaults();
    yc_rkey key = ui_rkey(RK_BRANCHES, root);
    if (!model_root_branch(root)) ui_res_use(key, YC_PRIO_BACKGROUND);   /* a folder no thread is on: its branch from the list (model.c) */
    cui_vec2 m = cui_mouse_pos(ui);
    bool on_item = anchor.w > 0 && m.x >= anchor.x && m.x < anchor.x + anchor.w && m.y >= anchor.y && m.y < anchor.y + anchor.h;
    if (cui_mouse_clicked(ui, CUI_MOUSE_LEFT) && on_item) BC.open_at_press = ui_branch_card_open(ui);
    if (clicked && !BC.open_at_press) {
        cui_popover_open(ui, "branches");
        BC.query[0] = 0;
        BC.focus = true;
        ui_res_refresh(key);   /* the branches may have changed since it was open last */
    }
    cui_rect card_rect = cui_get_rect(ui, cui_make_id(ui, "branches"));
    if (!kit_popover_begin_ex(ui, "branches", &(kit_popover_opts){ .placement = CUI_PLACE_TOP_END, .width = CARD_W, .anchor = anchor, .max_height = 640 })) return;
    test_card = card_rect;
    test_list = cui_get_rect(ui, cui_make_id(ui, "branch-list"));
    const ui_res *res = ui_res_use(key, YC_PRIO_VISIBLE);
    const ui_branches *list = res->data;
    const struct ui_branch *branches = list ? list->b : NULL;
    int nbranches = list ? list->n : 0;
    int r = 0;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(26)) {
        field_paint fp = { BC.focused };
        cui_canvas(ui, "branch-field", CUI_FILL, CUI_FILL, paint_field, &fp, sizeof fp);
        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_left = 28, .pad_right = 8) {
            r = kit_input(ui, "branch-query", BC.query, sizeof BC.query, .placeholder = TR(branch_search), .autofocus = BC.focus, .height = 22);
        }
    }
    BC.focus = false;
    if (r & CUI_FOCUSED) BC.focused = true;
    if (r & CUI_BLURRED) BC.focused = false;
    cui_gap(ui, 6);
    bool exact = false;
    for (int i = 0; i < nbranches; i++) if (!strcmp(branches[i].name, BC.query)) exact = true;
    bool can_make = BC.query[0] && !exact && !strchr(BC.query, ' ');
    if (can_make) {
        char label[160];
        TRF(label, sizeof label, branch_make, TS("name", BC.query));
        if (action(ui, "make", ACT_CREATE, label) || (r & CUI_SUBMITTED)) {
            M.git_busy = true;
            ui_cmd(CMD_GIT_SWITCH, 0, root, BC.query, NULL, YC_SWITCH_CREATE, 0);
            close_card(ui);
        }
    } else if (!BC.query[0]) {
        if (action(ui, "pull", ACT_PULL, TR(branch_pull))) { M.git_busy = M.git_net = true; ui_cmd(CMD_GIT_PULL, 0, root, NULL, NULL, 0, 0); close_card(ui); }
        if (action(ui, "push", ACT_PUSH, TR(branch_push))) { M.git_busy = M.git_net = true; ui_cmd(CMD_GIT_PUSH, 0, root, NULL, NULL, 0, 0); close_card(ui); }
        if (action(ui, "fetch", ACT_FETCH, TR(branch_fetch))) { M.git_busy = M.git_net = true; ui_cmd(CMD_GIT_FETCH, 0, root, NULL, NULL, 0, 0); close_card(ui); }
        if (action(ui, "new-branch", ACT_NEW_BRANCH, TR(branch_new))) { BC.focus = true; }
        if (action(ui, "new-worktree", ACT_NEW_WORKTREE, TR(branch_new_worktree))
) { ui_project *pr = model_root_project(root); if (pr) ui_new_thread(pr->id, true); close_card(ui); }
        if (action(ui, "history", ACT_HISTORY, TR(branch_history))) { ui_history_open(root); close_card(ui); }   /* F7 */
    }
    kit_separator(ui);
    if (res->state == RS_LOADING && !list)   /* placeholder rows until the branches come, from 150 ms on */
        kit_skeleton(ui, "branch-loading", 3, ROW, 30, KIT_AT_ONCE(res->loading_since));   /* the list is empty: at once */
    int first_match = -1, rows = 0;   /* the list as high as its rows, at most 480 */
    for (int g = 0; g < GROUPS; g++) {
        int count = 0;
        for (int i = 0; i < nbranches; i++) count += branches[i].kind == kinds[g] && matches(branches[i].name);
        if (!count && BC.query[0]) continue;
        rows += 1 + (!BC.closed[g] || BC.query[0] ? count : 0) + (g > 0);   /* and the line before it */
    }
    float list_h = (float)rows * ROW > 480 ? 480 : (float)rows * ROW;   /* it grows with the groups opened, the card with it */
    /* as high as its rows, at most 480, and less when the window has no room for the card: it shrinks
     * first (the card's height is the room on its side) */
    if (rows > BRANCH_VIRTUAL_AT) {
        /* many (a large repository): one list of rows, the groups' titles and their branches, only those in view built
         * (cui_virtual_list); the groups fold at once, without the motion of the short list below */
        static struct { short g; int i; } items[BRANCH_ROWS_MAX];   /* i -1: group g's title */
        int ni = 0;
        for (int g = 0; g < GROUPS && ni < BRANCH_ROWS_MAX; g++) {
            int count = 0;
            for (int i = 0; i < nbranches; i++) count += branches[i].kind == kinds[g] && matches(branches[i].name);
            if (!count && BC.query[0]) continue;
            items[ni].g = (short)g; items[ni++].i = -1;
            if (BC.closed[g] && !BC.query[0]) continue;
            for (int i = 0; i < nbranches && ni < BRANCH_ROWS_MAX; i++)
                if (branches[i].kind == kinds[g] && matches(branches[i].name)) {
                    if (first_match < 0) first_match = i;
                    items[ni].g = (short)g; items[ni++].i = i;
                }
        }
        int first = 0, last = 0;
        cui_virtual_list(ui, "branch-list", ni, ROW, CUI_PX(list_h), &first, &last) {
            for (int k = first; k < last; k++) {
                int g = items[k].g, i = items[k].i;
                if (i < 0) {
                    int count = 0;
                    for (int q = 0; q < nbranches; q++) count += branches[q].kind == kinds[g] && matches(branches[q].name);
                    char gid[16], n[16];
                    yc_snprintf(gid, sizeof gid, "bgrp-%d", g);
                    yc_snprintf(n, sizeof n, "%d", count);
                    bool open = !BC.closed[g] || BC.query[0];
                    float fold;
                    if (kit_group(ui, gid, open, &fold, .title = yc_tr(group_names[g]), .count = n, .box = KIT_NO_BOX, .chevron_x = 14, .count_pill = true,
                                  .muted_title = true, .height = ROW) == KIT_HIT_ROW)
                        BC.closed[g] = !BC.closed[g];
                    continue;
                }
                const struct ui_branch *b = &branches[i];
                branch_paint bp;
                memset(&bp, 0, sizeof bp);
                yc_snprintf(bp.name, sizeof bp.name, "%s", b->name);
                bp.current = b->current;
                char id[24];
                yc_snprintf(id, sizeof id, "br-%d", i);
                bp.hovered = kit_hovering(ui, id);
                if (bp.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                if (kit_painted(ui, id, CUI_FILL, CUI_PX(ROW), paint_branch, &bp, sizeof bp).clicked) switch_to(ui, root, b);
            }
        }
    } else {
    cui_column(ui, .width = CUI_FILL, .height = CUI_FIT, .max_height = list_h) {
    cui_scroll(ui, .id = "branch-list", .width = CUI_FILL, .height = CUI_FILL) {
        for (int g = 0; g < GROUPS; g++) {
            int count = 0;
            for (int i = 0; i < nbranches; i++) count += branches[i].kind == kinds[g] && matches(branches[i].name);
            if (!count && BC.query[0]) continue;
            if (g > 0) kit_separator(ui);   /* a line between the groups (Winc's card) */
            bool open = !BC.closed[g] || BC.query[0];
            char gid[16], n[16];
            yc_snprintf(gid, sizeof gid, "bgrp-%d", g);
            yc_snprintf(n, sizeof n, "%d", count);
            float fold;
            if (kit_group(ui, gid, open, &fold, .title = yc_tr(group_names[g]), .count = n, .box = KIT_NO_BOX, .chevron_x = 14, .count_pill = true,
                          .muted_title = true, .height = ROW) == KIT_HIT_ROW)
                BC.closed[g] = !BC.closed[g];
            if (!kit_fold_begin(ui, fold, open, (float)count * ROW)) continue;
            for (int i = 0; i < nbranches; i++) {
                const struct ui_branch *b = &branches[i];
                if (b->kind != kinds[g] || !matches(b->name)) continue;
                if (first_match < 0) first_match = i;
                branch_paint bp;
                memset(&bp, 0, sizeof bp);
                yc_snprintf(bp.name, sizeof bp.name, "%s", b->name);
                bp.current = b->current;
                char id[24];
                yc_snprintf(id, sizeof id, "br-%d", i);
                bp.hovered = kit_hovering(ui, id);
                if (bp.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                if (kit_painted(ui, id, CUI_FILL, CUI_PX(ROW), paint_branch, &bp, sizeof bp).clicked) switch_to(ui, root, b);
            }
            kit_fold_end(ui);
        }
    }
    }
    }
    if ((r & CUI_SUBMITTED) && !can_make && first_match >= 0) switch_to(ui, root, &branches[first_match]);   /* Enter: the first one found */
    kit_popover_end(ui);
}

/* self test: open the card as a click on the item would */
void ui_branch_test_open(cui_ctx *ui) { cui_popover_open(ui, "branches"); BC.query[0] = 0; BC.focus = true; BC.open_at_press = false; }

/* self test: the card and its list as laid out last frame */
void ui_branch_test_rects(cui_rect *card, cui_rect *list) { *card = test_card; *list = test_list; }
void ui_branch_test_open_groups(void) { for (int g = 0; g < GROUPS; g++) BC.closed[g] = false; }

/* self test: the branches listed for t's folder, -1 while they are on their way */
int ui_branch_test_listed(int64_t root) {
    const ui_res *r = root ? ui_res_peek(ui_rkey(RK_BRANCHES, root)) : NULL;
    if (!r || r->state == RS_LOADING || r->refreshing || !r->data) return -1;
    return ((const ui_branches *)r->data)->n;
}
