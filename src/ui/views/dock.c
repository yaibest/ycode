/* The project Dock (batch 14, docs/design/product/project-dock.md): the projects as tiles (kit_tile) showing what their
 * threads are at (EV_PROJECT_SUMMARY), in one of two places: the rail, a column beside the sidebar (here, D4), or the
 * bottom Dock that comes up from the status bar's middle (D5). Which one the layout's setting says (ui_dock_mode); A
 * may have none, the workbench always one, C none. A click on a tile goes to the project's thread waiting longest
 * for the person, else as its row in the thread list does; the hover card lists what waits and what failed. Bots'
 * folders are not in it (they are the Bots section's). */
#include "ui/ui_internal.h"
#include "ui/kit/tilefx.h"
#include "proto/link.h"
#include <ctype.h>
#include <stdio.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define RAIL_W 52.0f        /* the rail's column */
#define RAIL_ROW 46.0f      /* a tile's row in it */
#define RAIL_TILE 34.0f
#define RAIL_TOP (UI_TOP_INSET + UI_TOP_BAR)   /* under the sidebar's top bar (the window's buttons are up there) */
#define CARD_DELAY 0.3      /* the hover card after resting this long on a tile */
#define DRAG_AFTER 4.0f     /* a press moved this far is a drag */
#define UI_DOCK_PROJECTS TILE_KEYS   /* projects shown; past it they are not (the thread list has them all) */

/* ---- which Dock, if any ---- */

int ui_dock_mode(cui_ctx *ui) {
    const ui_layout *L = ui_lay();
    if (L->dock == UI_DOCK_NEVER) return UI_DOCK_NONE;
    int pick = L->dock == UI_DOCK_ALWAYS ? ui_pref(PREF_DOCK_BENCH) + 1 : ui_pref(PREF_DOCK_IDE);   /* the workbench's has no "off" */
    bool floats = L->sidebar_floats_below > 0 && cui_viewport_size(ui).x - 2 * UI_MARGIN < L->sidebar_floats_below;
    switch (pick) {
    case 1: return UI_DOCK_RAIL;
    case 2: return UI_DOCK_BOTTOM;
    case 3: return M.sidebar_shown && !floats ? UI_DOCK_RAIL : UI_DOCK_BOTTOM;
    default: return UI_DOCK_NONE;
    }
}

/* ---- the projects in it, their tiles ---- */

static bool docked(const ui_project *p) { return !p->bot; }

static void initials(const char *name, char out[8]) {
    int n = 0;
    for (const char *s = name ? name : ""; *s && n < 2; s++)
        if (isalnum((unsigned char)*s)) out[n++] = (char)toupper((unsigned char)*s);
    if (!n) out[n++] = '#';
    out[n] = 0;
}

static void tile_of(cui_ctx *ui, const ui_project *p, kit_tile *t, bool hovered, cui_color under) {
    memset(t, 0, sizeof *t);
    t->key = p->id;
    t->state = tile_state(p->sum_running, p->sum_waiting, p->sum_review, p->sum_error, p->sum_unseen);
    t->count = p->sum_waiting;
    t->color = ui_badge_color(p);
    initials(p->name, t->initials);
    const ui_project *cur = model_current_project();
    t->active = cur && cur->id == p->id;
    t->hovered = hovered;
    t->sideways = true;
    t->under = under;
    kit_tile_prepare(ui, t);
}

/* where a click on it goes: its thread waiting longest for the person (the summary's first "w" line), else as its row */
void ui_dock_open(int64_t project) {
    const ui_project *p = model_project(project);
    if (p && p->sum_list) {
        long long th = 0;
        char kind = 0;
        if (sscanf(p->sum_list, "%lld\t%c\t", &th, &kind) == 2 && kind == 'w' && model_thread(th)) { ui_select_thread(th); return; }
    }
    ui_open_project(project);
}

/* the hover card's second line: "1 waiting · 2 running", or that nothing goes on */
static void summary_line(const ui_project *p, char *out, size_t cap) {
    char part[64];
    size_t n = 0;
    out[0] = 0;
    struct { int v; int id; } parts[] = { { p->sum_waiting, TR_threads_waiting_count }, { p->sum_error, TR_dock_errors_count },
                                          { p->sum_review, TR_threads_review_count }, { p->sum_running, TR_sidebar_running },
                                          { p->sum_unseen, TR_dock_unseen_count } };
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        if (!parts[i].v) continue;
        yc_tr_fmt(part, sizeof part, parts[i].id, 1, (const yc_targ[]){ TN("n", parts[i].v) });
        n += (size_t)yc_snprintf(out + n, n < cap ? cap - n : 0, "%s%s", n ? " \xc2\xb7 " : "", part);
        if (n >= cap) break;
    }
    if (!out[0]) yc_snprintf(out, cap, "%s", TR(dock_nothing));
}

/* the hover card: the project's name, what its threads are at, the ones waiting or failed (a click goes there) */
static void card_body(cui_ctx *ui, const ui_project *p) {
    char line[256];
    kit_text(ui, p->name ? p->name : "", .medium = true, .fill = true, .nowrap = true);
    summary_line(p, line, sizeof line);
    kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .fill = true);
    if (!p->sum_list) return;
    cui_gap(ui, 4);
    const char *s = p->sum_list;
    for (int k = 0; *s && k < YC_DOCK_ASKS; k++) {
        const char *e = strchr(s, '\n');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        long long th = 0;
        char kind = 0;
        if (sscanf(s, "%lld\t%c\t", &th, &kind) == 2) {
            const char *title = memchr(s, '\t', len);
            title = title ? memchr(title + 1, '\t', len - (size_t)(title + 1 - s)) : NULL;
            char name[YC_DOCK_TITLE + 8];
            size_t tl = title ? len - (size_t)(title + 1 - s) : 0;
            yc_snprintf(name, sizeof name, "%.*s", (int)tl, title ? title + 1 : "");
            cui_push_id_int(ui, (int)th);
            if (kit_menu_item(ui, name[0] ? name : TR(common_thread), .icon = kind == 'w' ? CUI_ICON_MESSAGE_SQUARE : CUI_ICON_CIRCLE_ALERT, .danger = kind == 'e')) {
                ui_select_thread(th);
                cui_popover_close(ui, "dock-card");
            }
            cui_pop_id(ui);
        }
        s = e ? e + 1 : s + len;
    }
}

/* ---- the rail ---- */

static struct {
    int64_t hot, card_for, menu_for;   /* the tile under the pointer, the card's, the menu's (project ids) */
    double hot_since;
    bool held, dragging, dropped;   /* dropped: a drag let go this frame (its release is no click) */
    int press_at;                      /* the pressed tile's row */
    float press_y, drag_y;
    float pill_from, pill_to;
    ui_clock pill;
    cui_rect card_anchor;
    int drawn;                         /* self test: tiles prepared the last frame it was built in */
    uint64_t built;                    /* ...that frame */
    bool card_seen;                    /* self test: its card open, as its build saw it (ids hash the scope they are asked in) */
} R;

typedef struct {
    int n, lo, hi;                     /* the rows, the visible ones [lo, hi) */
    int drag, drop;                    /* a row being dragged and where it would go, -1 none */
    float drag_y, pill_y;
    bool pill;
    kit_tile t[UI_DOCK_PROJECTS];      /* (lo..hi only) */
} rail_paint;

static void paint_rail(cui_ctx *ui, cui_rect r, void *user) {
    const rail_paint *p = user;
    if (p->pill) cui_draw_rect(ui, (cui_rect){ r.x, r.y + p->pill_y, 4, 20 }, (cui_corners){ 0, 3, 3, 0 }, ui_c(ui_pal()->text));
    for (int i = p->lo; i < p->hi; i++) {
        if (i == p->drag) continue;
        int at = i;   /* making room for the dragged one */
        if (p->drag >= 0 && p->drop >= 0) {
            if (i > p->drag && i <= p->drop) at = i - 1;
            else if (i < p->drag && i >= p->drop) at = i + 1;
        }
        float y = r.y + at * RAIL_ROW + (RAIL_ROW - RAIL_TILE) / 2;
        kit_tile_paint(ui, &p->t[i], (cui_rect){ r.x + (RAIL_W - RAIL_TILE) / 2, y, RAIL_TILE, RAIL_TILE });
    }
    if (p->drag >= p->lo && p->drag < p->hi)
        kit_tile_paint(ui, &p->t[p->drag], (cui_rect){ r.x + (RAIL_W - RAIL_TILE) / 2, r.y + p->drag_y - RAIL_TILE / 2, RAIL_TILE, RAIL_TILE });
}

float ui_dock_rail_width(cui_ctx *ui) {
    float k = kit_fold_progress(ui, "dock-rail", ui_dock_mode(ui) == UI_DOCK_RAIL);
    return k > 0.002f ? roundf(RAIL_W * k) : 0;
}

void ui_dock_rail(cui_ctx *ui) {
    R.drawn = 0;
    float w = ui_dock_rail_width(ui);
    if (w <= 0) return;
    if (R.built + 1 < cui_frame_count(ui)) { cui_popover_close(ui, "dock-card"); R.hot = 0; }   /* back after a while away (another layout): no card left over */
    R.built = cui_frame_count(ui);
    const ui_project *list[UI_DOCK_PROJECTS];
    int n = 0;
    for (int i = 0; i < M.nprojects && n < UI_DOCK_PROJECTS; i++) if (docked(&M.projects[i])) list[n++] = &M.projects[i];
    cui_column(ui, .id = "dock-rail", .width = CUI_PX(w), .height = CUI_FILL, .clip = true) {
        cui_column(ui, .width = CUI_PX(RAIL_W), .height = CUI_FILL) {
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(RAIL_TOP - UI_TOP_INSET)) { ui_drag_area(ui, "dock-rail-drag", CUI_FILL); }
            /* the tiles, scrolling: as high as they are, at most what is left above the "+" */
            cui_scroll_info si = cui_scroll_get(ui, "dock-rail-scroll");
            float content = n * RAIL_ROW, view = si.view_h > 0 ? si.view_h : content;
            int lo = (int)floorf(si.y / RAIL_ROW) - 1, hi = (int)ceilf((si.y + view) / RAIL_ROW) + 1;
            if (lo < 0) lo = 0;
            if (hi > n) hi = n;
            static rail_paint paint_buf;   /* (one rail: no allocation a frame; ui_painted copies it) */
            rail_paint *rp = &paint_buf;
            memset(rp, 0, offsetof(rail_paint, t));
            rp->n = n; rp->lo = lo; rp->hi = hi; rp->drag = rp->drop = -1;
            cui_vec2 m = cui_mouse_pos(ui);
            cui_rect area = cui_get_rect(ui, cui_make_id(ui, "dock-rail-tiles"));
            bool over = area.w > 0 && m.x >= area.x && m.x < area.x + area.w && m.y >= area.y && m.y < area.y + area.h && ui_hovering(ui, "dock-rail-tiles");
            int hot = over ? (int)((m.y - area.y) / RAIL_ROW) : -1;
            if (hot >= n) hot = -1;
            cui_color under = ui_c(ui_pal()->frame_bg);
            for (int i = lo; i < hi; i++) { tile_of(ui, list[i], &rp->t[i], i == hot && !R.dragging, under); R.drawn++; }
            /* the marker by the current project's tile, sliding to another's (160 ms) */
            const ui_project *cur = model_current_project();
            int at = -1;
            for (int i = 0; i < n && cur; i++) if (list[i]->id == cur->id) at = i;
            if (at >= 0) {
                float to = at * RAIL_ROW + (RAIL_ROW - 20) / 2;
                if (to != R.pill_to) { R.pill_from = R.pill.duration > 0 ? ui_clock_between(ui, R.pill, R.pill_from, R.pill_to) : to; R.pill_to = to; R.pill = ui_clock_start(ui, 0.16f); }
                rp->pill = true;
                rp->pill_y = ui_clock_between(ui, R.pill, R.pill_from, R.pill_to);
            }
            /* pressing, dragging (the others make room), dropping: the projects' order (CMD_PROJECT_MOVE) */
            R.dropped = false;
            if (R.held && !cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
                R.dropped = R.dragging;
                if (R.dragging && R.press_at >= 0 && R.press_at < n) {
                    int to = (int)((m.y - area.y) / RAIL_ROW);
                    if (to < 0) to = 0;
                    if (to > n - 1) to = n - 1;
                    if (to != R.press_at) {
                        int64_t before = to > R.press_at ? (to + 1 < n ? list[to + 1]->id : 0) : list[to]->id;
                        yc_msg *mv = yc_msg_new(CMD_PROJECT_MOVE);
                        mv->project = list[R.press_at]->id;
                        mv->ver = (uint64_t)before;
                        yc_core_send(mv);
                    }
                }
                R.held = R.dragging = false;
            }
            if (R.held && !R.dragging && fabsf(m.y - R.press_y) > DRAG_AFTER) R.dragging = true;
            if (R.dragging && R.press_at >= 0 && R.press_at < n) {
                rp->drag = R.press_at;
                rp->drag_y = m.y - area.y;
                rp->drop = (int)(rp->drag_y / RAIL_ROW);
                if (rp->drop < 0) rp->drop = 0;
                if (rp->drop > n - 1) rp->drop = n - 1;
                if (rp->drag < lo || rp->drag >= hi) tile_of(ui, list[rp->drag], &rp->t[rp->drag], false, under);
                cui_set_cursor(ui, CUI_CURSOR_MOVE);
            }
            float scroll_h = content;
            cui_box(ui, .id = "dock-rail-scroll", .width = CUI_FILL, .height = CUI_PX(scroll_h), .max_height = fmaxf(RAIL_ROW, cui_viewport_size(ui).y - RAIL_TOP - UI_STATUS - 2 * RAIL_ROW),
                    .scroll_y = true) {
                cui_canvas_result r = ui_painted(ui, "dock-rail-tiles", CUI_PX(RAIL_W), CUI_PX(content), paint_rail, rp, sizeof *rp);
                if (r.pressed && hot >= 0 && !R.held) { R.held = true; R.press_at = hot; R.press_y = m.y; }
                if (r.clicked && !R.dragging && !R.dropped && hot >= 0) ui_dock_open(list[hot]->id);
                if (hot >= 0 && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) R.menu_for = list[hot]->id;
                kit_context_menu(ui, "dock-rail-menu") {
                    const ui_project *mp = model_project(R.menu_for);
                    if (mp && kit_menu_item(ui, TR(cmd_new_thread), .icon = CUI_ICON_PLUS)) ui_new_thread(mp->id, false);
                    if (mp && kit_menu_item(ui, TR(sidebar_remove_project), .icon = CUI_ICON_TRASH_2, .danger = true)) ui_confirm_remove_project(mp->id);
                }
                if (hot >= 0) cui_set_cursor(ui, R.dragging ? CUI_CURSOR_MOVE : CUI_CURSOR_HAND);
                /* the hover card: after resting on a tile; from one to the next at once while it is open */
                int64_t hid = hot >= 0 ? list[hot]->id : 0;
                bool card_open = cui_popover_is_open(ui, "dock-card");
                R.card_seen = card_open;
                if (hid != R.hot) { R.hot = hid; R.hot_since = cui_time(ui); }
                if (hid && !R.dragging && (card_open || cui_time(ui) - R.hot_since >= CARD_DELAY)) {
                    R.card_for = hid;
                    R.card_anchor = (cui_rect){ area.x + (RAIL_W - RAIL_TILE) / 2, area.y + hot * RAIL_ROW + (RAIL_ROW - RAIL_TILE) / 2, RAIL_TILE, RAIL_TILE };
                    if (!card_open) cui_popover_open(ui, "dock-card");
                } else if (hid && !card_open) cui_request_wakeup(ui, (float)(CARD_DELAY - (cui_time(ui) - R.hot_since)));
                const ui_project *cp = model_project(R.card_for);
                kit_popover(ui, "dock-card", .hover = true, .anchor = R.card_anchor, .placement = CUI_PLACE_RIGHT_START, .width = 260, .pad = 10, .gap = 2) {
                    if (cp) card_body(ui, cp);
                }
            }
            cui_row(ui, .width = CUI_FILL, .height = CUI_PX(RAIL_ROW), .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER) {
                if (ui_icon_button(ui, "dock-add", ICON_PLUS, UI_BUTTON, TR(sidebar_add_project))) ui_add_project();
            }
            ui_drag_area(ui, "dock-rail-rest", CUI_FILL);
        }
    }
}

int ui_dock_test_rail(cui_ctx *ui) { return R.built + 1 >= cui_frame_count(ui) ? R.drawn : 0; }   /* (built this frame or the last) */
bool ui_dock_test_card(void) { return R.card_seen; }
