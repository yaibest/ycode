/* The project Dock (batch 14, docs/design/product/project-dock.md): the projects as tiles (kit_tile) showing what their
 * threads are at (EV_PROJECT_SUMMARY), in one of two places: the rail, a column beside the sidebar (here, D4), or the
 * bottom Dock that comes up from the status bar's middle (D5). Which one the layout's setting says (ui_dock_mode); A
 * may have none, the workbench always one, C none. A click on a tile goes to the project's thread waiting longest
 * for the person, else as its row in the thread list does; the hover card lists what waits and what failed. Bots'
 * folders are not in it (they are the Bots section's).
 * With spaces made (docs/design/product/spaces.md SP3; PREF_DOCK_SPACES): every project by space, over the status bar or
 * out of the rail (dockpanel.c), in place of the strip here. What is in it, in which order, and dragging: dockdrag.c. */
#include "ui/views/dock_internal.h"
#include <ykit/dockbar.h>
#include "proto/link.h"
#include "client/spaces.h"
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
#define RAIL_TOP DOCK_RAIL_TOP
#define CARD_DELAY 0.3      /* the hover card after resting this long on a tile */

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

void ui_project_initials(const ui_project *p, char out[8]) { initials(p->name, out); }

void ui_home_path(const char *path, char *out, size_t cap) {
    const char *home = getenv("HOME");
    size_t hl = home ? strlen(home) : 0;
    if (!path) path = "";
    if (hl > 1 && !strncmp(path, home, hl) && (path[hl] == '/' || !path[hl])) yb_snprintf(out, cap, "~%s", path + hl);
    else yb_snprintf(out, cap, "%s", path);
}

bool dock_current(const ui_project *p) {
    const ui_project *cur = ui_list_project();
    return cur && (cur->id == p->id || (cur->group && ui_group_has(cur, p->id)));
}

/* all of a project's tile but its animations (kit_tile_prepare, the caller's) */
static void tile_fill(cui_ctx *ui, const ui_project *p, kit_tile *t, bool hovered, cui_color under) {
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
    t->active = dock_current(p);
    t->hovered = hovered;
    t->under = under;
    ui_picture pic = ui_project_picture(ui, p->id, 64, YC_PRIO_VISIBLE);   /* (64: sharp at 2x for the rail's 34, the Dock's 40) */
    t->has_picture = pic.state == UI_PIC_READY;
    t->picture = pic.tex;
}

void dock_plain_tile(cui_ctx *ui, const ui_project *p, kit_tile *t, cui_color under) {
    tile_fill(ui, p, t, false, under);
    t->parts = 0;
    t->count = 0;
    t->active = false;
}

void dock_tile(cui_ctx *ui, const ui_project *p, kit_tile *t, bool hovered, cui_color under) {
    tile_fill(ui, p, t, hovered, under);
    kit_tile_prepare(ui, t);
}

/* a space as one tile, while it is folded in the rail's panel: its short name over a row of its first projects' colors (the
 * current one longer, in the last place where it is not among them), its badges the sums */
void dock_space_tile(cui_ctx *ui, int64_t space, kit_tile *t, bool hovered, cui_color under) {
    const ui_project *cur = ui_list_project();
    int at = 0;
    while (at < M.nspaces && M.spaces[at].id != space) at++;
    const ui_space_sum *s = &dock_sums()[at];
    memset(t, 0, sizeof *t);
    t->key = -1 - space;
    t->group = true;
    t->hovered = hovered;
    t->under = under;
    t->active = ui_project_plain(cur) && ui_space_of(cur) == space;
    const ui_project *ps[KIT_TILE_MINIS];
    t->nmini = dock_projects(space, ps, KIT_TILE_MINIS);
    bool among = !t->active;
    for (int i = 0; i < t->nmini; i++) among = among || ps[i] == cur;
    if (!among && t->nmini) ps[t->nmini - 1] = cur;
    for (int i = 0; cur && cur->group && i < cur->nmembers && !t->active; i++) {   /* (a group in front: one of its members in it) */
        const ui_project *m = model_project(cur->members[i].id);
        t->active = m && ui_space_of(m) == space;
    }
    for (int i = 0; i < t->nmini; i++) {
        t->mini[i].color = ui_badge_color(ps[i]);
        t->mini[i].on = dock_current(ps[i]);
    }
    char name[YCS_SHORT_CAP];
    ycs_short(at < M.nspaces ? M.spaces[at].name : TR(space_none), name);
    yb_snprintf(t->initials, sizeof t->initials, "%s", name);
    t->parts = tile_parts(s->running, s->waiting, s->review, s->errors);
    t->count = s->waiting;
    kit_tile_prepare(ui, t);
}

/* ---- dragging, as the Dock of the system does (12-15; since batch 23 dockdrag.c's) ----
 * The dragged tile is lifted off its place (a shadow under it, a little larger) and follows the pointer; its place goes
 * with it as an empty slot and the other tiles glide aside to open it; let go, it glides from the pointer into that
 * slot. Gliding: each tile remembers the slot it was in; a new one turns the difference into an offset that eases to
 * nothing (SLIDE_TAU). In slots, not points, so the bottom Dock's growing under the pointer does not set it gliding.
 * Animations off: none of it, the tiles just are where they go */

#define SLIDE_TAU 0.06f       /* seconds: what is left of a glide falls to 1/e in it (settled in about 0.3 s) */
#define SLIDE_DONE 0.004f     /* slots: closer than this it is there */
#define LIFT_DEAD 2            /* frames a tile not built is remembered as gliding (past it it starts afresh) */

float dock_ease_away(cui_ctx *ui, float v) {   /* v this frame, a glide left of v last frame */
    return v * expf(-fminf(cui_delta_time(ui), 0.1f) / SLIDE_TAU);
}

/* tile key is at slot `at` this frame: how far (in slots) from it to draw it. snap: there at once (the dragged one) */
float dock_slide(cui_ctx *ui, slide_book *b, int64_t key, float at, bool snap) {
    uint64_t f = cui_frame_count(ui);
    slide_mem *e = NULL;
    for (int i = 0; i < b->n; i++) if (b->m[i].key == key) { e = &b->m[i]; break; }
    if (!e) {
        if (b->n < UI_DOCK_PROJECTS) e = &b->m[b->n++];
        else { e = &b->m[0]; for (int i = 1; i < b->n; i++) if (b->m[i].frame < e->frame) e = &b->m[i]; }
        e->key = key; e->at = at; e->off = 0; e->frame = f;
    }
    if (e->frame + LIFT_DEAD < f || snap || !kit_motion_on()) { e->at = at; e->off = 0; e->frame = f; return 0; }
    if (e->frame != f) { e->off = dock_ease_away(ui, e->off); e->frame = f; }
    if (at != e->at) { e->off += e->at - at; e->at = at; }
    if (fabsf(e->off) < SLIDE_DONE) e->off = 0;
    else cui_request_wakeup(ui, 0);
    return e->off;
}

/* where a click on it goes. The workbench (12-11): ui_project_focus's order alone (an error not seen, waiting, to review,
 * running, what it last showed). Else (not in the thread page) its first thread to review; its thread waiting longest for
 * the person (the summary's first "w" line); else as its row (ui_open_project) */
void ui_dock_open(int64_t project) {
    const ui_project *p = model_project(project);
    if (ui_lead_go_waiting(project)) return;   /* plan 30: what waits on its list, in its own conversation */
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
 * What was picked: nothing, an item, or one that opened a dialog (UI_PICKED_*: the bottom Dock stays while it is up) */
/* the tile's picture chosen (ui_pick): the core reads it (CMD_PROJECT_ICON) */
static void picture_picked(const char *path, int64_t project, int64_t b) { (void)b; ui_cmd(CMD_PROJECT_ICON, project, 0, path, NULL, 0, 0); }

int dock_project_menu(cui_ctx *ui, const ui_project *mp) {
    int picked = UI_PICKED_NONE;
    if (kit_menu_item(ui, TR(cmd_new_thread), .icon = CUI_ICON_PLUS)) { ui_new_thread(mp->id, false); picked = UI_PICKED_ITEM; }
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(dock_label_set), .icon = CUI_ICON_PENCIL)) { ui_start_tile_label(mp->id); picked = UI_PICKED_DIALOG; }   /* 12-10: its name */
    if (kit_menu_item(ui, TR(dock_picture_choose), .icon = CUI_ICON_IMAGE)) {   /* D6: its picture */
        ui_pick(&(ui_pick_opts){ .kind = UI_PICK_OPEN, .title = TR(dock_picture_choose), .filter_name = TR(dock_picture_kinds),
                                 .filter = "png;jpg;jpeg;gif;bmp;webp", .a = mp->id }, picture_picked);
        picked = UI_PICKED_ITEM;
    }
    if (kit_menu_item(ui, TR(dock_picture_initials), .icon = CUI_ICON_TYPE)) { ui_cmd(CMD_PROJECT_ICON, mp->id, 0, "-", NULL, 0, 0); picked = UI_PICKED_ITEM; }
    if (kit_menu_item(ui, TR(dock_picture_folder), .icon = CUI_ICON_FOLDER_OPEN)) { ui_cmd(CMD_PROJECT_ICON, mp->id, 0, NULL, NULL, 0, 0); picked = UI_PICKED_ITEM; }
    int gp = ui_group_project_menu(ui, mp);   /* plan 26: what it is; a group's members */
    if (gp != UI_PICKED_NONE) picked = gp;
    int sp = ui_space_project_menu(ui, mp);
    if (sp != UI_PICKED_NONE) picked = sp;
    kit_menu_separator(ui);
    if (kit_menu_item(ui, ui_remove_text(mp), .icon = CUI_ICON_X, .danger = true)) { ui_confirm_remove_project(mp->id); picked = UI_PICKED_DIALOG; }
    return picked;
}

/* the Dock's own menu ("+" with spaces made, a right click on it or on the Dock's empty part): what to add, and whether
 * the projects show by space. *add: a project, the caller's to do (once the bottom Dock is down) */
int dock_own_menu(cui_ctx *ui, bool *add) {
    int picked = UI_PICKED_NONE;
    if (kit_menu_item(ui, TR(sidebar_add_project), .icon = CUI_ICON_PLUS)) { *add = true; picked = UI_PICKED_ITEM; }
    if (kit_menu_item(ui, TR(group_new), .icon = CUI_ICON_PACKAGE)) { ui_group_new_open(0); picked = UI_PICKED_DIALOG; }
    if (!M.spaces_known) return picked;
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(space_new), .icon = CUI_ICON_LAYERS)) { ui_space_new_open(0); picked = UI_PICKED_DIALOG; }
    if (ui_space_tidy_can() && kit_menu_item(ui, TR(space_tidy), .icon = CUI_ICON_FOLDER)) { ui_space_tidy_open(); picked = UI_PICKED_DIALOG; }
    if (!ui_spaces_on()) return picked;
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(settings_dock_spaces), .checked = ui_pref(PREF_DOCK_SPACES) != 0)) { ui_pref_set(PREF_DOCK_SPACES, !ui_pref(PREF_DOCK_SPACES)); picked = UI_PICKED_ITEM; }
    return picked;
}

/* the hover card: the project's name, what its threads are at, the ones failed, waiting or to review (a click goes there) */
/* ---- the hover card (12-16): the project, then its threads in groups, each a row to go to ----
 * Its tile, name and folder at the top; under them the threads stopped on an error, waiting, done and not looked at yet (how
 * long ago), and running (the time since its turn began, counting), a group each with its count, YC_DOCK_ASKS rows at
 * most (the core's summary lists no more; the count is all of them). The same card by the rail (at its right) and over
 * the bottom Dock (above it) */

#define CARD_W 320.0f
#define CARD_ROW 30.0f
#define CARD_HEAD_TILE 30.0f

#define CARD_GROUPS UI_STATES   /* in ui_state_order */
static const char card_kind[CARD_GROUPS] = { 'e', 'w', 'r', 'u' };

typedef struct { char title[YC_DOCK_TITLE + 8], right[32]; int state; bool hovered; } card_row_paint;

static void paint_card_row(cui_ctx *ui, cui_rect row, void *user) {
    const card_row_paint *r = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, row, false, false, r->hovered);
    kit_color under = r->hovered ? kit_item_color(false, false, true) : p->popup_bg;
    float x = row.x + 8, cy = row.y + row.h / 2, is = 14;
    ui_state_icon(ui, r->state, (cui_vec2){ x + is / 2, cy }, is, 1);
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
bool dock_sum_line(const char *s, size_t len, long long *th, char *kind, long long *when, char *title, size_t cap) {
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

void dock_time(int state, long long when, time_t now, char *out, size_t cap) {
    out[0] = 0;
    if (when <= 0) return;
    long d = (long)(now - when);
    if (d < 0) d = 0;
    if (state == TILE_RUNNING) {   /* counting: 03:25, 1:02:07 */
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
    static const int group_name[CARD_GROUPS] = { TR_dock_card_failed, TR_dock_card_waiting, TR_dock_card_done, TR_dock_card_working };
    int counts[CARD_GROUPS] = { p->sum_error, p->sum_waiting, p->sum_review, p->sum_running };
    time_t now = time(NULL);
    {
        card_head_paint h;
        memset(&h, 0, sizeof h);
        dock_tile(ui, p, &h.t, false, kit_c(kit_pal()->popup_bg));
        h.t.active = false;
        h.t.parts = 0;   /* (its letters or picture alone: what it is at is in the groups under it) */
        h.t.fx = 0;
        yb_snprintf(h.name, sizeof h.name, "%s", p->label && *p->label ? p->label : p->name ? p->name : "");
        if (p->label && *p->label && p->name) yb_snprintf(h.name, sizeof h.name, "%s", p->name);
        ui_home_path(p->path, h.path, sizeof h.path);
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
            if (dock_sum_line(s, len, &th, &kind, &when, rp.title, sizeof rp.title) && kind == card_kind[g]) {
                if (!rp.title[0]) yb_snprintf(rp.title, sizeof rp.title, "%s", TR(common_thread));
                rp.state = ui_state_order[g];
                dock_time(rp.state, when, now, rp.right, sizeof rp.right);
                counting |= rp.state == TILE_RUNNING && when > 0;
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
    if (counting) { kit_wake_anim(ui, 0); cui_request_wakeup(ui, 1.0f - (float)fmod(cui_time(ui), 1.0)); }
    return picked;
}

/* ---- the rail ---- */

static struct {
    int64_t hot;                       /* the project under the pointer, */
    int64_t card_for, menu_for;        /* the card's project, the menu's */
    double hot_since;
    cui_rect card_anchor, add_r;
    int drawn;                         /* self test: tiles prepared the last frame it was built in */
    uint64_t built;                    /* ...that frame */
    bool card_seen;                    /* self test: its card open, as its build saw it (ids hash the scope they are asked in) */
} R;

typedef struct {
    int lo, hi;                        /* the visible rows [lo, hi) */
    float y[UI_DOCK_PROJECTS];             /* each one's top, gliding to its slot (lo..hi only) */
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
    dock_frame(ui);
    bool mine = ui_dock_mode(ui) == UI_DOCK_RAIL;   /* (else going: the bottom one's by now) */
    if (dock_panel()) {   /* its place in the row alone: it is a layer (dockpanel_side), as it widens over the page */
        cui_popover_close(ui, "dock-card");
        cui_column(ui, .id = "dock-rail", .width = CUI_PX(w), .height = CUI_FILL, .clip = true) {
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(RAIL_TOP - KIT_TOP_INSET)) { ui_drag_area(ui, "dock-rail-drag", CUI_FILL); }
            ui_drag_area(ui, "dock-rail-rest", CUI_FILL);
        }
        return;
    }
    static const ui_project *list[UI_DOCK_PROJECTS];
    int n = dock_strip(list, UI_DOCK_PROJECTS);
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
            rp->lo = lo; rp->hi = hi;
            cui_vec2 m = cui_mouse_pos(ui);
            cui_rect area = cui_get_rect(ui, cui_make_id(ui, "dock-rail-tiles"));
            bool over = area.w > 0 && m.x >= area.x && m.x < area.x + area.w && m.y >= area.y && m.y < area.y + area.h && kit_hovering(ui, "dock-rail-tiles");
            int hot = over && !dock_dragging() ? (int)floorf((m.y - area.y) / RAIL_ROW) : -1;
            if (hot < lo || hot >= hi) hot = -1;
            cui_color under = kit_c(kit_pal()->frame_bg);
            #define RAIL_RECT(i) ((cui_rect){ area.x + (RAIL_W - RAIL_TILE) / 2, area.y + (i) * RAIL_ROW + (RAIL_ROW - RAIL_TILE) / 2, RAIL_TILE, RAIL_TILE })
            for (int i = lo; i < hi; i++) {
                const ui_project *p = list[i];
                bool gap = dock_gap(false, p->id);
                dock_tile(ui, p, &rp->t[i], i == hot, under);
                rp->t[i].gap = gap;   /* (its place goes with it, empty; dockdrag.c paints it at the pointer) */
                rp->y[i] = (i + dock_slide(ui, &rail_slides, p->id, (float)i, gap)) * RAIL_ROW + (RAIL_ROW - RAIL_TILE) / 2;
                if (area.w > 0 && mine) dock_put(DT_PROJECT, p->id, 0, RAIL_RECT(i));
                R.drawn++;
            }
            if (area.w > 0 && mine) {
                dockhint_at((cui_rect){ area.x, RAIL_TOP, RAIL_W, fminf(cui_viewport_size(ui).y - RAIL_TOP - KIT_STATUS - 8, content + 2 * RAIL_ROW) }, true);
                dock_put_area((cui_rect){ area.x - 8, RAIL_TOP, RAIL_W + 24, cui_viewport_size(ui).y - RAIL_TOP - KIT_STATUS }, true, false);
            }
            cui_box(ui, .id = "dock-rail-scroll", .width = CUI_FILL, .height = CUI_PX(content),
                    .max_height = fmaxf(RAIL_ROW, cui_viewport_size(ui).y - RAIL_TOP - KIT_STATUS - 2 * RAIL_ROW), .scroll_y = true) {
                cui_canvas_result r = kit_painted(ui, "dock-rail-tiles", CUI_PX(RAIL_W), CUI_PX(content), paint_rail, rp, sizeof *rp);
                const ui_project *he = hot >= 0 ? list[hot] : NULL;
                if (r.pressed && he) dock_press(ui, false, he->id, RAIL_RECT(hot));
                if (r.clicked && !dock_dragging() && !dock_dropped() && he) ui_dock_open(he->id);
                if (cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) R.menu_for = he ? he->id : 0;
                kit_context_menu(ui, "dock-rail-menu") {
                    const ui_project *mp = model_project(R.menu_for);
                    if (mp) dock_project_menu(ui, mp);
                    else { bool add = false; dock_own_menu(ui, &add); if (add) ui_add_project(); }
                }
                if (he) cui_set_cursor(ui, CUI_CURSOR_HAND);
                /* the hover card: after resting on a tile; from one to the next at once while it is open */
                int64_t hid = he ? he->id : 0;
                bool card_open = cui_popover_is_open(ui, "dock-card");
                double now = cui_time(ui);
                R.card_seen = card_open;
                if (hid != R.hot) { R.hot = hid; R.hot_since = now; }
                if (he && (card_open || now - R.hot_since >= CARD_DELAY)) {
                    R.card_for = he->id;
                    R.card_anchor = RAIL_RECT(hot);
                    if (!card_open) cui_popover_open(ui, "dock-card");
                } else if (he) cui_request_wakeup(ui, (float)fmax(0.01, CARD_DELAY - (now - R.hot_since)));
                const ui_project *cp = model_project(R.card_for);
                kit_popover(ui, "dock-card", .hover = true, .anchor = R.card_anchor, .placement = CUI_PLACE_RIGHT_START, .width = CARD_W, .pad = 10, .gap = 0,
                            .max_height = cui_viewport_size(ui).y - 32) {
                    if (cp && card_body(ui, cp, cui_viewport_size(ui).y - 32)) cui_popover_close(ui, "dock-card");
                }
            }
            #undef RAIL_RECT
            cui_row(ui, .width = CUI_FILL, .height = CUI_PX(RAIL_ROW), .justify = CUI_JUSTIFY_CENTER, .align = CUI_ALIGN_CENTER) {
                if (ui_icon_button(ui, "dock-add", ICON_PLUS, KIT_BUTTON, TR(sidebar_add_project))) { if (ui_spaces_on()) cui_popover_open(ui, "dock-add-menu"); else ui_add_project(); }
                R.add_r = cui_last_rect(ui);
                if (cui_last_hovered(ui) && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) cui_popover_open(ui, "dock-add-menu");
                kit_menu(ui, "dock-add-menu", .anchor = R.add_r, .placement = CUI_PLACE_RIGHT_START) { bool add = false; dock_own_menu(ui, &add); if (add) ui_add_project(); }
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
#define HANDLE_DOTS KIT_HANDLE_DOTS   /* a dot a project, in the Dock's order (the Nth dot is the Nth tile); past it "+N" */
#define HANDLE_DOTS_NARROW 6   /* a status bar narrower than HANDLE_NARROW (what is at its right begins just past the middle), a message box than 600 */
#define HANDLE_NARROW 1000.0f
#define HANDLE_DOT_R KIT_HANDLE_DOT_R   /* a dot (12-11: 7 across, was 5: hard to see; ykit/dockbar.h) */
#define HANDLE_STEP KIT_HANDLE_STEP     /* from one dot to the next */
#define HANDLE_H 20.0f
#define PANEL_MOST 1100.0f     /* the panel no wider */
#define DOCK_EDGE 12.0f       /* the Dock kept this far inside the window's sides, centered over the handle */
#define DOCK_GROW 28.0f       /* room above the Dock for a tile growing (40 x 1.6 = 64, 24 more, and its ring) */
#define LIVE_CARD 6.0f         /* the live row's card over the strip, above the room a tile grows into: how much higher than its lines */
#define LIVE_CHIPS 58.0f       /* its chips, from its left */
#define DOCK_LEAVE 0.25        /* the pointer off the handle, the Dock and its card this long: it goes */
#define DOCK_RISE 8.0f         /* coming up: from this far below */
#define HANDLE_PING 0.9        /* a project starting to wait while the Dock is shut: a ring going out from the handle; a thread done: a green one */
#define DONE_SETTLE 0.4        /* one done is still to review this long after: the ring. The one being looked at is seen by then */
#define HANDLE_MARK 13.0f      /* the panel's handle: a state's icon, then its number */
#define HANDLE_BREATH_S 1.8    /* a running project's dot breathing (12-14): one breath */
#define HANDLE_BREATH_FPS 30.0f
#define NOTCH_H 16.0f          /* PREF_DOCK_AT composer: the handle as a notch on the message box's top edge */
#define NOTCH_MIN_W 240.0f     /* a message box narrower than this: the handle stays in the status bar */
#define BLUR_GRACE 0.3         /* the window not in front this long: the Dock goes (a file dialog from its menu comes back sooner) */

static struct {
    double on_since, moved_at, ping_at;
    cui_vec2 last;
    int waiting_was;           /* every project's waiting count, last frame: a rise pings the handle */
    unsigned dones_was;        /* M.dones last frame */
    int review_was, review_base;   /* the threads to review last frame; before the one just done */
    uint64_t frame;            /* the handle built last in */
    double done_at;            /* when it was done; 0 none to look at again */
    bool ping_done;            /* the ring is a done one's */
    int done_pings;            /* self test: those since the last call */
    int test_count[TILE_STATES], test_kinds, test_group;   /* self test: the handle as painted last */
    bool shown, opened;        /* self tests: the handle painted, the Dock open, last frame */
    int tiles;                 /* self test: tiles in the Dock last frame */
    float dock_w;              /* self test: the Dock's width as laid out */
    cui_rect live_r;           /* the live row's card over the strip, w 0 none */
    cui_rect dock_r;           /* its rectangle, as laid out last frame (the pointer on it keeps it) */
    double build_ms;           /* self test: the longest build of the open Dock since the last call */
    int pings;                 /* self test: the handle's pings since the last call */
    int64_t hot, card_for;     /* the project under the pointer, the card's */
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
    int slots;                 /* the tiles laid out last frame, their middles (what the glides are measured on) */
    float slot_x[UI_DOCK_PROJECTS];
    cui_rect menu_at;          /* what the Dock's own menu is anchored to */
    bool notch;                /* the handle on the message box (PREF_DOCK_AT): the layer paints it */
    bool panel;                /* as built last: the panel, not the strip */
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
    bool ping_done;            /* the ring: a thread done, not one waiting */
    int group;                 /* the strip's: the project groups' most pressing state, a dot after the others; TILE_IDLE none */
    bool group_run;
    float group_at;
    int kinds, kind[UI_STATES], count[UI_STATES];   /* the panel's: an icon and a number for each state something is in, not a dot a project */
    float at[UI_STATES], wide; /* each one's icon's left, from the handle's; its width (0: by its dots) */
} handle_paint;

static handle_paint notch_paint;   /* the handle the layer paints on the message box (ui_dock_bottom's, this frame) */

static kit_color dot_color(const kit_palette *p, int st) {
    return st == TILE_WAITING ? p->warning : st == TILE_ERROR ? p->error : st == TILE_REVIEW ? p->git[KIT_GIT_ADDED]
         : st == TILE_RUNNING ? p->accent : p->text_dim;
}

/* the handle as YKit's (ykit/dockbar.h): each dot its project's state's color, an idle one dimmer */
static void paint_handle(cui_ctx *ui, cui_rect window, void *user) {
    (void)window;
    const handle_paint *h = user;
    const kit_palette *p = kit_pal();
    kit_dock_handle k = { .r = h->r, .n = h->n, .more = h->more, .more_color = dot_color(p, h->more_state), .lit = h->lit, .notch = h->notch,
                          .fade = h->fade, .breath = h->breath };
    for (int i = 0; i < h->n && i < KIT_HANDLE_DOTS; i++) {
        k.dot[i] = dot_color(p, h->state[i]);
        k.dot_alpha[i] = h->state[i] == TILE_IDLE ? 0.55f : 1;
        k.run[i] = h->run[i];
    }
    kit_dock_handle_paint(ui, &k);
    float cy = h->r.y + h->r.h / 2;
    if (h->ping > 0 && h->ping < 1) {   /* the ring going out: something waits, or a thread is done */
        cui_color c = kit_c(dot_color(p, h->ping_done ? TILE_REVIEW : TILE_WAITING));
        c.a = (uint8_t)(c.a * 0.7f * (1 - h->ping) * h->fade);
        float e = 10 * h->ping;
        cui_draw_rect_border(ui, (cui_rect){ h->r.x - e, h->r.y - e, h->r.w + 2 * e, h->r.h + 2 * e }, CUI_CORNERS(h->r.h / 2 + e), (cui_color){ 0 }, c, 1.5f);
    }
    if (h->group != TILE_IDLE) {
        cui_color c = kit_c(dot_color(p, h->group));
        c.a = (uint8_t)(c.a * h->fade * (h->group_run ? 0.35f + 0.65f * h->breath : 1));
        cui_draw_circle(ui, (cui_vec2){ h->r.x + h->group_at, cy }, HANDLE_DOT_R, c);
    }
    for (int i = 0; i < h->kinds; i++) {
        cui_color num = kit_c(p->text_muted);
        num.a = (uint8_t)(num.a * h->fade);
        char t[16];
        yb_snprintf(t, sizeof t, "%d", h->count[i]);
        ui_state_icon(ui, h->kind[i], (cui_vec2){ h->r.x + h->at[i] + HANDLE_MARK / 2, cy }, HANDLE_MARK, h->fade);
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ h->r.x + h->at[i] + HANDLE_MARK + 4, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, h->r.y, h->r.h) }, num, t, -1);
    }
}

static bool in_rect(cui_vec2 m, cui_rect r) { return r.w > 0 && m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h; }

static void dock_shut(void) {
    if (B.open) dockpanel_closed();
    B.open = false; B.sticky = false; B.out_since = 0;
}

void dock_leave(void) { dock_shut(); }

static void dock_stick(void) { B.sticky = true; B.met = false; B.out_since = 0; }

static void dock_show(bool by_key, bool field) {   /* field: the panel's filter takes the keyboard (asked for, not just pointed at) */
    if (!B.open) { B.met = false; B.out_since = 0; dockpanel_opened(field); }
    B.open = true;
    B.sticky = by_key;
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
    dock_frame(ui);
    if (on) {
        bool name = false;
        int64_t made = ui_space_open_wanted(&name);
        if (made && dock_panel()) { dock_show(true, false); dockpanel_reveal(made, name); }   /* (one just made: the Dock comes up with it) */
    }
    static const ui_project *list[UI_DOCK_PROJECTS];
    bool panel = dock_panel();
    int n = panel ? 0 : dock_strip(list, UI_DOCK_PROJECTS);
    ui_space_sum groups;   /* (project groups have no tile here, but what goes on in them is said) */
    const ui_space_sum every = *dock_every(&groups);
    handle_paint h;
    memset(&h, 0, sizeof h);
    int most = bar.w < (notch ? 600 : HANDLE_NARROW) ? HANDLE_DOTS_NARROW : HANDLE_DOTS;
    for (int i = 0; i < n; i++) {
        const ui_project *p = list[i];
        ui_space_sum s = { p->sum_running, p->sum_waiting, p->sum_review, p->sum_error, 1 };
        int st = tile_state(s.running, s.waiting, s.review, s.errors);
        if (h.n < most) { h.run[h.n] = s.running > 0; h.state[h.n++] = st; }
        else if (st > h.more_state) h.more_state = st;   /* (TILE_* rise with how pressing they are) */
    }
    h.more = n - h.n;
    if (panel) {   /* what the projects are at, added up; nothing: three quiet dots */
        float x = 10;
        for (int i = 0; i < UI_STATES; i++) {
            int count = ui_sum_state(&every, ui_state_order[i]);
            if (!count) continue;
            char t[16];
            yb_snprintf(t, sizeof t, "%d", count);
            h.kind[h.kinds] = ui_state_order[i]; h.count[h.kinds] = count; h.at[h.kinds++] = x;
            x += HANDLE_MARK + 4 + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, t, -1).width + 10;
        }
        if (!h.kinds) for (h.n = 0; h.n < 3; h.n++) h.state[h.n] = TILE_IDLE;
        h.wide = h.kinds ? roundf(x) : 0;
    } else {   /* the project groups', after the projects' */
        h.group = tile_state(groups.running, groups.waiting, groups.review, groups.errors);
        h.group_run = groups.running > 0;
    }
    float w = h.wide > 0 ? h.wide : 20 + h.n * HANDLE_STEP + (h.more ? 28 : 0);
    if (h.group != TILE_IDLE) {   /* a dot more, a little apart */
        float x = 10 + h.n * HANDLE_STEP + 4;
        char t[16];
        yb_snprintf(t, sizeof t, "+%d", h.more);
        if (h.more) x += cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, t, -1).width + 6;
        h.group_at = x + HANDLE_DOT_R;
        w = roundf(x + 2 * HANDLE_DOT_R + 11);
    }
    memset(B.test_count, 0, sizeof B.test_count);
    for (int i = 0; i < h.kinds; i++) B.test_count[h.kind[i]] = h.count[i];
    B.test_kinds = h.kinds; B.test_group = h.group != TILE_IDLE ? h.group : -1;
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
    /* running projects' dots breathe, while the window can be seen and animations are on */
    if (panel) ui_counts_wake(ui, &every);   /* (its arc turns) */
    bool breathing = h.group_run;
    for (int i = 0; i < h.n; i++) breathing |= h.run[i];
    if (breathing && kit_motion_on()) {   /* (not seen: where it was) */
        h.breath = 0.5f - 0.5f * cosf((float)(2 * 3.14159265 * fmod(kit_anim_time(ui), HANDLE_BREATH_S) / HANDLE_BREATH_S));
        kit_wake_anim(ui, HANDLE_BREATH_FPS);
    } else h.breath = 1;
    /* opening: a click; or resting on it HANDLE_DWELL, not crossing it fast */
    cui_vec2 m = cui_mouse_pos(ui);
    bool over = focused && in_rect(m, h.r);
    float speed = now > B.moved_at ? hypotf(m.x - B.last.x, m.y - B.last.y) / (float)((now - B.moved_at) * 1000) : 0;
    if (m.x != B.last.x || m.y != B.last.y) { B.last = m; B.moved_at = now; }
    if (!over) B.on_since = 0;
    else if (!B.on_since || speed > HANDLE_FAST) B.on_since = now;
    if (on && over && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) { if (B.open) dock_shut(); else dock_show(false, true); }
    else if (on && over && !B.open && B.on_since && now - B.on_since >= HANDLE_DWELL) dock_show(false, false);
    else if (on && over && !B.open && B.on_since) cui_request_wakeup(ui, (float)(HANDLE_DWELL - (now - B.on_since)));
    if (over) cui_set_cursor(ui, CUI_CURSOR_HAND);
    /* staying: the pointer on the handle, the Dock (and the room above it a tile grows into) or its card; a menu or a
     * dialog from it up. Going: DOCK_LEAVE after the last of them ends; Esc, a click elsewhere at once */
    if (B.open) {
        cui_rect d = B.dock_r;
        if (d.w > 0) d = (cui_rect){ d.x - 8, d.y - (panel ? 8 : DOCK_GROW), d.w + 16, d.h + (panel ? 8 : DOCK_GROW) };
        cui_rect lr = B.live_r;   /* (the live row's card, down to the strip) */
        if (lr.w > 0) lr = (cui_rect){ lr.x - 8, lr.y - 8, lr.w + 16, lr.h + 8 + DOCK_GROW };
        bool pointer_on = focused && (over || in_rect(m, d) || in_rect(m, lr) || in_rect(m, B.card_r) || dockhint_has(m));
        bool released = B.dialog && !ui_project_dialog_open();   /* (its button's click, its Esc: not the Dock's) */
        if (released) { B.dialog = false; dock_stick(); }
        bool held = B.menu_was || docklive_busy() || B.dialog || released || dock_held() || dock_dropped() || (panel && dockpanel_busy());   /* (a tile dragged out past it: kept until let go) */
        if (pointer_on) B.met = true;
        bool typing = panel && dockpanel_has_esc();   /* (its filter: Esc empties it first) */
        if (pointer_on || held || typing || (B.sticky && !B.met)) B.out_since = 0;
        else if (B.out_since <= 0) B.out_since = now;
        else if (now - B.out_since > DOCK_LEAVE) dock_shut();
        if (B.open && B.out_since > 0) cui_request_wakeup(ui, (float)(DOCK_LEAVE - (now - B.out_since)) + 0.01f);
        if (B.open && !held && !typing && cui_key_pressed(ui, CUI_KEY_ESCAPE)) dock_shut();
        if (B.open && !held && !pointer_on && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) dock_shut();
    }
    /* a project starting to wait while it is shut: the handle pings once */
    if (every.waiting > B.waiting_was && !B.open && kit_motion_on()) { B.ping_at = now; B.ping_done = false; B.pings++; }
    B.waiting_was = every.waiting;
    /* a thread done: a green one, once it is sure nobody is looking at it (its end seen takes it off the count again) */
    if (B.frame + 1 < cui_frame_count(ui)) { B.dones_was = M.dones; B.review_was = every.review; B.done_at = 0; }   /* (the handle back after a while away: what was done meanwhile is old) */
    B.frame = cui_frame_count(ui);
    if (M.dones > B.dones_was && !B.done_at) { B.done_at = now; B.review_base = B.review_was; }
    B.dones_was = M.dones;
    if (B.done_at && now - B.done_at >= DONE_SETTLE) {
        B.done_at = 0;
        if (every.review > B.review_base && !B.open && kit_motion_on()) {
            B.done_pings++;
            if (!B.ping_at || now - B.ping_at >= HANDLE_PING) { B.ping_at = now; B.ping_done = true; }   /* (one that waits says more) */
        }
    } else if (B.done_at) cui_request_wakeup(ui, (float)(DONE_SETTLE - (now - B.done_at)) + 0.01f);
    B.review_was = every.review;
    if (B.ping_at > 0 && now - B.ping_at < HANDLE_PING) { h.ping = (float)((now - B.ping_at) / HANDLE_PING); h.ping_done = B.ping_done; cui_request_wakeup(ui, 0); }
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


/* x at a fractional slot (between the middles laid out last frame; past the ends, at the pitch of the nearest two) */
static float slot_x_at(const float *xs, int k, float at) { return kit_slot_x_at(xs, k, at); }

/* the strip: the tiles, growing under the pointer; where one was dragged, right clicked, pointed at: *he, its place *hr */
static void strip(cui_ctx *ui, const ui_project *const *list, int n, bool was_menu, float vw, const ui_project **he, cui_rect *hr, bool *shut, bool *add, bool *own) {
    cui_color under = kit_c(kit_pal()->popup_bg);
    kit_dock_begin(ui, "dock", &(kit_dock_opts){ .max_width = vw - 32 - 8, .scroll = true, .hold = was_menu, .hold_x = B.hold_x });
    int slots_was = B.slots;
    float xs_was[UI_DOCK_PROJECTS];   /* (last frame's middles: the glides measured on them) */
    memcpy(xs_was, B.slot_x, sizeof(float) * (size_t)slots_was);
    B.slots = 0;
    for (int i = 0; i < n; i++) {
        const ui_project *p = list[i];
        kit_tile t1;
        dock_tile(ui, p, &t1, false, under);
        t1.bar = true;   /* (12-14: the current one marked by a short bar under it, not a ring) */
        t1.gap = dock_gap(false, p->id);   /* (its place goes with it, empty; dockdrag.c paints it over the Dock) */
        float off = dock_slide(ui, &bottom_slides, p->id, (float)i, t1.gap);
        if (off != 0 && i < slots_was) t1.dx = slot_x_at(xs_was, slots_was, (float)i + off) - xs_was[i];
        cui_push_id_int(ui, (int)p->id);
        bool clicked = kit_dock_tile(ui, &t1, NULL);   /* (no tooltip: the card names it) */
        cui_rect lr = cui_last_rect(ui);
        if (lr.w > 0 && B.slots < UI_DOCK_PROJECTS) B.slot_x[B.slots++] = lr.x + lr.w / 2;
        dock_put(DT_PROJECT, p->id, 0, lr);
        if (clicked && !dock_dropped() && !dock_dragging()) { ui_dock_open(p->id); *shut = true; }
        if (cui_last_hovered(ui)) { *he = p; *hr = lr; }
        /* its menu (12-10: as the rail's): the Dock stays while it is open, and after an item is picked */
        kit_context_menu(ui, "tile-menu") {
            if (!was_menu || B.menu_for != p->id) B.hold_x = cui_mouse_pos(ui).x;   /* (just opened, on this tile) */
            B.menu = true;
            B.menu_for = p->id;
            int picked = dock_project_menu(ui, p);
            if (picked != UI_PICKED_NONE) dock_stick();   /* (the pointer is on the menu, off the Dock) */
            if (picked == UI_PICKED_DIALOG) B.dialog = true;
        }
        cui_pop_id(ui);
        B.tiles++;
    }
    if (kit_dock_add(ui, TR(sidebar_add_project))) {   /* a project added: after the Dock goes; with spaces made, its menu */
        if (ui_spaces_on()) { B.menu_at = cui_last_rect(ui); *own = true; }
        else { *shut = true; *add = true; }
    }
    if (cui_last_hovered(ui) && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) { B.menu_at = cui_last_rect(ui); *own = true; }
    kit_dock_end(ui);
}

static void paint_panel(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_shadow(ui, r, CUI_CORNERS(KIT_RADIUS_POPUP + 4), 24, 0, (cui_vec2){ 0, 8 }, (cui_color){ 0, 0, 0, kit_pal()->dark ? 130 : 50 });
    kit_card(ui, r, KIT_RADIUS_POPUP + 4, 1);
}

/* the Dock: the strip's tiles or the panel (dockpanel.c), within the window; over the layout, its last part (ui_window).
 * The room it takes (and the room above it a tile grows into) takes the clicks; the rest of the layer lets them through.
 * The handle on the message box (PREF_DOCK_AT) is painted here too, under the menus and dialogs */
void ui_dock_layer(cui_ctx *ui) {
    B.opened = false;
    B.tiles = 0;
    bool was_menu = B.menu, panel = dock_panel();
    B.menu_was = B.menu;
    B.menu = false;
    float t = kit_ease_progress(ui, "dock-bottom-open", B.live && B.open);
    bool up = t > 0.002f && B.live;
    if (!up) {
        if (t <= 0.002f) { B.dock_r = (cui_rect){ 0 }; B.card_r = (cui_rect){ 0 }; B.menu_was = false; }
        if (B.card_for) cui_popover_close(ui, "dock-bottom-card");
        B.card_for = 0;
        docklive_closed(ui);
        B.live_r = (cui_rect){ 0 };
        if (was_menu) cui_popover_close(ui, "dock-own");   /* (gone under its menu: another layout. Left open, a dialog would not take Esc) */
        dockpanel_side(ui, ui_dock_mode(ui) == UI_DOCK_RAIL ? ui_dock_rail_width(ui) : 0);
        if (!B.notch) return;
    }
    if (panel != B.panel) { B.dock_r = (cui_rect){ 0 }; B.dock_w = 0; B.panel = panel; }   /* (the setting changed: another width) */
    static const ui_project *list[UI_DOCK_PROJECTS];
    int n = panel ? 0 : dock_strip(list, UI_DOCK_PROJECTS);
    double now = cui_time(ui);
    float vw = cui_viewport_size(ui).x;
    bool shut = false, add = false, own = false;   /* a tile clicked, a thread in the card picked, "+": the Dock goes; its own menu asked for */
    const ui_project *he = NULL;      /* the tile under the pointer, where */
    cui_rect hr = { 0 };
    cui_vec2 mp = cui_mouse_pos(ui);
    double t0 = yb_now();
    dockpanel_at pat = { .width = vw - 32 < PANEL_MOST ? vw - 32 : PANEL_MOST, .room = cui_viewport_size(ui).y - B.bottom - DOCK_EDGE };
    float pw = 0, ph = 0;
    if (panel && up) { dockpanel_layout(ui, &pat, &pw, &ph); B.dock_w = pw; }
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        if (B.notch)   /* the handle on the message box's top edge: a canvas of its own there, so a click on it is not the box's */
            cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_left = notch_paint.r.x, .pad_top = notch_paint.r.y)
                kit_painted(ui, "dock-notch", CUI_PX(notch_paint.r.w), CUI_PX(notch_paint.r.h), paint_notch, &notch_paint, sizeof notch_paint);
        /* across: centered over the handle (12-15: it was the window's middle, off to one side of a handle on a message
         * box that is not in the middle), kept DOCK_EDGE inside the window. Its width as laid out last frame (coming up
         * again: as it was when it went); never laid out yet: the window's middle */
        float dw = pw > 0 ? pw : B.dock_r.w > 0 ? B.dock_r.w : B.dock_w, left = 0;
        if (dw > 0) {
            left = roundf(B.mid - dw / 2);
            if (left > vw - DOCK_EDGE - dw) left = vw - DOCK_EDGE - dw;
            if (left < DOCK_EDGE) left = DOCK_EDGE;
        }
        /* the live row over the strip: a card of its own, centered as the strip is (in the panel it is the panel's) */
        float lk = up && !panel ? docklive_shown(ui) : 0;
        B.live_r = (cui_rect){ 0 };
        if (lk > 0.002f && B.dock_r.h > 0) {
            float lw = roundf(LIVE_CHIPS + docklive_layout(ui, vw - 2 * DOCK_EDGE - LIVE_CHIPS - 10) + 10), up_by = B.bottom - DOCK_RISE * (1 - t) + B.dock_r.h + DOCK_GROW, lh = roundf(docklive_high(ui)) + LIVE_CARD;
            float lx = roundf(fmaxf(DOCK_EDGE, fminf(B.mid - lw / 2, vw - DOCK_EDGE - lw)));
            B.live_r = (cui_rect){ lx, cui_viewport_size(ui).y - roundf(up_by) - lh, lw, lh };
            cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_START, .justify = CUI_JUSTIFY_END, .pad_left = lx, .pad_bottom = roundf(up_by), .opacity = fmaxf(0.01f, t * lk)) {
                cui_push_disabled(ui, !B.open);
                cui_box(ui, .dir = CUI_STACK, .width = CUI_PX(lw), .height = CUI_PX(lh)) {
                    cui_canvas_ex(ui, "dock-live-card", CUI_PX(lw), CUI_PX(lh), paint_panel, NULL, 0, &(cui_canvas_opts){ .unclipped = true });
                    cui_box(ui, .width = CUI_PX(lw), .height = CUI_PX(lh), .justify = CUI_JUSTIFY_CENTER)
                        if (docklive_build(ui, lw, 14, LIVE_CHIPS, false)) shut = true;
                }
                cui_pop_disabled(ui);
            }
        }
        if (up)
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = dw > 0 ? CUI_ALIGN_START : CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_END,
                .pad_left = left, .pad_bottom = roundf(B.bottom - DOCK_RISE * (1 - t)), .opacity = t) {
            cui_push_disabled(ui, !B.open);   /* (going down: nothing in it answers) */
            B.opened = B.open;
            if (panel) cui_box(ui, .id = "dock", .dir = CUI_STACK, .width = CUI_PX(pw), .height = CUI_PX(ph)) {
                B.dock_r = (cui_rect){ left, cui_viewport_size(ui).y - roundf(B.bottom - DOCK_RISE * (1 - t)) - ph, pw, ph };
                cui_canvas_ex(ui, "dock-panel", CUI_PX(pw), CUI_PX(ph), paint_panel, NULL, 0, &(cui_canvas_opts){ .unclipped = true });
                int did = dockpanel_build(ui, &pat, B.dock_r);
                shut = did == DOCKPANEL_WENT || did == DOCKPANEL_ADD;
                add = did == DOCKPANEL_ADD;
                if (did == DOCKPANEL_MENU || did == DOCKPANEL_DIALOG) dock_stick();
                if (did == DOCKPANEL_DIALOG) B.dialog = true;
                B.tiles = ui_dock_test_panel(ui, NULL, NULL);
            }
            else cui_box(ui, .dir = CUI_STACK) {
                /* the floor: the Dock's rectangle and the room above it, so a click there is not the editor's under it */
                kit_painted(ui, "dock-floor", CUI_PX(B.dock_r.w), CUI_PX(B.dock_r.h > 0 ? B.dock_r.h + DOCK_GROW : 0), paint_nothing, NULL, 0);
                cui_column(ui) {
                    cui_box(ui, .width = CUI_PX(1), .height = CUI_PX(DOCK_GROW)) {}
                    B.dock_r = cui_get_rect(ui, cui_make_id(ui, "dock"));   /* (as laid out last frame) */
                    B.dock_w = B.dock_r.w;
                    strip(ui, list, n, was_menu, vw, &he, &hr, &shut, &add, &own);
                }
            }
            cui_pop_disabled(ui);
        }
    }
    if (!up) return;
    if (docklive_list(ui)) shut = true;
    if (B.open && B.dock_r.w > 0) {
        cui_rect all = B.dock_r;   /* (the hint stands over the live row's card too) */
        if (B.live_r.w > 0) { all.h += all.y - B.live_r.y; all.y = B.live_r.y; }
        dockhint_at(all, false);
        dock_put_area(panel ? B.dock_r : (cui_rect){ B.dock_r.x - 16, B.dock_r.y - DOCK_GROW, B.dock_r.w + 32, B.dock_r.h + DOCK_GROW + 24 }, false, panel);
    }
    /* the strip's own part right clicked (between the tiles, its edges) */
    if (!panel && B.open && !he && !own && !was_menu && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT) && in_rect(mp, B.dock_r) && !cui_popover_is_open(ui, "dock-own")) {
        B.menu_at = (cui_rect){ mp.x, mp.y, 1, 1 };
        own = true;
    }
    if (own) cui_popover_open(ui, "dock-own");
    if (!panel) kit_menu(ui, "dock-own", .anchor = B.menu_at, .placement = CUI_PLACE_TOP_START) {
        B.menu = true;
        int picked = dock_own_menu(ui, &add);
        if (add) shut = true;
        else if (picked != UI_PICKED_NONE) dock_stick();
        if (picked == UI_PICKED_DIALOG) B.dialog = true;
    }
    if (B.menu && !was_menu && B.menu_at.w > 0 && !he) B.hold_x = mp.x;
    if (B.open && he && !B.menu && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) dock_press(ui, false, he->id, hr);   /* held, maybe dragged (dockdrag.c, next frames) */
    /* the hover card over a tile, as the rail's: after resting on it, from one to the next at once while it is open; none
     * while a menu is open or a tile is dragged */
    bool card_open = cui_popover_is_open(ui, "dock-bottom-card");
    if (B.menu || !B.open || dock_dragging() || panel) { he = NULL; if (card_open) { cui_popover_close(ui, "dock-bottom-card"); card_open = false; } }
    B.card_seen = card_open;
    int64_t hid = he ? he->id : 0;
    if (hid != B.hot) { B.hot = hid; B.hot_since = now; }
    if (he && (card_open || now - B.hot_since >= CARD_DELAY)) {
        B.card_for = he->id;
        B.card_anchor = hr;
        if (!card_open) cui_popover_open(ui, "dock-bottom-card");
    } else if (he) cui_request_wakeup(ui, (float)(CARD_DELAY - (now - B.hot_since)));
    B.card_r = card_open ? cui_get_rect(ui, cui_make_id(ui, "dock-bottom-card")) : (cui_rect){ 0 };
    const ui_project *cp = model_project(B.card_for);
    kit_popover(ui, "dock-bottom-card", .hover = true, .anchor = B.card_anchor, .placement = CUI_PLACE_TOP, .width = CARD_W, .pad = 10, .gap = 0,
                .max_height = fmaxf(120, B.card_anchor.y - 16)) {
        if (cp && card_body(ui, cp, B.card_anchor.y - 16)) shut = true;
    }
    if ((panel ? dockpanel_menu() : B.menu) && B.open) B.menu_kept++;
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
int ui_dock_test_dones(void) { int n = B.done_pings; B.done_pings = 0; return n; }
int ui_dock_test_handle(int count[TILE_STATES], int *group) { memcpy(count, B.test_count, sizeof B.test_count); *group = B.test_group; return B.test_kinds; }
int ui_dock_test_menu_kept(void) { int n = B.menu_kept; B.menu_kept = 0; return n; }
int ui_dock_test_drags(void) { return dock_test_drags(); }
bool ui_dock_test_notch(cui_rect *r) { if (r) *r = B.notch ? notch_paint.r : (cui_rect){ 0 }; return B.notch; }
/* self test: the bottom Dock's tile slots' middles as laid out last frame; how many */
int ui_dock_test_slots(float *x, int cap) { int k = B.slots < cap ? B.slots : cap; for (int i = 0; i < k; i++) x[i] = B.slot_x[i]; return k; }

/* ---- keys: the Dock, the next thread waiting, a project by its place ---- */

void ui_dock_key_open(cui_ctx *ui) {
    int mode = ui_dock_mode(ui);
    if (mode == UI_DOCK_BOTTOM) { if (B.open) dock_shut(); else dock_show(true, true); }
    else if (mode == UI_DOCK_RAIL && dock_panel()) dockpanel_side_key();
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

void ui_dock_project(int place) {   /* 1..9: the one at that place, as a click on it */
    static const ui_project *e[UI_DOCK_PROJECTS];
    const ui_project *p = NULL;
    if (dock_panel()) p = dockpanel_nth(place);
    else if (place >= 1 && place <= dock_strip(e, UI_DOCK_PROJECTS)) p = e[place - 1];
    if (p) ui_dock_open(p->id);
}
