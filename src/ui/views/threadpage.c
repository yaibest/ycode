/* The thread page (C, PREF_LAYOUT; research/ycode-界面形态.html 4.2), after Codex's desktop app: the
 * thread list at the left (threadlist.c), the selected thread's conversation in the middle, and
 * beside it a panel opened on demand. The panel belongs to the thread's root as its tabs do: in the
 * same folder another thread changes only the page; another folder's thread brings that folder's
 * tabs and panel (session.c keeps them, open or closed). The panel shows the root's file and diff
 * tabs (the threads are pages here, not tabs), or the root's terminals (M.panel_term: termpanel.c,
 * the panel A has under its content; unless PREF_TERM_PLACE puts them at the bottom), or, with
 * nothing to show, the launcher. One of the sidebar's views (files, search, Git: M.panel_view with
 * M.sidebar_view) opens as a narrow drawer at the panel's left, beside what it shows, as Codex's file
 * list does. The panel and the drawer open and close over 160 ms, as the sidebar does. Maximized the
 * panel takes the page's place; in a main card narrower than PAGE_NARROW it covers the page. */
#include "ui/ui_internal.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PAGE_DEFAULT 560.0f   /* the page's width beside the open panel until dragged */
#define PAGE_MIN 440.0f      /* the page's content needs about this much (the composer's row of pickers) */
#define PANEL_MIN 360.0f
#define PAGE_NARROW 900.0f    /* narrower: the open panel covers the page */
#define DRAWER_DEFAULT 260.0f /* the drawer's width until dragged */
#define DRAWER_MIN 200.0f
#define CONTENT_MIN 240.0f    /* what the drawer leaves of the panel */

bool ui_term_in_panel(void) { return ui_lay()->term_in_panel && ui_pref(PREF_TERM_PLACE) == 0; }

/* ---- the panel's state ---- */

static bool page_tab(const ui_tab *a) { return a && (a->kind == TAB_THREAD || a->kind == TAB_DRAFT); }   /* C shows it as the page */

static int panel_tab(void) {   /* the tab the panel shows: the active one unless it is a thread's or a draft's */
    ui_tab *a = ui_tab_active();
    return a && !page_tab(a) ? M.active_tab : -1;
}

void ui_panel_toggle(void) {
    M.panel_open = !M.panel_open;
    if (!M.panel_open) M.panel_max = false;
}

void ui_panel_show_view(int view) {   /* the drawer, beside whatever the panel shows */
    M.sidebar_view = view;
    M.panel_open = M.panel_view = true;
}

void ui_panel_show_changes(ui_thread *t, int turn) {
    if (!t) return;
    ui_load_changes(t, turn);
    ui_tab_open_diff(t->id, t->root);
    M.panel_open = true;
    M.panel_term = false;
}

/* what else opened something in the panel: a file tab (the tree, quick open, a link), a sidebar
 * view (⇧⌘F, the changes): the panel opens to show it */
static void follow(void) {
    static int last_view = -1;
    static const ui_tab *last_tab;
    static char *last_path;
    static int64_t last_root;
    ui_tab *a = ui_tab_active();
    bool tab_moved = a && a->kind != TAB_THREAD && (a != last_tab || (a->path && (!last_path || strcmp(a->path, last_path))));
    bool same_root = last_root == ui_session_root();   /* another root's tabs came with its own panel, open or not */
    last_root = ui_session_root();
    if (!same_root) {}
    else if (last_view >= 0 && M.sidebar_view != last_view) M.panel_open = M.panel_view = true;
    else if (tab_moved) { M.panel_open = true; M.panel_term = false; }
    last_view = M.sidebar_view;
    last_tab = a && a->kind != TAB_THREAD ? a : NULL;
    yc_replace(&last_path, last_tab ? last_tab->path : NULL);
}

/* ---- the sidebar: the threads ---- */

#define BOTS_ROWS_C 6   /* the bots above the threads: at most this many rows, then they scroll */

void ui_threadpage_sidebar(cui_ctx *ui) {
    /* the bots first, a section of their own above the threads (docs/design/bot/page.md: apart from the threads) */
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_SIDEBAR_HEADER), .align = CUI_ALIGN_CENTER, .pad_left = 18, .pad_right = 8, .gap = UI_BUTTON_GAP) {
        kit_text(ui, TR(threads_bots), .medium = true, .fill = true, .nowrap = true);
        if (ui_icon_button(ui, "new-bot", ICON_PLUS, UI_BUTTON_SMALL, TR(bot_new_title))) ui_bots_new();
    }
    ui_bots_list(ui, ui_bots_height(BOTS_ROWS_C));
    cui_gap(ui, 6);
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_SIDEBAR_HEADER), .align = CUI_ALIGN_CENTER, .pad_left = 18, .pad_right = 8, .gap = UI_BUTTON_GAP) {
        kit_text(ui, TR(threads_title), .medium = true, .fill = true, .nowrap = true);
        if (ui_icon_button(ui, "add-project", ICON_ADD_FOLDER, UI_BUTTON_SMALL, TR(sidebar_add_project))) ui_add_project();
        ui_thread *t = model_thread(M.selected);
        int64_t pr = t ? t->project : M.current_project ? M.current_project : M.nprojects ? M.projects[0].id : 0;
        if (pr && ui_icon_button(ui, "new-thread", ICON_NEW_THREAD, UI_BUTTON_SMALL, ui_tip(TR(cmd_new_thread), UI_K_NEW_THREAD))) ui_new_thread(pr, false);
    }
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) { ui_thread_list(ui); }
}

/* ---- the launcher: the panel with nothing in it (research 4.2, the start page's rows) ---- */

typedef struct { int icon; bool hovered; char label[64]; } tile_paint;

static void paint_tile(cui_ctx *ui, cui_rect r, void *user) {
    const tile_paint *t = user;
    const yc_palette *p = ui_pal();
    cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_POPUP), ui_c(t->hovered ? p->hover : p->group_bg));
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2 - 9;
    cui_color c = ui_c(t->hovered ? p->text : p->text_muted);
    switch (t->icon) {
    case ICON_FILES: ui_icon_files(ui, cx, cy, 1, c); break;
    case ICON_SEARCH: ui_icon_search(ui, cx, cy, 1, c); break;
    case ICON_GIT: ui_icon_git(ui, cx, cy, 1, c); break;
    default: ui_icon_terminal(ui, cx, cy, c); break;
    }
    float w = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, t->label, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ cx - w / 2, cy + 14 }, c, t->label, -1);
}

typedef struct { bool hovered; char text[160]; } field_paint;

static void paint_field(cui_ctx *ui, cui_rect r, void *user) {
    const field_paint *f = user;
    const yc_palette *p = ui_pal();
    cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_ROW), ui_c(f->hovered ? p->hover : p->group_bg));
    ui_icon_search(ui, r.x + 16, r.y + r.h / 2, 0.86f, ui_c(p->text_dim));
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ r.x + 32, ui_text_top(ui, CUI_FONT_BODY, UI_FONT, r.y, r.h) }, ui_c(p->text_dim), f->text, -1);
}

static bool launched;   /* self test: the launcher was built last frame */

static void launcher(cui_ctx *ui) {
    ui_thread *t = model_thread(M.selected);
    launched = true;
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER, .gap = 18, .pad = 24) {
        cui_column(ui, .width = CUI_FILL, .max_width = 420, .gap = 18) {
            field_paint fp = { ui_hovering(ui, "launch-find"), "" };
            TRF(fp.text, sizeof fp.text, panel_find, TS("keys", ui_keys(UI_K_GO_TO_FILE)));
            if (ui_painted(ui, "launch-find", CUI_FILL, CUI_PX(34), paint_field, &fp, sizeof fp).clicked) ui_picker_open(ui);
            kit_text(ui, TR(panel_open_label), .small = true, .tone = KIT_TONE_DIM);
            static const struct { int icon, label; } tiles[4] = {
                { ICON_FILES, TR_view_files }, { ICON_SEARCH, TR_view_search }, { ICON_GIT, TR_common_changes }, { ICON_TERMINAL, TR_chat_terminal } };
            cui_row(ui, .width = CUI_FILL, .gap = 10) {
                for (int i = 0; i < 4; i++) {
                    char id[16];
                    yc_snprintf(id, sizeof id, "tile-%d", i);
                    tile_paint tp = { tiles[i].icon, ui_hovering(ui, id), "" };
                    yc_snprintf(tp.label, sizeof tp.label, "%s", yc_tr(tiles[i].label));
                    if (!ui_painted(ui, id, CUI_FILL, CUI_PX(72), paint_tile, &tp, sizeof tp).clicked) continue;
                    if (i == 0) ui_panel_show_view(VIEW_FILES);
                    else if (i == 1) { ui_panel_show_view(VIEW_SEARCH); ui_search_focus(); }
                    else if (i == 2) { if (t) ui_panel_show_changes(t, 0); else ui_panel_show_view(VIEW_GIT); }
                    else if (t) { ui_term_show(true); ui_term_panel_focus(t->root); }
                }
            }
        }
    }
}

/* ---- the panel ---- */

/* The panel's bar (research/ycode-root与会话草稿设计.html 4): each way in once. The drawer's switch (its
 * views are chosen in the drawer), the root's tabs and the terminals' (a tab like the others when they
 * are the panel's), then new tab, maximize and close. */
static cui_rect test_close, test_card;   /* self test: the close button and the card, as last laid out */
void ui_threadpage_test_fit(cui_rect *close, cui_rect *card) { *close = test_close; *card = test_card; }
static cui_rect test_page;   /* self test: the page beside the panel, as last laid out */
cui_rect ui_threadpage_test_page(void) { return test_page; }

#define PANEL_BAR_RIGHT 12   /* the bar's right padding: close clear of the window's rounded corner */

static void panel_bar(cui_ctx *ui, float w) {
    /* what is really there, as last laid out: the bar's width (the panel may be narrower than w: revealed as it
     * grows, the card narrower than estimated) and the right end's (the preview buttons fade in at their own size) */
    cui_rect bar_was = cui_get_rect(ui, cui_make_id(ui, "panel-bar")), right_was = cui_get_rect(ui, cui_make_id(ui, "panel-bar-end"));
    if (bar_was.w > 0 && bar_was.w < w) w = bar_was.w;
    cui_row(ui, .id = "panel-bar", .width = CUI_FILL, .height = CUI_PX(UI_TOP_BAR), .align = CUI_ALIGN_CENTER, .pad_left = UI_TAB_INSET, .pad_right = PANEL_BAR_RIGHT, .gap = UI_TAB_GAP) {
        if (ui_icon_toggle(ui, "pv-drawer", ICON_FILES, UI_BUTTON, ui_tip(TR(panel_drawer), UI_K_VIEW_FILES), M.panel_view)) {
            if (M.panel_view) M.panel_view = false;
            else ui_panel_show_view(M.sidebar_view);
        }
        cui_box(ui, .width = CUI_PX(1), .height = CUI_PX(16), .bg = ui_c(ui_pal()->separator)) {}
        int leaves[YC_PANES];
        float shares[YC_PANES];
        int n = ui_panes_top_row(leaves, shares);
        bool term = ui_term_in_panel() && M.panel_term_tab;
        ui_tab *at = ui_tab_active();
        bool modes = !M.panel_term && at && at->kind == TAB_FILE && ui_file_previews(at->path);
        /* what the tabs have: the bar less its padding and every other part in it, each with its gap
         * (the drawer's switch and the line, ＋ after the tabs, the modes, maximize and close) */
        /* the tabs' box is exactly what the buttons leave (a FILL box grows to its content: a tab wider than the
         * room pushed maximize and close out of a narrow panel); inside it the tabs clip */
        float end = (modes ? 3 * (UI_BUTTON + UI_TAB_GAP) : 0) + 2 * (UI_BUTTON + UI_TAB_GAP) - UI_TAB_GAP;   /* modes, maximize, close */
        if (right_was.w > end) end = right_was.w;
        float box = w - UI_TAB_INSET - PANEL_BAR_RIGHT - (UI_BUTTON + UI_TAB_GAP) - (1 + UI_TAB_GAP) - end - UI_TAB_GAP;
        if (box < 0) box = 0;
        float room = box - (UI_BUTTON + UI_TAB_GAP) - (term ? ui_tabs_pseudo_width(ui, TR(chat_terminal)) + UI_TAB_GAP : 0) - 8;
        if (room < 1) room = 1;   /* 0 would mean "no limit" to the strip */
        cui_box(ui, .dir = CUI_ROW, .width = CUI_PX(box), .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = UI_TAB_GAP, .clip = true) {
            if (term) {   /* the root's terminals: shown, or switched to; closed: hidden, the shells go on */
                int hit = ui_tabs_pseudo(ui, "pv-term", TR(chat_terminal), M.panel_term);
                if (hit == 2) ui_term_show(false);
                else if (hit == 1 && !M.panel_term) { M.panel_term = true; ui_term_panel_focus(ui_term_root()); }
            }
            for (int k = 0; k < n; k++) ui_tabs_strip(ui, leaves[k], room * shares[k]);
            /* right after the tabs, as A's top bar has it */
            if (ui_icon_button(ui, "panel-new", ICON_PLUS, UI_BUTTON, TR(panel_new_tab))) { M.panel_term = false; M.active_tab = -1; }
            ui_drag_area(ui, "drag-panel", CUI_FILL);   /* the rest: moves the window */
        }
        cui_row(ui, .id = "panel-bar-end", .gap = UI_TAB_GAP, .align = CUI_ALIGN_CENTER) {   /* measured: the tabs get the rest */
            if (!M.panel_term) ui_preview_modes(ui);   /* a Markdown file's source / split / preview */
            if (ui_icon_button(ui, "panel-max", M.panel_max ? ICON_RESTORE : ICON_MAXIMIZE, UI_BUTTON, M.panel_max ? TR(term_restore) : TR(term_maximize)))
                M.panel_max = !M.panel_max;
            if (ui_icon_button(ui, "panel-close", ICON_CLOSE, UI_BUTTON, TR(panel_close))) { M.panel_open = false; M.panel_max = false; }
            test_close = cui_last_rect(ui);
        }
    }
}

static void panel_content(cui_ctx *ui, float height) {
    ui_thread *t = model_thread(M.selected);
    if (M.panel_term && t && ui_term_in_panel()) {   /* the same terminals A shows under its content, never taller than the body */
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(height), .clip = true) { ui_term_panel(ui, ui_term_root(), height); }
        return;
    }
    if (page_tab(ui_tab_active())) {   /* a thread's or a draft's tab active (from A, a session restored): the pane's file instead */
        int k = ui_pane_tab(ui_pane_focused());
        M.active_tab = k;
        if (k >= 0) ui_pane_show(k);
    }
    if (panel_tab() < 0) { launcher(ui); return; }
    ui_main_panes(ui);
}

static struct { bool held; float x0, w0; } SPLIT, DSPLIT;
static void paint_split(cui_ctx *ui, cui_rect r, void *user);

/* the drawer's edge: dragged, its width */
static void drawer_split(cui_ctx *ui, float dw, float pw) {
    bool lit = ui_hovering(ui, "drawer-split") || DSPLIT.held;
    cui_canvas_result r = ui_painted(ui, "drawer-split", CUI_PX(5), CUI_FILL, paint_split, &lit, sizeof lit);
    cui_vec2 m = cui_mouse_pos(ui);
    if (r.pressed && !DSPLIT.held) { DSPLIT.held = true; DSPLIT.x0 = m.x; DSPLIT.w0 = dw; }
    if (DSPLIT.held) {
        if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) DSPLIT.held = false;
        else {
            float w = DSPLIT.w0 + m.x - DSPLIT.x0, most = pw - CONTENT_MIN;
            M.drawer_width = w > most ? most : w < DRAWER_MIN ? DRAWER_MIN : w;
        }
    }
    if (lit) cui_set_cursor(ui, CUI_CURSOR_RESIZE_EW);
}

static bool drawer_drawn, drawer_settled;   /* self test: drawn, and fully open */
bool ui_threadpage_test_drawer_open(void) { return drawer_settled; }

static void panel_body(cui_ctx *ui, float pw, float height) {
    float dw = M.drawer_width > 0 ? M.drawer_width : DRAWER_DEFAULT;
    if (dw > pw - CONTENT_MIN) dw = pw - CONTENT_MIN;
    if (dw < DRAWER_MIN) dw = DRAWER_MIN;
    float k = kit_fold_progress(ui, "c-drawer", M.panel_view);
    drawer_drawn = k > 0.002f;
    drawer_settled = k >= 0.998f;
    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH) {
        if (drawer_drawn) {   /* laid out at its width, shown as it grows (the sidebar's way) */
            float shown = roundf((dw + 5) * k);   /* its own: the panel's content (an editor's, a terminal's least width) does not squeeze it */
            cui_column(ui, .id = "drawer", .width = CUI_PX(shown), .min_width = shown, .height = CUI_FILL, .clip = true) {
                cui_row(ui, .width = CUI_PX(dw + 5), .height = CUI_FILL, .align = CUI_ALIGN_STRETCH) {
                    cui_column(ui, .width = CUI_PX(dw), .height = CUI_FILL) {
                        /* its views, switched here (not on the panel's bar), with A's sidebar's own switch */
                        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_TOP_BAR), .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_END, .pad_right = 8) {
                            ui_view_switch(ui);   /* at the right, as in A's sidebar top bar */
                        }
                        switch (M.sidebar_view) {
                        case VIEW_SEARCH: ui_search_view(ui); break;
                        case VIEW_GIT: ui_git_view(ui); break;
                        default: ui_files_tree(ui); break;
                        }
                    }
                    drawer_split(ui, dw, pw);
                }
            }
        }
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .clip = true) { panel_content(ui, height); }
    }
}

/* the line between the page and the panel, 1 px in the separator's color; the accent, 2 px, while
 * it is hovered or dragged (the sidebar's split) */
static void paint_split(cui_ctx *ui, cui_rect r, void *user) {
    bool lit = *(const bool *)user;
    const yc_palette *p = ui_pal();
    float w = lit ? 2 : 1;
    cui_draw_rect(ui, (cui_rect){ roundf(r.x + r.w / 2 - w / 2), r.y, w, r.h }, CUI_CORNERS(0), ui_c(lit ? p->accent : p->separator));
}

static void page_split(cui_ctx *ui, float page_w, float card_w) {
    bool lit = ui_hovering(ui, "page-split") || SPLIT.held;
    cui_canvas_result r = ui_painted(ui, "page-split", CUI_PX(5), CUI_FILL, paint_split, &lit, sizeof lit);
    cui_vec2 m = cui_mouse_pos(ui);
    if (r.pressed && !SPLIT.held) { SPLIT.held = true; SPLIT.x0 = m.x; SPLIT.w0 = page_w; }
    if (SPLIT.held) {
        if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) SPLIT.held = false;
        else {
            float w = SPLIT.w0 + m.x - SPLIT.x0, most = card_w - PANEL_MIN;
            M.page_width = w < PAGE_MIN ? PAGE_MIN : w > most ? most : w;
        }
    }
    if (lit) cui_set_cursor(ui, CUI_CURSOR_RESIZE_EW);
}

static char drew[8];   /* self test: "p" the page, "P" the panel, "M" maximized or covering, "d" the drawer */
const char *ui_threadpage_test_drew(bool *launcher_shown) { *launcher_shown = launched; return drew; }
static int squeezed_frames;
int ui_threadpage_test_squeezed(void) { int n = squeezed_frames; squeezed_frames = 0; return n; }
static float sq_lo = 1e9f, sq_hi = -1e9f;   /* the panel's left end on the way, as laid out */
float ui_threadpage_test_squeeze_span(void) {
    float s = sq_hi > sq_lo ? sq_hi - sq_lo : 0;
    sq_lo = 1e9f; sq_hi = -1e9f;
    return s;
}

float ui_main_width(cui_ctx *ui) {   /* the main card's width: C's as laid out last frame, else from the window less the sidebar */
    float vw = cui_viewport_size(ui).x;
    float side = M.sidebar_shown ? (M.sidebar_width > 0 ? M.sidebar_width : UI_PANEL_WIDTH) : 0;
    float w = vw - side - UI_MARGIN - UI_GAP / 2;
    cui_rect laid = ui_lay()->thread_page ? cui_get_rect(ui, cui_make_id(ui, "c-card")) : (cui_rect){ 0 };
    return laid.w > 0 && laid.w < w + 1 ? laid.w : w;
}

void ui_threadpage_main(cui_ctx *ui) {
    follow();
    launched = false;
    drew[0] = 0;
    float vw = cui_viewport_size(ui).x;
    float side = M.sidebar_shown ? (M.sidebar_width > 0 ? M.sidebar_width : UI_PANEL_WIDTH) : 0;
    float card_w = vw - side - UI_MARGIN - UI_GAP / 2;
    /* the card's width as last laid out: the estimate from the window ran past it while the window or the
     * sidebar changed width, and the panel, that much too wide, had its right end (maximize, close) cut off */
    cui_rect laid = cui_get_rect(ui, cui_make_id(ui, "c-card"));
    if (laid.w > 0) card_w = laid.w;
    test_card = laid;
    test_page = cui_get_rect(ui, cui_make_id(ui, "c-page"));
    ui_thread *t = ui_shown_thread();   /* the selected thread, else the current project's draft */
    bool open = M.panel_open && M.nprojects && !ui_bot_page_bot(t);   /* (the bot page has its own panel) */
    float k = kit_fold_progress(ui, "c-panel-fold", open);   /* opening and closing: its width, 160 ms */
    bool panel = k > 0.002f;
    /* maximizing and restoring take 220 ms on an ease (a spring jumped most of the way in two frames and
     * read as a hitch): the panel widens to the card (its content follows), the page shrinks to nothing,
     * laid out at its own width, clipped and fading out; a card too narrow covers at once */
    float kx = kit_ease_progress(ui, "c-panel-max", open && M.panel_max);
    bool cover = open && (kx >= 0.998f || card_w < PAGE_NARROW);
    bool squeezed = open && !cover && kx > 0.002f;
    squeezed_frames += squeezed;
    if (squeezed) {
        float x = cui_get_rect(ui, cui_make_id(ui, "c-panel")).x;
        sq_lo = fminf(sq_lo, x); sq_hi = fmaxf(sq_hi, x);
    }
    float page_w = M.page_width > 0 ? M.page_width : PAGE_DEFAULT;
    if (page_w > card_w - PANEL_MIN) page_w = card_w - PANEL_MIN;
    if (page_w < PAGE_MIN) page_w = PAGE_MIN;
    float pw = cover ? card_w : card_w - page_w - 6;
    if (squeezed) pw = roundf(pw + (card_w - 5 - pw) * kx);
    /* laid out at its full width, revealed as it grows (the sidebar's way); covering, at once */
    float shown = cover ? card_w : roundf((pw + 5) * k);
    cui_box(ui, .id = "c-card", .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH) {
            if (!cover) {
                strcat(drew, "p");
                /* exactly what the panel leaves: a FILL column grew to its content's width (the composer's row of
                 * pickers) past page_w and pushed the panel off the card, maximize and close cut off */
                float page_box = card_w - (panel ? shown : 0);
                /* squeezed too: a FILL column stays as wide as its content (the page at its width at rest), so
                 * the panel grew off the card's right end and jumped into place at the end */
                cui_column(ui, .id = "c-page", .width = panel ? CUI_PX(page_box > 0 ? page_box : 0) : CUI_FILL, .height = CUI_FILL,
                           .clip = squeezed || panel) {
                    if (squeezed) cui_column_begin(ui, &(cui_box){ .width = CUI_PX(page_w + 1), .height = CUI_FILL, .opacity = kit_squeeze_opacity(kx) });   /* its width at rest */
                    ui_conversation_of(ui, t, true);
                    if (squeezed) cui_box_end(ui);
                }
            }
            if (panel) {
                strcat(drew, cover ? "M" : "P");
                cui_row(ui, .id = "c-panel", .width = cover ? CUI_FILL : CUI_PX(shown), .height = CUI_FILL, .align = CUI_ALIGN_STRETCH, .clip = true) {
                if (squeezed) cui_box(ui, .width = CUI_PX(5)) {}   /* the split's place; not dragged on the way */
                else if (!cover) page_split(ui, page_w, card_w);
                cui_column(ui, .width = CUI_PX(pw), .height = CUI_FILL) {
                    panel_bar(ui, pw);
                    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = ui_c(ui_pal()->separator)) {}   /* 1 px: the body's height below counts on it */
                    /* the body's height as laid out last frame (the terminal is as high as it is given; the
                     * first frame's from the window, less the card's bars) */
                    float body_h = cui_get_rect(ui, cui_make_id(ui, "panel-body")).h;
                    if (body_h <= 0) body_h = cui_viewport_size(ui).y - UI_MARGIN - UI_STATUS - UI_TOP_BAR - 1 - (M.sidebar_shown ? 0 : UI_TOP_BAR);
                    cui_column(ui, .id = "panel-body", .width = CUI_FILL, .height = CUI_FILL, .clip = true) { panel_body(ui, pw, body_h); }
                    if (drawer_drawn) strcat(drew, "d");
                }
                }
            }
        }
        ui_picker(ui, card_w);
    }
}
