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
#include "ui/spaces.h"
#include "ui/desk/desk.h"
#include <ykit/split.h>
#include <ykit/stack.h>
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

/* (the remote desktop's page covers the panel: its terminal, the home folder's, at the bottom meanwhile: plan 19) */
bool ui_term_in_panel(void) { return ui_lay()->term_in_panel && ui_pref(PREF_TERM_PLACE) == 0 && !ui_desk_shown(); }

/* ---- the panel's state ---- */

static bool page_tab(const ui_tab *a) { return a && (a->kind == TAB_THREAD || a->kind == TAB_DRAFT); }   /* C shows it as the page */

static int panel_tab(void) {   /* the tab the panel shows: the active one unless it is a thread's or a draft's */
    ui_tab *a = ui_tab_active();
    return a && !page_tab(a) ? M.active_tab : -1;
}

bool ui_panel_has_tab(void) {   /* a file's or a diff's tab of the root's: the panel has something to show */
    for (int i = 0; i < M.ntabs; i++) if (!page_tab(&M.tabs[i])) return true;
    return false;
}

void ui_panel_toggle(void) {
    M.panel_open = !M.panel_open;
    if (!M.panel_open) M.panel_max = false;
}

void ui_panel_show_view(int view) {   /* the drawer, beside whatever the panel shows */
    M.sidebar_view = view;
    if (!ui_lay()->views_in_panel) { M.sidebar_shown = true; return; }   /* (the workbench: they are its sidebar's) */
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
    else if (last_view >= 0 && M.sidebar_view != last_view && ui_lay()->views_in_panel) M.panel_open = M.panel_view = true;   /* (the workbench: the sidebar's) */
    else if (tab_moved) { M.panel_open = true; M.panel_term = false; }
    last_view = M.sidebar_view;
    last_tab = a && a->kind != TAB_THREAD ? a : NULL;
    yb_replace(&last_path, last_tab ? last_tab->path : NULL);
}

/* ---- the sidebar: the threads ---- */

#define BOTS_ROWS_C 6   /* the bots above the threads: at most this many rows until dragged, then they scroll */
#define C_THREADS_MIN 220.0f   /* what the threads keep under a dragged Bots section: the search, a few rows, the activity's header */

static void bots_tools(cui_ctx *ui, void *user) {
    (void)user;
    if (ui_icon_button(ui, "new-bot", ICON_PLUS, KIT_BUTTON_SMALL, TR(bot_new_title))) ui_bots_new();
}

static void threads_tools(cui_ctx *ui, void *user) {
    (void)user;
    bool plus = ui_lay()->list_spaces && ui_spaces_on();   /* (batch 23: the list's own "+" adds one) */
    if (!plus && ui_icon_button(ui, "add-project", ICON_ADD_FOLDER, KIT_BUTTON_SMALL, TR(sidebar_add_project))) ui_add_project();
    ui_thread *t = model_thread(M.selected);
    int64_t pr = t ? t->project : M.current_project ? M.current_project : M.nprojects ? M.projects[0].id : 0;
    if (pr && ui_icon_button(ui, "new-thread", ICON_NEW_THREAD, KIT_BUTTON_SMALL, ui_tip(TR(cmd_new_thread), UI_K_NEW_THREAD))) ui_new_thread(pr, false);
}

static void groups_tools(cui_ctx *ui, void *user) {
    (void)user;
    if (ui_icon_button(ui, "new-group", ICON_PLUS, KIT_BUTTON_SMALL, TR(group_new_title))) ui_group_new_open(0);
}

/* what the Bots' and the groups' rows may take of the sidebar together, over the threads' least */
static float c_room(cui_ctx *ui) {
    return cui_viewport_size(ui).y - KIT_TOP_BAR_END - KIT_STATUS - (ui_groups_count() ? 3 : 2) * KIT_SIDEBAR_HEADER - C_THREADS_MIN;
}
static float c_bots_h;   /* the Bots' rows this frame (built before the groups') */
static float c_groups_height(cui_ctx *ui) {   /* the groups' rows: as dragged, the Bots keeping one */
    if (!ui_groups_count()) return 0;
    float h = M.groups_height > 0 ? M.groups_height : ui_groups_height(BOTS_ROWS_C), most = c_room(ui) - (ui_bots_on() ? ui_bots_height(1) : 0);
    return fmaxf(fminf(h, most), ui_groups_height(1));
}

/* C's sidebar's sections (ui/layout/presets.c): the bots first, a section of their own above the threads
 * (docs/design/bot/page.md: apart from the threads), as high as their list (h, or the card's) */
void ui_csection_bots(cui_ctx *ui, kit_stack_section *s) {   /* (12-10: bots off, no section; the gap under it goes with it) */
    float groups = c_groups_height(ui), least = ui_bots_height(1);
    float most = fmaxf(c_room(ui) - groups, least);
    float h = ui_bots_count() && M.bots_height > 0 ? M.bots_height : ui_bots_height(BOTS_ROWS_C);
    if (h > most) h = most;
    if (h < least) h = least;
    c_bots_h = ui_bots_on() ? h : 0;
    *s = (kit_stack_section){ .look = KIT_SEC_TITLE, .title = TR(threads_bots), .tools = bots_tools, .shown_id = "c-bots-shown", .hidden = !ui_bots_on(), .gap_after = 6,
                       .height = ui_bots_count() ? KIT_SEC_DRAG : KIT_SEC_OWN, .h = h, .grip_id = "c-bots-grip", .grip_plain = true,
                       .drag = &M.bots_height, .min = least, .most = most };
}
void ui_cbots_list(cui_ctx *ui) { ui_bots_list(ui); }

/* the project groups under them (plan 27): there while there is one */
void ui_csection_groups(cui_ctx *ui, kit_stack_section *s) {
    float least = ui_groups_height(1), h = c_groups_height(ui);
    *s = (kit_stack_section){ .look = KIT_SEC_TITLE, .title = TR(threads_groups), .tools = groups_tools, .shown_id = "c-groups-shown", .hidden = !ui_groups_count(), .gap_after = 6,
                       .height = KIT_SEC_DRAG, .h = h > 0 ? h : least, .grip_id = "c-groups-grip", .grip_plain = true,
                       .drag = &M.groups_height, .min = least, .most = fmaxf(c_room(ui) - c_bots_h, least) };
}
void ui_csection_threads(cui_ctx *ui, kit_stack_section *s) {
    (void)ui;
    *s = (kit_stack_section){ .look = KIT_SEC_TITLE, .title = TR(threads_title), .tools = threads_tools, .height = KIT_SEC_FILL };
}

/* ---- the launcher: the panel with nothing in it (research 4.2, the start page's rows) ---- */

typedef struct { int icon; bool hovered; char label[64]; } tile_paint;

static void paint_tile(cui_ctx *ui, cui_rect r, void *user) {
    const tile_paint *t = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_POPUP), kit_c(t->hovered ? p->hover : p->group_bg));
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2 - 9;
    cui_color c = kit_c(t->hovered ? p->text : p->text_muted);
    switch (t->icon) {
    case ICON_FILES: kit_icon_files(ui, cx, cy, 1, c); break;
    case ICON_SEARCH: kit_icon_search(ui, cx, cy, 1, c); break;
    case ICON_GIT: kit_icon_git(ui, cx, cy, 1, c); break;
    default: kit_icon_terminal(ui, cx, cy, c); break;
    }
    float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, t->label, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ cx - w / 2, cy + 14 }, c, t->label, -1);
}

typedef struct { bool hovered; char text[160]; } field_paint;

static void paint_field(cui_ctx *ui, cui_rect r, void *user) {
    const field_paint *f = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(f->hovered ? p->hover : p->group_bg));
    kit_icon_search(ui, r.x + 16, r.y + r.h / 2, 0.86f, kit_c(p->text_dim));
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ r.x + 32, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text_dim), f->text, -1);
}

static bool launched;   /* self test: the launcher was built last frame */

static void launcher(cui_ctx *ui) {
    ui_thread *t = model_thread(M.selected);
    launched = true;
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER, .gap = 18, .pad = 24) {
        cui_column(ui, .width = CUI_FILL, .max_width = 420, .gap = 18) {
            field_paint fp = { kit_hovering(ui, "launch-find"), "" };
            TRF(fp.text, sizeof fp.text, panel_find, TS("keys", ui_keys(UI_K_GO_TO_FILE)));
            if (kit_painted(ui, "launch-find", CUI_FILL, CUI_PX(34), paint_field, &fp, sizeof fp).clicked) ui_picker_open(ui);
            kit_text(ui, TR(panel_open_label), .small = true, .tone = KIT_TONE_DIM);
            static const struct { int icon, label; } tiles[4] = {
                { ICON_FILES, TR_view_files }, { ICON_SEARCH, TR_view_search }, { ICON_GIT, TR_common_changes }, { ICON_TERMINAL, TR_chat_terminal } };
            cui_row(ui, .width = CUI_FILL, .gap = 10) {
                for (int i = 0; i < 4; i++) {
                    char id[16];
                    yb_snprintf(id, sizeof id, "tile-%d", i);
                    tile_paint tp = { tiles[i].icon, kit_hovering(ui, id), "" };
                    yb_snprintf(tp.label, sizeof tp.label, "%s", yc_tr(tiles[i].label));
                    if (!kit_painted(ui, id, CUI_FILL, CUI_PX(72), paint_tile, &tp, sizeof tp).clicked) continue;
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

static cui_rect plus;   /* self test: its "+" */
static int64_t blank;   /* "+" was pressed in this folder's panel: the launcher, in the workbench too, until something is opened or the panel is closed */
bool ui_panel_blank(void) { return blank && ui_lay()->thread_page && blank == model_current_root(); }

#define PANEL_BAR_RIGHT 12   /* the bar's right padding: close clear of the window's rounded corner */

static void panel_bar(cui_ctx *ui, float w) {
    /* what is really there, as last laid out: the bar's width (the panel may be narrower than w: revealed as it
     * grows, the card narrower than estimated) and the right end's (the preview buttons fade in at their own size) */
    cui_rect bar_was = cui_get_rect(ui, cui_make_id(ui, "panel-bar")), right_was = cui_get_rect(ui, cui_make_id(ui, "panel-bar-end"));
    if (bar_was.w > 0 && bar_was.w < w) w = bar_was.w;
    cui_row(ui, .id = "panel-bar", .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .align = CUI_ALIGN_CENTER, .pad_left = KIT_TAB_INSET, .pad_right = PANEL_BAR_RIGHT, .gap = KIT_TAB_GAP) {
        if (ui_icon_toggle(ui, "pv-drawer", ICON_FILES, KIT_BUTTON, ui_tip(TR(panel_drawer), UI_K_VIEW_FILES), M.panel_view)) {
            if (M.panel_view) M.panel_view = false;
            else ui_panel_show_view(M.sidebar_view);
        }
        cui_box(ui, .width = CUI_PX(1), .height = CUI_PX(16), .bg = kit_c(kit_pal()->separator)) {}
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
        float end = (modes ? 3 * (KIT_BUTTON + KIT_TAB_GAP) : 0) + 2 * (KIT_BUTTON + KIT_TAB_GAP) - KIT_TAB_GAP;   /* modes, maximize, close */
        if (right_was.w > end) end = right_was.w;
        float box = w - KIT_TAB_INSET - PANEL_BAR_RIGHT - (KIT_BUTTON + KIT_TAB_GAP) - (1 + KIT_TAB_GAP) - end - KIT_TAB_GAP;
        if (box < 0) box = 0;
        float room = box - (KIT_BUTTON + KIT_TAB_GAP) - (term ? ui_tabs_pseudo_width(ui, TR(chat_terminal)) + KIT_TAB_GAP : 0) - 8;
        if (room < 1) room = 1;   /* 0 would mean "no limit" to the strip */
        cui_box(ui, .dir = CUI_ROW, .width = CUI_PX(box), .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = KIT_TAB_GAP, .clip = true) {
            if (term) {   /* the root's terminals: shown, or switched to; closed: hidden, the shells go on */
                int hit = ui_tabs_pseudo(ui, "pv-term", TR(chat_terminal), M.panel_term);
                if (hit == 2) ui_term_show(false);
                else if (hit == 1 && !M.panel_term) { M.panel_term = true; ui_term_panel_focus(ui_term_root()); }
            }
            for (int k = 0; k < n; k++) ui_tabs_strip(ui, leaves[k], room * shares[k]);
            /* right after the tabs, as A's top bar has it */
            plus = cui_get_rect(ui, cui_make_id(ui, "panel-new"));
            if (ui_icon_button(ui, "panel-new", ICON_PLUS, KIT_BUTTON, TR(panel_new_tab))) { M.panel_term = false; M.active_tab = -1; blank = model_current_root(); }
            ui_drag_area(ui, "drag-panel", CUI_FILL);   /* the rest: moves the window */
        }
        cui_row(ui, .id = "panel-bar-end", .gap = KIT_TAB_GAP, .align = CUI_ALIGN_CENTER) {   /* measured: the tabs get the rest */
            if (!M.panel_term) ui_preview_modes(ui);   /* a Markdown file's source / split / preview */
            if (ui_icon_button(ui, "panel-max", M.panel_max ? ICON_RESTORE : ICON_MAXIMIZE, KIT_BUTTON, M.panel_max ? TR(term_restore) : TR(term_maximize)))
                M.panel_max = !M.panel_max;
            if (ui_icon_button(ui, "panel-close", ICON_CLOSE, KIT_BUTTON, TR(panel_close))) { blank = 0; M.panel_open = false; M.panel_max = false; }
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
    if (panel_tab() >= 0) blank = 0;
    if (panel_tab() < 0) {   /* nothing to show: C's launcher; the workbench's panel closes (opened again with the next file), unless a new tab was asked for */
        if (ui_lay()->launcher || ui_panel_blank()) launcher(ui);
        else if (ui_lay()->panel_auto) M.panel_open = false;
        return;
    }
    ui_main_panes(ui);
}

static bool drawer_drawn, drawer_settled;   /* self test: drawn, and fully open */
bool ui_threadpage_test_drawer_open(void) { return drawer_settled; }

static char drew[8];   /* self test: "p" the page, "P" the panel, "M" maximized or covering, "d" the drawer */
cui_rect ui_threadpage_test_plus(void) { return plus; }
const char *ui_threadpage_test_drew(bool *launcher_shown) { *launcher_shown = launched; return drew; }
int ui_threadpage_test_squeezed(void) { return kit_split_test_squeezed("c-panel"); }
float ui_threadpage_test_squeeze_span(void) { return kit_split_test_span("c-panel"); }

float ui_main_width(cui_ctx *ui) {   /* the main card's width: C's and the workbench's as laid out last frame, else what the window has beside the rail and the sidebar (chrome.c's split) */
    const float rail = ui_dock_rail_width(ui), vw = cui_viewport_size(ui).x - rail;
    const bool beside = M.sidebar_shown && !ui_sidebar_floats(ui, rail);
    const float w = beside ? vw - (M.sidebar_width > 0 ? M.sidebar_width : KIT_PANEL_WIDTH) - KIT_MARGIN - KIT_GAP / 2 : vw - 2 * KIT_MARGIN;
    cui_rect laid = ui_lay()->thread_page ? cui_get_rect(ui, cui_make_id(ui, "c-card")) : (cui_rect){ 0 };
    return laid.w > 0 && laid.w < w + 1 ? laid.w : w;
}

/* ---- C's main card's parts (ui/layout/presets.c) ---- */

static ui_thread *page_thread;   /* this frame's: what the page shows (the selected thread, else the project's draft) */
static float page_card_w;        /* the card's width */
static bool page_cover;          /* the panel covers the page */
static float body_h;             /* the panel body's height, as laid out last frame */

/* which of the two the person is in (M.panel_front): a press in the panel, or in the page, as laid out last
 * frame. Not the keyboard focus: a press on the page's empty space or a scroll of its messages takes it from
 * the editor and gives it to nothing, and the status bar would flicker. A press on the divider moves neither. */
static bool press_was;
static int test_press;   /* self test: 1 the page, 2 the panel: a press at its middle on the next frame */
void ui_threadpage_test_press(bool panel) { test_press = panel ? 2 : 1; }

static void front_follow_press(cui_ctx *ui) {
    bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT), pressed = down && !press_was;
    press_was = down;
    cui_rect page = cui_get_rect(ui, cui_make_id(ui, "c-page")), panel = cui_get_rect(ui, cui_make_id(ui, "c-panel"));
    cui_vec2 m = cui_mouse_pos(ui);
    if (test_press) {
        cui_rect r = test_press == 2 ? panel : page;
        m = (cui_vec2){ r.x + r.w / 2, r.y + r.h / 2 };
        pressed = true;
        test_press = 0;
    }
    if (!pressed) return;
    if (panel.w > 0 && m.x >= panel.x && m.x < panel.x + panel.w && m.y >= panel.y && m.y < panel.y + panel.h) M.panel_front = true;
    else if (page.w > 0 && m.x >= page.x && m.x < page.x + page.w && m.y >= page.y && m.y < page.y + page.h) M.panel_front = false;
}

bool ui_cpage_panel_front(void) { return M.panel_front || page_cover; }   /* covering the page, the panel is all there is */

/* the card: the page and the panel beside it, quick open over them; what they need this frame */
void ui_cpage_card(cui_ctx *ui, cui_box *b) {
    follow();
    front_follow_press(ui);
    launched = false;
    drew[0] = 0;
    float vw = cui_viewport_size(ui).x;
    float side = M.sidebar_shown ? (M.sidebar_width > 0 ? M.sidebar_width : KIT_PANEL_WIDTH) : 0;
    float card_w = vw - side - KIT_MARGIN - KIT_GAP / 2;
    /* the card's width as last laid out: the estimate from the window ran past it while the window or the
     * sidebar changed width, and the panel, that much too wide, had its right end (maximize, close) cut off */
    cui_rect laid = cui_get_rect(ui, cui_make_id(ui, "c-card"));
    if (laid.w > 0) card_w = laid.w;
    test_card = laid;
    test_page = cui_get_rect(ui, cui_make_id(ui, "c-page"));
    page_thread = ui_shown_thread();
    page_card_w = card_w;
    *b = (cui_box){ .id = "c-card", .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL };
}

/* the page and the panel (ui/layout/split.c): the panel laid out at its full width and revealed as it grows (160
 * ms); a card too narrow, or the panel maximized and settled, the panel covers the page at once; maximizing and
 * restoring take 220 ms on an ease (a spring jumped most of the way in two frames and read as a hitch): the
 * panel widens to the card, the page keeps its width, clipped and fading out */
void ui_cpage_split(cui_ctx *ui, kit_split_opts *o) {
    float card_w = page_card_w;
    bool open = M.panel_open && M.nprojects;   /* (P5a: on the bot page too, in the bot's panel's place: botpage.c) */
    float k = kit_fold_progress(ui, "c-panel-fold", open);
    float kx = kit_ease_progress(ui, "c-panel-max", open && M.panel_max);
    bool cover = open && (kx >= 0.998f || card_w < PAGE_NARROW);
    float page_w = M.page_width > 0 ? M.page_width : PAGE_DEFAULT;
    if (page_w > card_w - PANEL_MIN) page_w = card_w - PANEL_MIN;
    if (page_w < PAGE_MIN) page_w = PAGE_MIN;
    page_cover = cover;
    *o = (kit_split_opts){ .total = card_w, .size = card_w - page_w - 6, .k = k, .kmax = kx, .whole = cover, .div = KIT_DIV_GRIP,
                          .div_id = "page-split", .drag = &M.page_width, .drag_from = page_w, .drag_min = PAGE_MIN,
                          .drag_max = card_w - PANEL_MIN, .side = { .id = "c-panel" }, .other = { .id = "c-page" } };
}

void ui_cpage_page(cui_ctx *ui) {
    strcat(drew, "p");
    ui_conversation_of(ui, page_thread, true);
}

/* the panel's bar and the line under it */
void ui_cpanel_head(cui_ctx *ui) {
    const kit_split_info *i = kit_split_now();
    strcat(drew, page_cover ? "M" : "P");
    panel_bar(ui, i ? i->len : 0);
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = kit_c(kit_pal()->separator)) {}   /* 1 px: the body's height below counts on it */
}

/* the panel's body: its height as laid out last frame (the terminal is as high as it is given; the first frame's
 * from the window, less the card's bars) */
void ui_cpanel_body(cui_ctx *ui, cui_box *b) {
    body_h = cui_get_rect(ui, cui_make_id(ui, "panel-body")).h;
    if (body_h <= 0) body_h = cui_viewport_size(ui).y - KIT_MARGIN - KIT_STATUS - KIT_TOP_BAR - 1 - (M.sidebar_shown ? 0 : KIT_TOP_BAR);
    *b = (cui_box){ .id = "panel-body", .width = CUI_FILL, .height = CUI_FILL, .clip = true };
}

/* the drawer at the panel's left: one of the sidebar's views, its edge dragged for its width; its own width (the
 * panel's content, an editor's or a terminal's least width, does not squeeze it) */
void ui_cpanel_drawer(cui_ctx *ui, kit_split_opts *o) {
    const kit_split_info *i = kit_split_now();   /* (the page's split: the panel's width) */
    float pw = i ? i->len : 0;
    float dw = M.drawer_width > 0 ? M.drawer_width : DRAWER_DEFAULT;
    if (dw > pw - CONTENT_MIN) dw = pw - CONTENT_MIN;
    if (dw < DRAWER_MIN) dw = DRAWER_MIN;
    float k = kit_fold_progress(ui, "c-drawer", M.panel_view);
    drawer_drawn = k > 0.002f;
    drawer_settled = k >= 0.998f;
    if (drawer_drawn) strcat(drew, "d");
    *o = (kit_split_opts){ .sized_first = true, .total = pw, .size = dw, .k = k, .div = KIT_DIV_GRIP, .div_id = "drawer-split",
                          .drag = &M.drawer_width, .drag_from = dw, .drag_min = DRAWER_MIN, .drag_max = pw - CONTENT_MIN,
                          .side = { .id = "drawer" }, .side_keep = true, .other = { .clip = true }, .other_fill = true };
}

/* the drawer's views, switched in it (not on the panel's bar) with A's sidebar's own switch, at the right */
void ui_cpanel_views(cui_ctx *ui) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_END, .pad_right = 8) {
        ui_view_switch(ui);
    }
    switch (M.sidebar_view) {
    case VIEW_SEARCH: ui_search_view(ui); break;
    case VIEW_GIT: ui_git_view(ui); break;
    default: ui_files_tree(ui); break;
    }
}

void ui_cpanel_content(cui_ctx *ui) { panel_content(ui, body_h); }
void ui_cpage_picker(cui_ctx *ui) { ui_picker(ui, page_card_w); }
