/* The project Dock (batch 14, docs/design/product/project-dock.md): the projects as tiles (kit_tile) showing what their
 * threads are at (EV_PROJECT_SUMMARY), in one of two places: the rail, a column beside the sidebar (here, D4), or the
 * bottom Dock that comes up from the status bar's middle (D5). Which one the layout's setting says (ui_dock_mode); A
 * may have none, the workbench always one, C none. A click on a tile goes to the project's thread waiting longest
 * for the person, else as its row in the thread list does; the hover card lists what waits and what failed. Bots'
 * folders are not in it (they are the Bots section's). */
#include "ui/ui_internal.h"
#include <ykit/tilefx.h>
#include "proto/link.h"
#include <cui/cui_app.h>
#include <ctype.h>
#include <stdio.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RAIL_W 52.0f        /* the rail's column */
#define RAIL_ROW 46.0f      /* a tile's row in it */
#define RAIL_TILE 34.0f
#define RAIL_TOP (KIT_TOP_INSET + KIT_TOP_BAR)   /* under the sidebar's top bar (the window's buttons are up there) */
#define CARD_DELAY 0.3      /* the hover card after resting this long on a tile */
#define DRAG_AFTER 4.0f     /* a press moved this far is a drag */
#define UI_DOCK_PROJECTS TILE_KEYS   /* projects shown; past it they are not (the thread list has them all) */

/* ---- which Dock, if any ---- */

/* the sidebar floats over the main column (ui/layout/split.c: the room beside the rail narrower than the layout's
 * sidebar_floats_below); rail: the rail's width taken first. One rule for the split, the Dock and the self tests */
bool ui_sidebar_floats(cui_ctx *ui, float rail) {
    const ui_layout *L = ui_lay();
    return L->sidebar_floats_below > 0 && cui_viewport_size(ui).x - rail - 2 * KIT_MARGIN < L->sidebar_floats_below;
}

bool ui_dock_rail_fits(cui_ctx *ui) { return !ui_sidebar_floats(ui, RAIL_W); }   /* auto's rule: the sidebar beside the rail */

int ui_dock_mode(cui_ctx *ui) {
    const ui_layout *L = ui_lay();
    if (L->dock == UI_DOCK_NEVER) return UI_DOCK_NONE;
    int pick = L->dock == UI_DOCK_ALWAYS ? ui_pref(PREF_DOCK_BENCH) + 1 : ui_pref(PREF_DOCK_IDE);   /* the workbench's has no "off" */
    /* auto: the rail only where the sidebar would not float with it there (taking the rail's width; with it left out,
     * a window a little wider than the limit had the rail and a floating sidebar both) */
    bool floats = ui_sidebar_floats(ui, RAIL_W);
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
    t->parts = tile_parts(p->sum_running, p->sum_waiting, p->sum_review, p->sum_error);
    t->count = p->sum_waiting;
    t->color = ui_badge_color(p);
    t->look = ui_pref(PREF_DOCK_TILES);
    if (p->label && *p->label) yb_snprintf(t->initials, sizeof t->initials, "%s", p->label);   /* the person's name for it (12-10) */
    else if (t->look == KIT_TILE_SOLID) initials(p->name, t->initials);   /* (as it always was) */
    else {
        initials_apart(p, t->initials);
        if (t->look == KIT_TILE_GRADIENT) for (char *c = t->initials; *c; c++) *c = (char)toupper((unsigned char)*c);   /* (12-10: capitals, as solid's) */
    }
    const ui_project *cur = model_current_project();
    t->active = cur && cur->id == p->id;
    t->hovered = hovered;
    t->under = under;
    ui_picture pic = ui_project_picture(ui, p->id, 64, YC_PRIO_VISIBLE);   /* (64: sharp at 2x for the rail's 34, the Dock's 40) */
    t->has_picture = pic.state == UI_PIC_READY;
    t->picture = pic.tex;
    kit_tile_prepare(ui, t);
}

/* ---- dragging, as the Dock of the system does (12-15) ----
 * The dragged tile is lifted off its place (a shadow under it, a little larger) and follows the pointer; its place goes
 * with it as an empty slot and the other tiles glide aside to open it; let go, it glides from the pointer into that
 * slot. Gliding: each tile remembers the slot it was in; a new one turns the difference into an offset that eases to
 * nothing (SLIDE_TAU). In slots, not points, so the bottom Dock's growing under the pointer does not set it gliding.
 * Animations off: none of it, the tiles just are where they go */

#define SLIDE_TAU 0.06f       /* seconds: what is left of a glide falls to 1/e in it (settled in about 0.3 s) */
#define SLIDE_DONE 0.004f     /* slots: closer than this it is there */
#define LAND_DONE 0.5f        /* points: a let-go tile closer than this to its slot is in it */
#define LIFT_SCALE 1.08f      /* the dragged tile, lifted */
#define LIFT_ROOM 20.0f       /* round the lifted tile, for its shadow */
#define LIFT_DEAD 2            /* frames a tile not built is remembered as gliding (past it it starts afresh) */

typedef struct { int64_t key; float at, off; uint64_t frame; } slide_mem;
typedef struct { slide_mem m[UI_DOCK_PROJECTS]; int n; } slide_book;   /* (bounded: a tile a project shown; past it the oldest goes) */

static float ease_away(cui_ctx *ui, float v) {   /* v this frame, a glide left of v last frame */
    return v * expf(-fminf(cui_delta_time(ui), 0.1f) / SLIDE_TAU);
}

/* tile key is at slot `at` this frame: how far (in slots) from it to draw it. snap: there at once (the dragged one) */
static float slide(cui_ctx *ui, slide_book *b, int64_t key, float at, bool snap) {
    uint64_t f = cui_frame_count(ui);
    slide_mem *e = NULL;
    for (int i = 0; i < b->n; i++) if (b->m[i].key == key) { e = &b->m[i]; break; }
    if (!e) {
        if (b->n < UI_DOCK_PROJECTS) e = &b->m[b->n++];
        else { e = &b->m[0]; for (int i = 1; i < b->n; i++) if (b->m[i].frame < e->frame) e = &b->m[i]; }
        e->key = key; e->at = at; e->off = 0; e->frame = f;
    }
    if (e->frame + LIFT_DEAD < f || snap || !kit_motion_on()) { e->at = at; e->off = 0; e->frame = f; return 0; }
    if (e->frame != f) { e->off = ease_away(ui, e->off); e->frame = f; }
    if (at != e->at) { e->off += e->at - at; e->at = at; }
    if (fabsf(e->off) < SLIDE_DONE) e->off = 0;
    else cui_request_wakeup(ui, 0);
    return e->off;
}

/* the dragged tile, lifted: its shadow, a little larger, centered on c (d: its size in its place) */
typedef struct { kit_tile t; cui_vec2 c; float d, k; } lift_paint;   /* k: 1 lifted, to 0 set down in its slot */
static void paint_lift(cui_ctx *ui, cui_rect r, void *user) {
    (void)r;
    const lift_paint *l = user;
    float d = l->d * (1 + (LIFT_SCALE - 1) * l->k);
    cui_rect box = { l->c.x - d / 2, l->c.y - d / 2, d, d };
    cui_draw_shadow(ui, box, CUI_CORNERS(d * 0.28f), 12, 1, (cui_vec2){ 0, 5 * l->k }, (cui_color){ 0, 0, 0, (uint8_t)((kit_pal()->dark ? 160 : 90) * l->k) });
    kit_tile t = l->t;
    t.dx = t.dy = 0; t.gap = false; t.press = 0; t.hovered = false; t.bar = false; t.active = false;
    kit_tile_paint(ui, &t, box);
}

/* where a click on it goes. The workbench (12-11): ui_project_focus's order alone (an error not seen, waiting, to review,
 * running, what it last showed). Else (not in the thread page) its first thread to review; its thread waiting longest for
 * the person (the summary's first "w" line); else as its row (ui_open_project) */
void ui_dock_open(int64_t project) {
    const ui_project *p = model_project(project);
    if (ui_lay()->focus_last) { ui_open_project(project); return; }
    if (!ui_lay()->thread_page) {   /* (12-10: one to review first of all, then one waiting; the thread page as it was) */
        int64_t th = ui_project_focus(project);
        if (ui_thread_to_review(model_thread(th))) { ui_select_thread(th); return; }
    }
    for (const char *s = p ? p->sum_list : NULL; s && *s;) {   /* the first "w" line (12-11: the errors come before them) */
        long long th = 0;
        char kind = 0;
        if (sscanf(s, "%lld\t%c\t", &th, &kind) == 2 && kind == 'w' && model_thread(th)) { ui_select_thread(th); return; }
        s = strchr(s, '\n');
        if (s) s++;
    }
    ui_open_project(project);
}

/* a tile's menu (right click, the rail's and the bottom Dock's): a thread, its picture or name, removed from the list.
 * What was picked: nothing, an item, or one that opened a dialog (the bottom Dock stays while it is up) */
enum { TILE_PICK_NONE, TILE_PICK_ITEM, TILE_PICK_DIALOG };
/* the tile's picture chosen (ui_pick): the core reads it (CMD_PROJECT_ICON) */
static void picture_picked(const char *path, int64_t project, int64_t b) { (void)b; ui_cmd(CMD_PROJECT_ICON, project, 0, path, NULL, 0, 0); }

static int tile_menu(cui_ctx *ui, const ui_project *mp) {
    int picked = TILE_PICK_NONE;
    if (kit_menu_item(ui, TR(cmd_new_thread), .icon = CUI_ICON_PLUS)) { ui_new_thread(mp->id, false); picked = TILE_PICK_ITEM; }
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(dock_label_set), .icon = CUI_ICON_PENCIL)) { ui_start_tile_label(mp->id); picked = TILE_PICK_DIALOG; }   /* 12-10: its name */
    if (kit_menu_item(ui, TR(dock_picture_choose), .icon = CUI_ICON_IMAGE)) {   /* D6: its picture */
        ui_pick(&(ui_pick_opts){ .kind = UI_PICK_OPEN, .title = TR(dock_picture_choose), .filter_name = TR(dock_picture_kinds),
                                 .filter = "png;jpg;jpeg;gif;bmp;webp", .a = mp->id }, picture_picked);
        picked = TILE_PICK_ITEM;
    }
    if (kit_menu_item(ui, TR(dock_picture_initials), .icon = CUI_ICON_TYPE)) { ui_cmd(CMD_PROJECT_ICON, mp->id, 0, "-", NULL, 0, 0); picked = TILE_PICK_ITEM; }
    if (kit_menu_item(ui, TR(dock_picture_folder), .icon = CUI_ICON_FOLDER_OPEN)) { ui_cmd(CMD_PROJECT_ICON, mp->id, 0, NULL, NULL, 0, 0); picked = TILE_PICK_ITEM; }
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(sidebar_remove_project), .icon = CUI_ICON_X, .danger = true)) { ui_confirm_remove_project(mp->id); picked = TILE_PICK_DIALOG; }
    return picked;
}

/* the hover card: the project's name, what its threads are at, the ones failed, waiting or to review (a click goes there) */
/* ---- the hover card (12-16): the project, then its threads in groups, each a row to go to ----
 * Its tile, name and folder at the top; under them the threads stopped on an error, waiting, running (the time since its
 * turn began, counting) and done, not looked at yet (how long ago), a group each with its count, YC_DOCK_ASKS rows at
 * most (the core's summary lists no more; the count is all of them). The same card by the rail (at its right) and over
 * the bottom Dock (above it) */

#define CARD_W 320.0f
#define CARD_ROW 30.0f
#define CARD_HEAD_TILE 30.0f

enum { CARD_ERROR, CARD_WAITING, CARD_RUNNING, CARD_DONE, CARD_GROUPS };
static const char card_kind[CARD_GROUPS] = { 'e', 'w', 'u', 'r' };

typedef struct { char title[YC_DOCK_TITLE + 8], right[32]; int group; bool hovered; double now; } card_row_paint;

static void paint_card_row(cui_ctx *ui, cui_rect row, void *user) {
    const card_row_paint *r = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, row, false, false, r->hovered);
    kit_color under = r->hovered ? kit_item_color(false, false, true) : p->popup_bg;
    float x = row.x + 8, cy = row.y + row.h / 2, is = 14;
    cui_rect ir = { x, cy - is / 2, is, is };
    if (r->group == CARD_RUNNING) {   /* a turning arc, as the tile's corner */
        float rr = 5.5f, a0 = 2 * 3.14159265f * (float)fmod(r->now, 1.0);
        cui_color ac = kit_c(p->accent), track = ac;
        track.a = (uint8_t)(track.a * 0.25f);
        cui_vec2 c = { x + is / 2, cy };
        cui_draw_arc(ui, c, rr, 0, 2 * 3.14159265f, 1.8f, track);
        cui_draw_arc(ui, c, rr, a0, a0 + 1.4f * 3.14159265f, 1.8f, ac);
    } else {
        const char *icon = r->group == CARD_DONE ? CUI_ICON_CIRCLE_CHECK : r->group == CARD_ERROR ? CUI_ICON_CIRCLE_ALERT : CUI_ICON_MESSAGE_SQUARE;
        kit_color c = r->group == CARD_DONE ? p->git[KIT_GIT_ADDED] : r->group == CARD_ERROR ? p->error : p->warning;
        cui_draw_icon(ui, icon, ir, is, kit_c(c));
    }
    x += is + 10;
    float rw = r->right[0] ? cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r->right, -1).width : 0;
    float right = row.x + row.w - 8 - (rw > 0 ? rw + 12 : 0);
    if (right > x) {
        float tw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, r->title, -1).width;
        cui_push_clip(ui, (cui_rect){ x, row.y, right - x, row.h });
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, row.y, row.h) }, kit_c(p->text), r->title, -1);
        cui_pop_clip(ui);
        if (tw > right - x) kit_paint_fade_edge(ui, row, right, 20, under);
    }
    if (rw > 0)
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ row.x + row.w - 8 - rw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, row.y, row.h) },
                      kit_c(p->text_dim), r->right, -1);
}

/* the card's head: its tile, its name, its folder (the home folder as "~", the middle left out when long) */
typedef struct { kit_tile t; char name[160], path[256]; } card_head_paint;

static void paint_card_head(cui_ctx *ui, cui_rect r, void *user) {
    const card_head_paint *h = user;
    const kit_palette *p = kit_pal();
    float d = CARD_HEAD_TILE, cy = r.y + r.h / 2;
    kit_tile_paint(ui, &h->t, (cui_rect){ r.x + 2, cy - d / 2, d, d });
    float x = r.x + 2 + d + 10, w = r.x + r.w - x;
    char fit[256];
    kit_fit_text(ui, CUI_FONT_MEDIUM, KIT_FONT, h->name, w, false, fit, sizeof fit);
    float lh = 18, top = cy - lh - 1;
    cui_draw_text(ui, CUI_FONT_MEDIUM, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_MEDIUM, KIT_FONT, top, lh) }, kit_c(p->text), fit, -1);
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, h->path, w, true, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, cy + 1, lh) }, kit_c(p->text_dim), fit, -1);
}

/* a group's head: its name, its count in a pill */
typedef struct { char name[64], count[16]; } card_group_paint;

static void paint_card_group(cui_ctx *ui, cui_rect r, void *user) {
    const card_group_paint *g = user;
    const kit_palette *p = kit_pal();
    float x = r.x + 8;
    float nw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, g->name, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_muted), g->name, -1);
    float cw = cui_measure_text(ui, CUI_FONT_MEDIUM, 10.5f, g->count, -1).width, pw = fmaxf(18, cw + 10), ph = 16;
    cui_rect pill = { x + nw + 8, r.y + (r.h - ph) / 2, pw, ph };
    cui_draw_rect(ui, pill, CUI_CORNERS(ph / 2), kit_c(p->hover));
    cui_draw_text(ui, CUI_FONT_MEDIUM, 10.5f, (cui_vec2){ roundf(pill.x + (pw - cw) / 2), kit_text_top(ui, CUI_FONT_MEDIUM, 10.5f, pill.y, ph) }, kit_c(p->text_muted), g->count, -1);
}

/* a line of the summary's list: "thread \t kind \t time \t title" (msg.h EV_PROJECT_SUMMARY) */
static bool card_line(const char *s, size_t len, long long *th, char *kind, long long *when, char *title, size_t cap) {
    if (sscanf(s, "%lld\t%c\t%lld\t", th, kind, when) != 3) return false;
    const char *t = s;
    for (int tabs = 0; tabs < 3; tabs++) {
        t = memchr(t, '\t', len - (size_t)(t - s));
        if (!t) return false;
        t++;
    }
    yb_snprintf(title, cap, "%.*s", (int)(len - (size_t)(t - s)), t);
    return true;
}

static void card_time(int group, long long when, time_t now, char *out, size_t cap) {
    out[0] = 0;
    if (when <= 0) return;
    long d = (long)(now - when);
    if (d < 0) d = 0;
    if (group == CARD_RUNNING) {   /* counting: 03:25, 1:02:07 */
        if (d >= 3600) yb_snprintf(out, cap, "%ld:%02ld:%02ld", d / 3600, d / 60 % 60, d % 60);
        else yb_snprintf(out, cap, "%02ld:%02ld", d / 60, d % 60);
        return;
    }
    char ago[32];
    ui_ago(when, now, ago, sizeof ago);
    if (d < 60) yb_snprintf(out, cap, "%s", ago);   /* ("just now": no "ago" after it) */
    else TRF(out, cap, dock_card_ago, TS("when", ago));
}

/* max_h: the most the card may be (the room on its side of the tile); the groups scroll under its head past it.
 * True: a thread in it picked (gone to) */
static bool card_body(cui_ctx *ui, const ui_project *p, float max_h) {
    static const int group_name[CARD_GROUPS] = { TR_dock_card_failed, TR_dock_card_waiting, TR_dock_card_working, TR_dock_card_done };
    int counts[CARD_GROUPS] = { p->sum_error, p->sum_waiting, p->sum_running, p->sum_review };
    time_t now = time(NULL);
    {
        card_head_paint h;
        memset(&h, 0, sizeof h);
        tile_of(ui, p, &h.t, false, kit_c(kit_pal()->popup_bg));
        h.t.active = false;
        h.t.parts = 0;   /* (its letters or picture alone: what it is at is in the groups under it) */
        h.t.fx = 0;
        yb_snprintf(h.name, sizeof h.name, "%s", p->label && *p->label ? p->label : p->name ? p->name : "");
        if (p->label && *p->label && p->name) yb_snprintf(h.name, sizeof h.name, "%s", p->name);
        const char *home = getenv("HOME"), *path = p->path ? p->path : "";
        size_t hl = home ? strlen(home) : 0;
        if (hl > 1 && !strncmp(path, home, hl) && (path[hl] == '/' || !path[hl])) yb_snprintf(h.path, sizeof h.path, "~%s", path + hl);
        else yb_snprintf(h.path, sizeof h.path, "%s", path);
        kit_painted(ui, "card-head", CUI_FILL, CUI_PX(CARD_HEAD_TILE + 12), paint_card_head, &h, sizeof h);
    }
    bool any = false, picked = false, counting = false;
    /* the groups: as high as they were laid out last frame (before that, as high as their rows make them), at most the
     * room under the head */
    float est = 0;
    for (int g = 0; g < CARD_GROUPS; g++) {
        if (!counts[g]) continue;
        int rows = 0;
        for (const char *s = p->sum_list; s && *s; s++) if ((s == p->sum_list || s[-1] == '\n') && strchr(s, '\t') && strchr(s, '\t')[1] == card_kind[g]) rows++;
        est += 5 + 24 + rows * CARD_ROW;
    }
    cui_scroll_info si = cui_scroll_get(ui, "card-groups");
    float room = fmaxf(CARD_ROW * 2, max_h - (CARD_HEAD_TILE + 12) - 2 * 10), gh = fminf(si.content_h > 0 ? si.content_h : est, room);
    if (gh > 0)
    cui_box(ui, .id = "card-groups", .width = CUI_FILL, .height = CUI_PX(gh), .scroll_y = true)
    for (int g = 0; g < CARD_GROUPS; g++) {
        if (!counts[g]) continue;
        cui_gap(ui, 2);
        kit_separator(ui);
        cui_gap(ui, 2);
        any = true;
        cui_push_id_int(ui, g);
        card_group_paint gp;
        yb_snprintf(gp.name, sizeof gp.name, "%s", yc_tr(group_name[g]));
        yb_snprintf(gp.count, sizeof gp.count, "%d", counts[g]);
        kit_painted(ui, "card-group", CUI_FILL, CUI_PX(24), paint_card_group, &gp, sizeof gp);
        for (const char *s = p->sum_list; s && *s;) {
            const char *e = strchr(s, '\n');
            size_t len = e ? (size_t)(e - s) : strlen(s);
            card_row_paint rp;
            memset(&rp, 0, sizeof rp);
            long long th = 0, when = 0;
            char kind = 0;
            if (card_line(s, len, &th, &kind, &when, rp.title, sizeof rp.title) && kind == card_kind[g]) {
                if (!rp.title[0]) yb_snprintf(rp.title, sizeof rp.title, "%s", TR(common_thread));
                rp.group = g;
                rp.now = cui_time(ui);
                card_time(g, when, now, rp.right, sizeof rp.right);
                counting |= g == CARD_RUNNING && when > 0;
                cui_push_id_int(ui, (int)th);
                rp.hovered = kit_hovering(ui, "card-row");
                if (kit_painted(ui, "card-row", CUI_FILL, CUI_PX(CARD_ROW), paint_card_row, &rp, sizeof rp).clicked) {
                    ui_select_thread(th);
                    picked = true;
                }
                if (rp.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                cui_pop_id(ui);
            }
            s = e ? e + 1 : s + len;
        }
        cui_pop_id(ui);
    }
    if (!any) {
        cui_gap(ui, 2);
        kit_separator(ui);
        cui_box(ui, .width = CUI_FILL, .pad_x = 8, .pad_y = 6) { kit_text(ui, TR(dock_nothing), .small = true, .tone = KIT_TONE_DIM, .fill = true); }
    }
    /* the spinners turn and the running times count: a frame a 30th of a second while running rows show (animations on),
     * else at the next whole second */
    if (counting) cui_request_wakeup(ui, kit_motion_on() && cui_window_focused(ui) ? 1.0f / 30 : 1.0f - (float)fmod(cui_time(ui), 1.0));
    return picked;
}

/* ---- the rail ---- */

static struct {
    int64_t hot, card_for, menu_for;   /* the tile under the pointer, the card's, the menu's (project ids) */
    double hot_since;
    bool held, dragging, dropped;   /* dropped: a drag let go this frame (its release is no click) */
    int press_at;                      /* the pressed tile's row */
    float press_y, grab_dy;            /* grab_dy: the pointer below the pressed tile's middle (12-15: it follows the pointer so) */
    int64_t land_id;                   /* a tile let go, gliding from the pointer into its slot, land_dy (points) from it */
    float land_dy;
    int64_t pend_id;                   /* a tile moved to row pend_to: shown there until the core's order has it (or 1 s) */
    int pend_to;
    double pend_at;
    cui_rect card_anchor;
    int drawn;                         /* self test: tiles prepared the last frame it was built in */
    uint64_t built;                    /* ...that frame */
    bool card_seen;                    /* self test: its card open, as its build saw it (ids hash the scope they are asked in) */
} R;

typedef struct {
    int n, lo, hi;                     /* the rows, the visible ones [lo, hi) */
    float y[UI_DOCK_PROJECTS];         /* each one's top, gliding to its slot (lo..hi only) */
    kit_tile t[UI_DOCK_PROJECTS];      /* (lo..hi only; the dragged one a gap: it is painted lifted, at the pointer) */
} rail_paint;

static slide_book rail_slides;

static void paint_rail(cui_ctx *ui, cui_rect r, void *user) {
    const rail_paint *p = user;
    for (int i = p->lo; i < p->hi; i++)
        kit_tile_paint(ui, &p->t[i], (cui_rect){ r.x + (RAIL_W - RAIL_TILE) / 2, r.y + p->y[i], RAIL_TILE, RAIL_TILE });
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
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(RAIL_TOP - KIT_TOP_INSET)) { ui_drag_area(ui, "dock-rail-drag", CUI_FILL); }
            /* the tiles, scrolling: as high as they are, at most what is left above the "+" */
            cui_scroll_info si = cui_scroll_get(ui, "dock-rail-scroll");
            float content = n * RAIL_ROW, view = si.view_h > 0 ? si.view_h : content;
            int lo = (int)floorf(si.y / RAIL_ROW) - 1, hi = (int)ceilf((si.y + view) / RAIL_ROW) + 1;
            if (lo < 0) lo = 0;
            if (hi > n) hi = n;
            static rail_paint paint_buf;   /* (one rail: no allocation a frame; kit_painted copies it) */
            rail_paint *rp = &paint_buf;
            memset(rp, 0, offsetof(rail_paint, t));
            rp->n = n; rp->lo = lo; rp->hi = hi;
            cui_vec2 m = cui_mouse_pos(ui);
            cui_rect area = cui_get_rect(ui, cui_make_id(ui, "dock-rail-tiles"));
            bool over = area.w > 0 && m.x >= area.x && m.x < area.x + area.w && m.y >= area.y && m.y < area.y + area.h && kit_hovering(ui, "dock-rail-tiles");
            int hot = over ? (int)((m.y - area.y) / RAIL_ROW) : -1;
            if (hot >= n) hot = -1;
            cui_color under = kit_c(kit_pal()->frame_bg);
            for (int i = lo; i < hi; i++) { tile_of(ui, list[i], &rp->t[i], i == hot && !R.dragging, under); R.drawn++; }
            /* pressing, dragging (lifted, following the pointer; the others glide aside), dropping: the projects' order
             * (CMD_PROJECT_MOVE), the tile gliding into its slot */
            R.dropped = false;
            if (R.press_at >= n) R.held = R.dragging = false;   /* (gone meanwhile) */
            float lift_cy = m.y - R.grab_dy;   /* the dragged tile's middle */
            int to = (int)floorf((lift_cy - area.y) / RAIL_ROW);
            if (to < 0) to = 0;
            if (to > n - 1) to = n - 1;
            if (R.held && !cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
                R.dropped = R.dragging;
                if (R.dragging) {
                    int64_t id = list[R.press_at]->id;
                    if (to != R.press_at) {
                        int64_t before = to > R.press_at ? (to + 1 < n ? list[to + 1]->id : 0) : list[to]->id;
                        yc_msg *mv = yc_msg_new(CMD_PROJECT_MOVE);
                        mv->project = id;
                        mv->ver = (uint64_t)before;
                        yc_core_send(mv);
                        R.pend_id = id; R.pend_to = to; R.pend_at = cui_time(ui);
                    }
                    if (kit_motion_on()) { R.land_id = id; R.land_dy = lift_cy - (area.y + to * RAIL_ROW + RAIL_ROW / 2); }
                }
                R.held = R.dragging = false;
            }
            if (R.held && !R.dragging && fabsf(m.y - R.press_y) > DRAG_AFTER) R.dragging = true;
            /* the order shown: the dragged one moved to where it would go, a dropped one where it went until the core's
             * order has it */
            int from = -1, into = -1;
            if (R.dragging) { from = R.press_at; into = to; }
            else if (R.pend_id) {
                int at = -1;
                for (int i = 0; i < n; i++) if (list[i]->id == R.pend_id) at = i;
                if (at < 0 || at == R.pend_to || R.pend_to >= n || cui_time(ui) - R.pend_at > 1.0) R.pend_id = 0;
                else { from = at; into = R.pend_to; }
            }
            if (R.land_id) {
                R.land_dy = ease_away(ui, R.land_dy);
                if (fabsf(R.land_dy) < LAND_DONE || !kit_motion_on()) R.land_id = 0;
                else cui_request_wakeup(ui, 0);
            }
            for (int i = lo; i < hi; i++) {
                int at = i;
                if (from >= 0) {
                    if (i == from) at = into;
                    else if (i > from && i <= into) at = i - 1;
                    else if (i < from && i >= into) at = i + 1;
                }
                float off = slide(ui, &rail_slides, list[i]->id, (float)at, i == from && R.dragging);
                rp->y[i] = (at + off) * RAIL_ROW + (RAIL_ROW - RAIL_TILE) / 2;
                if (list[i]->id == R.land_id) rp->t[i].dy = R.land_dy;
                if (i == from && R.dragging) rp->t[i].gap = true;
            }
            if (R.dragging) {
                lift_paint lp = { .c = { area.x + RAIL_W / 2, lift_cy }, .d = RAIL_TILE };
                tile_of(ui, list[R.press_at], &lp.t, false, under);
                cui_paint_overlay(ui, paint_lift, &lp, sizeof lp);
                cui_set_cursor(ui, CUI_CURSOR_MOVE);
            }
            float scroll_h = content;
            cui_box(ui, .id = "dock-rail-scroll", .width = CUI_FILL, .height = CUI_PX(scroll_h), .max_height = fmaxf(RAIL_ROW, cui_viewport_size(ui).y - RAIL_TOP - KIT_STATUS - 2 * RAIL_ROW),
                    .scroll_y = true) {
                cui_canvas_result r = kit_painted(ui, "dock-rail-tiles", CUI_PX(RAIL_W), CUI_PX(content), paint_rail, rp, sizeof *rp);
                if (r.pressed && hot >= 0 && !R.held) {
                    R.held = true; R.press_at = hot; R.press_y = m.y;
                    R.grab_dy = m.y - (area.y + hot * RAIL_ROW + RAIL_ROW / 2);
                }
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
                kit_popover(ui, "dock-card", .hover = true, .anchor = R.card_anchor, .placement = CUI_PLACE_RIGHT_START, .width = CARD_W, .pad = 10, .gap = 0,
                            .max_height = cui_viewport_size(ui).y - 32) {
                    if (cp && card_body(ui, cp, cui_viewport_size(ui).y - 32)) cui_popover_close(ui, "dock-card");
                }
            }
            cui_row(ui, .width = CUI_FILL, .height = CUI_PX(RAIL_ROW), .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER) {
                if (ui_icon_button(ui, "dock-add", ICON_PLUS, KIT_BUTTON, TR(sidebar_add_project))) ui_add_project();
            }
            ui_drag_area(ui, "dock-rail-rest", CUI_FILL);
        }
    }
}

int ui_dock_test_rail(cui_ctx *ui) { return R.built + 1 >= cui_frame_count(ui) ? R.drawn : 0; }   /* (built this frame or the last) */
bool ui_dock_test_card(void) { return R.card_seen; }

/* ---- the bottom Dock (D5): a handle in the status bar's middle, the Dock coming up over it ----
 *
 * 12-10: the Dock is a layer of the window (ui_dock_layer, over the layout in a CUI_STACK), not a popover: CUI closes
 * every popover when a menu opens or an item in one is picked, so a tile's right-click menu took the Dock with it. As a
 * layer it stays while its menu is open, after an item is picked and while a dialog the menu opened is up; menus and
 * cards stay popovers, over it. When it comes and goes is this file's: open on the handle (resting, a click, ⌘⌥0),
 * kept while the pointer is on the handle, the Dock or its card, or a menu or dialog from it is up; shut DOCK_LEAVE
 * after all that ends, at once on Esc, a click elsewhere, a tile, a thread in the card or "+". */

#define HANDLE_DWELL 0.12      /* resting on the handle this long opens it (crossing the bar does not) */
#define HANDLE_FAST 0.6f       /* points a millisecond: faster than this over the handle, crossing it */
#define HANDLE_DOTS 16         /* a dot a project, in the Dock's order (the Nth dot is the Nth tile); past it "+N" */
#define HANDLE_DOTS_NARROW 6   /* a status bar narrower than 600 */
#define HANDLE_DOT_R 3.5f      /* a dot (12-11: 7 across, was 5: hard to see) */
#define HANDLE_STEP 12.0f      /* from one dot to the next */
#define HANDLE_H 20.0f
#define DOCK_EDGE 12.0f       /* the Dock kept this far inside the window's sides, centered over the handle */
#define DOCK_GROW 28.0f       /* room above the Dock for a tile growing (40 x 1.6 = 64, 24 more, and its ring) */
#define DOCK_LEAVE 0.25        /* the pointer off the handle, the Dock and its card this long: it goes */
#define DOCK_RISE 8.0f         /* coming up: from this far below */
#define HANDLE_PING 0.9        /* a project starting to wait while the Dock is shut: a ring going out from the handle */
#define HANDLE_BREATH_S 1.8    /* a running project's dot breathing (12-14): one breath */
#define HANDLE_BREATH_FPS 30.0f
#define NOTCH_H 16.0f          /* PREF_DOCK_AT composer: the handle as a notch on the message box's top edge */
#define NOTCH_MIN_W 240.0f     /* a message box narrower than this: the handle stays in the status bar */
#define BLUR_GRACE 0.3         /* the window not in front this long: the Dock goes (a file dialog from its menu comes back sooner) */

static struct {
    double on_since, moved_at, ping_at;
    cui_vec2 last;
    int waiting_was;           /* every project's waiting count, last frame: a rise pings the handle */
    bool shown, opened;        /* self tests: the handle painted, the Dock open, last frame */
    int tiles;                 /* self test: tiles in the Dock last frame */
    float dock_w;              /* self test: the Dock's width as laid out */
    cui_rect dock_r;           /* its rectangle, as laid out last frame (the pointer on it keeps it) */
    double build_ms;           /* self test: the longest build of the open Dock since the last call */
    int pings;                 /* self test: the handle's pings since the last call */
    int64_t hot, card_for;     /* the tile under the pointer, the card's (project ids) */
    double hot_since;
    cui_rect card_anchor;      /* the card's tile, as laid out (it grows) */
    cui_rect card_r;           /* the card, as laid out last frame (zero when shut) */
    bool open;                 /* wanted open: the layer comes up, or goes down when false */
    bool live;                 /* the layer built this frame: the handle's state settled first (ui_dock_bottom) */
    float bottom;              /* the Dock's bottom edge, from the window's: the handle's top */
    float mid;                 /* the handle's middle across: the Dock is centered over it (12-15) */
    bool sticky;               /* opened by ⌘⌥0, or a menu item picked or its dialog closed: it stays until the pointer has
                                  been on it and left (or Esc, a click elsewhere) */
    bool met;                  /* the pointer has been on the handle, the Dock or the card since then */
    double out_since;          /* the pointer off all of it since (0: on it, or held) */
    bool menu, menu_was;       /* a tile's menu built this frame, last frame */
    int64_t menu_for;          /* its project */
    float hold_x;              /* the pointer's x as the menu opened: the tiles stay grown about it */
    bool dialog;               /* a dialog opened from the menu (a name, the removal) is up: it stays */
    bool add;                  /* "+" clicked: add a project once it is shut */
    bool card_seen;            /* self test: its card open, as its build saw it */
    int menu_kept;             /* self test: frames the Dock stayed open with its menu open, since the last call */
    double blur_since;         /* the window not in front since (0: it is). 12-14: while it is not, no pointer moves come
                                  (CUI hears the pointer only in the key window), so the last place the pointer was is stale:
                                  it neither opens nor keeps the Dock, and it goes after BLUR_GRACE (it stayed up, its tiles'
                                  animations held while the window is away, until a click brought the window back) */
    /* 12-14: dragging a tile to another place (as the rail's), CMD_PROJECT_MOVE on letting go */
    bool held, dragging, dropped;   /* dropped: let go this frame (its release is no click) */
    int64_t press_id;          /* the pressed tile's project */
    float press_x;
    cui_vec2 grab;             /* 12-15: the pointer from the pressed tile's middle (it follows the pointer so, lifted) */
    float press_d;             /* ...and its size then */
    int64_t land_id;           /* a tile let go, gliding from the pointer into its slot, land (points) from it, land0 at first */
    cui_vec2 land;
    float land0;
    int64_t pend_id;           /* a tile moved to slot pend_to: shown there until the core's order has it (or 1 s) */
    int pend_to;
    double pend_at;
    int slots;                 /* the tiles laid out last frame, their middles (the slots a tile can be dropped in) */
    float slot_x[UI_DOCK_PROJECTS], slot_y[UI_DOCK_PROJECTS];
    int drags;                 /* self test: drops that moved a project, since the last call */
    bool notch;                /* the handle on the message box (PREF_DOCK_AT): the layer paints it */
} B;

/* the message box the handle sits on (PREF_DOCK_AT), as laid out: the shown thread's, else the last one built this frame */
static struct { cui_rect r; uint64_t frame; bool selected; } CB;

void ui_dock_composer_at(cui_ctx *ui, cui_rect r, bool selected) {
    uint64_t f = cui_frame_count(ui);
    if (r.w <= 0 || (CB.frame == f && CB.selected && !selected)) return;
    CB.r = r; CB.frame = f; CB.selected = selected;
}

/* the layout's Dock setting can put it at the bottom (the handle's setting shows only then) */
bool ui_dock_may_be_bottom(void) {
    const ui_layout *L = ui_lay();
    if (L->dock == UI_DOCK_NEVER) return false;
    int pick = L->dock == UI_DOCK_ALWAYS ? ui_pref(PREF_DOCK_BENCH) + 1 : ui_pref(PREF_DOCK_IDE);
    return pick == 2 || pick == 3;
}

/* a dot: the color of its project's most pressing state (tile_state: error > waiting > review > running) */
typedef struct {
    cui_rect r;
    int n, more, more_state;
    int state[HANDLE_DOTS];
    bool run[HANDLE_DOTS];     /* its project has a thread running: the dot breathes (12-14) */
    bool lit, notch;           /* notch: on the message box's top edge, a pill of its own under the dots */
    float fade, ping, breath;  /* breath 0..1, 1 still */
} handle_paint;

static handle_paint notch_paint;   /* the handle the layer paints on the message box (ui_dock_bottom's, this frame) */

static kit_color dot_color(const kit_palette *p, int st) {
    return st == TILE_WAITING ? p->warning : st == TILE_ERROR ? p->error : st == TILE_REVIEW ? p->git[KIT_GIT_ADDED]
         : st == TILE_RUNNING ? p->accent : p->text_dim;
}

static void paint_handle(cui_ctx *ui, cui_rect window, void *user) {
    (void)window;
    const handle_paint *h = user;
    const kit_palette *p = kit_pal();
    if (h->notch) {   /* a pill of the message box's own colors, sitting on its top edge */
        cui_color fill = kit_c(p->group_bg), edge = kit_over(p->group_bg, p->border);
        fill.a = (uint8_t)(fill.a * h->fade);
        edge.a = (uint8_t)(edge.a * h->fade);
        cui_draw_rect_border(ui, h->r, CUI_CORNERS(h->r.h / 2), fill, edge, 1);
    }
    cui_color bg = kit_c(p->hover);
    bg.a = (uint8_t)(bg.a * h->fade * (h->lit ? 1 : 0));
    if (h->lit) cui_draw_rect(ui, h->r, CUI_CORNERS(h->r.h / 2), bg);
    if (h->ping > 0 && h->ping < 1) {   /* the ring going out, in the warning color */
        cui_color c = kit_c(p->warning);
        c.a = (uint8_t)(c.a * 0.7f * (1 - h->ping) * h->fade);
        float e = 10 * h->ping;
        cui_draw_rect_border(ui, (cui_rect){ h->r.x - e, h->r.y - e, h->r.w + 2 * e, h->r.h + 2 * e }, CUI_CORNERS(h->r.h / 2 + e), (cui_color){ 0 }, c, 1.5f);
    }
    float x = h->r.x + 10, cy = h->r.y + h->r.h / 2;
    for (int i = 0; i < h->n; i++) {
        cui_vec2 at = { x + HANDLE_STEP / 2 - 1, cy };
        cui_color c = kit_c(dot_color(p, h->state[i]));
        float k = h->run[i] ? 0.35f + 0.65f * h->breath : 1;   /* running: breathing, a little larger as it is brighter */
        c.a = (uint8_t)(c.a * h->fade * (h->state[i] == TILE_IDLE ? 0.55f : 1) * k);
        float rr = h->run[i] ? HANDLE_DOT_R * (0.86f + 0.22f * h->breath) : HANDLE_DOT_R;
        if (h->run[i] && h->breath > 0.5f) {   /* the glow round it at the top of a breath */
            cui_color g = c;
            g.a = (uint8_t)(g.a * 0.35f * (h->breath - 0.5f) * 2);
            cui_draw_circle(ui, at, rr + 2.5f, g);
        }
        cui_draw_circle(ui, at, rr, c);
        x += HANDLE_STEP;
    }
    if (h->more) {
        char n[16];
        yb_snprintf(n, sizeof n, "+%d", h->more);
        cui_color c = kit_c(dot_color(p, h->more_state));   /* (colored as the most pressing of the ones it stands for) */
        c.a = (uint8_t)(c.a * h->fade);
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x + 2, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, h->r.y, h->r.h) }, c, n, -1);
    }
}

static bool in_rect(cui_vec2 m, cui_rect r) { return r.w > 0 && m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h; }

static void dock_shut(void) { B.open = false; B.sticky = false; B.out_since = 0; }

static void dock_stick(void) { B.sticky = true; B.met = false; B.out_since = 0; }

static void dock_show(bool by_key) {
    if (!B.open) { B.met = false; B.out_since = 0; }
    B.open = true;
    B.sticky = by_key;
}

/* the docked projects in the Dock's order; their waiting count */
static int bottom_list(const ui_project **list, int *waiting) {
    int n = 0;
    *waiting = 0;
    for (int i = 0; i < M.nprojects && n < UI_DOCK_PROJECTS; i++) if (docked(&M.projects[i])) { list[n++] = &M.projects[i]; *waiting += M.projects[i].sum_waiting; }
    return n;
}

/* the handle, and whether the Dock is up: the layer (ui_dock_layer) builds what this decides */
void ui_dock_bottom(cui_ctx *ui, cui_rect bar) {
    B.shown = false;
    B.live = false;
    bool on = ui_dock_mode(ui) == UI_DOCK_BOTTOM;
    float fade = kit_fold_progress(ui, "dock-handle", on);   /* (comes in as the rail goes, in auto) */
    B.notch = false;
    /* PREF_DOCK_AT: on the message box's top edge, when one is laid out this frame (built before the status bar) and wide enough */
    bool notch = ui_pref(PREF_DOCK_AT) == 1 && CB.frame == cui_frame_count(ui) && CB.r.w >= NOTCH_MIN_W;
    if (notch) bar = CB.r;
    if (fade <= 0.002f || bar.w <= 0) { if (!on) dock_shut(); return; }
    if (!on) dock_shut();
    /* its dots: the projects in the Dock's order, so a dot sits where its tile will (12-10: sorting the busy ones first
     * put their dots under other tiles) */
    const ui_project *list[UI_DOCK_PROJECTS];
    int waiting = 0, n = bottom_list(list, &waiting);
    handle_paint h;
    memset(&h, 0, sizeof h);
    int most = bar.w < 600 ? HANDLE_DOTS_NARROW : HANDLE_DOTS;
    for (int i = 0; i < n; i++) {
        const ui_project *p = list[i];
        int st = tile_state(p->sum_running, p->sum_waiting, p->sum_review, p->sum_error);
        if (h.n < most) { h.run[h.n] = p->sum_running > 0; h.state[h.n++] = st; }
        else if (st > h.more_state) h.more_state = st;   /* (TILE_* rise with how pressing they are) */
    }
    h.more = n - h.n;
    float w = 20 + h.n * HANDLE_STEP + (h.more ? 28 : 0);
    if (notch) h.r = (cui_rect){ roundf(bar.x + (bar.w - w) / 2), roundf(bar.y - NOTCH_H / 2), w, NOTCH_H };
    else h.r = (cui_rect){ roundf(bar.x + (bar.w - w) / 2), roundf(bar.y + (bar.h - HANDLE_H) / 2), w, HANDLE_H };
    h.fade = fade;
    h.notch = notch;
    B.bottom = cui_viewport_size(ui).y - h.r.y + (notch ? 4 : 0);   /* (on the message box: a little above the notch) */
    B.mid = h.r.x + h.r.w / 2;
    /* the window away: the pointer's place is stale (no moves come), nothing opens or keeps the Dock; it goes after a moment */
    double now = cui_time(ui);
    bool focused = cui_window_focused(ui);
    if (focused) B.blur_since = 0;
    else if (!B.blur_since) B.blur_since = now;
    if (!focused && B.open && !B.dialog && now - B.blur_since > BLUR_GRACE) dock_shut();
    else if (!focused && B.open) cui_request_wakeup(ui, (float)(BLUR_GRACE - (now - B.blur_since)) + 0.01f);
    /* running projects' dots breathe, while the window is in front and animations are on */
    bool breathing = false;
    for (int i = 0; i < h.n; i++) breathing |= h.run[i];
    if (breathing && focused && kit_motion_on()) {
        h.breath = 0.5f - 0.5f * cosf((float)(2 * 3.14159265 * fmod(now, HANDLE_BREATH_S) / HANDLE_BREATH_S));
        cui_request_wakeup(ui, 1.0f / HANDLE_BREATH_FPS);
    } else h.breath = 1;
    /* opening: a click; or resting on it HANDLE_DWELL, not crossing it fast */
    cui_vec2 m = cui_mouse_pos(ui);
    bool over = focused && in_rect(m, h.r);
    float speed = now > B.moved_at ? hypotf(m.x - B.last.x, m.y - B.last.y) / (float)((now - B.moved_at) * 1000) : 0;
    if (m.x != B.last.x || m.y != B.last.y) { B.last = m; B.moved_at = now; }
    if (!over) B.on_since = 0;
    else if (!B.on_since || speed > HANDLE_FAST) B.on_since = now;
    if (on && over && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) { if (B.open) dock_shut(); else dock_show(false); }
    else if (on && over && !B.open && B.on_since && now - B.on_since >= HANDLE_DWELL) dock_show(false);
    else if (on && over && !B.open && B.on_since) cui_request_wakeup(ui, (float)(HANDLE_DWELL - (now - B.on_since)));
    if (over) cui_set_cursor(ui, CUI_CURSOR_HAND);
    /* staying: the pointer on the handle, the Dock (and the room above it a tile grows into) or its card; a menu or a
     * dialog from it up. Going: DOCK_LEAVE after the last of them ends; Esc, a click elsewhere at once */
    if (B.open) {
        cui_rect d = B.dock_r;
        if (d.w > 0) d = (cui_rect){ d.x - 8, d.y - DOCK_GROW, d.w + 16, d.h + DOCK_GROW };
        bool pointer_on = focused && (over || in_rect(m, d) || in_rect(m, B.card_r));
        bool released = B.dialog && !ui_project_dialog_open();   /* (its button's click, its Esc: not the Dock's) */
        if (released) { B.dialog = false; dock_stick(); }
        bool held = B.menu_was || B.dialog || released || B.held;   /* (a tile dragged out past it: kept until let go) */
        if (pointer_on) B.met = true;
        if (pointer_on || held || (B.sticky && !B.met)) B.out_since = 0;
        else if (B.out_since <= 0) B.out_since = now;
        else if (now - B.out_since > DOCK_LEAVE) dock_shut();
        if (B.open && B.out_since > 0) cui_request_wakeup(ui, (float)(DOCK_LEAVE - (now - B.out_since)) + 0.01f);
        if (B.open && !held && cui_key_pressed(ui, CUI_KEY_ESCAPE)) dock_shut();
        if (B.open && !held && !pointer_on && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) dock_shut();
    }
    /* a project starting to wait while it is shut: the handle pings once */
    if (waiting > B.waiting_was && !B.open && kit_motion_on()) { B.ping_at = now; B.pings++; }
    B.waiting_was = waiting;
    if (B.ping_at > 0 && now - B.ping_at < HANDLE_PING) { h.ping = (float)((now - B.ping_at) / HANDLE_PING); cui_request_wakeup(ui, 0); }
    h.lit = over || B.open;
    if (notch) { notch_paint = h; B.notch = true; }   /* (the layer paints it: under the menus and dialogs over the message box) */
    else cui_paint_overlay(ui, paint_handle, &h, sizeof h);
    B.shown = true;
    B.live = on;
}

static slide_book bottom_slides;

static void paint_nothing(cui_ctx *ui, cui_rect r, void *user) { (void)ui; (void)r; (void)user; }

static void paint_notch(cui_ctx *ui, cui_rect r, void *user) {
    handle_paint h = *(const handle_paint *)user;
    h.r = r;
    paint_handle(ui, r, &h);
}


/* the tile slot nearest x (the middles laid out last frame: they do not depend on which project is in which) */
static int nearest_slot(float x, int n) {
    int k = n < B.slots ? n : B.slots, best = -1;
    float bd = 0;
    for (int i = 0; i < k; i++) {
        float d = fabsf(x - B.slot_x[i]);
        if (best < 0 || d < bd) { best = i; bd = d; }
    }
    return best;
}

/* x at a fractional slot (between the middles laid out last frame; past the ends, at the pitch of the nearest two) */
static float slot_x_at(const float *xs, int k, float at) {
    if (k <= 0) return 0;
    if (k == 1) return xs[0];
    int i = (int)floorf(at);
    if (i < 0) i = 0;
    if (i > k - 2) i = k - 2;
    return xs[i] + (at - (float)i) * (xs[i + 1] - xs[i]);
}

/* pressing a tile, dragging it (lifted, following the pointer; the others glide aside as it passes them), letting go:
 * CMD_PROJECT_MOVE (12-14, as the rail's), the tile gliding from the pointer into its slot (12-15). shown: the order to
 * build, the dragged one where it would go (and a dropped one where it went, until the core's order has it) */
static void bottom_drag(cui_ctx *ui, const ui_project **list, int n, const ui_project **shown) {
    for (int i = 0; i < n; i++) shown[i] = list[i];
    B.dropped = false;
    if (B.land_id) {
        B.land.x = ease_away(ui, B.land.x);
        B.land.y = ease_away(ui, B.land.y);
        if ((fabsf(B.land.x) < LAND_DONE && fabsf(B.land.y) < LAND_DONE) || !kit_motion_on()) B.land_id = 0;
        else cui_request_wakeup(ui, 0);
    }
    int from = -1, to = -1;
    if (B.held) {
        cui_vec2 m = cui_mouse_pos(ui);
        for (int i = 0; i < n; i++) if (list[i]->id == B.press_id) from = i;
        if (from < 0) { B.held = B.dragging = false; return; }   /* (gone meanwhile) */
        if (!B.dragging && fabsf(m.x - B.press_x) > DRAG_AFTER) B.dragging = true;
        cui_vec2 c = { m.x - B.grab.x, m.y - B.grab.y };   /* the lifted tile's middle */
        to = B.dragging ? nearest_slot(c.x, n) : from;
        if (to < 0) to = from;
        if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) {   /* let go */
            B.dropped = B.dragging;
            if (B.dragging && to != from) {
                int64_t before = to > from ? (to + 1 < n ? list[to + 1]->id : 0) : list[to]->id;
                yc_msg *mv = yc_msg_new(CMD_PROJECT_MOVE);
                mv->project = list[from]->id;
                mv->ver = (uint64_t)before;
                yc_core_send(mv);
                B.drags++;
                B.pend_id = list[from]->id; B.pend_to = to; B.pend_at = cui_time(ui);   /* (the core's order comes back in a moment) */
            }
            if (B.dragging && kit_motion_on() && to < B.slots) {
                B.land_id = list[from]->id;
                B.land = (cui_vec2){ c.x - B.slot_x[to], c.y - B.slot_y[to] };
                B.land0 = fmaxf(LAND_DONE, hypotf(B.land.x, B.land.y));
            }
            if (!B.dragging) to = from;
            B.held = B.dragging = false;
        }
    } else if (B.pend_id) {
        for (int i = 0; i < n; i++) if (list[i]->id == B.pend_id) from = i;
        if (from < 0 || from == B.pend_to || B.pend_to >= n || cui_time(ui) - B.pend_at > 1.0) { B.pend_id = 0; from = -1; }
        else to = B.pend_to;
    }
    if (from >= 0 && to != from) {
        const ui_project *moved = shown[from];
        if (to > from) for (int i = from; i < to; i++) shown[i] = shown[i + 1];
        else for (int i = from; i > to; i--) shown[i] = shown[i - 1];
        shown[to] = moved;
    }
    if (B.dragging) cui_set_cursor(ui, CUI_CURSOR_MOVE);
}

/* the Dock: the tiles, growing under the pointer, within the window; over the layout, its last part (ui_window). The
 * room it takes (and the room above it a tile grows into) takes the clicks; the rest of the layer lets them through.
 * The handle on the message box (PREF_DOCK_AT) is painted here too, under the menus and dialogs */
void ui_dock_layer(cui_ctx *ui) {
    B.opened = false;
    B.tiles = 0;
    bool was_menu = B.menu;
    B.menu_was = B.menu;
    B.menu = false;
    float t = kit_ease_progress(ui, "dock-bottom-open", B.live && B.open);
    bool up = t > 0.002f && B.live;
    if (!up) {
        if (t <= 0.002f) { B.dock_r = (cui_rect){ 0 }; B.card_r = (cui_rect){ 0 }; B.menu_was = false; }
        if (B.card_for) cui_popover_close(ui, "dock-bottom-card");
        B.card_for = 0;
        B.held = B.dragging = false;
        if (!B.notch) return;
    }
    const ui_project *list[UI_DOCK_PROJECTS], *shown[UI_DOCK_PROJECTS];
    int waiting = 0, n = bottom_list(list, &waiting);
    bottom_drag(ui, list, n, shown);
    double now = cui_time(ui);
    float vw = cui_viewport_size(ui).x;
    cui_color under = kit_c(kit_pal()->popup_bg);
    bool shut = false, add = false;   /* a tile clicked, a thread in the card picked, "+": the Dock goes */
    int64_t hid = 0;
    cui_rect hr = { 0 };
    lift_paint lift = { 0 };
    double t0 = yb_now();
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        if (B.notch)   /* the handle on the message box's top edge: a canvas of its own there, so a click on it is not the box's */
            cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = notch_paint.r.x, .pad_top = notch_paint.r.y)
                kit_painted(ui, "dock-notch", CUI_PX(notch_paint.r.w), CUI_PX(notch_paint.r.h), paint_notch, &notch_paint, sizeof notch_paint);
        /* across: centered over the handle (12-15: it was the window's middle, off to one side of a handle on a message
         * box that is not in the middle), kept DOCK_EDGE inside the window. Its width as laid out last frame (coming up
         * again: as it was when it went); never laid out yet: the window's middle */
        float dw = B.dock_r.w > 0 ? B.dock_r.w : B.dock_w, left = 0;
        if (dw > 0) {
            left = roundf(B.mid - dw / 2);
            if (left > vw - DOCK_EDGE - dw) left = vw - DOCK_EDGE - dw;
            if (left < DOCK_EDGE) left = DOCK_EDGE;
        }
        if (up)
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = dw > 0 ? CUI_ALIGN_START : CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_END,
                .pad_left = left, .pad_bottom = roundf(B.bottom - DOCK_RISE * (1 - t)), .opacity = t) {
            cui_push_disabled(ui, !B.open);   /* (going down: nothing in it answers) */
            cui_box(ui, .dir = CUI_STACK) {
                /* the floor: the Dock's rectangle and the room above it, so a click there is not the editor's under it */
                kit_painted(ui, "dock-floor", CUI_PX(B.dock_r.w), CUI_PX(B.dock_r.h > 0 ? B.dock_r.h + DOCK_GROW : 0), paint_nothing, NULL, 0);
                cui_column(ui) {
                    cui_box(ui, .width = CUI_PX(1), .height = CUI_PX(DOCK_GROW)) {}
                    B.opened = B.open;
                    B.dock_r = cui_get_rect(ui, cui_make_id(ui, "dock"));   /* (as laid out last frame) */
                    B.dock_w = B.dock_r.w;
                    kit_dock_begin(ui, "dock", &(kit_dock_opts){ .max_width = vw - 32 - 8, .scroll = true, .hold = was_menu, .hold_x = B.hold_x });
                    int slots_was = B.slots;
                    float xs_was[UI_DOCK_PROJECTS];   /* (last frame's middles: the glides measured on them) */
                    memcpy(xs_was, B.slot_x, sizeof(float) * (size_t)slots_was);
                    B.slots = 0;
                    for (int i = 0; i < n; i++) {
                        const ui_project *pr = shown[i];
                        kit_tile t1;
                        tile_of(ui, pr, &t1, false, under);
                        t1.bar = true;   /* (12-14: the current one marked by a short bar under it, not a ring) */
                        bool lifted = B.dragging && pr->id == B.press_id, landing = !lifted && pr->id == B.land_id;
                        t1.gap = lifted || landing;   /* (its place goes with it, empty; it is painted over the Dock) */
                        float off = slide(ui, &bottom_slides, pr->id, (float)i, lifted);
                        if (off != 0 && i < slots_was) t1.dx = slot_x_at(xs_was, slots_was, (float)i + off) - xs_was[i];
                        cui_push_id_int(ui, (int)pr->id);
                        bool clicked = kit_dock_tile(ui, &t1, NULL);   /* (no tooltip: the card names it) */
                        cui_rect lr = cui_last_rect(ui);
                        if (lifted) { lift.t = t1; lift.k = 1; }
                        if (landing && lr.w > 0) {   /* set down: from where it was let go into its slot, shrinking back */
                            lift.t = t1;
                            lift.c = (cui_vec2){ lr.x + lr.w / 2 + B.land.x, lr.y + lr.h / 2 + B.land.y };
                            lift.d = fminf(lr.w, lr.h);
                            lift.k = fminf(1, hypotf(B.land.x, B.land.y) / B.land0);
                        }
                        if (lr.w > 0 && B.slots < UI_DOCK_PROJECTS) { B.slot_y[B.slots] = lr.y + lr.h / 2; B.slot_x[B.slots++] = lr.x + lr.w / 2; }
                        if (clicked && !B.dropped && !B.dragging) { ui_dock_open(pr->id); shut = true; }
                        if (cui_last_hovered(ui)) { hid = pr->id; hr = lr; }
                        /* its menu (12-10: as the rail's): the Dock stays while it is open, and after an item is picked */
                        kit_context_menu(ui, "tile-menu") {
                            if (!was_menu || B.menu_for != pr->id) B.hold_x = cui_mouse_pos(ui).x;   /* (just opened, on this tile) */
                            B.menu = true;
                            B.menu_for = pr->id;
                            int picked = tile_menu(ui, pr);
                            if (picked != TILE_PICK_NONE) dock_stick();   /* (the pointer is on the menu, off the Dock) */
                            if (picked == TILE_PICK_DIALOG) B.dialog = true;
                        }
                        cui_pop_id(ui);
                        B.tiles++;
                    }
                    if (kit_dock_add(ui, TR(sidebar_add_project))) { shut = true; add = true; }   /* a project added: after the Dock goes */
                    kit_dock_end(ui);
                }
            }
            cui_pop_disabled(ui);
        }
        /* the dragged tile, lifted, at the pointer (and let go, on its way into its slot): over the Dock (its own layer paints after the page's overlays), a
         * canvas that takes no input, so the pointer still reaches the tiles under it */
        if (up && lift.t.key) {
            if (B.dragging) {
                cui_vec2 m = cui_mouse_pos(ui);
                lift.c = (cui_vec2){ m.x - B.grab.x, m.y - B.grab.y };
                lift.d = B.press_d;
            }
            float room = roundf(lift.d * LIFT_SCALE) + 2 * LIFT_ROOM;
            cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = fmaxf(0, roundf(lift.c.x - room / 2)), .pad_top = fmaxf(0, roundf(lift.c.y - room / 2)))
                cui_canvas_ex(ui, "dock-lift", CUI_PX(room), CUI_PX(room), paint_lift, &lift, sizeof lift, &(cui_canvas_opts){ .no_input = true });
        }
    }
    if (!up) return;
    /* a press on a tile: held, maybe dragged (bottom_drag, next frames) */
    if (B.open && !B.held && hid && !B.menu && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) {
        cui_vec2 m = cui_mouse_pos(ui);
        B.held = true; B.press_id = hid; B.press_x = m.x;
        B.grab = (cui_vec2){ m.x - (hr.x + hr.w / 2), m.y - (hr.y + hr.h / 2) };
        B.press_d = fminf(hr.w, hr.h);
    }
    /* the hover card over a tile, as the rail's: after resting on it, from one to the next at once while it is open;
     * none while a menu is open or a tile is dragged */
    bool card_open = cui_popover_is_open(ui, "dock-bottom-card");
    if (B.menu || !B.open || B.dragging) { hid = 0; if (card_open) { cui_popover_close(ui, "dock-bottom-card"); card_open = false; } }
    B.card_seen = card_open;
    if (hid != B.hot) { B.hot = hid; B.hot_since = now; }
    if (hid && (card_open || now - B.hot_since >= CARD_DELAY)) {
        B.card_for = hid;
        B.card_anchor = hr;
        if (!card_open) cui_popover_open(ui, "dock-bottom-card");
    } else if (hid && !card_open) cui_request_wakeup(ui, (float)(CARD_DELAY - (now - B.hot_since)));
    B.card_r = card_open ? cui_get_rect(ui, cui_make_id(ui, "dock-bottom-card")) : (cui_rect){ 0 };
    const ui_project *cp = model_project(B.card_for);
    kit_popover(ui, "dock-bottom-card", .hover = true, .anchor = B.card_anchor, .placement = CUI_PLACE_TOP, .width = CARD_W, .pad = 10, .gap = 0,
                .max_height = fmaxf(120, B.card_anchor.y - 16)) {
        if (cp && card_body(ui, cp, B.card_anchor.y - 16)) shut = true;
    }
    if (B.menu && B.open) B.menu_kept++;
    if (shut) { cui_popover_close(ui, "dock-bottom-card"); dock_shut(); }
    double ms = (yb_now() - t0) * 1000;
    if (B.open && ms > B.build_ms) B.build_ms = ms;
    if (add) ui_add_project();   /* (the folder picker: the Dock going) */
}

bool ui_dock_test_bottom(int *tiles, float *width, bool *handle) { *tiles = B.tiles; *width = B.dock_w; *handle = B.shown; return B.opened; }
cui_rect ui_dock_test_rect(void) { return B.dock_r; }
bool ui_dock_test_bottom_card(void) { return B.card_seen; }
double ui_dock_test_build_ms(void) { double v = B.build_ms; B.build_ms = 0; return v; }
int ui_dock_test_pings(void) { int n = B.pings; B.pings = 0; return n; }
int ui_dock_test_menu_kept(void) { int n = B.menu_kept; B.menu_kept = 0; return n; }
int ui_dock_test_drags(void) { int n = B.drags; B.drags = 0; return n; }
bool ui_dock_test_notch(cui_rect *r) { if (r) *r = B.notch ? notch_paint.r : (cui_rect){ 0 }; return B.notch; }
/* self test: the bottom Dock's tile slots' middles as laid out last frame; how many */
int ui_dock_test_slots(float *x, int cap) { int k = B.slots < cap ? B.slots : cap; for (int i = 0; i < k; i++) x[i] = B.slot_x[i]; return k; }

/* ---- keys: the Dock, the next thread waiting, a project by its place ---- */

void ui_dock_key_open(cui_ctx *ui) {
    int mode = ui_dock_mode(ui);
    if (mode == UI_DOCK_BOTTOM) { if (B.open) dock_shut(); else dock_show(true); }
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
