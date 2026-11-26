/* The window, laid out like T3 Code: projects and threads on the left, the
 * conversation in the middle with the composer and terminal under it, and the
 * changes panel on the right. See ui_internal.h for the parts. */
#include "ui/view.h"
#include "os/wake.h"
#include "ui/ui_internal.h"
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

static void shortcuts(cui_ctx *ui) {
    int64_t troot = ui_term_root();
    ui_thread *t = model_thread(M.selected);
    if (troot && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_J)) ui_toggle_terminal(troot);   /* also from inside the terminal */
    if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_P)) ui_palette_open(ui);   /* the command palette */
    else if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_P)) ui_picker_open(ui);   /* also from the editor */
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_COMMA)) ui_settings_open(-1);
    if (cui_shortcut(ui, CUI_MOD_PRIMARY | CUI_MOD_SHIFT, CUI_KEY_F)) { M.sidebar_view = VIEW_SEARCH; M.sidebar_shown = true; ui_search_focus(); }
#ifdef __APPLE__   /* back and forward (session.c), from the editor too: ⌃- types nothing there */
    if (cui_shortcut(ui, CUI_MOD_CTRL | CUI_MOD_SHIFT, CUI_KEY_MINUS)) ui_nav_forward();
    else if (cui_shortcut(ui, CUI_MOD_CTRL, CUI_KEY_MINUS)) ui_nav_back();
#else
    if (cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_LEFT)) ui_nav_back();
    if (cui_shortcut(ui, CUI_MOD_ALT, CUI_KEY_RIGHT)) ui_nav_forward();
#endif
    if (cui_wants_keyboard(ui)) return;
    static const cui_key views[3] = { CUI_KEY_1, CUI_KEY_2, CUI_KEY_3 };
    for (int i = 0; i < 3; i++)
        if (cui_shortcut(ui, CUI_MOD_PRIMARY, views[i])) { if (ui_layout_thread()) ui_panel_show_view(i); else ui_set_view(ui, i); }
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_0)) { if (ui_layout_thread()) M.sidebar_shown = !M.sidebar_shown; else ui_toggle_threads(); }
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_N)) {
        int64_t p = t ? t->project : (M.nprojects ? M.projects[0].id : 0);
        if (p) ui_new_thread(p, false);
    }
    if (t && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_D)) ui_toggle_changes(t);
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_W) && M.active_tab >= 0) ui_tab_close(M.active_tab);
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_BACKSLASH)) ui_split_active();
    if (t && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_E)) { if (M.diff_open && M.panel == PANEL_FILES) M.diff_open = false; else ui_show_files(t->root); }
}

/* Badge = approvals waiting anywhere; bounce when one appears or a turn ends
 * while the window is in the background. */
static void attention(cui_ctx *ui) {
    static int last_pending = -1, last_busy = 0;
    int pending = 0, busy = 0;
    for (int i = 0; i < M.nthreads; i++) {
        ui_thread *t = M.threads[i];
        busy += ui_thread_busy(t);
        pending += t->pending;   /* the core's count: a thread's items may not be here */
    }
    bool away = !cui_window_focused(ui);
    if (pending != last_pending || busy < last_busy)
        yc_attention(pending, away && (pending > last_pending || busy < last_busy));
    last_pending = pending;
    last_busy = busy;
}

static void toasts(cui_ctx *ui) {
    if (!M.toast_text) return;
    kit_toast(ui, yc_tr_core_rot(M.toast_text), M.toast_tone);   /* the core's ids in this language */

    free(M.toast_text);
    M.toast_text = NULL;
}

/* The main card under its top bar: the conversation, and beside it the
 * changes or a file (until they become tabs of their own). */
static void main_content(cui_ctx *ui);

/* ⌘\: the active tab moves into a new pane on the right of its own (when its pane has others) */
void ui_split_active(void) {
    int a = M.active_tab;
    if (a < 0) return;
    int others = 0;
    for (int i = 0; i < M.ntabs; i++) others += i != a && M.tabs[i].pane == M.tabs[a].pane;
    if (!others) return;
    int leaf = ui_pane_split(M.tabs[a].pane, 0, a);
    if (leaf >= 0) ui_tab_activate(a);
}

/* one pane: its own row of tabs unless they are in the top bar, then its tab; the focused
 * pane's as it always was, the others' as they were last drawn */
static void pane_leaf(cui_ctx *ui, int leaf) {
    bool focused = leaf == ui_pane_focused() || ui_panes_count() == 1;
    if (!ui_pane_in_top_row(leaf)) {
        kit_separator(ui);
        char rid[24];
        snprintf(rid, sizeof rid, "pane-tabs-%d", leaf);
        cui_rect last = cui_get_rect(ui, cui_make_id(ui, rid));
        cui_row(ui, .id = rid, .width = CUI_FILL, .height = CUI_PX(UI_TOP_BAR), .align = CUI_ALIGN_CENTER, .pad_left = UI_TAB_INSET, .gap = UI_TAB_GAP, .clip = true) {
            ui_tabs_strip(ui, leaf, last.w > 0 ? last.w - 2 * UI_TAB_INSET : 0);
        }
    }
    int ti = ui_pane_tab(leaf);
    ui_tab *tab = ti >= 0 ? &M.tabs[ti] : NULL;
    ui_editor_use(leaf);
    if (focused) main_content(ui);
    else if (tab && tab->kind == TAB_FILE) ui_editor_view_idle(ui, tab);
    else if (tab && tab->kind == TAB_THREAD) ui_conversation_of(ui, model_thread(tab->thread), false);
    else if (tab && tab->kind == TAB_DRAFT) {
        ui_project *p = model_root_project(tab->root);
        ui_conversation_of(ui, p ? model_draft(p->id, true) : NULL, false);
    }
    else if (tab)
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            kit_text(ui, TR(common_changes), .tone = KIT_TONE_DIM);
        }
    ui_editor_use(ui_pane_focused());
}

/* the panes and their tabs' content: A's main card, C's panel (threadpage.c) */
void ui_main_panes(cui_ctx *ui) { ui_panes_draw(ui, pane_leaf); }

/* the main card under its top bar: the active tab, and quick open over it */
static void main_body(cui_ctx *ui) {
    float vw = cui_viewport_size(ui).x;
    float side = M.sidebar_shown ? (M.sidebar_width > 0 ? M.sidebar_width : UI_PANEL_WIDTH) : 0;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) { ui_panes_draw(ui, pane_leaf); }
        ui_picker(ui, vw - side - UI_MARGIN - UI_GAP / 2);
    }
}

/* ---- the start page: no tab open ----
 * Winc's empty editor (crates/winc-app/src/view/editor/placeholder.rs, draw_welcome, and
 * view.rs, draw_keycap; Apache-2.0): rows of 36 in a column of 280 in the middle, the icon
 * centered 10 in, the label 32 in, muted; the shortcut in a 20 high chip at the right end. */
enum { START_ADD_PROJECT, START_NEW_THREAD, START_GO_TO_FILE, START_FIND, START_SIDEBAR, START_ITEMS };
static const int start_labels[START_ITEMS] = { TR_start_add_project, TR_cmd_new_thread, TR_cmd_go_to_file, TR_cmd_find_in_files, TR_cmd_sidebar };
static const char *const start_keys[START_ITEMS] = { NULL, "\xe2\x8c\x98N", "\xe2\x8c\x98P", "\xe2\x87\xa7\xe2\x8c\x98" "F", NULL };

typedef struct { int item; bool hovered; } start_paint;

static void paint_start_row(cui_ctx *ui, cui_rect row, void *user) {
    const start_paint *s = user;
    const yc_palette *p = ui_pal();
    if (s->hovered) cui_draw_rect(ui, row, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->hover));
    float cx = row.x + 10, cy = ui_icon_center_y(ui, UI_FONT, row.y, row.h);
    cui_color c = ui_c(p->text_muted);
    switch (s->item) {
    case START_ADD_PROJECT: ui_icon_folder(ui, cx - 7.5f, cy - 6, true, c); break;
    case START_NEW_THREAD: ui_icon_sessions(ui, cx, cy, 0.86f, c); break;
    case START_GO_TO_FILE: ui_icon_files(ui, cx, cy, 1, c); break;
    case START_FIND: ui_icon_search(ui, cx, cy, 1, c); break;
    default: ui_icon_sidebar(ui, cx, cy, true, c); break;
    }
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ row.x + 32, ui_text_top(ui, CUI_FONT_BODY, UI_FONT, row.y, row.h) }, c, yc_tr(start_labels[s->item]), -1);

    const char *key = start_keys[s->item];
    if (key) {
        float kw = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, key, -1).width;
        cui_rect chip = { row.x + row.w - kw - 14, roundf(row.y + (row.h - 20) / 2), kw + 14, 20 };
        cui_draw_rect(ui, chip, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->selected_inactive));
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ chip.x + 7, ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL, chip.y, chip.h) }, c, key, -1);
    }
}

static void start_page(cui_ctx *ui) {
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
        cui_column(ui, .width = CUI_PX(280), .gap = 0) {
            for (int i = 0; i < START_ITEMS; i++) {
                ui_thread *t = model_thread(M.selected);
                int64_t project = t ? t->project : (M.nprojects ? M.projects[0].id : 0);
                if (i == START_NEW_THREAD && !project) continue;   /* nothing to start it in yet */
                char id[16];
                snprintf(id, sizeof id, "start-%d", i);
                start_paint sp = { i, ui_hovering(ui, id) };
                if (!ui_painted(ui, id, CUI_FILL, CUI_PX(36), paint_start_row, &sp, sizeof sp).clicked) continue;
                switch (i) {
                case START_ADD_PROJECT: ui_add_project(); break;
                case START_NEW_THREAD: ui_new_thread(project, false); break;
                case START_GO_TO_FILE: ui_picker_open(ui); break;
                case START_FIND: M.sidebar_view = VIEW_SEARCH; M.sidebar_shown = true; ui_search_focus(); break;
                default: M.sidebar_shown = !M.sidebar_shown; break;
                }
            }
        }
    }
}

static void main_content(cui_ctx *ui) {
    float vw = cui_viewport_size(ui).x;
    ui_tab *tab = ui_tab_active();
    if (!M.ntabs) { start_page(ui); return; }
    if (tab && tab->kind == TAB_FILE) { ui_file_view(ui); return; }
    if (tab && tab->kind == TAB_DIFF) { ui_diff_tab(ui); return; }
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH) {
        ui_conversation(ui);
        float side = M.sidebar_shown ? (M.sidebar_width > 0 ? M.sidebar_width : UI_PANEL_WIDTH) : 0;
        if (M.diff_open && M.panel == PANEL_FILES && model_thread(M.selected) && vw - side >= 700) {
            kit_separator(ui);
            float pw = (vw - side) * 0.45f;
            ui_files_panel(ui, pw > 640 ? 640 : pw);
        }
    }
}

void view_frame(cui_ctx *ui) {
    ui_tabs_sync();
    shortcuts(ui);
    if (ui_layout_thread()) ui_window(ui, ui_threadpage_sidebar, ui_threadpage_main);
    else ui_window(ui, ui_sidebar, main_body);
    ui_reveal_frame(ui);
    ui_dialogs(ui);
    ui_settings_window(ui);
    toasts(ui);
    attention(ui);
}
