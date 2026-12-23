/* The project Dock (batch 14, docs/design/product/project-dock.md): the projects as tiles (kit_tile) showing what their
 * threads are at (EV_PROJECT_SUMMARY), in one of two places: the rail, a column beside the sidebar (here, D4), or the
 * bottom Dock that comes up from the status bar's middle (D5). Which one the layout's setting says (ui_dock_mode); A
 * may have none, the workbench always one, C none. A click on a tile goes to the project's thread waiting longest
 * for the person, else as its row in the thread list does; the hover card lists what waits and what failed. Bots'
 * folders are not in it (they are the Bots section's).
 * Batch 23 (docs/design/product/spaces.md SP3): with spaces made, a tile a space and the projects in none (hover: a
 * space's projects as a grid over its tile, spacepop.c), or one space's projects and a switch (PREF_DOCK_SPACES). What is
 * in it, in which order, and dragging: dockdrag.c, for the rail, the bottom Dock and the grid. */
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
#define RAIL_TOP (KIT_TOP_INSET + KIT_TOP_BAR)   /* under the sidebar's top bar (the window's buttons are up there) */
#define CARD_DELAY 0.3      /* the hover card after resting this long on a tile */
#define RAIL_LINE 13.0f     /* the line between the spaces and the projects in none */
#define POP_SWITCH 0.12     /* a grid open: from its tile to the next after this long (crossing one on the way to the grid is not it) */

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
    const ui_project *cur = model_current_project();
    t->active = cur && cur->id == p->id;
    t->hovered = hovered;
    t->under = under;
    ui_picture pic = ui_project_picture(ui, p->id, 64, YC_PRIO_VISIBLE);   /* (64: sharp at 2x for the rail's 34, the Dock's 40) */
    t->has_picture = pic.state == UI_PIC_READY;
    t->picture = pic.tex;
}

/* another one's edge above a project group's tile, in its color, thinner (plan 26; as small_badge's in the thread list) */
void dock_group_edge(cui_ctx *ui, const kit_tile *t, cui_rect r) {
    const ui_project *p = t->group || t->gap ? NULL : model_project(t->key);
    if (!p || !p->group) return;
    float d = fminf(r.w, r.h), in = roundf(d * 0.2f), up = roundf(d * (t->active && !t->bar ? 0.06f : 0.1f)), x = r.x + (r.w - d) / 2 + t->dx + in, y = r.y + (r.h - d) / 2 + t->dy;
    cui_color back = kit_c(kit_pal()->badges[t->color % KIT_BADGE_COLORS].bg);
    back.a *= 0.5f;
    cui_push_clip(ui, (cui_rect){ x, y - up, d - 2 * in, up });   /* (what is above the tile alone: drawn after it) */
    cui_draw_rect(ui, (cui_rect){ x, y - up, d - 2 * in, d * 0.4f }, CUI_CORNERS(d * 0.12f), back);
    cui_pop_clip(ui);
}
void dock_tile_paint(cui_ctx *ui, const kit_tile *t, cui_rect r) { kit_tile_paint(ui, t, r); dock_group_edge(ui, t, r); }

static void tile_of(cui_ctx *ui, const ui_project *p, kit_tile *t, bool hovered, cui_color under) {
    tile_fill(ui, p, t, hovered, under);
    kit_tile_prepare(ui, t);
}

/* what the other spaces have for the person, for the switch: waiting and failed */
static ui_space_sum others(int64_t space) {
    const ui_space_sum *s = dock_sums();
    ui_space_sum o = { 0 };
    for (int i = 0; i <= M.nspaces; i++)
        if ((i < M.nspaces ? M.spaces[i].id : 0) != space) { o.waiting += s[i].waiting; o.errors += s[i].errors; }
    return o;
}

static const ui_space_sum *sum_of(int64_t space) {
    int i = 0;
    while (i < M.nspaces && M.spaces[i].id != space) i++;
    return &dock_sums()[i];
}

/* a tile of what is in the Dock: a project's; a space's, its short name over a row of its first projects' colors (the
 * current one longer, in the last place where it is not among them), its badges the sums; the switch, the space's name and what the others have */
void dock_entry_tile(cui_ctx *ui, const dock_entry *e, kit_tile *t, bool hovered, cui_color under) {
    if (e->kind == ENT_PROJECT) { tile_of(ui, e->p, t, hovered, under); return; }
    const ui_project *cur = model_current_project();
    if (e->kind == ENT_SPACE) {
        const ui_space_sum *s = sum_of(e->id);
        memset(t, 0, sizeof *t);
        t->group = true;
        t->hovered = hovered;
        t->under = under;
        t->active = cur && !cur->bot && ui_space_of(cur) == e->id;
        const ui_project *ps[KIT_TILE_MINIS];
        t->nmini = dock_projects(e->id, ps, KIT_TILE_MINIS);
        bool among = !t->active;
        for (int i = 0; i < t->nmini; i++) among = among || ps[i] == cur;
        if (!among && t->nmini) ps[t->nmini - 1] = cur;
        for (int i = 0; i < t->nmini; i++) {
            t->mini[i].color = ui_badge_color(ps[i]);
            t->mini[i].on = t->active && ps[i] == cur;
        }
        const ui_space *sp = ui_space_get(e->id);
        char name[YCS_SHORT_CAP];
        ycs_short(sp ? sp->name : "", name);
        yb_snprintf(t->initials, sizeof t->initials, "%s", name);
        t->parts = tile_parts(s->running, s->waiting, s->review, s->errors);
        t->count = s->waiting;
    } else {
        const ui_space *s = ui_space_get(e->id);
        ui_space_sum o = others(e->id);
        memset(t, 0, sizeof *t);
        t->look = KIT_TILE_PLAIN;
        t->chevron = true;
        t->hovered = hovered;
        t->under = under;
        const char *name = s ? s->name : TR(space_none);
        int n = 0;   /* (as many characters as a tile's own name may be) */
        size_t at = 0;
        for (; name[at] && n < YC_TILE_LABEL; n++) { at++; while (((unsigned char)name[at] & 0xc0) == 0x80) at++; }
        yb_snprintf(t->initials, sizeof t->initials, "%.*s", (int)at, name);
        t->count = o.waiting + o.errors;
        t->parts = o.waiting ? tile_parts(0, t->count, 0, 0) : tile_parts(0, 0, 0, o.errors);
    }
    t->key = dock_key(e);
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
        if (b->n < DOCK_ENTRIES) e = &b->m[b->n++];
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

/* the Dock's own menu ("+" with spaces made, a right click on it or on the Dock's empty part): what to add, and how the
 * spaces show. *add: a project, the caller's to do (once the bottom Dock is down) */
static int dock_menu(cui_ctx *ui, bool *add) {
    int picked = UI_PICKED_NONE;
    if (kit_menu_item(ui, TR(sidebar_add_project), .icon = CUI_ICON_PLUS)) { *add = true; picked = UI_PICKED_ITEM; }
    if (kit_menu_item(ui, TR(group_new), .icon = CUI_ICON_PACKAGE)) { ui_group_new_open(0); picked = UI_PICKED_DIALOG; }
    if (!M.spaces_known) return picked;
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(space_new), .icon = CUI_ICON_LAYERS)) { ui_space_new_open(0); picked = UI_PICKED_DIALOG; }
    if (ui_space_tidy_can() && kit_menu_item(ui, TR(space_tidy), .icon = CUI_ICON_FOLDER)) { ui_space_tidy_open(); picked = UI_PICKED_DIALOG; }
    if (!ui_spaces_on()) return picked;
    kit_menu_separator(ui);
    kit_menu_label(ui, TR(settings_dock_spaces));
    for (int i = 0; i < 2; i++)
        if (kit_menu_item(ui, i ? TR(settings_dock_spaces_one) : TR(settings_dock_spaces_hover), .checked = ui_pref(PREF_DOCK_SPACES) == i)) { ui_pref_set(PREF_DOCK_SPACES, i); picked = UI_PICKED_ITEM; }
    return picked;
}

/* a space's tile clicked: to its project last used; the current one's: its grid now. True: gone somewhere */
static bool space_clicked(cui_ctx *ui, int64_t space, cui_rect r, bool beside) {
    const ui_project *cur = model_current_project();
    int64_t to = ui_space_last(space);
    if (!to || (cur && !cur->bot && ui_space_of(cur) == space)) { spacepop_show(ui, space, false, r, beside, false); return false; }
    ui_dock_space_go(space);
    return true;
}

/* a space made: the Dock shows it, its grid open (its name being typed: made by dropping a project on another) */
static void space_wanted(cui_ctx *ui, bool beside) {
    bool name = false;
    int64_t s = ui_space_open_wanted(&name);
    if (!s) return;
    if (dock_one()) { ui_dock_space_go(s); if (name) ui_space_rename_open(s); return; }
    spacepop_show(ui, s, false, (cui_rect){ 0 }, beside, true);
    if (name) spacepop_name(s);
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
    dock_tile_paint(ui, &h->t, (cui_rect){ r.x + 2, cy - d / 2, d, d });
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
            if (card_line(s, len, &th, &kind, &when, rp.title, sizeof rp.title) && kind == card_kind[g]) {
                if (!rp.title[0]) yb_snprintf(rp.title, sizeof rp.title, "%s", TR(common_thread));
                rp.group = g;
                rp.now = kit_anim_time(ui);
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
    if (counting) { kit_wake_anim(ui, 0); cui_request_wakeup(ui, 1.0f - (float)fmod(cui_time(ui), 1.0)); }
    return picked;
}

/* ---- the rail ---- */

static struct {
    int64_t hot;                       /* the tile under the pointer (dock_key), */
    int64_t card_for, menu_for;        /* the card's project, the menu's */
    int64_t quiet;                     /* a tile clicked: no grid over it until the pointer has been off it */
    double hot_since;
    cui_rect card_anchor, add_r;
    int drawn;                         /* self test: tiles prepared the last frame it was built in */
    uint64_t built;                    /* ...that frame */
    bool card_seen;                    /* self test: its card open, as its build saw it (ids hash the scope they are asked in) */
} R;

typedef struct {
    int lo, hi;                        /* the visible rows [lo, hi) */
    float line;                        /* the line's middle, 0 none */
    float y[DOCK_ENTRIES];             /* each one's top, gliding to its slot (lo..hi only) */
    kit_tile t[DOCK_ENTRIES];          /* (lo..hi only; the dragged one a gap: it is painted lifted, at the pointer) */
} rail_paint;

static slide_book rail_slides;

static void paint_rail(cui_ctx *ui, cui_rect r, void *user) {
    const rail_paint *p = user;
    if (p->line > 0) cui_draw_rect(ui, (cui_rect){ r.x + (RAIL_W - 20) / 2, roundf(r.y + p->line), 20, 1 }, CUI_CORNERS(0), kit_c(kit_pal()->popup_border));
    for (int i = p->lo; i < p->hi; i++)
        dock_tile_paint(ui, &p->t[i], (cui_rect){ r.x + (RAIL_W - RAIL_TILE) / 2, r.y + p->y[i], RAIL_TILE, RAIL_TILE });
}

/* row i's top (a fraction between two: a tile gliding); line: the row the line goes before, -1 none */
static float rail_y(float i, int line) { return i * RAIL_ROW + (line >= 0 ? fmaxf(0, fminf(1, i - line + 1)) * RAIL_LINE : 0); }

/* the switch at the rail's top: the space shown, its menu the others */
static void rail_switch(cui_ctx *ui, const dock_entry *e) {
    kit_tile t;
    cui_rect r = cui_get_rect(ui, cui_make_id(ui, "dock-rail-switch"));
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(RAIL_ROW)) {
        bool hov = kit_hovering(ui, "dock-rail-switch");
        static rail_paint one;
        memset(&one, 0, offsetof(rail_paint, t));
        dock_entry_tile(ui, e, &t, hov, kit_c(kit_pal()->frame_bg));
        one.hi = 1; one.y[0] = (RAIL_ROW - RAIL_TILE) / 2; one.t[0] = t;
        if (kit_painted(ui, "dock-rail-switch", CUI_PX(RAIL_W), CUI_PX(RAIL_ROW), paint_rail, &one, offsetof(rail_paint, t) + sizeof t).clicked && !dock_dragging()) cui_popover_toggle(ui, "dock-rail-spaces");
        if (hov) cui_set_cursor(ui, CUI_CURSOR_HAND);
        cui_rect tr = { r.x + (RAIL_W - RAIL_TILE) / 2, r.y + (RAIL_ROW - RAIL_TILE) / 2, RAIL_TILE, RAIL_TILE };
        if (r.w > 0) dock_put(DT_SWITCH, e->id, e->id, tr);
        const ui_space *s = ui_space_get(e->id);
        if (hov && r.w > 0 && !cui_popover_is_open(ui, "dock-rail-spaces")) kit_tooltip_rect(ui, s ? s->name : TR(space_none), 0, tr);
        kit_menu(ui, "dock-rail-spaces", .anchor = tr, .placement = CUI_PLACE_RIGHT_START, .width = 260) {
            int64_t to = e->id;
            if (ui_space_choice_menu(ui, e->id, false, &to) == UI_PICKED_ITEM && to != e->id) ui_dock_space_go(to);
        }
    }
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(RAIL_LINE), .pad_left = (RAIL_W - 20) / 2, .pad_top = 6) {
        cui_box(ui, .width = CUI_PX(20), .height = CUI_PX(1), .bg = kit_c(kit_pal()->popup_border)) {}
    }
}

float ui_dock_rail_width(cui_ctx *ui) {
    float k = kit_fold_progress(ui, "dock-rail", ui_dock_mode(ui) == UI_DOCK_RAIL);
    return k > 0.002f ? roundf(RAIL_W * k) : 0;
}

void ui_dock_rail(cui_ctx *ui) {
    R.drawn = 0;
    float w = ui_dock_rail_width(ui);
    if (w <= 0) return;
    if (R.built + 1 < cui_frame_count(ui)) { cui_popover_close(ui, "dock-card"); R.hot = R.quiet = 0; }   /* back after a while away (another layout): no card left over */
    R.built = cui_frame_count(ui);
    dock_frame(ui);
    bool mine = ui_dock_mode(ui) == UI_DOCK_RAIL;   /* (else going: the bottom one's by now) */
    if (mine) space_wanted(ui, true);
    static dock_entry all[DOCK_ENTRIES];
    int line = -1, n = dock_entries(all, &line);
    const dock_entry *list = all;
    bool sw = n && all[0].kind == ENT_SWITCH;
    if (sw) { list++; n--; line = -1; }   /* (above the ones that scroll) */
    cui_column(ui, .id = "dock-rail", .width = CUI_PX(w), .height = CUI_FILL, .clip = true) {
        cui_column(ui, .width = CUI_PX(RAIL_W), .height = CUI_FILL) {
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(RAIL_TOP - KIT_TOP_INSET)) { ui_drag_area(ui, "dock-rail-drag", CUI_FILL); }
            if (sw) rail_switch(ui, all);
            /* the tiles, scrolling: as high as they are, at most what is left above the "+" */
            cui_scroll_info si = cui_scroll_get(ui, "dock-rail-scroll");
            float content = rail_y((float)n, line), view = si.view_h > 0 ? si.view_h : content;
            int lo = (int)floorf((si.y - (line >= 0 ? RAIL_LINE : 0)) / RAIL_ROW) - 1, hi = (int)ceilf((si.y + view) / RAIL_ROW) + 1;
            if (lo < 0) lo = 0;
            if (hi > n) hi = n;
            static rail_paint paint_buf;   /* (one rail: no allocation a frame; kit_painted copies it) */
            rail_paint *rp = &paint_buf;
            memset(rp, 0, offsetof(rail_paint, t));
            rp->lo = lo; rp->hi = hi;
            if (line >= 0) rp->line = rail_y((float)line, line) - RAIL_LINE / 2 - 0.5f;
            cui_vec2 m = cui_mouse_pos(ui);
            cui_rect area = cui_get_rect(ui, cui_make_id(ui, "dock-rail-tiles"));
            bool over = area.w > 0 && m.x >= area.x && m.x < area.x + area.w && m.y >= area.y && m.y < area.y + area.h && kit_hovering(ui, "dock-rail-tiles");
            int hot = -1;
            for (int i = lo; i < hi && over; i++) { float y = area.y + rail_y((float)i, line); if (m.y >= y && m.y < y + RAIL_ROW) hot = i; }
            if (dock_dragging()) hot = -1;
            cui_color under = kit_c(kit_pal()->frame_bg);
            #define RAIL_RECT(i) ((cui_rect){ area.x + (RAIL_W - RAIL_TILE) / 2, area.y + rail_y((float)(i), line) + (RAIL_ROW - RAIL_TILE) / 2, RAIL_TILE, RAIL_TILE })
            for (int i = lo; i < hi; i++) {
                const dock_entry *e = &list[i];
                bool sp = e->kind == ENT_SPACE, gap = dock_gap(sp, e->id);
                dock_entry_tile(ui, e, &rp->t[i], i == hot || dock_lit(sp, e->id), under);
                rp->t[i].gap = gap;   /* (its place goes with it, empty; dockdrag.c paints it at the pointer) */
                rp->y[i] = rail_y(i + dock_slide(ui, &rail_slides, dock_key(e), (float)i, gap), line) + (RAIL_ROW - RAIL_TILE) / 2;
                if (area.w > 0 && mine) dock_put(sp ? DT_SPACE : DT_PROJECT, e->id, sp ? e->id : dock_one() ? all[0].id : 0, RAIL_RECT(i));
                if (area.w > 0 && sp && mine) spacepop_tile(e->id, false, RAIL_RECT(i));
                R.drawn++;
            }
            if (area.w > 0 && mine) dockhint_at((cui_rect){ area.x, RAIL_TOP, RAIL_W, fminf(cui_viewport_size(ui).y - RAIL_TOP - KIT_STATUS - 8, content + 2 * RAIL_ROW) }, true);
            if (area.w > 0 && mine) dock_put_area((cui_rect){ area.x - 8, RAIL_TOP, RAIL_W + 24, cui_viewport_size(ui).y - RAIL_TOP - KIT_STATUS }, true);
            cui_box(ui, .id = "dock-rail-scroll", .width = CUI_FILL, .height = CUI_PX(content),
                    .max_height = fmaxf(RAIL_ROW, cui_viewport_size(ui).y - RAIL_TOP - KIT_STATUS - 2 * RAIL_ROW - (sw ? RAIL_ROW + RAIL_LINE : 0)), .scroll_y = true) {
                cui_canvas_result r = kit_painted(ui, "dock-rail-tiles", CUI_PX(RAIL_W), CUI_PX(content), paint_rail, rp, sizeof *rp);
                const dock_entry *he = hot >= 0 ? &list[hot] : NULL;
                if (r.pressed && he) {
                    dock_press(ui, he->kind == ENT_SPACE, he->id, RAIL_RECT(hot));
                    if (he->kind == ENT_PROJECT || he->id != spacepop_space()) spacepop_close();
                }
                if (r.clicked && !dock_dragging() && !dock_dropped() && he) {
                    if (he->kind == ENT_PROJECT) ui_dock_open(he->id);
                    else if (space_clicked(ui, he->id, RAIL_RECT(hot), true)) { spacepop_close(); R.quiet = dock_key(he); }
                }
                if (cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) R.menu_for = he ? dock_key(he) : 0;
                kit_context_menu(ui, "dock-rail-menu") {
                    const ui_project *mp = model_project(R.menu_for);
                    if (mp) dock_project_menu(ui, mp);
                    else if (R.menu_for < 0) ui_space_manage_menu(ui, -R.menu_for / 2, false);
                    else { bool add = false; dock_menu(ui, &add); if (add) ui_add_project(); }
                }
                if (he) cui_set_cursor(ui, CUI_CURSOR_HAND);
                /* the hover card: after resting on a tile; from one to the next at once while it is open. A space's: its grid */
                int64_t hkey = he ? dock_key(he) : 0;
                bool card_open = cui_popover_is_open(ui, "dock-card"), pop = spacepop_space() != 0;
                double now = cui_time(ui);
                R.card_seen = card_open;
                if (hkey != R.hot) { R.hot = hkey; R.hot_since = now; if (hkey) R.quiet = 0; }
                double rest = pop ? POP_SWITCH : card_open ? 0 : CARD_DELAY;
                if (he && he->kind == ENT_SPACE) {
                    if (card_open) cui_popover_close(ui, "dock-card");
                    if (spacepop_space() == he->id || R.quiet == hkey || dock_held() || cui_popover_is_open(ui, "dock-rail-menu")) {}
                    else if (now - R.hot_since >= rest) spacepop_show(ui, he->id, false, RAIL_RECT(hot), true, false);
                    else cui_request_wakeup(ui, (float)(rest - (now - R.hot_since)));
                } else if (he && !spacepop_busy() && (card_open || now - R.hot_since >= rest)) {
                    if (pop) spacepop_close();
                    R.card_for = he->id;
                    R.card_anchor = RAIL_RECT(hot);
                    if (!card_open) cui_popover_open(ui, "dock-card");
                } else if (he && !card_open) cui_request_wakeup(ui, (float)fmax(0.01, rest - (now - R.hot_since)));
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
                kit_menu(ui, "dock-add-menu", .anchor = R.add_r, .placement = CUI_PLACE_RIGHT_START) { bool add = false; dock_menu(ui, &add); if (add) ui_add_project(); }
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
#define HANDLE_DOTS_NARROW 6   /* a status bar narrower than 600 */
#define HANDLE_DOT_R KIT_HANDLE_DOT_R   /* a dot (12-11: 7 across, was 5: hard to see; ykit/dockbar.h) */
#define HANDLE_STEP KIT_HANDLE_STEP     /* from one dot to the next */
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
    int64_t hot, card_for;     /* the tile under the pointer (dock_key), the card's project */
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
    int64_t menu_for;          /* its tile (dock_key) */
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
    float slot_x[DOCK_ENTRIES];
    int64_t quiet;             /* a space's tile clicked: no grid over it until the pointer has been off it */
    cui_rect menu_at;          /* what the switch's menu, or the Dock's own, is anchored to */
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

/* the handle as YKit's (ykit/dockbar.h): each dot its project's state's color, an idle one dimmer */
static void paint_handle(cui_ctx *ui, cui_rect window, void *user) {
    (void)window;
    const handle_paint *h = user;
    const kit_palette *p = kit_pal();
    kit_dock_handle k = { .r = h->r, .n = h->n, .more = h->more, .more_color = dot_color(p, h->more_state), .lit = h->lit, .notch = h->notch,
                          .fade = h->fade, .ping = h->ping, .breath = h->breath };
    for (int i = 0; i < h->n && i < KIT_HANDLE_DOTS; i++) {
        k.dot[i] = dot_color(p, h->state[i]);
        k.dot_alpha[i] = h->state[i] == TILE_IDLE ? 0.55f : 1;
        k.run[i] = h->run[i];
    }
    kit_dock_handle_paint(ui, &k);
}

static bool in_rect(cui_vec2 m, cui_rect r) { return r.w > 0 && m.x >= r.x && m.x < r.x + r.w && m.y >= r.y && m.y < r.y + r.h; }

static void dock_shut(void) {
    if (B.open) spacepop_close();   /* (its grid with it) */
    B.open = false; B.sticky = false; B.out_since = 0;
}

void dock_leave(void) { dock_shut(); }

static void dock_stick(void) { B.sticky = true; B.met = false; B.out_since = 0; }

static void dock_show(bool by_key) {
    if (!B.open) { B.met = false; B.out_since = 0; }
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
        bool was = spacepop_open();
        space_wanted(ui, false);
        if (!was && spacepop_open()) dock_show(true);   /* (one just made: the Dock comes up with it) */
    }
    static dock_entry list[DOCK_ENTRIES];
    int line = -1, n = dock_entries(list, &line), waiting = 0;
    for (int i = 0; i <= M.nspaces; i++) waiting += dock_sums()[i].waiting;   /* (every project's, whichever show) */
    handle_paint h;
    memset(&h, 0, sizeof h);
    int most = bar.w < 600 ? HANDLE_DOTS_NARROW : HANDLE_DOTS;
    for (int i = 0; i < n; i++) {
        const ui_project *p = list[i].p;
        ui_space_sum s = p ? (ui_space_sum){ p->sum_running, p->sum_waiting, p->sum_review, p->sum_error, 1 } : list[i].kind == ENT_SPACE ? *sum_of(list[i].id) : others(list[i].id);
        int st = tile_state(s.running, s.waiting, s.review, s.errors);
        if (h.n < most) { h.run[h.n] = s.running > 0; h.state[h.n++] = st; }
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
    if (breathing && kit_motion_on()) {   /* (away: where it was) */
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
    if (on && over && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) { if (B.open) dock_shut(); else dock_show(false); }
    else if (on && over && !B.open && B.on_since && now - B.on_since >= HANDLE_DWELL) dock_show(false);
    else if (on && over && !B.open && B.on_since) cui_request_wakeup(ui, (float)(HANDLE_DWELL - (now - B.on_since)));
    if (over) cui_set_cursor(ui, CUI_CURSOR_HAND);
    /* staying: the pointer on the handle, the Dock (and the room above it a tile grows into) or its card; a menu or a
     * dialog from it up. Going: DOCK_LEAVE after the last of them ends; Esc, a click elsewhere at once */
    if (B.open) {
        cui_rect d = B.dock_r;
        if (d.w > 0) d = (cui_rect){ d.x - 8, d.y - DOCK_GROW, d.w + 16, d.h + DOCK_GROW };
        bool pointer_on = focused && (over || in_rect(m, d) || in_rect(m, B.card_r) || spacepop_has(m) || dockhint_has(m));
        bool released = B.dialog && !ui_project_dialog_open();   /* (its button's click, its Esc: not the Dock's) */
        if (released) { B.dialog = false; dock_stick(); }
        bool held = B.menu_was || B.dialog || released || dock_held() || dock_dropped() || spacepop_busy();   /* (a tile dragged out past it: kept until let go) */
        if (pointer_on) B.met = true;
        if (pointer_on || held || (B.sticky && !B.met)) B.out_since = 0;
        else if (B.out_since <= 0) B.out_since = now;
        else if (now - B.out_since > DOCK_LEAVE) dock_shut();
        if (B.open && B.out_since > 0) cui_request_wakeup(ui, (float)(DOCK_LEAVE - (now - B.out_since)) + 0.01f);
        if (B.open && !held && !spacepop_open() && cui_key_pressed(ui, CUI_KEY_ESCAPE)) dock_shut();   /* (the grid open: it goes first) */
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


/* x at a fractional slot (between the middles laid out last frame; past the ends, at the pitch of the nearest two) */
static float slot_x_at(const float *xs, int k, float at) { return kit_slot_x_at(xs, k, at); }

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
        if (was_menu) { cui_popover_close(ui, "dock-spaces"); cui_popover_close(ui, "dock-own"); }   /* (gone under its menu: another layout. Left open, a dialog would not take Esc) */
        if (!B.notch) return;
    }
    static dock_entry list[DOCK_ENTRIES];
    int line = -1, n = dock_entries(list, &line);
    double now = cui_time(ui);
    float vw = cui_viewport_size(ui).x;
    cui_color under = kit_c(kit_pal()->popup_bg);
    bool shut = false, add = false;   /* a tile clicked, a thread in the card picked, "+": the Dock goes */
    const dock_entry *he = NULL;      /* the tile under the pointer, where */
    const char *open_menu = NULL;     /* asked for in the Dock's own scope, opened out of it (an id is its scope's) */
    cui_rect hr = { 0 };
    cui_vec2 mp = cui_mouse_pos(ui);
    bool on_pop = spacepop_has(mp) && !dock_dragging();   /* (in the grid: the tiles stay grown about its own) */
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
                    kit_dock_begin(ui, "dock", &(kit_dock_opts){ .max_width = vw - 32 - 8, .scroll = true, .hold = was_menu || on_pop, .hold_x = B.hold_x });
                    int slots_was = B.slots;
                    float xs_was[DOCK_ENTRIES];   /* (last frame's middles: the glides measured on them) */
                    memcpy(xs_was, B.slot_x, sizeof(float) * (size_t)slots_was);
                    B.slots = 0;
                    for (int i = 0; i < n; i++) {
                        const dock_entry *e = &list[i];
                        bool sp = e->kind == ENT_SPACE;
                        int64_t key = dock_key(e);
                        if (i == line) kit_dock_separator(ui);
                        kit_tile t1;
                        dock_entry_tile(ui, e, &t1, dock_lit(sp, e->id), under);
                        t1.bar = true;   /* (12-14: the current one marked by a short bar under it, not a ring) */
                        t1.gap = e->kind != ENT_SWITCH && dock_gap(sp, e->id);   /* (its place goes with it, empty; dockdrag.c paints it over the Dock) */
                        float off = dock_slide(ui, &bottom_slides, key, (float)i, t1.gap);
                        if (off != 0 && i < slots_was) t1.dx = slot_x_at(xs_was, slots_was, (float)i + off) - xs_was[i];
                        cui_push_id_int(ui, (int)key);
                        bool clicked = kit_dock_tile(ui, &t1, NULL);   /* (no tooltip: the card names it) */
                        cui_rect lr = cui_last_rect(ui);
                        if (lr.w > 0 && B.slots < DOCK_ENTRIES) B.slot_x[B.slots++] = lr.x + lr.w / 2;
                        dock_put(sp ? DT_SPACE : e->kind == ENT_SWITCH ? DT_SWITCH : DT_PROJECT, e->id, e->kind == ENT_PROJECT ? (dock_one() ? list[0].id : 0) : e->id, lr);
                        if (sp && lr.w > 0) spacepop_tile(e->id, false, (cui_rect){ lr.x, B.dock_r.h > 0 ? B.dock_r.y - DOCK_GROW + 14 : lr.y, lr.w, lr.h });
                        if (clicked && !dock_dropped() && !dock_dragging()) {
                            if (e->kind == ENT_PROJECT) { ui_dock_open(e->id); shut = true; }
                            else if (e->kind == ENT_SWITCH) { B.menu_at = lr; open_menu = "dock-spaces"; }
                            else if (space_clicked(ui, e->id, lr, false)) { shut = true; B.quiet = key; }
                        }
                        if (cui_last_hovered(ui)) { he = e; hr = lr; }
                        /* its menu (12-10: as the rail's): the Dock stays while it is open, and after an item is picked */
                        if (e->kind != ENT_SWITCH) kit_context_menu(ui, "tile-menu") {
                            if (!was_menu || B.menu_for != key) B.hold_x = cui_mouse_pos(ui).x;   /* (just opened, on this tile) */
                            B.menu = true;
                            B.menu_for = key;
                            int picked = sp ? ui_space_manage_menu(ui, e->id, false) : dock_project_menu(ui, e->p);
                            if (picked != UI_PICKED_NONE) dock_stick();   /* (the pointer is on the menu, off the Dock) */
                            if (picked == UI_PICKED_DIALOG) B.dialog = true;
                        }
                        cui_pop_id(ui);
                        B.tiles++;
                    }
                    if (kit_dock_add(ui, TR(sidebar_add_project))) {   /* a project added: after the Dock goes; with spaces made, its menu */
                        if (ui_spaces_on()) { B.menu_at = cui_last_rect(ui); open_menu = "dock-own"; }
                        else { shut = true; add = true; }
                    }
                    if (cui_last_hovered(ui) && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT)) { B.menu_at = cui_last_rect(ui); open_menu = "dock-own"; }
                    kit_dock_end(ui);
                }
            }
            cui_pop_disabled(ui);
        }
    }
    if (!up) return;
    if (B.open && B.dock_r.w > 0) dockhint_at(B.dock_r, false);
    if (B.open && B.dock_r.w > 0) dock_put_area((cui_rect){ B.dock_r.x - 16, B.dock_r.y - DOCK_GROW, B.dock_r.w + 32, B.dock_r.h + DOCK_GROW + 24 }, false);
    /* the Dock's own part right clicked (between the tiles, its edges) */
    if (B.open && !he && !open_menu && !was_menu && cui_mouse_clicked(ui, CUI_MOUSE_RIGHT) && in_rect(mp, B.dock_r) && !cui_popover_is_open(ui, "dock-own")) {
        B.menu_at = (cui_rect){ mp.x, mp.y, 1, 1 };
        open_menu = "dock-own";
    }
    if (open_menu) cui_popover_open(ui, open_menu);
    kit_menu(ui, "dock-spaces", .anchor = B.menu_at, .placement = CUI_PLACE_TOP_START, .width = 260) {
        B.menu = true;
        int64_t from = ui_dock_space(), to = from;
        int picked = ui_space_choice_menu(ui, from, false, &to);
        if (picked != UI_PICKED_NONE) dock_stick();
        if (picked == UI_PICKED_DIALOG) B.dialog = true;
        if (picked == UI_PICKED_ITEM && to != from) ui_dock_space_go(to);   /* (the Dock stays: another project of it may be the one meant) */
    }
    kit_menu(ui, "dock-own", .anchor = B.menu_at, .placement = CUI_PLACE_TOP_START) {
        B.menu = true;
        int picked = dock_menu(ui, &add);
        if (add) shut = true;
        else if (picked != UI_PICKED_NONE) dock_stick();
        if (picked == UI_PICKED_DIALOG) B.dialog = true;
    }
    if (B.menu && !was_menu && B.menu_at.w > 0 && !he) B.hold_x = mp.x;
    if (!was_menu && !B.menu && !on_pop && he && he->kind == ENT_SPACE) B.hold_x = mp.x;   /* (its grid: the tiles as they are now) */
    /* a press on a tile: held, maybe dragged (dockdrag.c, next frames) */
    if (B.open && he && he->kind != ENT_SWITCH && !B.menu && !on_pop && cui_mouse_clicked(ui, CUI_MOUSE_LEFT)) {
        dock_press(ui, he->kind == ENT_SPACE, he->id, hr);
        if (he->kind == ENT_PROJECT || he->id != spacepop_space()) spacepop_close();   /* (a grid left open from before: not in the drag's way) */
    }
    /* the hover card over a project's tile, as the rail's: after resting on it, from one to the next at once while it is
     * open; none while a menu is open or a tile is dragged. A space's: its grid */
    bool card_open = cui_popover_is_open(ui, "dock-bottom-card"), pop = spacepop_space() != 0;
    if (B.menu || !B.open || dock_dragging() || spacepop_busy()) { he = NULL; if (card_open) { cui_popover_close(ui, "dock-bottom-card"); card_open = false; } }
    B.card_seen = card_open;
    int64_t hkey = he ? dock_key(he) : 0;
    if (hkey != B.hot) { B.hot = hkey; B.hot_since = now; if (hkey) B.quiet = 0; }
    double rest = pop ? POP_SWITCH : card_open ? 0 : CARD_DELAY;
    if (he && he->kind != ENT_PROJECT) {
        if (card_open) { cui_popover_close(ui, "dock-bottom-card"); card_open = false; }
        if (he->kind == ENT_SWITCH) {
            const ui_space *s = ui_space_get(he->id);
            if (pop) spacepop_close();
            kit_tooltip_rect(ui, s ? s->name : TR(space_none), 0, hr);
        } else if (spacepop_space() == he->id || B.quiet == hkey || dock_held()) {}
        else if (now - B.hot_since >= rest) spacepop_show(ui, he->id, false, (cui_rect){ hr.x, B.dock_r.y - DOCK_GROW + 14, hr.w, hr.h }, false, false);
        else cui_request_wakeup(ui, (float)(rest - (now - B.hot_since)));
    } else if (he && (card_open || now - B.hot_since >= rest)) {
        if (pop) spacepop_close();
        B.card_for = he->id;
        B.card_anchor = hr;
        if (!card_open) cui_popover_open(ui, "dock-bottom-card");
    } else if (he && !card_open) cui_request_wakeup(ui, (float)(rest - (now - B.hot_since)));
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
int ui_dock_test_drags(void) { return dock_test_drags(); }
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

void ui_dock_project(int place) {   /* 1..9: the tile at that place, the switch not counted: as a click on it */
    static dock_entry e[DOCK_ENTRIES];
    int line, n = dock_entries(e, &line), at = place - 1 + (n && e[0].kind == ENT_SWITCH);
    if (at < 0 || at >= n) return;
    if (e[at].kind == ENT_PROJECT) ui_dock_open(e[at].id);
    else ui_dock_space_go(e[at].id);
}
