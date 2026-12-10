/* The project Dock (batch 14, docs/design/product/project-dock.md): the projects as tiles (kit_tile) showing what their
 * threads are at (EV_PROJECT_SUMMARY), in one of two places: the rail, a column beside the sidebar (here, D4), or the
 * bottom Dock that comes up from the status bar's middle (D5). Which one the layout's setting says (ui_dock_mode); A
 * may have none, the workbench always one, C none. A click on a tile goes to the project's thread waiting longest
 * for the person, else as its row in the thread list does; the hover card lists what waits and what failed. Bots'
 * folders are not in it (they are the Bots section's). */
#include "ui/ui_internal.h"
#include "ui/kit/tilefx.h"
#include "proto/link.h"
#include <cui/cui_app.h>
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

/* letters that tell it apart (PREF_DOCK_TILES plain, gradient): when another project's name starts with the same word
 * ("sx-api", "sx-web"), the next word's first two ("Ap", "We"); else two words' first letters ("agent-platform": "AP");
 * else its first letter and the next ("ycode": "Yc") */
static void initials_apart(const ui_project *p, char out[8]) {
    const char *name = p->name ? p->name : "";
    const char *w[3];
    size_t wl[3];
    int nw = 0;
    for (const char *s = name; *s && nw < 3;) {
        while (*s && !isalnum((unsigned char)*s)) s++;
        if (!*s) break;
        const char *e = s;
        while (*e && isalnum((unsigned char)*e)) e++;
        w[nw] = s; wl[nw] = (size_t)(e - s); nw++;
        s = e;
    }
    if (!nw) { out[0] = '#'; out[1] = 0; return; }
    bool shared = false;
    for (int i = 0; i < M.nprojects && nw > 1 && !shared; i++) {
        const ui_project *o = &M.projects[i];
        if (o == p || o->bot || !o->name) continue;
        shared = !strncasecmp(o->name, w[0], wl[0]) && !isalnum((unsigned char)o->name[wl[0]]);
    }
    const char *a = nw > 1 && shared ? w[1] : w[0];
    size_t al = nw > 1 && shared ? wl[1] : wl[0];
    out[0] = (char)toupper((unsigned char)a[0]);
    if (nw > 1 && !shared) out[1] = (char)toupper((unsigned char)w[1][0]);
    else out[1] = al > 1 ? (char)tolower((unsigned char)a[1]) : 0;
    out[2] = 0;
}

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
    t->look = ui_pref(PREF_DOCK_TILES);
    if (p->label && *p->label) yc_snprintf(t->initials, sizeof t->initials, "%s", p->label);   /* the person's name for it (12-10) */
    else if (t->look == KIT_TILE_SOLID) initials(p->name, t->initials);   /* (as it always was) */
    else {
        initials_apart(p, t->initials);
        if (t->look == KIT_TILE_GRADIENT) for (char *c = t->initials; *c; c++) *c = (char)toupper((unsigned char)*c);   /* (12-10: capitals, as solid's) */
    }
    const ui_project *cur = model_current_project();
    t->active = cur && cur->id == p->id;
    t->hovered = hovered;
    t->sideways = true;
    t->under = under;
    ui_picture pic = ui_project_picture(ui, p->id, 64, YC_PRIO_VISIBLE);   /* (64: sharp at 2x for the rail's 34, the Dock's 40) */
    t->has_picture = pic.state == UI_PIC_READY;
    t->picture = pic.tex;
    kit_tile_prepare(ui, t);
}

/* where a click on it goes: (not in the thread page) its first thread to accept; its thread waiting longest for the person
 * (the summary's first "w" line); else as its row (ui_open_project) */
void ui_dock_open(int64_t project) {
    const ui_project *p = model_project(project);
    if (!ui_lay()->thread_page) {   /* (12-10: one to accept first of all, then one waiting; the thread page as it was) */
        int64_t th = ui_project_focus(project);
        const ui_thread *t = model_thread(th);
        if (t && t->review.turn > 0 && !ui_thread_busy(t)) { ui_select_thread(th); return; }
    }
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

/* a tile's menu (right click, the rail's and the bottom Dock's): a thread, its picture or name, removed from the list.
 * True when an item was picked (the bottom Dock then goes) */
static bool tile_menu(cui_ctx *ui, const ui_project *mp) {
    bool picked = false;
    if (kit_menu_item(ui, TR(cmd_new_thread), .icon = CUI_ICON_PLUS)) { ui_new_thread(mp->id, false); picked = true; }
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(dock_label_set), .icon = CUI_ICON_PENCIL)) { ui_start_tile_label(mp->id); picked = true; }   /* 12-10: its name */
    if (kit_menu_item(ui, TR(dock_picture_choose), .icon = CUI_ICON_IMAGE)) {   /* D6: its picture */
        char path[4096];
        if (cui_app_file_dialog(NULL, &(cui_file_dialog_opts){ .kind = CUI_FILE_OPEN, .title = TR(dock_picture_choose),
                                                               .filter_name = TR(dock_picture_kinds), .filter = "png;jpg;jpeg;gif;bmp;webp" }, path, sizeof path))
            ui_cmd(CMD_PROJECT_ICON, mp->id, 0, path, NULL, 0, 0);
        picked = true;
    }
    if (kit_menu_item(ui, TR(dock_picture_initials), .icon = CUI_ICON_TYPE)) { ui_cmd(CMD_PROJECT_ICON, mp->id, 0, "-", NULL, 0, 0); picked = true; }
    if (kit_menu_item(ui, TR(dock_picture_folder), .icon = CUI_ICON_FOLDER_OPEN)) { ui_cmd(CMD_PROJECT_ICON, mp->id, 0, NULL, NULL, 0, 0); picked = true; }
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(sidebar_remove_project), .icon = CUI_ICON_X, .danger = true)) { ui_confirm_remove_project(mp->id); picked = true; }
    return picked;
}

/* the hover card: the project's name, what its threads are at, the ones waiting or failed (a click goes there) */
static bool card_body(cui_ctx *ui, const ui_project *p) {   /* true: a thread in it picked (gone to) */
    char line[256];
    kit_text(ui, p->name ? p->name : "", .medium = true, .fill = true, .nowrap = true);
    summary_line(p, line, sizeof line);
    kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .fill = true);
    if (!p->sum_list) return false;
    bool picked = false;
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
                picked = true;
            }
            cui_pop_id(ui);
        }
        s = e ? e + 1 : s + len;
    }
    return picked;
}

/* ---- the rail ---- */

static struct {
    int64_t hot, card_for, menu_for;   /* the tile under the pointer, the card's, the menu's (project ids) */
    double hot_since;
    bool held, dragging, dropped;   /* dropped: a drag let go this frame (its release is no click) */
    int press_at;                      /* the pressed tile's row */
    float press_y, drag_y;
    cui_rect card_anchor;
    int drawn;                         /* self test: tiles prepared the last frame it was built in */
    uint64_t built;                    /* ...that frame */
    bool card_seen;                    /* self test: its card open, as its build saw it (ids hash the scope they are asked in) */
} R;

typedef struct {
    int n, lo, hi;                     /* the rows, the visible ones [lo, hi) */
    int drag, drop;                    /* a row being dragged and where it would go, -1 none */
    float drag_y;
    kit_tile t[UI_DOCK_PROJECTS];      /* (lo..hi only) */
} rail_paint;

static void paint_rail(cui_ctx *ui, cui_rect r, void *user) {
    const rail_paint *p = user;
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
                kit_context_menu(ui, "dock-rail-menu") { const ui_project *mp = model_project(R.menu_for); if (mp) tile_menu(ui, mp); }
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
                    if (cp && card_body(ui, cp)) cui_popover_close(ui, "dock-card");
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

/* ---- the bottom Dock (D5): a handle in the status bar's middle, the Dock coming up over it ---- */

#define HANDLE_DWELL 0.12      /* resting on the handle this long opens it (crossing the bar does not) */
#define HANDLE_FAST 0.6f       /* points a millisecond: faster than this over the handle, crossing it */
#define HANDLE_DOTS 16         /* a dot a project, in the Dock's order (the Nth dot is the Nth tile); past it "+N" */
#define HANDLE_DOTS_NARROW 6   /* a status bar narrower than 600 */
#define HANDLE_H 20.0f
#define DOCK_GROW 28.0f       /* room above the Dock for a tile growing (40 x 1.6 = 64, 24 more, and its ring) */
#define HANDLE_PING 0.9        /* a project starting to wait while the Dock is shut: a ring going out from the handle */

static struct {
    double on_since, moved_at, ping_at;
    cui_vec2 last;
    int waiting_was;           /* every project's waiting count, last frame: a rise pings the handle */
    bool shown, opened;        /* self tests: the handle painted, the Dock open, last frame */
    int tiles;                 /* self test: tiles in the Dock last frame */
    float dock_w;              /* self test: the Dock's width as laid out */
    cui_rect dock_r;           /* self test: its rectangle */
    double build_ms;           /* self test: the longest build of the open Dock since the last call */
    int pings;                 /* self test: the handle's pings since the last call */
    int64_t hot, card_for;     /* the tile under the pointer, the card's (project ids) */
    double hot_since;
    cui_rect card_anchor;      /* the card's tile, as laid out (it grows) */
    bool was_open;             /* the Dock open last frame */
    bool close;                /* shut it (asked from inside it) */
    bool add;                  /* "+" clicked: add a project once it is shut */
    bool card_seen;            /* self test: its card open, as its build saw it */
} B;

typedef struct { cui_rect r; int n, more, more_state; int state[HANDLE_DOTS]; bool lit; float fade, ping; } handle_paint;

static yc_color dot_color(const yc_palette *p, int st) {
    return st == TILE_WAITING ? p->warning : st == TILE_ERROR ? p->error : st == TILE_REVIEW ? p->git[YC_GIT_ADDED]
         : st == TILE_RUNNING || st == TILE_UNSEEN ? p->accent : p->text_dim;
}

static void paint_handle(cui_ctx *ui, cui_rect window, void *user) {
    (void)window;
    const handle_paint *h = user;
    const yc_palette *p = ui_pal();
    cui_color bg = ui_c(p->hover);
    bg.a = (uint8_t)(bg.a * h->fade * (h->lit ? 1 : 0));
    if (h->lit) cui_draw_rect(ui, h->r, CUI_CORNERS(h->r.h / 2), bg);
    if (h->ping > 0 && h->ping < 1) {   /* the ring going out, in the warning color */
        cui_color c = ui_c(p->warning);
        c.a = (uint8_t)(c.a * 0.7f * (1 - h->ping) * h->fade);
        float e = 10 * h->ping;
        cui_draw_rect_border(ui, (cui_rect){ h->r.x - e, h->r.y - e, h->r.w + 2 * e, h->r.h + 2 * e }, CUI_CORNERS(h->r.h / 2 + e), (cui_color){ 0 }, c, 1.5f);
    }
    float x = h->r.x + 10, cy = h->r.y + h->r.h / 2;
    for (int i = 0; i < h->n; i++) {
        cui_color c = ui_c(dot_color(p, h->state[i]));
        c.a = (uint8_t)(c.a * h->fade * (h->state[i] == TILE_IDLE ? 0.55f : 1));
        cui_draw_circle(ui, (cui_vec2){ x + 2.5f, cy }, 2.5f, c);
        x += 9;
    }
    if (h->more) {
        char n[16];
        yc_snprintf(n, sizeof n, "+%d", h->more);
        cui_color c = ui_c(dot_color(p, h->more_state));   /* (colored as the most pressing of the ones it stands for) */
        c.a = (uint8_t)(c.a * h->fade);
        cui_draw_text(ui, CUI_FONT_BODY, UI_FONT_SMALL, (cui_vec2){ x + 2, ui_text_top(ui, CUI_FONT_BODY, UI_FONT_SMALL, h->r.y, h->r.h) }, c, n, -1);
    }
}

void ui_dock_bottom(cui_ctx *ui, cui_rect bar) {
    B.shown = B.opened = false;
    B.tiles = 0;
    bool on = ui_dock_mode(ui) == UI_DOCK_BOTTOM;
    float fade = kit_fold_progress(ui, "dock-handle", on);   /* (comes in as the rail goes, in auto) */
    if (fade <= 0.002f || bar.w <= 0) { if (!on) cui_popover_close(ui, "dock-bottom"); return; }
    /* its dots: the projects in the Dock's order, so a dot sits where its tile will (12-10: sorting the busy ones first
     * put their dots under other tiles) */
    const ui_project *list[UI_DOCK_PROJECTS];
    int n = 0, waiting = 0;
    for (int i = 0; i < M.nprojects && n < UI_DOCK_PROJECTS; i++) if (docked(&M.projects[i])) { list[n++] = &M.projects[i]; waiting += M.projects[i].sum_waiting; }
    handle_paint h;
    memset(&h, 0, sizeof h);
    int most = bar.w < 600 ? HANDLE_DOTS_NARROW : HANDLE_DOTS;
    for (int i = 0; i < n; i++) {
        const ui_project *p = list[i];
        int st = tile_state(p->sum_running, p->sum_waiting, p->sum_review, p->sum_error, p->sum_unseen);
        if (h.n < most) h.state[h.n++] = st;
        else if (st > h.more_state) h.more_state = st;   /* (TILE_* rise with how pressing they are) */
    }
    h.more = n - h.n;
    float w = 20 + h.n * 9 + (h.more ? 26 : 0);
    h.r = (cui_rect){ roundf(bar.x + (bar.w - w) / 2), roundf(bar.y + (bar.h - HANDLE_H) / 2), w, HANDLE_H };
    h.fade = fade;
    /* opening: a click; or resting on it HANDLE_DWELL, not crossing it fast; it stays while the pointer is on it or the
     * Dock, and goes a moment after it leaves both (CUI's hover card) */
    double now = cui_time(ui);
    cui_vec2 m = cui_mouse_pos(ui);
    bool over = m.x >= h.r.x && m.x < h.r.x + h.r.w && m.y >= h.r.y && m.y < h.r.y + h.r.h;
    bool open = cui_popover_is_open(ui, "dock-bottom");
    float speed = now > B.moved_at ? hypotf(m.x - B.last.x, m.y - B.last.y) / (float)((now - B.moved_at) * 1000) : 0;
    if (m.x != B.last.x || m.y != B.last.y) { B.last = m; B.moved_at = now; }
    if (!over) B.on_since = 0;
    else if (!B.on_since || speed > HANDLE_FAST) B.on_since = now;
    if (over && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) { if (open) cui_popover_close(ui, "dock-bottom"); else cui_popover_open(ui, "dock-bottom"); open = !open; }
    else if (over && !open && B.on_since && now - B.on_since >= HANDLE_DWELL) { cui_popover_open(ui, "dock-bottom"); open = true; }
    else if (over && !open && B.on_since) cui_request_wakeup(ui, (float)(HANDLE_DWELL - (now - B.on_since)));
    if (over) cui_set_cursor(ui, CUI_CURSOR_HAND);
    /* a project starting to wait while it is shut: the handle pings once */
    if (waiting > B.waiting_was && !open && ui_motion_on()) { B.ping_at = now; B.pings++; }
    B.waiting_was = waiting;
    if (B.ping_at > 0 && now - B.ping_at < HANDLE_PING) { h.ping = (float)((now - B.ping_at) / HANDLE_PING); cui_request_wakeup(ui, 0); }
    h.lit = over || open;
    cui_paint_overlay(ui, paint_handle, &h, sizeof h);
    B.shown = true;
    /* the Dock: the tiles, growing under the pointer, within the window */
    float vw = cui_viewport_size(ui).x;
    cui_color under = ui_c(ui_pal()->popup_bg);
    /* bare: the Dock is its own surface (no panel around it, no second frame), and the tiles growing past its top are not
     * cut off; the room above it is the popover's, so the pointer on a grown tile is still on it */
    kit_popover(ui, "dock-bottom", .hover = true, .anchor = h.r, .placement = CUI_PLACE_TOP, .pad = 0.01f, .gap = 0, .bare = true) {
        cui_box(ui, .width = CUI_PX(1), .height = CUI_PX(DOCK_GROW)) {}
        B.opened = true;
        double t0 = yc_now();
        B.dock_r = cui_get_rect(ui, cui_make_id(ui, "dock"));   /* (as laid out last frame) */
        B.dock_w = B.dock_r.w;
        bool shut = false, add = false;   /* a tile clicked, a thread in the card picked, "+": the Dock goes */
        if (!B.was_open) { cui_popover_close(ui, "dock-bottom-card"); B.hot = 0; }   /* just opened: no card left over */
        kit_dock_begin(ui, "dock", &(kit_dock_opts){ .max_width = vw - 32 - 8, .scroll = true });
        int64_t hid = 0;
        cui_rect hr = { 0 };
        for (int i = 0; i < n; i++) {
            kit_tile t;
            tile_of(ui, list[i], &t, false, under);
            t.sideways = false;
            cui_push_id_int(ui, (int)list[i]->id);
            if (kit_dock_tile(ui, &t, NULL)) { ui_dock_open(list[i]->id); shut = true; }   /* (no tooltip: the card names it) */
            if (cui_last_hovered(ui)) { hid = list[i]->id; hr = cui_last_rect(ui); }
            kit_context_menu(ui, "tile-menu") { if (tile_menu(ui, list[i])) shut = true; }   /* (12-10: as the rail's) */
            cui_pop_id(ui);
            B.tiles++;
        }
        if (kit_dock_add(ui, TR(sidebar_add_project))) { shut = true; add = true; }   /* a project added: after the Dock goes */
        kit_dock_end(ui);
        /* the hover card over a tile, as the rail's: after resting on it, from one to the next at once while it is open;
         * the pointer on the card keeps it, and the Dock (a popover opened from it) */
        bool card_open = cui_popover_is_open(ui, "dock-bottom-card");
        B.card_seen = card_open;
        if (hid != B.hot) { B.hot = hid; B.hot_since = now; }
        if (hid && (card_open || now - B.hot_since >= CARD_DELAY)) {
            B.card_for = hid;
            B.card_anchor = hr;
            if (!card_open) cui_popover_open(ui, "dock-bottom-card");
        } else if (hid && !card_open) cui_request_wakeup(ui, (float)(CARD_DELAY - (now - B.hot_since)));
        const ui_project *cp = model_project(B.card_for);
        kit_popover(ui, "dock-bottom-card", .hover = true, .anchor = B.card_anchor, .placement = CUI_PLACE_TOP, .width = 260, .pad = 10, .gap = 2) {
            if (cp && card_body(ui, cp)) shut = true;
        }
        if (shut) { cui_popover_close(ui, "dock-bottom-card"); B.close = true; }
        if (add) B.add = true;
        double ms = (yc_now() - t0) * 1000;
        if (ms > B.build_ms) B.build_ms = ms;
    }
    if (B.close) { cui_popover_close(ui, "dock-bottom"); B.close = false; B.opened = false; }   /* (in the scope it was opened in) */
    if (B.add) { B.add = false; ui_add_project(); }   /* (the folder picker: once the Dock is shut) */
    B.was_open = B.opened;
}

bool ui_dock_test_bottom(int *tiles, float *width, bool *handle) { *tiles = B.tiles; *width = B.dock_w; *handle = B.shown; return B.opened; }
cui_rect ui_dock_test_rect(void) { return B.dock_r; }
bool ui_dock_test_bottom_card(void) { return B.card_seen; }
double ui_dock_test_build_ms(void) { double v = B.build_ms; B.build_ms = 0; return v; }
int ui_dock_test_pings(void) { int n = B.pings; B.pings = 0; return n; }

/* ---- keys: the Dock, the next thread waiting, a project by its place ---- */

void ui_dock_key_open(cui_ctx *ui) {
    int mode = ui_dock_mode(ui);
    if (mode == UI_DOCK_BOTTOM) cui_popover_toggle(ui, "dock-bottom");
}

/* the next thread waiting for the person, across the projects (their summaries' lists, in the projects' order), after the
 * one shown; around to the first */
void ui_dock_next_waiting(void) {
    int64_t ids[UI_DOCK_PROJECTS];
    int n = 0;
    for (int i = 0; i < M.nprojects && n < UI_DOCK_PROJECTS; i++) {
        const char *s = M.projects[i].sum_list;
        while (s && *s && n < UI_DOCK_PROJECTS) {
            long long th = 0;
            char kind = 0;
            if (sscanf(s, "%lld\t%c\t", &th, &kind) == 2 && kind == 'w' && model_thread(th)) ids[n++] = th;
            const char *e = strchr(s, '\n');
            s = e ? e + 1 : NULL;
        }
    }
    if (!n) return;
    int at = -1;
    for (int i = 0; i < n; i++) if (ids[i] == M.selected) at = i;
    ui_select_thread(ids[(at + 1) % n]);
}

void ui_dock_project(int place) {   /* 1..9: the docked project at that place */
    int k = 0;
    for (int i = 0; i < M.nprojects; i++)
        if (docked(&M.projects[i]) && ++k == place) { ui_dock_open(M.projects[i].id); return; }
}
