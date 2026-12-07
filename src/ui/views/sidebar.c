/* The sidebar: the project button and the view's tools, the view (files, search, Git), and at its
 * foot the threads panel: every project's threads (threadlist.c). */
#include "ui/ui_internal.h"
#include "ui/res.h"
#include <cui/cui_app.h>
#include <stdio.h>
#include <string.h>

/* ---- the context bar: which project ---- */

static ui_project *current_project(void) { return model_current_project(); }

/* The project button, Winc's (crates/winc-app/src/view/workspace/sidebar.rs,
 * draw_context_bar and draw_badge): a badge of 20 at 6 in from the left with
 * the name's first two letters on one of ten colors kept per project, the
 * name 34 in, a chevron 9 past it; 24 high, hover and open filled. */
typedef struct {
    char name[128], initials[8];
    int color;
    bool hovered, open, have;
} project_paint;

static void paint_project(cui_ctx *ui, cui_rect r, void *user) {
    const project_paint *b = user;
    const yc_palette *p = ui_pal();
    if (b->hovered || b->open) cui_draw_rect(ui, r, CUI_CORNERS(UI_RADIUS_ROW), ui_c(b->open ? p->selected_inactive : p->hover));
    float cy = r.y + r.h / 2, x = r.x + 8;
    if (b->have) {
        const yc_badge *c = &p->badges[b->color % YC_BADGE_COLORS];
        cui_rect badge = { r.x + 6, cy - 10, 20, 20 };
        cui_draw_rect(ui, badge, CUI_CORNERS(6), ui_c(c->bg));
        cui_text_metrics m = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_INITIALS, b->initials, -1);
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_INITIALS, (cui_vec2){ badge.x + (badge.w - m.width) / 2, cy - m.height / 2 }, ui_c(c->fg), b->initials, -1);
        x = r.x + 34;
    }
    cui_text_metrics m = cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, b->name, -1);
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT, (cui_vec2){ x, cy - m.height / 2 }, ui_c(b->have ? p->text : p->text_muted), b->name, -1);
    ui_icon_chevron(ui, x + m.width + 9, cy, 6.5f, 1.57079633f, ui_c(p->text_muted));
}

static bool test_project_menu;   /* self test: open the menu as a click on the button would */
void ui_sidebar_test_project_menu(void) { test_project_menu = true; }

static void project_items(cui_ctx *ui, ui_project *cur) {
    for (int i = 0; i < M.nprojects; i++) {
        ui_project *pr = &M.projects[i];
        int busy = 0;
        for (int k = 0; k < M.nthreads; k++) busy += M.threads[k]->project == pr->id && ui_thread_busy(M.threads[k]);
        char n[24] = "";
        if (busy) TRF(n, sizeof n, sidebar_running, TN("n", busy));
        if (kit_menu_item(ui, pr->name, .checked = cur == pr, .shortcut = n)) {
            /* the project's own folder: its tabs as they were left (session.c), else its newest thread there */
            bool any = false;
            for (int k = 0; k < M.nthreads && !any; k++) any = M.threads[k]->project == pr->id;
            M.current_project = pr->id;
            M.selected = 0;
            if (!any) M.select_next_new = pr->id;   /* its folder still browses (model_browse_thread) */
            cui_popover_close(ui, "project-menu");
        }
    }
    if (M.nprojects) kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(sidebar_add_project), .icon = CUI_ICON_FOLDER_OPEN)) { cui_popover_close(ui, "project-menu"); ui_add_project(); }
    if (kit_menu_item(ui, TR(sidebar_new_bot), .icon = CUI_ICON_SPARKLES)) { cui_popover_close(ui, "project-menu"); ui_new_bot(); }
    if (cur && cur->bot && kit_menu_item(ui, TR(sidebar_bot_automations), .icon = CUI_ICON_CLOCK)) { cui_popover_close(ui, "project-menu"); ui_bot_automations(cur->bot); }
    if (cur && kit_menu_item(ui, TR(sidebar_remove_project), .icon = CUI_ICON_TRASH_2, .danger = true)) { cui_popover_close(ui, "project-menu"); ui_confirm_remove_project(cur->id); }
}

static void project_button(cui_ctx *ui, ui_project *cur) {
    project_paint b;
    memset(&b, 0, sizeof b);
    b.have = cur != NULL;
    yc_snprintf(b.name, sizeof b.name, "%s", cur ? cur->name : TR(sidebar_no_project));
    if (cur) {
        int n = 0;
        for (const char *s = cur->name; *s && n < 2; s++)
            if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9')) b.initials[n++] = (char)(*s >= 'a' && *s <= 'z' ? *s - 32 : *s);
        if (!n) b.initials[0] = '#';
        b.color = ui_badge_color(cur);
    }
    b.hovered = ui_hovering(ui, "project");
    b.open = cui_popover_is_open(ui, "project-menu");
    float w = (b.have ? 34 : 8) + cui_measure_text(ui, CUI_FONT_BODY, UI_FONT, b.name, -1).width + 18;
    cui_canvas_result r = ui_painted(ui, "project", CUI_PX(w), CUI_PX(UI_BUTTON_SMALL), paint_project, &b, sizeof b);
    if (r.clicked || test_project_menu) cui_popover_toggle(ui, "project-menu");
    test_project_menu = false;
    kit_menu(ui, "project-menu", .placement = CUI_PLACE_BOTTOM_START, .width = 260) { project_items(ui, cur); }
}

/* a project's badge color (Winc's badge_color and preferred_color, crates/winc-config/src/state.rs,
 * Apache-2.0): FNV-1a of the folder's name; the first YC_BADGE_COLORS projects each a different
 * one, a later one taking the next free color from its own */
static int preferred_color(const char *path) {
    const char *name = strrchr(path, '/');
    name = name && name[1] ? name + 1 : path;
    uint32_t h = 0x811c9dc5u;
    for (const unsigned char *q = (const unsigned char *)name; *q; q++) h = (h ^ *q) * 0x01000193u;
    return (int)(h % YC_BADGE_COLORS);
}

int ui_badge_color(const ui_project *pr) {
    bool taken[YC_BADGE_COLORS] = { false };
    for (int i = 0; i < M.nprojects && i < YC_BADGE_COLORS; i++) {
        int c = preferred_color(M.projects[i].path ? M.projects[i].path : "");
        for (int k = 0; k < YC_BADGE_COLORS && taken[c]; k++) c = (c + 1) % YC_BADGE_COLORS;
        taken[c] = true;
        if (&M.projects[i] == pr) return c;
    }
    return preferred_color(pr && pr->path ? pr->path : "");
}

static void context_bar(cui_ctx *ui) {
    ui_project *cur = current_project();
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_SIDEBAR_HEADER), .align = CUI_ALIGN_CENTER, .pad_left = 8, .pad_right = 8, .gap = UI_BUTTON_GAP) {
        project_button(ui, cur);
        cui_box(ui, .width = CUI_FILL) {}
        int64_t t = model_current_root();   /* the views' folder: the selected thread's, else the project's */
        if (M.sidebar_view == VIEW_FILES) {
            /* Winc's tree tools, in its order */
            if (t && ui_icon_button(ui, "new-file", ICON_ADD_FILE, UI_BUTTON_SMALL, TR(sidebar_new_file))) ui_files_new(t, false);
            if (t && ui_icon_button(ui, "new-folder", ICON_ADD_FOLDER, UI_BUTTON_SMALL, TR(sidebar_new_folder))) ui_files_new(t, true);
            if (t && ui_icon_button(ui, "refresh", ICON_REFRESH, UI_BUTTON_SMALL, TR(common_refresh))) ui_files_refresh();
            if (t && ui_icon_button(ui, "collapse", ICON_COLLAPSE_ALL, UI_BUTTON_SMALL, TR(sidebar_collapse))) model_files_collapse();
            if (t && ui_icon_button(ui, "locate", ICON_LOCATE, UI_BUTTON_SMALL, TR(sidebar_locate))) ui_files_locate(t);
        } else if (M.sidebar_view == VIEW_SEARCH) {
            if (t) ui_search_tools(ui, t);
        } else if (M.sidebar_view == VIEW_GIT) {
            if (t) ui_git_tools(ui, t);
        }
    }
}

/* ---- the threads panel at the sidebar's foot (A, research/ycode-界面形态.html 4.3) ----
 * Every project's threads (threadlist.c) under the view, whichever view it is, so they stay while
 * the files, search or Git view shows; above it the files view keeps its outline. Its header is the
 * outline's (a separator, a chevron, the name), with what waits and runs beside the name, so a
 * closed panel still tells; its top edge drags its height. */
#define THREADS_GAP 2.0f
#define THREADS_HEADER (1.0f + THREADS_GAP + UI_TREE_ROW + THREADS_GAP)
#define THREADS_MIN (3 * UI_TREE_ROW)
#define BOTS_ROWS_A 5   /* the bots' panel above (A): rows shown, then its list scrolls */

typedef struct { bool hovered, lit; float turn; int waiting, running, review; const char *name; } threads_head_paint;   /* name: NULL the threads' */

static void paint_threads_head(cui_ctx *ui, cui_rect r, void *user) {
    const threads_head_paint *h = user;
    const yc_palette *p = ui_pal();
    cui_draw_rect(ui, (cui_rect){ r.x, r.y, r.w, 1 }, CUI_CORNERS(0), ui_c(h->lit ? p->accent : p->separator));
    cui_rect band = { r.x + 8, r.y + 1 + THREADS_GAP, r.w - 16, UI_TREE_ROW };
    if (h->hovered) cui_draw_rect(ui, (cui_rect){ band.x, band.y + 1, band.w, band.h - 2 }, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->hover));
    float cy = band.y + band.h / 2, ty = ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL, band.y, band.h);
    ui_icon_chevron(ui, band.x + 10, cy, 6, h->turn * 1.57079633f, ui_c(p->text_dim));
    float x = band.x + 20;
    const char *name = h->name ? h->name : TR(threads_title);
    cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x, ty }, ui_c(p->text_muted), name, -1);
    x += cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, name, -1).width + 10;
    char n[48];
    if (h->waiting) {   /* a dot and the count in the warning color */
        cui_draw_circle(ui, (cui_vec2){ x + 3, cy }, 3, ui_c(p->warning));
        TRF(n, sizeof n, threads_waiting_count, TN("n", h->waiting));
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x + 10, ty }, ui_c(p->warning), n, -1);
        x += 10 + cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, n, -1).width + 8;
    }
    bool any = h->waiting;
    if (h->review) {   /* then the turns waiting for review, in the added color */
        TRF(n, sizeof n, threads_review_count, TN("n", h->review));
        if (any) { cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x - 4, ty }, ui_c(p->text_dim), "\xc2\xb7", -1); x += 6; }
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x, ty }, ui_c(p->git[YC_GIT_ADDED]), n, -1);
        x += cui_measure_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, n, -1).width + 8;
        any = true;
    }
    if (h->running) {
        TRF(n, sizeof n, sidebar_running, TN("n", h->running));
        if (any) { cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x - 4, ty }, ui_c(p->text_dim), "\xc2\xb7", -1); x += 6; }
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x, ty }, ui_c(p->text_dim), n, -1);
    }
}

static struct { bool held; float y0, h0; } GRIP;
static float threads_shown_h;   /* the list's height last frame (self test) */
float ui_sidebar_test_threads_height(void) { return threads_shown_h; }

static void threads_panel(cui_ctx *ui) {
    /* what the sidebar's column has under its bars: the panel leaves the view 120 */
    float avail = cui_viewport_size(ui).y - UI_MARGIN - UI_STATUS - UI_TOP_BAR - UI_SIDEBAR_HEADER - THREADS_HEADER
                - THREADS_HEADER - (M.bots_panel_closed ? 0 : ui_bots_height(BOTS_ROWS_A));   /* (the bots' panel above it) */
    float most = avail - 120, h = M.threads_height > 0 ? M.threads_height : 10 * UI_TREE_ROW + 4;
    if (M.threads_height <= 0 && h > avail / 2) h = avail / 2;   /* first: half, with the view (and its outline) above */
    if (h > most) h = most;
    if (h < THREADS_MIN) h = THREADS_MIN;
    float fold = kit_fold_progress(ui, "threads-fold", M.threads_open);
    threads_head_paint hp;
    memset(&hp, 0, sizeof hp);
    hp.hovered = ui_hovering(ui, "threads-head");
    hp.lit = GRIP.held || ui_hovering(ui, "threads-grip");
    hp.turn = fold;
    ui_thread_list_counts(&hp.waiting, &hp.running, &hp.review);
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(THREADS_HEADER)) {
        if (ui_painted(ui, "threads-head", CUI_FILL, CUI_PX(THREADS_HEADER), paint_threads_head, &hp, sizeof hp).clicked) M.threads_open = !M.threads_open;
        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_right = 10, .pad_top = 1) {
            ui_project *cur = current_project();
            if (cur && ui_icon_button(ui, "new-thread", ICON_NEW_THREAD, UI_BUTTON_SMALL, ui_tip(TR(cmd_new_thread), UI_K_NEW_THREAD))) {
                M.threads_open = true;
                ui_new_thread(cur->id, false);
            }
        }
        if (M.threads_open && fold >= 0.998f) {   /* the top edge: dragged, the list's height */
            cui_canvas_result g = ui_painted(ui, "threads-grip", CUI_FILL, CUI_PX(4), NULL, NULL, 0);
            cui_vec2 m = cui_mouse_pos(ui);
            if (g.pressed && !GRIP.held) { GRIP.held = true; GRIP.y0 = m.y; GRIP.h0 = h; }
            if (GRIP.held) {
                if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) GRIP.held = false;
                else {
                    float nh = GRIP.h0 - (m.y - GRIP.y0);
                    M.threads_height = h = nh < THREADS_MIN ? THREADS_MIN : nh > most ? most : nh;
                }
            }
            if (hp.lit) cui_set_cursor(ui, CUI_CURSOR_RESIZE_NS);
        }
    }
    threads_shown_h = M.threads_open ? h : 0;
    if (kit_fold_begin(ui, fold, M.threads_open, h)) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(h)) { ui_thread_list(ui); }
        kit_fold_end(ui);
    }
}

/* the bots' panel above the threads' (docs/design/bot/page.md; A): folds as that one does; its header says what waits */
static void bots_panel(cui_ctx *ui) {
    bool open = !M.bots_panel_closed;
    float fold = kit_fold_progress(ui, "bots-panel-fold", open);
    threads_head_paint hp;
    memset(&hp, 0, sizeof hp);
    hp.name = TR(threads_bots);
    hp.hovered = ui_hovering(ui, "bots-head");
    hp.turn = fold;
    hp.waiting = ui_bots_waiting();
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(THREADS_HEADER)) {
        if (ui_painted(ui, "bots-head", CUI_FILL, CUI_PX(THREADS_HEADER), paint_threads_head, &hp, sizeof hp).clicked) M.bots_panel_closed = open;
        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_END, .align = CUI_ALIGN_CENTER, .pad_right = 10, .pad_top = 1) {
            if (ui_icon_button(ui, "new-bot", ICON_PLUS, UI_BUTTON_SMALL, TR(bot_new_title))) { M.bots_panel_closed = false; ui_bots_new(); }
        }
    }
    float h = ui_bots_height(BOTS_ROWS_A);
    if (kit_fold_begin(ui, fold, open, h)) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(h)) { ui_bots_list(ui, h); }
        kit_fold_end(ui);
    }
}

void ui_sidebar(cui_ctx *ui) {
    context_bar(ui);
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
        switch (M.sidebar_view) {
        case VIEW_SEARCH: ui_search_view(ui); break;
        case VIEW_GIT: ui_git_view(ui); break;
        default: ui_files_tree(ui); break;
        }
    }
    bots_panel(ui);
    threads_panel(ui);
}
