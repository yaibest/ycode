/* The window's frame, laid out like Winc's (https://github.com/DEEIX-AI/Winc,
 * crates/winc-app/src/layout.rs, view/workspace/panel.rs, Apache-2.0): two
 * rounded cards on the window color, the sidebar and the main area, whose
 * first rows are the top bar (window buttons, sidebar toggle, view switch,
 * tabs), and the status bar under them.
 *
 *   sidebar card  x 6 .. sidebar_w - 3, y 6 .. h - 26
 *   main card     x sidebar_w + 3 .. w - 6
 *   toggle        28 x 28, 10 right of the window buttons (macOS), y 12
 *   view switch   3 segments of 28 x 22 in a 26 high track, 8 from the card's right edge */
#include "ui/ui_internal.h"
#include "ui/servers.h"
#include "ui/desk/desk.h"
#include "ui/env.h"
#include <ykit/split.h>
#include "client/res.h"
#include <yyjson.h>
#include <cui/cui_app.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define VIEW_SLIDE 0.150f
#define SIDEBAR_SLIDE 0.200f
#define NSEG 3
#define TRACK_W (NSEG * KIT_SEGMENT_W + (NSEG - 1) * KIT_SEGMENT_SPACING + 4.0f)

static struct {
    int view_from;          /* the view the raised segment slides from */
    kit_clock view_clock;
} C;

#define VIEW_ICON 0.93f   /* the view icons' scale in the switch (Winc's) */

static void view_icon(cui_ctx *ui, int view, float cx, float cy, cui_color c) {
    switch (view) {
    case VIEW_FILES: kit_icon_files(ui, cx, cy, VIEW_ICON, c); break;
    case VIEW_SEARCH: kit_icon_search(ui, cx, cy, VIEW_ICON, c); break;
    default: kit_icon_git(ui, cx, cy, VIEW_ICON, c); break;
    }
}
static const int view_names[NSEG] = { TR_view_files, TR_view_search, TR_view_git };
static const int view_keys[NSEG] = { UI_K_VIEW_FILES, UI_K_VIEW_SEARCH, UI_K_VIEW_GIT };

void ui_set_view(cui_ctx *ui, int view) {
    if (view < 0 || view >= NSEG || view == M.sidebar_view) return;
    C.view_from = M.sidebar_view;
    C.view_clock = kit_clock_start(ui, VIEW_SLIDE);
    M.sidebar_view = view;
    if (!M.sidebar_shown && !ui_lay()->views_in_panel) M.sidebar_shown = true;   /* C: its drawer's, not the sidebar's */
}

/* ---- the empty parts of the top bar move the window ---- */

/* the window moves only from these, by the system (CUI's title bar hit test: its double click and Windows' snapping
 * too); every bar in the title bar's band marks its empty parts with them, sixteen in a frame at most */
void ui_drag_area(cui_ctx *ui, const char *id, cui_size w) { cui_window_drag_area(ui, id, w, CUI_FILL); }

#ifndef __APPLE__
static bool win_titlebar(void) { return true; }

/* Windows & Linux integrated title bar (34 pt, above the cards): app mark, sidebar toggle, back/forward on the left;
 * draggable empty strip in the middle; minimize, maximize/restore, close (46 x 34) flush right. */
#define WIN_CAP_W 46.0f

typedef struct { int kind; bool hovered, maxed; } win_cap_paint;   /* kind: 0 min, 1 max/restore, 2 close */

static void paint_win_logo(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    ui_icon_logo(ui, floorf(r.x + (r.w - 18.0f) / 2.0f), floorf(r.y + (r.h - 18.0f) / 2.0f), 18.0f);
}

static void paint_win_cap(cui_ctx *ui, cui_rect r, void *user) {
    const win_cap_paint *b = user;
    const kit_palette *p = kit_pal();
    if (b->hovered) {
        cui_color bg = b->kind == 2 ? (cui_color){ 196, 43, 28, 255 } : kit_c(p->hover);
        cui_draw_rect(ui, r, CUI_CORNERS(0), bg);
    }
    cui_color fg = b->kind == 2 && b->hovered ? (cui_color){ 255, 255, 255, 255 }
                 : kit_c(b->hovered ? p->text : p->text_muted);
    float cx = floorf(r.x + r.w / 2.0f) + 0.5f;
    float cy = floorf(r.y + r.h / 2.0f) + 0.5f;
    if (b->kind == 0) {   /* minimize: crisp 10px horizontal line */
        cui_draw_line(ui, (cui_vec2){ cx - 5.0f, cy }, (cui_vec2){ cx + 5.0f, cy }, 1.0f, fg);
    } else if (b->kind == 1 && !b->maxed) {   /* maximize: crisp 10x10 outline square */
        cui_draw_rect_border(ui, (cui_rect){ floorf(r.x + r.w / 2.0f) - 5.0f, floorf(r.y + r.h / 2.0f) - 5.0f, 10.0f, 10.0f },
                             CUI_CORNERS(1.0f), (cui_color){ 0, 0, 0, 0 }, fg, 1.0f);
    } else if (b->kind == 1) {   /* restore: overlapping double square */
        float x0 = floorf(r.x + r.w / 2.0f) - 5.0f, y0 = floorf(r.y + r.h / 2.0f) - 3.0f;
        cui_draw_rect_border(ui, (cui_rect){ x0, y0, 8.0f, 8.0f }, CUI_CORNERS(1.0f), (cui_color){ 0, 0, 0, 0 }, fg, 1.0f);
        /* back square's top and right edges, offset (+2, -2) */
        cui_draw_line(ui, (cui_vec2){ x0 + 2.5f, y0 }, (cui_vec2){ x0 + 2.5f, y0 - 1.5f }, 1.0f, fg);
        cui_draw_line(ui, (cui_vec2){ x0 + 2.0f, y0 - 1.5f }, (cui_vec2){ x0 + 9.5f, y0 - 1.5f }, 1.0f, fg);
        cui_draw_line(ui, (cui_vec2){ x0 + 9.5f, y0 - 1.5f }, (cui_vec2){ x0 + 9.5f, y0 + 5.5f }, 1.0f, fg);
        cui_draw_line(ui, (cui_vec2){ x0 + 8.0f, y0 + 5.5f }, (cui_vec2){ x0 + 9.5f, y0 + 5.5f }, 1.0f, fg);
    } else {   /* close: crisp 9x9 diagonal cross */
        cui_draw_line(ui, (cui_vec2){ cx - 4.5f, cy - 4.5f }, (cui_vec2){ cx + 4.5f, cy + 4.5f }, 1.15f, fg);
        cui_draw_line(ui, (cui_vec2){ cx + 4.5f, cy - 4.5f }, (cui_vec2){ cx - 4.5f, cy + 4.5f }, 1.15f, fg);
    }
}

static void nav_buttons(cui_ctx *ui, const char *where);

static void win_caption_bar(cui_ctx *ui) {
    cui_window_state state = cui_app_window_state(NULL);
    bool maxed = state == CUI_WINDOW_MAXIMIZED || state == CUI_WINDOW_FULLSCREEN;   /* (the middle button restores from both) */
    cui_row(ui, .id = "win-titlebar", .width = CUI_FILL, .height = CUI_PX(KIT_WIN_TITLEBAR), .align = CUI_ALIGN_CENTER) {
        cui_row(ui, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_left = 10, .gap = 4) {
            cui_canvas(ui, "win-logo", CUI_PX(22), CUI_FILL, paint_win_logo, NULL, 0);
            cui_box(ui, .width = CUI_PX(2)) {}
            const char *sid = M.sidebar_shown ? "sidebar-hide" : "sidebar-show";
            if (ui_icon_button(ui, sid, M.sidebar_shown ? ICON_SIDEBAR : ICON_SIDEBAR_CLOSED, KIT_BUTTON, TR(cmd_sidebar)))
                M.sidebar_shown = !M.sidebar_shown;
            nav_buttons(ui, "win");
        }
        ui_drag_area(ui, "win-drag", CUI_FILL);
        cui_row(ui, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH) {
            static const char *const ids[3] = { "win-min", "win-max", "win-close" };
            const char *tips[3] = { TR(win_minimize), maxed ? TR(win_restore) : TR(win_maximize), TR(win_close) };
            for (int i = 0; i < 3; i++) {
                win_cap_paint cp = { i, kit_hovering(ui, ids[i]), maxed };
                cui_canvas_result r = kit_painted(ui, ids[i], CUI_PX(WIN_CAP_W), CUI_FILL, paint_win_cap, &cp, sizeof cp);
                if (i == 1) cui_window_maximize_button(ui);   /* (Windows 11: its snap layouts open over it) */
                if (r.hovered) kit_tooltip(ui, tips[i], UI_K_NONE);
                if (r.clicked) {
                    if (i == 0) cui_app_minimize(NULL);
                    else if (i == 1) { if (maxed) cui_app_restore(NULL); else cui_app_maximize(NULL); }
                    else cui_app_quit(NULL);
                }
            }
        }
    }
}
#else
static bool win_titlebar(void) { return false; }
static void win_caption_bar(cui_ctx *ui) { (void)ui; }
#endif

/* ---- small parts painted by hand ---- */

typedef struct {
    int icon;
    bool hovered, on, off;        /* off: nothing to do now, dimmed */
} button_paint;

static void paint_button(cui_ctx *ui, cui_rect r, void *user) {
    const button_paint *b = user;
    const kit_palette *p = kit_pal();
    /* Winc's draw_button: pressed in selected_inactive, the hover laid over it */
    if (b->on) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->selected_inactive));
    if (b->hovered) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
    cui_color c = kit_c(b->off ? p->text_dim : b->hovered || b->on ? p->text : p->text_muted);
    float cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    switch (b->icon) {
    case ICON_SIDEBAR: case ICON_SIDEBAR_CLOSED: kit_icon_sidebar(ui, cx, cy, b->icon == ICON_SIDEBAR, c); break;
    case ICON_PLUS: kit_icon_plus(ui, cx, cy, 10, c); break;
    case ICON_REFRESH: kit_icon_refresh(ui, cx, cy, 0, c); break;
    case ICON_ADD_FILE: kit_icon_add_file(ui, cx, cy, c); break;
    case ICON_ADD_FOLDER: kit_icon_add_folder(ui, cx, cy, c); break;
    case ICON_COLLAPSE_ALL: kit_icon_collapse_all(ui, cx, cy, c); break;
    case ICON_CLEAR_RESULTS: kit_icon_clear_results(ui, cx, cy, c); break;
    case ICON_EXPAND_ALL: kit_icon_expand_all(ui, cx, cy, c); break;
    case ICON_LOCATE: kit_icon_locate(ui, cx, cy, c); break;
    case ICON_MORE: kit_icon_more(ui, cx, cy, c); break;
    case ICON_GEAR: kit_icon_gear(ui, cx, cy, c); break;
    case ICON_FAST: {   /* a bolt: the agent's faster speed (the composer's) */
        static const float pts[][2] = { { 1.8f, -6.5f }, { -3.6f, 0.8f }, { 0.2f, 0.8f }, { -1.8f, 6.5f }, { 3.6f, -0.8f }, { -0.2f, -0.8f }, { 1.8f, -6.5f } };
        for (int k = 0; k + 1 < 7; k++)
            cui_draw_line(ui, (cui_vec2){ cx + pts[k][0], cy + pts[k][1] }, (cui_vec2){ cx + pts[k + 1][0], cy + pts[k + 1][1] }, 1.25f, c);
        break;
    }
    case ICON_CLOSE: kit_icon_close(ui, cx, cy, 8, c); break;
    case ICON_NEW_THREAD: kit_icon_sessions(ui, cx, cy, 0.86f, c); break;
    case ICON_WORKTREE: kit_icon_git(ui, cx, cy, 0.86f, c); break;
    case ICON_LIST: cui_draw_icon(ui, CUI_ICON_LIST_CHECKS, (cui_rect){ cx - 8, cy - 8, 16, 16 }, 16, c); break;
    case ICON_CODE: kit_icon_code(ui, cx, cy, c); break;
    case ICON_SPLIT: kit_icon_split(ui, cx, cy, c); break;
    case ICON_EYE: kit_icon_eye(ui, cx, cy, c); break;
    case ICON_FILTER: kit_icon_filter(ui, cx, cy, c); break;
    case ICON_TERMINAL: kit_icon_terminal(ui, cx, cy, c); break;
    case ICON_FILES: kit_icon_files(ui, cx, cy, 0.86f, c); break;
    case ICON_GIT: kit_icon_git(ui, cx, cy, 0.86f, c); break;
    case ICON_BACK: kit_icon_chevron(ui, cx, cy, 8, 3.14159265f, c); break;
    case ICON_FORWARD: kit_icon_chevron(ui, cx, cy, 8, 0, c); break;
    case ICON_SEARCH: kit_icon_search(ui, cx, cy, 0.86f, c); break;
    case ICON_MAXIMIZE: case ICON_RESTORE: kit_icon_maximize(ui, cx, cy, b->icon == ICON_RESTORE, c); break;
    case ICON_PANEL: case ICON_PANEL_OPEN: {   /* a window with a panel at its right, filled while open */
        kit_stroke s[5] = { { KIT_STROKE_LINE, { cx - 7, cy - 6, cx + 7, cy - 6, 0 } }, { KIT_STROKE_LINE, { cx + 7, cy - 6, cx + 7, cy + 6, 0 } },
                           { KIT_STROKE_LINE, { cx + 7, cy + 6, cx - 7, cy + 6, 0 } }, { KIT_STROKE_LINE, { cx - 7, cy + 6, cx - 7, cy - 6, 0 } },
                           { KIT_STROKE_LINE, { cx + 2, cy - 6, cx + 2, cy + 6, 0 } } };
        kit_stroke_draw(ui, s, 5, KIT_STROKE_W, c);
        if (b->icon == ICON_PANEL_OPEN) cui_draw_rect(ui, (cui_rect){ cx + 2, cy - 6, 5, 12 }, CUI_CORNERS(0), c);
        break;
    }
    }
}

/* A hand-painted part's hover, known before it is submitted (its paint data is copied then):
 * the part under the pointer, hit tested by CUI against last frame's layout, so a row clipped
 * by its scroll area or under a header, menu or popup is not hovered. */
/* ---- a cut row, shown whole while hovered ----
 * As Winc's tree, change list and search results do (view/workspace/sidebar.rs
 * draw_overflow_band, panel/overflow.rs, Apache-2.0): a hand-painted row whose text does not fit
 * shows its whole width while the pointer is on it, its hover band reaching past the sidebar
 * over the editor, on the sidebar's color so it reads as the same row. The same paint function
 * draws it, given the wider rectangle; it is a cui_paint_overlay, so clicks still reach the row.
 * It grows in 150 ms, and when the pointer leaves it goes back the same way. One row at a time. */
#define REVEAL_GROW 0.15f
typedef struct {
    cui_paint_fn paint;
    void *data;
    cui_rect row, band;    /* the row as painted, widened; the band under it */
} reveal_paint;

static struct {
    cui_id id;
    cui_paint_fn paint;
    void *data;
    size_t size, cap;
    cui_rect row;
    float inset, to, from, w;
    kit_clock clock;
    bool touched, leaving;
    int shown;             /* frames shown (self test) */
} RV;

static void paint_reveal(cui_ctx *ui, cui_rect full, void *user) {
    (void)full;
    const reveal_paint *rp = user;
    cui_draw_rect(ui, rp->band, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(kit_pal()->sidebar_bg));
    cui_push_clip(ui, rp->band);
    rp->paint(ui, rp->row, rp->data);
    cui_pop_clip(ui);
}

int ui_reveal_test(float *grown) { *grown = RV.id ? RV.w - RV.row.w : 0; return RV.shown; }   /* self test */

void ui_reveal(cui_ctx *ui, const char *id, cui_rect row, float inset, float need_w, bool hovered, cui_paint_fn paint, const void *data, size_t size) {
    if (!hovered || row.w <= 0) return;
    float room = cui_viewport_size(ui).x - 8 - row.x;
    float to = need_w < room ? need_w : room;
    if (to <= row.w + 0.5f) return;   /* it fits: nothing to show */
    cui_id key = cui_make_id(ui, id);
    if (RV.id != key || RV.leaving) {   /* hovered anew: grows from where it is */
        RV.from = RV.id == key ? RV.w : row.w;
        RV.clock = kit_clock_start(ui, REVEAL_GROW);
        RV.id = key;
        RV.leaving = false;
    }
    if (size > RV.cap) {
        void *grown = realloc(RV.data, size);
        if (!grown) return;
        RV.data = grown;
        RV.cap = size;
    }
    memcpy(RV.data, data, size);
    RV.size = size;
    RV.paint = paint;
    RV.row = row;
    RV.inset = inset;
    RV.to = to;
    RV.touched = true;
}

/* once a frame, after every row: the row shown whole, growing or going back */
void ui_reveal_frame(cui_ctx *ui) {
    if (!RV.id) return;
    if (!RV.touched && !RV.leaving) { RV.leaving = true; RV.from = RV.w; RV.clock = kit_clock_start(ui, REVEAL_GROW); }
    RV.touched = false;
    float target = RV.leaving ? RV.row.w : RV.to;
    RV.w = kit_clock_between(ui, RV.clock, RV.from, target);
    if (RV.leaving && RV.w <= RV.row.w + 0.5f) { RV.id = 0; return; }
    reveal_paint rp;
    rp.paint = RV.paint;
    rp.data = cui_frame_alloc(ui, RV.size);
    if (!rp.data) return;
    memcpy(rp.data, RV.data, RV.size);
    rp.row = (cui_rect){ RV.row.x, RV.row.y, RV.w, RV.row.h };
    rp.band = (cui_rect){ RV.row.x + RV.inset, RV.row.y + 1, RV.w - 2 * RV.inset, RV.row.h - 2 };
    cui_paint_overlay(ui, paint_reveal, &rp, sizeof rp);
    RV.shown++;
}

/* A click that is the second on the same thing within 0.35 s: a double click. Call it on each click
 * with what was clicked (a path, an id); it remembers the last one. */
bool ui_double_click(cui_ctx *ui, const char *what) {
    static char last[512];
    static double at;
    double now = cui_time(ui);
    bool twice = what && !strcmp(last, what) && now - at < 0.35;
    yb_snprintf(last, sizeof last, "%s", twice || !what ? "" : what);   /* a third click starts over */
    at = now;
    return twice;
}

bool ui_icon_toggle(cui_ctx *ui, const char *id, int icon, float size, const char *tip, bool on) {
    button_paint b = { icon, kit_hovering(ui, id), on };
    cui_canvas_result r = kit_painted(ui, id, CUI_PX(size), CUI_PX(size), paint_button, &b, sizeof b);
    if (tip && r.hovered) kit_tooltip(ui, tip, UI_K_NONE);
    return r.clicked;
}

bool ui_icon_button(cui_ctx *ui, const char *id, int icon, float size, const char *tip) {
    button_paint b = { icon, kit_hovering(ui, id), false };
    cui_canvas_result r = kit_painted(ui, id, CUI_PX(size), CUI_PX(size), paint_button, &b, sizeof b);
    if (tip && r.hovered) kit_tooltip(ui, tip, UI_K_NONE);
    return r.clicked;
}

typedef struct {
    float slot_x;        /* the raised segment's left edge, relative to the track; it slides */
    int hovered, view;
    bool attention[NSEG];
} switch_paint;

static void paint_switch(cui_ctx *ui, cui_rect r, void *user) {
    const switch_paint *s = user;
    const kit_palette *p = kit_pal();
    uint32_t card = kit_argb(p->sidebar_bg), track = kit_argb_over(card, p->hover);
    cui_color raised, edge;
    kit_segment_colors(track, &raised, &edge);
    cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_TAB), kit_over(p->sidebar_bg, p->hover));
    cui_rect slot = { r.x + s->slot_x, r.y + 2, KIT_SEGMENT_W, KIT_SEGMENT_H };
    cui_draw_rect(ui, slot, CUI_CORNERS(KIT_RADIUS_ROW), edge);
    cui_draw_rect(ui, (cui_rect){ slot.x + 0.5f, slot.y + 0.5f, slot.w - 1, slot.h - 1 }, CUI_CORNERS(KIT_RADIUS_ROW - 0.5f), raised);
    kit_color track_c = kit_rgb_hex(track & 0xffffff);
    for (int i = 0; i < NSEG; i++) {
        cui_rect seg = { r.x + 2 + (float)i * (KIT_SEGMENT_W + KIT_SEGMENT_SPACING), r.y + 2, KIT_SEGMENT_W, KIT_SEGMENT_H };
        bool hov = s->hovered == i;
        if (hov && i != s->view) cui_draw_rect(ui, seg, CUI_CORNERS(KIT_RADIUS_ROW), kit_over(track_c, p->hover));
        view_icon(ui, i, seg.x + seg.w / 2, seg.y + seg.h / 2, kit_c(hov ? p->text : p->text_muted));
        if (s->attention[i]) {
            /* a small dot over the icon's top right, ringed in the segment's color (Winc's change dot) */
            float cx = seg.x + seg.w / 2 + 8.5f, cy = seg.y + seg.h / 2 - 6.5f, rr = 2.5f;
            cui_color ring = i == s->view ? raised : kit_c(track_c);
            cui_draw_circle(ui, (cui_vec2){ cx, cy }, rr + 1.5f, ring);
            cui_draw_circle(ui, (cui_vec2){ cx, cy }, rr, kit_c(p->accent));
        }
    }
}

static bool git_dot;   /* drawn last frame (self test) */
bool ui_chrome_test_git_dot(void) { return git_dot; }

/* the views' switch: A's sidebar top bar, C's panel drawer (threadpage.c): the same part, one look */
void ui_view_switch(cui_ctx *ui) {
    static cui_rect last;   /* where the track was last frame, for the hovered segment */
    switch_paint s;
    memset(&s, 0, sizeof s);
    s.view = M.sidebar_view;
    float to = 2 + (float)M.sidebar_view * (KIT_SEGMENT_W + KIT_SEGMENT_SPACING);
    float from = 2 + (float)C.view_from * (KIT_SEGMENT_W + KIT_SEGMENT_SPACING);
    s.slot_x = C.view_clock.duration > 0 && !kit_clock_done(ui, C.view_clock) ? kit_clock_between(ui, C.view_clock, from, to) : to;
    cui_vec2 m = cui_mouse_pos(ui);
    s.hovered = -1;
    if (m.x >= last.x + 2 && m.x < last.x + last.w - 2 && m.y >= last.y && m.y < last.y + last.h)
        s.hovered = (int)((m.x - last.x - 2) / (KIT_SEGMENT_W + KIT_SEGMENT_SPACING));
    if (s.hovered >= NSEG) s.hovered = NSEG - 1;
    /* the folder's git state (the tree's letters, RK_GITSTATUS), kept subscribed while the switch shows:
     * the dot is there before the Git view is ever opened (the change list is the view's own) */
    s.attention[VIEW_GIT] = model_git_status(model_view_root(), YC_PRIO_BACKGROUND)->n > 0;
    git_dot = s.attention[VIEW_GIT];
    cui_canvas_result r = cui_canvas(ui, "view-switch", CUI_PX(TRACK_W), CUI_PX(KIT_TAB_HEIGHT), paint_switch, &s, sizeof s);
    if (!r.hovered) s.hovered = -1;
    if (r.hovered && s.hovered >= 0)   /* over the segment, not the whole track */
        kit_tooltip_rect(ui, ui_tip(yc_tr(view_names[s.hovered]), view_keys[s.hovered]), UI_K_NONE, (cui_rect){ last.x + 2 + (float)s.hovered * (KIT_SEGMENT_W + KIT_SEGMENT_SPACING), last.y, KIT_SEGMENT_W, last.h });
    if (r.clicked && s.hovered >= 0) ui_set_view(ui, s.hovered);
    last = r.rect;
}

/* back and forward (session.c), beside the sidebar's toggle; dimmed when there is nowhere to go */
/* back and forward; `where` keeps the sidebar's pair apart from the main card's while the sidebar
 * closes (both are on screen then, and one id would take one click twice) */
static void nav_buttons(cui_ctx *ui, const char *where) {
    cui_push_id(ui, where);
    static const struct { const char *id; int icon, name, keys; } b[2] = {
        { "nav-back", ICON_BACK, TR_cmd_back, UI_K_BACK }, { "nav-forward", ICON_FORWARD, TR_cmd_forward, UI_K_FORWARD } };
    for (int i = 0; i < 2; i++) {
        bool can = i == 0 ? ui_nav_can_back() : ui_nav_can_forward();
        button_paint bp = { b[i].icon, can && kit_hovering(ui, b[i].id), false, !can };
        cui_canvas_result r = kit_painted(ui, b[i].id, CUI_PX(KIT_BUTTON), CUI_PX(KIT_BUTTON), paint_button, &bp, sizeof bp);
        if (r.hovered) kit_tooltip(ui, yc_tr(b[i].name), b[i].keys);
        if (r.clicked && can) { if (i == 0) ui_nav_back(); else ui_nav_forward(); }
    }
    cui_pop_id(ui);
}

/* ---- the sidebar's top bar ---- */

static float buttons_end(void) {
    float e = cui_app_titlebar_buttons_end(NULL);
    return e > 0 ? e : 0;
}

/* x of the toggle, from the window's left edge: Winc's first_button_x for a 16 wide icon */
static float toggle_x(void) {
    float end = buttons_end();
    return end > 0 ? end + 16 - (KIT_BUTTON - 16) / 2 : KIT_MARGIN + 8;
}

static void sidebar_top_bar(cui_ctx *ui) {
    if (win_titlebar()) {
        /* Windows: sidebar toggle and back/forward live in win_caption_bar; Layout A keeps only the view switch here */
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .align = CUI_ALIGN_CENTER, .pad_left = 10, .pad_right = 8) {
            cui_box(ui, .width = CUI_FILL) {}
            if (!ui_lay()->views_in_panel) ui_view_switch(ui);
        }
        return;
    }
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .align = CUI_ALIGN_CENTER, .pad_right = 8) {
        ui_drag_area(ui, "drag-l", CUI_PX(toggle_x() - KIT_MARGIN));
        /* not the id of the main card's "show" button: built in the same frame once this one is
         * clicked, at the same place, it would take the same click and open the sidebar again */
        if (ui_icon_button(ui, "sidebar-hide", ICON_SIDEBAR, KIT_BUTTON, TR(cmd_sidebar))) M.sidebar_shown = false;
        /* a narrow sidebar has no room for them beside the view switch: the keys and the palette still go back */
        float sw = M.sidebar_width > 0 ? M.sidebar_width : KIT_PANEL_WIDTH;
        if (sw >= toggle_x() - KIT_MARGIN + 3 * KIT_BUTTON + TRACK_W + 24) nav_buttons(ui, "side");
        ui_drag_area(ui, "drag-m", CUI_FILL);
        if (!ui_lay()->views_in_panel) ui_view_switch(ui);   /* C: the views are the panel's drawer's (threadpage.c) */
    }
}

/* a file that previews (Markdown): source, split, preview (Winc's place_preview_button), at the right
 * of the bar the file's tab is in: A's top bar, C's panel bar (threadpage.c) */
void ui_preview_modes(cui_ctx *ui) {
    ui_tab *at = ui_tab_active();
    bool modes = at && at->kind == TAB_FILE && ui_file_previews(at->path);
    static bool modes_were;
    static kit_clock modes_in;
    if (modes && !modes_were) modes_in = kit_clock_start(ui, 0.15f);   /* another kind of tab: its buttons fade and grow in */
    modes_were = modes;
    if (!modes) return;
    static const int icons[3] = { ICON_CODE, ICON_SPLIT, ICON_EYE };
    const char *tips[3] = { TR(md_source), TR(md_split), TR(md_preview) };
    float k = modes_in.duration > 0 ? kit_clock_progress(ui, modes_in) : 1;
    cui_row(ui, .gap = KIT_TAB_GAP, .align = CUI_ALIGN_CENTER, .opacity = k < 0.02f ? 0.02f : k, .scale = 0.92f + 0.08f * k) {
        for (int m = 0; m < 3; m++) {
            char id[16];
            yb_snprintf(id, sizeof id, "mode-%d", m);
            if (ui_icon_toggle(ui, id, icons[m], KIT_BUTTON, tips[m], at->mode == m)) at->mode = m;
        }
    }
}

/* ---- the main card's top bar ---- */

static void main_top_bar(cui_ctx *ui) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .align = CUI_ALIGN_CENTER, .pad_left = KIT_TAB_INSET, .pad_right = 8, .gap = KIT_TAB_GAP) {
        if (!M.sidebar_shown && !win_titlebar()) {
            /* the toggle stays beside the window buttons; the tabs start after it */
            float x = toggle_x() - KIT_MARGIN - KIT_TAB_INSET;
            if (x > 0) ui_drag_area(ui, "drag-t", CUI_PX(x));
            if (ui_icon_button(ui, "sidebar-show", ICON_SIDEBAR_CLOSED, KIT_BUTTON, TR(cmd_sidebar))) M.sidebar_shown = true;
            nav_buttons(ui, "main");
        }
        /* the first row of panes keeps its tabs here, each over its pane (Winc's PaneRects) */
        int leaves[YC_PANES];
        float shares[YC_PANES];
        int nl = ui_panes_top_row(leaves, shares);
        for (int k = 0; k < nl; k++) {
            bool last = k == nl - 1;
            char bid[16];
            yb_snprintf(bid, sizeof bid, "top-%d", k);
            float w = 0;
            if (!last) {   /* to its pane's right edge, as laid out last frame */
                cui_rect pane = ui_pane_rect(leaves[k]), box = cui_get_rect(ui, cui_make_id(ui, bid));
                w = pane.x + pane.w - box.x - KIT_TAB_GAP;
                if (w < 0) w = 0;
            }
            float room = w;
            if (last) {   /* the box's width last frame, less the new thread button and the preview modes */
                cui_rect box = cui_get_rect(ui, cui_make_id(ui, bid));
                room = box.w > 0 ? box.w - (KIT_BUTTON + KIT_TAB_GAP) - 3 * (KIT_BUTTON + KIT_TAB_GAP) - 24 : 0;
            }
            cui_box(ui, .id = bid, .dir = CUI_ROW, .width = last ? CUI_FILL : CUI_PX(w), .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = KIT_TAB_GAP,
                    .clip = !last) {
                ui_tabs_strip(ui, leaves[k], room);
                if (!last) continue;
                ui_thread *t = model_thread(M.selected);
                if (ui_icon_button(ui, "new", ICON_PLUS, KIT_BUTTON, ui_tip(TR(cmd_new_thread), UI_K_NEW_THREAD))) {
                    int64_t pr = t ? t->project : (M.nprojects ? M.projects[0].id : 0);
                    if (pr) ui_new_thread(pr, false);
                    else ui_add_project();
                }
                ui_drag_area(ui, "drag-r", CUI_FILL);
                ui_preview_modes(ui);
            }
        }
    }
}

/* ---- the status bar ---- */

/* Winc's status bar (crates/winc-app/src/view/status.rs, Apache-2.0): from the
 * right, the settings gear, the lock of a document, then its items (line:column,
 * line ending, encoding, indent, language) 15 apart, each as wide as its text with
 * every digit at the widest digit's width, so they hold still as the caret moves;
 * on the left the path, its parts 22 apart with a chevron between, the last one
 * in the text color. Small interface text, muted; hovered parts get a pill. */
#define STATUS_GAP 15.0f
#define CRUMB_GAP 22.0f
#define CRUMB_PAD 5.0f
#define STATUS_SLOT 16.0f
/* "5h 34% · W 77% · M 12%": the agent's usage limits (msg.h), "" when it said none. Short letters, one per
 * kind of window, the highest of that kind (Antigravity and omp report a 5h and a week per model group or
 * per account): the bar stays narrow however many windows the plan has; every window, by name, is in the
 * item's tooltip (limits_detail), and a click opens Settings > Usage. */
static char limits_said[96];   /* self test */
const char *ui_status_test_limits(void) { return limits_said; }
static bool limits_high;      /* the last made text has one at LIMIT_WARN or more (F11) */
bool ui_status_test_limits_high(void) { return limits_high; }
#define LIMITS_DETAIL 1024    /* the tooltip: each window a line; at the cap the rest are cut (yb_snprintf) */
static char limits_detail[LIMITS_DETAIL];
const char *ui_status_test_limits_detail(void) { return limits_detail; }

#define LIMIT_WARN 80   /* F11: a usage limit at this many percent or more: the item in the warning's color */

/* the kind of a window by its name's first word ("week Gemini Models" is a week): 0 5h, 1 day, 2 week, 3 month; -1 none */
static int limit_kind(const char *name) {
    static const char *const K[][2] = { { "5h", "5h" }, { "day", "1d" }, { "week", "7d" }, { "month", "30d" } };
    size_t n = strcspn(name, " ");
    for (int k = 0; k < 4; k++)
        for (int j = 0; j < 2; j++)
            if (strlen(K[k][j]) == n && !memcmp(name, K[k][j], n)) return k;
    return -1;
}

/* batch 13: from RK_QUOTA (a profile's plan, its sessions' report or its API's answer; a balance when it has no window) */
static void limits_text(const char *agent, char *out, size_t cap) {
    char key[96];
    yb_snprintf(key, sizeof key, "%s", agent);
    const ui_res *r = ui_res_use((yc_rkey){ RK_QUOTA, 0, 0, key }, YC_PRIO_BACKGROUND);
    /* U14: made again only when the limits, the agent or the language changed; not parsed each frame */
    static char made_key[96], made[96];
    static uint64_t made_ver;
    static int made_locale = -1;
    static bool made_ready;
    bool ready = r && r->state == RS_READY && r->blob;
    if (ready == made_ready && (!ready || r->ver == made_ver) && made_locale == yc_tr_locale() && !strcmp(made_key, key)) {
        yb_snprintf(out, cap, "%s", made);
        return;
    }
    made_ready = ready;
    made_ver = ready ? r->ver : 0;
    made_locale = yc_tr_locale();
    yb_snprintf(made_key, sizeof made_key, "%s", key);
    out[0] = 0;
    limits_detail[0] = 0;
    limits_high = false;
    yyjson_doc *d = r && r->state == RS_READY && r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    int most[4] = { -1, -1, -1, -1 }, other = -1;   /* the highest of each kind; of the rest, for a plan with none of the four */
    size_t i, n, at = 0, dat = 0;
    yyjson_val *w;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "windows"), i, n, w) {
        const char *name = yyjson_get_str(yyjson_obj_get(w, "name"));
        double pct = yyjson_get_num(yyjson_obj_get(w, "used_pct"));
        if (!name || pct < 0) continue;
        int used = (int)(pct + 0.5), k = limit_kind(name);
        if (k >= 0) { if (used > most[k]) most[k] = used; }
        else if (used > other) other = used;
        if (dat + 1 < sizeof limits_detail) {
            char nm[96];
            ui_quota_window_name(name, nm, sizeof nm);
            dat += (size_t)yb_snprintf(limits_detail + dat, sizeof limits_detail - dat, "%s%s  %d%%", dat ? "\n" : "", nm, used);
        }
    }
    for (int k = 0; k < 4; k++) {
        if (most[k] < 0 || at + 1 >= cap) continue;
        char part[48];
        if (k == 0) TRF(part, sizeof part, status_limit_5h, TN("n", most[k]));
        else if (k == 1) TRF(part, sizeof part, status_limit_day, TN("n", most[k]));
        else if (k == 2) TRF(part, sizeof part, status_limit_week, TN("n", most[k]));
        else TRF(part, sizeof part, status_limit_month, TN("n", most[k]));
        limits_high |= most[k] >= LIMIT_WARN;
        at += (size_t)yb_snprintf(out + at, cap - at, "%s%s", at ? " \xc2\xb7 " : "", part);
    }
    if (!at && other >= 0) {   /* none of the four (a plain quota): its highest */
        TRF(out, cap, status_limit_other, TN("n", other));
        limits_high = other >= LIMIT_WARN;
        at = strlen(out);
    }
    yyjson_val *b0 = yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(d), "balance"), 0);
    if (!at && b0) ui_quota_money(yyjson_get_num(yyjson_obj_get(b0, "amount")), yyjson_get_str(yyjson_obj_get(b0, "currency")), out, cap);   /* a balance only */
    yyjson_doc_free(d);
    yb_snprintf(limits_said, sizeof limits_said, "%s", out);
    yb_snprintf(made, sizeof made, "%s", out);
}

#define STATUS_ITEMS 10
#define STATUS_CRUMBS 8

enum { SB_NONE = 0, SB_GEAR, SB_LOCK, SB_TERMINAL, SB_RUNNING, SB_BRANCH, SB_LIMITS, SB_ENV, SB_DESK, SB_SRVF, SB_COUNT };

typedef struct {
    char items[STATUS_ITEMS][96];
    float fade[STATUS_ITEMS];     /* an item's text that just changed fades in: 0..1 */
    int nitems;
    char crumbs[STATUS_CRUMBS][128];
    int ncrumbs;
    bool lock, locked, generated;   /* generated (P5a): a bot home's AGENTS.md, CLAUDE.md: locked for good */
    bool terminal, terminal_on;   /* the terminal's switch (a thread to open it in), and whether it shows */
    int running_item;             /* the item that counts running agents, -1 none: a click lists them */
    int branch_item;              /* the branch, -1 none: drawn with its icon and a chevron, a click opens the branch card */
    bool branch_wt;               /* worktree step 3: the folder is a thread's worktree: the worktree icon instead of the branch's */
    int warn_item;                /* F11: the usage limits at LIMIT_WARN or more, -1 none: in the warning's color */
    int limits_item;              /* the usage limits, -1 none: their windows in a tooltip, a click opens Settings > Usage */
    int desk_item;                /* plan 19: this computer's desktop viewed now, -1 none: in the warning's color, a click lists who */
    int srvf_item;                /* plan 22: files on their way to or from servers, -1 none: a click opens them */
    bool branch_open;
    char env[64];         /* batch 9: the environment chooser, first at the left ("Local" on this computer) */
    bool env_remote, env_open;
    char envq[32];        /* a remote one's path and round trip, short ("UDP 140ms"); "" none (env.c ui_env_quality) */
    bool envq_warn;       /* slow (past ENVQ_SLOW_MS) or not answering: in the warning's color */
    float envq_fade;      /* its text just changed (another path): fades in, 0..1 */
    int hover;            /* SB_* under the pointer */
} status_paint;

static cui_rect sb_hits[SB_COUNT];   /* where the clickable parts were drawn, for the next frame */

#define ENVQ_SLOW_MS 300   /* a remote environment's round trip past it: its number in the warning's color */

/* a remote environment's path, short (the status bar) and in full (the card, with what it means) */
static const char *env_path_short(int path) {
    switch (path) {
    case UI_PATH_SSH: return TR(env_q_ssh);
    case UI_PATH_UDP: return TR(env_q_udp);
    case UI_PATH_WS: return TR(env_q_ws);
    default: return TR(env_q_direct);
    }
}

static void env_card_row(cui_ctx *ui, const char *label, const char *value, bool warn) {
    cui_row(ui, .width = CUI_FILL, .gap = 12) {
        cui_box(ui, .width = CUI_PX(96)) { kit_text(ui, label, .small = true, .tone = KIT_TONE_MUTED); }
        cui_box(ui, .width = CUI_FILL) { kit_text(ui, value, .small = true, .tone = warn ? KIT_TONE_WARNING : KIT_TONE_TEXT); }
    }
}

static void env_ms_text(char *out, size_t cap, int ms) {
    if (ms < 0) yb_snprintf(out, cap, "%s", TR(env_q_unknown));
    else yb_snprintf(out, cap, "%d ms", ms);
}

/* the hover card over the environment's part of the status bar: how it is reached, both round trips, the last change
 * of path, and what each means; the click still opens the environments (the menu) */
static bool env_card_built;   /* (self test: the card built last frame) */
cui_rect ui_chrome_test_env_rect(void) { return sb_hits[SB_ENV]; }
bool ui_chrome_test_env_card(void) { return env_card_built; }

static void env_card(cui_ctx *ui, cui_rect anchor) {
    ui_env_q q;
    env_card_built = false;
    if (!ui_env_quality(&q) || !q.path) return;
    kit_hover_card_rect(ui, "env-card", anchor, 320) {
        env_card_built = true;
        const char *title = q.path == UI_PATH_SSH ? TR(env_q_ssh_long) : q.path == UI_PATH_UDP ? TR(env_q_udp_long)
                          : q.path == UI_PATH_WS ? TR(env_q_ws_long) : q.path == UI_PATH_P2P ? TR(env_q_p2p_long) : TR(env_q_direct_long);
        const char *about = q.path == UI_PATH_SSH ? TR(env_q_ssh_about) : q.path == UI_PATH_UDP ? TR(env_q_udp_about)
                          : q.path == UI_PATH_WS ? TR(env_q_ws_about) : q.path == UI_PATH_P2P ? TR(env_q_p2p_about) : TR(env_q_direct_about);
        cui_column(ui, .width = CUI_FILL, .gap = 6) {
            kit_text(ui, title);
            char v[64];
            if (q.path != UI_PATH_SSH) {
                env_ms_text(v, sizeof v, q.net_ms);
                env_card_row(ui, TR(env_q_net), v, q.net_ms > ENVQ_SLOW_MS);
            }
            env_ms_text(v, sizeof v, q.app_ms);
            env_card_row(ui, TR(env_q_app), q.stuck ? TR(env_q_stuck) : v, q.stuck || q.app_ms > ENVQ_SLOW_MS);
            if (q.prev_path && q.changed_at > 0) {
                char at[16], line[160];
                struct tm tm;
                yb_localtime((int64_t)q.changed_at, &tm);
                strftime(at, sizeof at, "%H:%M", &tm);
                TRF(line, sizeof line, env_q_switched, TS("at", at), TS("from", env_path_short(q.prev_path)), TS("to", env_path_short(q.path)));
                env_card_row(ui, TR(env_q_change), line, false);
            }
            if (q.udp_bad) {   /* why it is not on UDP: the signs that added up, when UDP is tried again */
                char why[256] = "", line[320];
                static const struct { int bit; int tr; } SIGNS[] = { { UI_UDPBAD_NO_RTT, TR_env_q_why_no_rtt }, { UI_UDPBAD_PEER, TR_env_q_why_peer },
                    { UI_UDPBAD_PEER_LONG, TR_env_q_why_peer_long }, { UI_UDPBAD_SILENT, TR_env_q_why_silent }, { UI_UDPBAD_LOSS, TR_env_q_why_loss } };
                for (size_t i = 0; i < sizeof SIGNS / sizeof *SIGNS; i++)
                    if (q.udp_bad & SIGNS[i].bit) {
                        size_t l = strlen(why);
                        yb_snprintf(why + l, sizeof why - l, "%s%s", l ? TR(env_q_why_sep) : "", yc_tr(SIGNS[i].tr));
                    }
                env_card_row(ui, TR(env_q_why), why, false);
                char at[16] = "";
                if (q.udp_bad_at > 0) { struct tm tm; yb_localtime(q.udp_bad_at, &tm); strftime(at, sizeof at, "%H:%M", &tm); }
                TRF(line, sizeof line, env_q_udp_again, TS("at", at), TN("min", (q.udp_again_s + 59) / 60));
                env_card_row(ui, TR(env_q_udp_row), line, false);
            }
            kit_separator(ui);
            kit_text(ui, about, .small = true, .tone = KIT_TONE_MUTED);
            kit_text(ui, TR(env_q_numbers), .small = true, .tone = KIT_TONE_DIM);
            kit_text(ui, TR(env_q_click), .small = true, .tone = KIT_TONE_DIM);
        }
    }
}

#define terminal_mark kit_icon_terminal

static float stable_width(cui_ctx *ui, const char *text) {
    static float widest = -1;
    if (widest < 0) {
        widest = 0;
        for (char d = '0'; d <= '9'; d++) {
            float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, &d, 1).width;
            if (w > widest) widest = w;
        }
    }
    float w = 0;
    for (const char *p = text; *p;) {
        if (*p >= '0' && *p <= '9') { w += widest; p++; continue; }
        const char *q = p + 1;
        while (*q && !(*q >= '0' && *q <= '9')) q++;
        w += cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, p, (int)(q - p)).width;
        p = q;
    }
    return w;
}

static void paint_status(cui_ctx *ui, cui_rect bar, void *user) {
    const status_paint *s = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect(ui, bar, CUI_CORNERS(0), kit_c(p->frame_bg));
    float ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, bar.y, bar.h), icy = kit_icon_center_y(ui, KIT_FONT_SMALL, bar.y, bar.h);
    float right = bar.x + bar.w - 14;
    /* the gear, always at the right end */
    float slot = right - STATUS_SLOT;
    cui_rect pill = { slot - CRUMB_PAD, bar.y + 4, STATUS_SLOT + 2 * CRUMB_PAD, bar.h - 8 };
    if (s->hover == SB_GEAR) cui_draw_rect(ui, pill, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
    kit_icon_gear(ui, slot + STATUS_SLOT / 2, bar.y + bar.h / 2, kit_c(s->hover == SB_GEAR ? p->text : p->text_muted));
    sb_hits[SB_GEAR] = pill;
    right -= STATUS_SLOT + STATUS_GAP;
    sb_hits[SB_TERMINAL] = (cui_rect){ 0, 0, 0, 0 };
    if (s->terminal) {   /* the terminal's switch, by the gear */
        slot = right - STATUS_SLOT;
        pill = (cui_rect){ slot - CRUMB_PAD, bar.y + 4, STATUS_SLOT + 2 * CRUMB_PAD, bar.h - 8 };
        if (s->hover == SB_TERMINAL || s->terminal_on) cui_draw_rect(ui, pill, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
        terminal_mark(ui, slot + STATUS_SLOT / 2, bar.y + bar.h / 2, kit_c(s->hover == SB_TERMINAL || s->terminal_on ? p->text : p->text_muted));
        sb_hits[SB_TERMINAL] = pill;
        right -= STATUS_SLOT + STATUS_GAP;
    }
    sb_hits[SB_LOCK] = (cui_rect){ 0, 0, 0, 0 };
    if (s->lock) {
        slot = right - STATUS_SLOT;
        pill = (cui_rect){ slot - CRUMB_PAD, bar.y + 4, STATUS_SLOT + 2 * CRUMB_PAD, bar.h - 8 };
        if (s->hover == SB_LOCK || s->locked) cui_draw_rect(ui, pill, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
        ui_icon_status_lock(ui, slot + STATUS_SLOT / 2, bar.y + bar.h / 2, !s->locked,
                            kit_c(s->locked || s->hover == SB_LOCK ? p->text : p->text_muted));
        sb_hits[SB_LOCK] = pill;
        right -= STATUS_SLOT + STATUS_GAP;
    }
    sb_hits[SB_RUNNING] = sb_hits[SB_BRANCH] = sb_hits[SB_LIMITS] = sb_hits[SB_DESK] = sb_hits[SB_SRVF] = (cui_rect){ 0, 0, 0, 0 };
    for (int i = s->nitems - 1; i >= 0; i--) {   /* right aligned in their stable width */
        float w = stable_width(ui, s->items[i]), cw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s->items[i], -1).width;
        if (i == s->branch_item) {   /* the branch: its icon, the name, a chevron; a pill on hover */
            float bw = 14 + cw + 4 + 10;
            right -= bw;
            cui_rect bp = { right - CRUMB_PAD, bar.y + 4, bw + 2 * CRUMB_PAD, bar.h - 8 };
            bool on = s->hover == SB_BRANCH || s->branch_open;
            if (on) cui_draw_rect(ui, bp, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
            kit_color bc = on ? p->text : p->text_muted;
            cui_color c = kit_c(kit_alpha(bc, bc.a * s->fade[i]));
            if (s->branch_wt) kit_icon_worktree(ui, right + 5, icy, c);
            else kit_icon_branch(ui, right + 5, icy, c);
            cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right + 14, ty }, c, s->items[i], -1);
            kit_icon_chevron(ui, right + 14 + cw + 8, icy, 5, 1.57079633f, kit_c(p->text_dim));
            sb_hits[SB_BRANCH] = bp;
            right -= STATUS_GAP;
            continue;
        }
        right -= w;
        int hit = i == s->running_item ? SB_RUNNING : i == s->limits_item ? SB_LIMITS : i == s->desk_item ? SB_DESK : i == s->srvf_item ? SB_SRVF : SB_NONE;
        if (hit) {   /* the running agents (a click lists them), the usage limits: a pill on hover */
            cui_rect rp = { right + w - cw - CRUMB_PAD, bar.y + 4, cw + 2 * CRUMB_PAD, bar.h - 8 };
            if (s->hover == hit) cui_draw_rect(ui, rp, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
            sb_hits[hit] = rp;
        }
        kit_color ic = i == s->warn_item || i == s->desk_item ? p->warning : hit && s->hover == hit ? p->text : p->text_muted;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right + w - cw, ty }, kit_c(kit_alpha(ic, ic.a * s->fade[i])), s->items[i], -1);
        right -= STATUS_GAP;
    }
    /* the environment, first: its name and a chevron; a pill on hover or while its menu is open */
    float x = bar.x + 14, limit = right - 16 + STATUS_GAP;
    {
        float ew = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s->env, -1).width, max = (limit - x) * 0.4f;
        float qw = s->envq[0] ? cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s->envq, -1).width + 8 : 0;
        if (qw > max * 0.5f) qw = 0;   /* (a narrow window: the name first; the card still tells) */
        if (ew > max - 18 - qw) ew = max - 18 - qw > 0 ? max - 18 - qw : 0;
        cui_rect ep = { x - CRUMB_PAD, bar.y + 4, ew + qw + 16 + 2 * CRUMB_PAD, bar.h - 8 };
        bool on = s->hover == SB_ENV || s->env_open;
        if (on) cui_draw_rect(ui, ep, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->hover));
        kit_color ec = s->env_remote ? p->accent : on ? p->text : p->text_muted;
        cui_push_clip(ui, (cui_rect){ x, bar.y, ew, bar.h });
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, ty }, kit_c(ec), s->env, -1);
        cui_pop_clip(ui);
        if (qw > 0) {   /* the path and its round trip, after the name */
            kit_color qc = s->envq_warn ? p->warning : p->text_muted;
            cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x + ew + 8, ty }, kit_c(kit_alpha(qc, qc.a * s->envq_fade)), s->envq, -1);
        }
        kit_icon_chevron(ui, x + ew + qw + 9, icy, 5, 1.57079633f * 3, kit_c(p->text_dim));
        sb_hits[SB_ENV] = ep;
        x += ew + qw + 16 + CRUMB_GAP;
    }
    /* the path */
    cui_push_clip(ui, (cui_rect){ bar.x, bar.y, limit - bar.x > 0 ? limit - bar.x : 0, bar.h });
    for (int i = 0; i < s->ncrumbs; i++) {
        if (i) {
            kit_icon_chevron(ui, x + CRUMB_GAP / 2, icy, 6.5f, 0, kit_c(p->text_dim));
            x += CRUMB_GAP;
        }
        bool last = i + 1 == s->ncrumbs;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, ty }, kit_c(last ? p->text : p->text_muted), s->crumbs[i], -1);
        x += cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s->crumbs[i], -1).width;
    }
    cui_pop_clip(ui);
}

static bool status_file;   /* self test: the file's items were in the bar last frame */
bool ui_chrome_test_status_file(void) { return status_file; }

static bool status_wt;   /* self test: the status bar's branch drawn as a worktree's last frame */
bool ui_chrome_test_status_wt(void) { return status_wt; }

static void status_bar(cui_ctx *ui) {
    ui_res_use((yc_rkey){ RK_AGENTOPTS, 0, 0, "pick:" }, YC_PRIO_BACKGROUND);   /* the person's last agent, there when a draft is made (actions.c) */
    status_file = false;
    status_paint s;
    memset(&s, 0, sizeof s);
    s.running_item = s.branch_item = s.warn_item = s.limits_item = s.desk_item = s.srvf_item = -1;
    int viewed = ui_desk_viewers();   /* plan 19: first at the right, while someone views this computer's desktop */
    if (viewed > 0) { s.desk_item = s.nitems; TRF(s.items[s.nitems++], sizeof s.items[0], desk_viewed, TN("n", viewed)); }
    const char *srvf = NULL;
    char srvf_words[96];
    ui_srvfiles_status(srvf_words, sizeof srvf_words, &srvf);   /* plan 22: whatever is shown */
    if (srvf_words[0]) { s.srvf_item = s.nitems; yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "%s", srvf_words); }
    s.branch_open = ui_branch_card_open(ui);
    ui_tab *tab = ui_tab_active();
    /* what the status bar tells of is what shows: C's page is its thread, and a file or a diff only
     * while the panel shows it (closed, or on the terminal, the file's line and encoding go) and the
     * person is in the panel (M.panel_front: back in the page, its thread's agent again) */
    bool page = ui_lay()->thread_page, panel_tab = !page || (M.panel_open && !M.panel_term && ui_cpage_panel_front());
    if (tab && (tab->kind == TAB_THREAD || !panel_tab)) tab = page ? NULL : tab;
    int64_t sroot = tab ? tab->root : model_current_root();   /* the folder it tells of; its thread, when one is in front */
    ui_thread *t = model_thread(!page && tab && tab->thread ? tab->thread : M.selected);
    if (t && t->root != sroot) t = NULL;
    ui_project *pr = model_root_project(sroot);
    const char *branch = model_root_branch(sroot);
    ui_env_label(s.env, sizeof s.env);   /* batch 9: the environment chooser, the bar's first thing */
    s.env_remote = M.env[0] != 0;
    ui_env_q eq;
    if (ui_env_quality(&eq) && eq.path) {   /* how it is reached, one number; the whole in the hover card (env_card) */
        if (eq.shown_ms >= 0) yb_snprintf(s.envq, sizeof s.envq, "%s %dms", env_path_short(eq.path), eq.shown_ms);
        else yb_snprintf(s.envq, sizeof s.envq, "%s", env_path_short(eq.path));
        s.envq_warn = eq.stuck || eq.shown_ms > ENVQ_SLOW_MS;
        s.envq_fade = kit_ease_progress(ui, eq.path == UI_PATH_UDP ? "envq-udp" : eq.path == UI_PATH_WS ? "envq-ws" : eq.path == UI_PATH_SSH ? "envq-ssh" : "envq-direct", true);
    }
    s.env_open = cui_popover_is_open(ui, "env-menu");
    if (pr) yb_snprintf(s.crumbs[s.ncrumbs++], sizeof s.crumbs[0], "%s", pr->name);
    kit_doc_status d;
    int ticking = -1;   /* the item that counts seconds */
    int busy = 0;   /* the design's first item on the right, whatever the tab: the agents running anywhere */
    for (int i = 0; i < M.nthreads; i++) {
        busy += ui_thread_busy(M.threads[i]);
        if (M.threads[i]->root == sroot && M.threads[i]->worktree) s.branch_wt = true;
    }
    status_wt = s.branch_wt;
    if (busy) {
        s.running_item = s.nitems;
        TRF(s.items[s.nitems++], sizeof s.items[0], status_running, TN("n", busy));
    }
    if (ui_term_root()) { s.terminal = true; s.terminal_on = ui_term_shown(); }   /* the terminal panel's switch */
    if (tab && tab->kind == TAB_FILE && tab->path) {
        if (branch) { s.branch_item = s.nitems; yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "%s", branch); }
        /* the file's path, a part per folder */
        char path[1024];
        yb_snprintf(path, sizeof path, "%s", tab->path);
        for (char *part = strtok(path, "/"); part && s.ncrumbs < STATUS_CRUMBS; part = strtok(NULL, "/"))
            yb_snprintf(s.crumbs[s.ncrumbs++], sizeof s.crumbs[0], "%s", part);
        if (kit_editor_status(&d)) {
            status_file = true;
            if (d.selected) TRF(s.items[s.nitems++], sizeof s.items[0], status_position_selected, TN("line", d.line), TN("col", d.col), TN("n", d.selected));
            else yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "%d:%d", d.line, d.col);
            yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "%s", d.crlf ? "CRLF" : "LF");
            yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "UTF-8");
            if (d.tabs) TRF(s.items[s.nitems++], sizeof s.items[0], status_tab_size, TN("n", d.indent));
            else TRF(s.items[s.nitems++], sizeof s.items[0], status_spaces, TN("n", d.indent));
            yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "%s", d.language);
            if ((d.errors || d.warnings) && s.nitems < STATUS_ITEMS)   /* lint: "✕ 2 ⚠ 1" */
                yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "\xe2\x9c\x95 %d  \xe2\x9a\xa0 %d", d.errors, d.warnings);
            s.lock = d.can_lock || d.generated;
            s.generated = d.generated;
            s.locked = d.read_only;
        }
    } else if (t) {
        yb_snprintf(s.crumbs[s.ncrumbs++], sizeof s.crumbs[0], "%s", tab && tab->kind == TAB_DIFF ? TR(common_changes) : t->title ? t->title : TR(common_thread));
        if (t->branch) { s.branch_item = s.nitems; yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "%s", t->branch); }
        /* a thread: its agent, model, how much of the context is used, and how long this turn has run */
        if (t->agent) {
            const ui_agent *a = model_agent(t->agent);
            yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "%s", a ? a->name : t->agent);
        }
        for (int i = 0; i < t->nconfigs && s.nitems < STATUS_ITEMS; i++) {
            const ui_config *c = &t->configs[i];
            if (!c->category || strcmp(c->category, "model") || c->selected < 0 || c->selected >= c->nchoices) continue;
            yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "%s", c->names && c->names[c->selected] ? c->names[c->selected] : c->current ? c->current : "");
            break;
        }
        if (t->size > 0 && s.nitems < STATUS_ITEMS) TRF(s.items[s.nitems++], sizeof s.items[0], status_context, TN("n", (long long)t->used * 100 / t->size));
        if (t->agent && s.nitems < STATUS_ITEMS) {   /* its account's usage limits, as the agent last said (RK_AGENTOPTS "limits:") */
            limits_text(t->agent, s.items[s.nitems], sizeof s.items[0]);
            if (s.items[s.nitems][0]) { if (limits_high) s.warn_item = s.nitems; s.limits_item = s.nitems++; }
        }
        if (ui_thread_busy(t) && t->started > 0 && s.nitems < STATUS_ITEMS) {
            int secs = (int)(yb_now() - t->started);   /* started is on yb_now's clock (model.c) */
            if (secs < 0) secs = 0;
            ticking = s.nitems;
            if (secs >= 60) TRF(s.items[s.nitems++], sizeof s.items[0], status_elapsed, TN("m", secs / 60), TN("s", secs % 60));
            else yb_snprintf(s.items[s.nitems++], sizeof s.items[0], "%ds", secs);
            cui_request_wakeup(ui, 1);
        }
    }
    /* an item whose text changed (another tab, another file, the line moved on) fades in over 150 ms;
     * the caret's place, changing as one types, does not */
    static char was[STATUS_ITEMS][96];
    static double changed[STATUS_ITEMS];
    double now = yb_now();
    for (int i = 0; i < STATUS_ITEMS; i++) {
        const char *it = i < s.nitems ? s.items[i] : "";
        bool caret = it[0] >= '0' && it[0] <= '9' && strchr(it, ':') && !strstr(it, "context");
        if (strcmp(was[i], it)) {
            bool both_carets = caret && was[i][0] >= '0' && was[i][0] <= '9' && strchr(was[i], ':');
            if (!both_carets && it[0] && i != ticking && i != s.srvf_item) changed[i] = now;   /* (nor the seconds: nine frames of fading for each; a transfer's numbers go on changing) */
            yb_snprintf(was[i], sizeof was[i], "%s", it);
        }
        float k = (float)((now - changed[i]) / 0.15);
        s.fade[i] = k >= 1 ? 1 : k < 0 ? 0 : k;
        if (k < 1) cui_request_wakeup(ui, 0);
    }
    cui_vec2 m = cui_mouse_pos(ui);
    for (int h = SB_GEAR; h < SB_COUNT; h++) {
        cui_rect r = sb_hits[h];
        if (r.w > 0 && m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h) s.hover = h;
    }
    cui_canvas_result r = kit_painted(ui, "status", CUI_FILL, CUI_PX(KIT_STATUS), paint_status, &s, sizeof s);
    ui_dock_bottom(ui, cui_get_rect(ui, cui_make_id(ui, "status")));   /* batch 14: the project Dock's handle, in the middle (the Dock: ui_dock_layer) */
    if (s.hover == SB_LOCK) kit_tooltip_rect(ui, s.generated ? TR(editor_bot_generated) : s.locked ? TR(status_read_only) : TR(status_make_read_only), UI_K_NONE, sb_hits[SB_LOCK]);
    if (s.hover == SB_GEAR) kit_tooltip_rect(ui, TR(settings_title), UI_K_SETTINGS, sb_hits[SB_GEAR]);
    if (r.clicked && s.hover == SB_GEAR) ui_settings_open(-1);
    if (r.clicked && s.hover == SB_LOCK) kit_editor_toggle_lock();
    if (s.hover == SB_TERMINAL) kit_tooltip_rect(ui, TR(cmd_terminal), UI_K_TERMINAL, sb_hits[SB_TERMINAL]);
    if (r.clicked && s.hover == SB_TERMINAL) ui_toggle_terminal(ui_term_root());
    if (r.clicked && s.hover == SB_RUNNING) cui_popover_toggle(ui, "running");
    if (r.hovered && s.hover == SB_DESK) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (r.clicked && s.hover == SB_DESK) cui_popover_toggle(ui, "desk-viewers");
    ui_desk_viewers_menu(ui, "desk-viewers", sb_hits[SB_DESK]);
    if (s.hover == SB_SRVF) kit_tooltip_rect(ui, TR(srvf_status_tip), UI_K_NONE, sb_hits[SB_SRVF]);
    if (r.hovered && s.hover == SB_SRVF) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (r.clicked && s.hover == SB_SRVF && srvf) ui_srvfiles_open(srvf);
    if (s.hover == SB_LIMITS && limits_detail[0]) kit_tooltip_rect(ui, limits_detail, UI_K_NONE, sb_hits[SB_LIMITS]);
    if (r.hovered && s.hover == SB_LIMITS) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (r.clicked && s.hover == SB_LIMITS) ui_settings_open(SET_PAGE_USAGE);
    if (r.hovered && s.hover == SB_BRANCH) cui_set_cursor(ui, CUI_CURSOR_HAND);
    ui_branch_card(ui, sroot, sb_hits[SB_BRANCH], r.clicked && s.hover == SB_BRANCH);
    if (s.envq[0] && !s.env_open) env_card(ui, sb_hits[SB_ENV]);   /* a remote one: how it is reached, in full */
    else if (s.hover == SB_ENV && !s.env_open) kit_tooltip_rect(ui, TR(env_list_title), UI_K_NONE, sb_hits[SB_ENV]);
    if (r.hovered && s.hover == SB_ENV) cui_set_cursor(ui, CUI_CURSOR_HAND);
    if (r.clicked && s.hover == SB_ENV) cui_popover_toggle(ui, "env-menu");
    ui_env_menu(ui, "env-menu", sb_hits[SB_ENV]);
    if (kit_popover_begin_ex(ui, "running", &(kit_popover_opts){ .placement = CUI_PLACE_TOP_END, .width = 280, .anchor = sb_hits[SB_RUNNING] })) {   /* the running threads, over their item */
        for (int i = 0; i < M.nthreads; i++) {
            ui_thread *rt = M.threads[i];
            if (!ui_thread_busy(rt)) continue;
            const ui_project *rp = model_project(rt->project);
            cui_push_id_int(ui, (int)rt->id);
            if (kit_menu_item(ui, rt->title ? rt->title : TR(common_thread),
 .shortcut = rp ? rp->name : NULL)) {
                ui_select_thread(rt->id);
                cui_popover_close(ui, "running");
            }
            cui_pop_id(ui);
        }
        kit_popover_end(ui);
    }
}

/* ---- the frame ---- */

/* the sidebar's width within Winc's bounds (theme.rs MIN_PANEL_WIDTH, layout.rs): at least
 * KIT_PANEL_MIN, and the main card keeps 320 */
static float sidebar_clamp(float w, float vw) {
    if (w > vw - 320) w = vw - 320;
    if (w < KIT_PANEL_MIN) w = KIT_PANEL_MIN;
    return (float)(int)(w + 0.5f);
}

/* (the gaps between the cards, dragged, are ui/layout/split.c's) */

/* self test: the middle of the gap above the terminal panel, and the panel's height now */
float ui_term_test_split_y(cui_ctx *ui, float *height) {
    float vh = cui_viewport_size(ui).y;
    float th = ui_term_panel_height(vh - KIT_TOP_INSET - KIT_STATUS - KIT_GAP);
    *height = th;
    return vh - KIT_STATUS - th - KIT_GAP / 2;
}

int ui_term_test_squeezed(void) { return kit_split_test_squeezed("term-card"); }
float ui_term_test_squeeze_span(void) { return kit_split_test_span("term-card"); }

/* ---- the window's parts that the layouts' trees put together (ui/layout/presets.c) ---- */

/* the sidebar's card beside the main column (ui/layout/split.c): laid out at its full width, revealed as it grows
 * (160 ms); the gap after it dragged for its width; the main column's width fixed, so content that asks for more
 * does not push the card past the window */
void ui_frame_row(cui_ctx *ui, cui_box *b) {   /* the rail (when it shows) beside the sidebar's split */
    (void)ui;
    *b = (cui_box){ .dir = CUI_ROW, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH };
}

void ui_frame_sidebar_split(cui_ctx *ui, kit_split_opts *o) {
    float vw = cui_viewport_size(ui).x - ui_dock_rail_width(ui);   /* (the rail's column, beside it) */
    float sw = sidebar_clamp(M.sidebar_width > 0 ? M.sidebar_width : KIT_PANEL_WIDTH, vw);
    float ks = kit_fold_progress(ui, "sidebar-shown", M.sidebar_shown);
    float card_w = sw - KIT_MARGIN - KIT_GAP / 2;
    *o = (kit_split_opts){ .box = { .pad_top = win_titlebar() ? 0 : KIT_MARGIN, .pad_x = KIT_MARGIN }, .sized_first = true,
                          .total = vw - 2 * KIT_MARGIN, .size = card_w, .k = ks, .div = KIT_DIV_GAP, .gap = KIT_GAP,
                          .div_id = "sidebar-split", .drag = &M.sidebar_width, .drag_from = sw, .drag_min = KIT_PANEL_MIN,
                          .drag_max = vw - 320, .drag_round = true,
                          .side = { .id = "sidebar-card", .bg = CUI_COLOR_SURFACE, .radius = KIT_RADIUS_CARD }, .other_px = true,
                          .float_below = ui_lay()->sidebar_floats_below, .float_open = &M.sidebar_shown };
}

/* the sidebar's top: its bar (A, the workbench), or under the window's own title bar a little room (C) */
void ui_frame_sidebar_top(cui_ctx *ui) {
    if (win_titlebar() && !ui_lay()->sidebar_bar) cui_gap(ui, 6);
    else sidebar_top_bar(ui);
}

/* the terminal's card under the content's, the gap above it dragged for its height. Maximized, the terminal takes
 * the content's place; maximizing and restoring take 220 ms on an ease (kit_ease_progress): the terminal's card
 * grows to the column's height (its rows follow, as when the gap is dragged), the content's card above shrinks to
 * nothing, laid out at its own height, clipped and fading out, so it does not reflow */
static int64_t term_shown;   /* the root whose terminals the split shows this frame, 0 none */
float ui_main_card_h;        /* (this frame's: the main card above the terminal) */
void ui_frame_term_split(cui_ctx *ui, kit_split_opts *o) {
    float kt = kit_fold_progress(ui, "terminal-shown", M.term_open);
    int64_t tt = (M.term_open || kt > 0.002f) && !ui_term_in_panel() ? ui_term_root() : 0;   /* C: the panel's tab, unless at the bottom */
    float column_h = cui_viewport_size(ui).y - KIT_TOP_INSET - KIT_STATUS;
    float km = tt ? kit_ease_progress(ui, "terminal-max", M.term_open && ui_term_panel_maximized()) : 0;
    float th_user = tt ? ui_term_panel_height(column_h - KIT_GAP) : 0;
    term_shown = tt;
    /* the main card's height above the terminal (the remote desktop's page is built to it: a picture's box of its own
     * size grows its parent, ui/desk/deskui.c) */
    ui_main_card_h = column_h - (tt ? (km >= 0.998f ? column_h : (th_user + KIT_GAP) * kt) : 0);
    *o = (kit_split_opts){ .vertical = true, .total = column_h, .size = th_user, .k = tt ? kt : 0, .kmax = km,
                          .whole = tt && km >= 0.998f, .div = KIT_DIV_GAP, .gap = KIT_GAP, .div_id = "term-split",
                          .drag = &M.term_height, .drag_from = roundf(th_user), .drag_min = 96,
                          .drag_max = column_h - KIT_GAP - 120, .drag_back = true,
                          .side = { .id = "term-card", .bg = CUI_COLOR_SURFACE, .radius = KIT_RADIUS_CARD },
                          .other = { .id = "main-card", .bg = CUI_COLOR_SURFACE, .radius = KIT_RADIUS_CARD, .clip = true },
                          .other_fill = true };
}

void ui_frame_term(cui_ctx *ui) {
    const kit_split_info *i = kit_split_now();
    ui_term_panel(ui, term_shown, roundf(i ? i->len : 0));
}

/* the main card's top: its bar (A); with the page's own bars, the sidebar's toggle and back and forward while the
 * sidebar is hidden and there is no title bar of the window's own for them */
/* the left end of the bar of a page that covers the content (desk/rtools.c): what the main content's bar has there, while
 * the sidebar is closed */
void ui_frame_page_left(cui_ctx *ui) {
    if (M.sidebar_shown || win_titlebar()) { cui_box(ui, .width = CUI_PX(4)) {} return; }
    float x = toggle_x() - KIT_MARGIN;
    if (x > 0) ui_drag_area(ui, "drag-page-t", CUI_PX(x));
    if (ui_icon_button(ui, "sidebar-show-page", ICON_SIDEBAR_CLOSED, KIT_BUTTON, TR(cmd_sidebar))) M.sidebar_shown = true;
}

void ui_frame_main_top(cui_ctx *ui) {
    if (!ui_lay()->own_bars) main_top_bar(ui);
    else if (!M.sidebar_shown && !win_titlebar())
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .align = CUI_ALIGN_CENTER, .pad_right = 8, .gap = KIT_TAB_GAP) {
            float x = toggle_x() - KIT_MARGIN;
            if (x > 0) ui_drag_area(ui, "drag-t", CUI_PX(x));
            if (ui_icon_button(ui, "sidebar-show", ICON_SIDEBAR_CLOSED, KIT_BUTTON, TR(cmd_sidebar))) M.sidebar_shown = true;
            nav_buttons(ui, "main");
            ui_drag_area(ui, "drag-r", CUI_FILL);
        }
}

/* the window: its title bar, the layout's tree (ui_lay()), the status bar */
void ui_window(cui_ctx *ui) {
    float frame_border = 0;
#if !defined(__APPLE__) && !defined(_WIN32)
    /* X11 borderless windows have no DWM frame border: keep a crisp 1px edge while neither maximized nor fullscreen */
    if (cui_app_window_state(NULL) == CUI_WINDOW_NORMAL) frame_border = 1.0f;
#endif
    /* a stack: the window, and over it the bottom Dock (a layer of it, not a popover: dock.c) */
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND,
                   .border = frame_border, .border_color = kit_c(kit_pal()->separator)) {
            if (win_titlebar()) win_caption_bar(ui);
            ui_layout_build(ui, ui_lay()->tree);
            status_bar(ui);
        }
        ui_dock_layer(ui);
        dockhint(ui);
        ui_dock_lift(ui);   /* what is dragged in it, over all of it */
    }
}
