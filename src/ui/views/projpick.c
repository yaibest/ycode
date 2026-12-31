/* Projects chosen, one part for every place (projpick.h). The rows are laid out each frame from the list of projects (a
 * person's: tens, at most hundreds) and only those in view are built. */
#include "ui/views/projpick.h"
#include "ui/views/dock_internal.h"
#include <math.h>
#include <string.h>

#define SIDE_W 172.0f          /* the sections, at the left */
#define SIDE_ROW 30.0f
#define SIDE_LEAST 520.0f      /* a picker narrower than this has no left column: the sections' titles stand in the list anyway */
#define HEAD_H 32.0f           /* a section's title */
#define ROW_H 34.0f
#define TALL_H 46.0f           /* with a second line */
#define ONE_H 30.0f            /* a popover's row */
#define TITLE_H 26.0f
#define TILE 20.0f
#define PAD_X 10.0f
#define OVER 80.0f             /* built above and below what is in view */
#define RECENTS 3
#define RECENTS_FROM 9         /* with fewer projects than this the last used are in sight anyway */
#define FOLDERS 48             /* sections by folder at most; the projects of one more go with "other folders" */
#define SECTIONS (YC_SPACES_MAX + FOLDERS + 6)

enum { S_NONE = 0, S_GROUPS = -2, S_GONE = -3, S_BOTS = -4, S_RECENT = -5, S_OTHER = -6 };   /* a section's key: a space's id (0 those in none), a folder's hash (below -1000), or one of these */

typedef struct { int64_t key; const char *name; int all, on, shown, ticked; } section;   /* on: ticked of all; ticked: of those shown */
typedef struct { const ui_project *p; const ui_member *gone; int s; float y, h; } row;    /* p and gone NULL: the section's title */
typedef struct { section s[SECTIONS]; int ns; row *r; int nr, items; float h; } listing;

static int test_rows, test_built, test_ticks;
int ui_projpick_test(int *built, int *ticks) { if (built) *built = test_built; if (ticks) *ticks = test_ticks; return test_rows; }

static struct { int what; int64_t id; cui_rect at, seen; } T;   /* the part a self test asks for: where it was drawn, this frame and the one before */
cui_rect ui_projpick_test_at(int what, int64_t id) { if (T.what != what || T.id != id) { T.what = what; T.id = id; T.at = T.seen = (cui_rect){ 0 }; } return T.seen; }

void ui_projpick_init(ui_projpick_state *s, int64_t *ids, int cap) {
    memset(s, 0, sizeof *s);
    s->ids = ids;
    s->cap = cap;
    s->section = UI_PROJPICK_ALL;
    s->at = -1;
}
static int place(const ui_projpick_state *s, int64_t id) { for (int i = 0; i < s->n; i++) if (s->ids[i] == id) return i; return -1; }
bool ui_projpick_has(const ui_projpick_state *s, int64_t id) { return place(s, id) >= 0; }
void ui_projpick_tick(ui_projpick_state *s, int64_t id, bool on) {
    int at = place(s, id);
    s->full = on && at < 0 && s->n >= s->cap;
    if (on && at < 0 && !s->full) s->ids[s->n++] = id;
    if (!on && at >= 0) { memmove(&s->ids[at], &s->ids[at + 1], (size_t)(s->n - at - 1) * sizeof *s->ids); s->n--; }
}
void ui_projpick_escape(cui_ctx *ui, ui_projpick_state *s) {
    if (s->query[0] && cui_key_take(ui, CUI_KEY_ESCAPE)) { s->query[0] = 0; s->at = -1; s->focus = true; }
}

/* ---- sections ---- */

static int64_t folder_key(const char *path) {
    size_t n = 0;
    if (!path || !ycs_parent(path, &n)) return S_OTHER;
    uint64_t h = 1469598103934665603u;
    for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)path[i]) * 1099511628211u;
    return -1001 - (int64_t)(h >> 2);
}

static int section_of(listing *l, int64_t key, const char *name) {
    for (int i = 0; i < l->ns; i++) if (l->s[i].key == key) return i;
    if (l->ns == SECTIONS) return l->ns - 1;
    l->s[l->ns] = (section){ .key = key, .name = name };
    return l->ns++;
}

/* which section each project is in: its space, or the folder it is in where two and more are (ycs_tidy) */
static void sort_out(cui_ctx *ui, listing *l, int *of, bool folders, bool groups, bool bots, const ui_project *gone_of) {
    int n = 0;
    if (gone_of) for (int i = 0; i < gone_of->nmembers; i++) if (!model_project(gone_of->members[i].id)) { section_of(l, S_GONE, TR(projpick_gone)); break; }
    if (!folders) for (int i = 0; i < M.nspaces; i++) section_of(l, M.spaces[i].id, M.spaces[i].name);
    const char **paths = cui_frame_alloc(ui, sizeof *paths * (size_t)(M.nprojects + 1));
    int *g = cui_frame_alloc(ui, sizeof *g * (size_t)(M.nprojects + 1)), *who = cui_frame_alloc(ui, sizeof *who * (size_t)(M.nprojects + 1));
    bool *in = cui_frame_alloc(ui, sizeof *in * (size_t)(M.nprojects + 1));
    for (int i = 0; i < M.nprojects; i++) {
        of[i] = -1;
        if (!ui_project_plain(&M.projects[i])) continue;
        if (!folders) of[i] = section_of(l, ui_space_of(&M.projects[i]), TR(space_none));
        else { who[n] = i; in[n] = false; paths[n++] = M.projects[i].path ? M.projects[i].path : ""; }
    }
    if (folders) {
        ycs_group *fg = cui_frame_alloc(ui, sizeof *fg * FOLDERS);
        int k = ycs_tidy(paths, in, n, NULL, 0, g, fg, FOLDERS);
        for (int i = 0; i < k; i++) {
            char *name = cui_frame_alloc(ui, YCS_NAME_CAP);
            yb_snprintf(name, YCS_NAME_CAP, "%s", fg[i].name);
            section_of(l, folder_key(paths[fg[i].first]), name);
        }
        for (int i = 0; i < n; i++) of[who[i]] = g[i] < 0 ? section_of(l, S_OTHER, k ? TR(projpick_other) : TR(projpick_projects)) : section_of(l, folder_key(paths[fg[g[i]].first]), "");
    }
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *p = &M.projects[i];
        if (p->group && groups) of[i] = section_of(l, S_GROUPS, TR(threads_groups));
        else if (p->bot && bots) of[i] = section_of(l, S_BOTS, TR(threads_bots));
    }
}

static bool found(const ui_project *p, const char *name, const char *section_name, const char *q) {
    if (!q[0]) return true;
    if (ui_holds(name, q) || ui_holds(section_name, q)) return true;
    if (!p) return false;
    char path[600];
    ui_home_path(p->path, path, sizeof path);
    return ui_holds(path, q) || (p->label && ui_holds(p->label, q));
}

/* the rows as they stand: each section shown with one found, its title, then its projects */
static void lay_out(cui_ctx *ui, listing *l, const ui_projpick_state *s, const int *of, const ui_project *gone_of, float head_h, float row_h) {
    l->r = cui_frame_alloc(ui, sizeof *l->r * (size_t)(M.nprojects + YC_GROUP_MEMBERS + SECTIONS + RECENTS + 1));
    char q[sizeof s->query];
    yb_snprintf(q, sizeof q, "%s", s->query);
    for (size_t n = strlen(q); n && q[n - 1] == ' ';) q[--n] = 0;
    for (int k = 0; k < l->ns; k++) {
        section *x = &l->s[k];
        int head = l->nr;
        bool shown = s->section == UI_PROJPICK_ALL || s->section == x->key;
        bool gone = x->key == S_GONE;
        int m = gone ? gone_of->nmembers : M.nprojects;
        for (int i = 0; i < m; i++) {
            const ui_project *p = gone ? NULL : &M.projects[i];
            const ui_member *g = gone ? &gone_of->members[i] : NULL;
            if (gone ? model_project(g->id) != NULL : of[i] != k) continue;
            bool on = s->ids && ui_projpick_has(s, p ? p->id : g->id);
            const char *name = p ? (p->name ? p->name : "") : g->name;
            x->all++;
            x->on += on;
            if (!shown || (s->only && !on) || !found(p, name ? name : "", x->name, q)) continue;
            if (l->nr == head) { l->r[l->nr++] = (row){ NULL, NULL, k, l->h, head_h }; l->h += head_h; }
            l->r[l->nr++] = (row){ p, g, k, l->h, row_h };
            l->h += row_h;
            l->items++;
            x->shown++;
            x->ticked += on;
        }
    }
}

/* ---- painted ---- */

typedef struct {
    kit_tile tile;
    char name[200], right[320], line[340], query[64];
    int box;                   /* 2 none; -1 off, 0 some, 1 on */
    bool hovered, at, current, faint, has_tile;
} row_paint;

static void name_text(cui_ctx *ui, const row_paint *d, float x, float y, float h, float max) {   /* what was searched for in it in the accent */
    const kit_palette *p = kit_pal();
    char fit[220];
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, d->name, max, false, fit, sizeof fit);
    float ty = kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, y, h);
    kit_color ink = d->faint ? p->text_dim : p->text;
    size_t q = strlen(d->query);
    const char *hit = NULL;
    for (const char *c = fit; q && *c && !hit; c++) if (!strncasecmp(c, d->query, q)) hit = c;
    if (!hit) { cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, ty }, kit_c(ink), fit, -1); return; }
    int a = (int)(hit - fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, ty }, kit_c(ink), fit, a);
    x += a ? cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, fit, a).width : 0;
    cui_draw_text(ui, CUI_FONT_MEDIUM, KIT_FONT, (cui_vec2){ x, ty }, kit_c(p->accent), hit, (int)q);
    x += cui_measure_text(ui, CUI_FONT_MEDIUM, KIT_FONT, hit, (int)q).width;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, ty }, kit_c(ink), hit + q, -1);
}

static void paint_row(cui_ctx *ui, cui_rect r, void *user) {
    const row_paint *d = user;
    const kit_palette *p = kit_pal();
    if (d->hovered || d->at) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->popup_hover));
    float line = d->line[0] ? 21 : r.h, top = d->line[0] ? r.y + 3 : r.y, x = r.x + PAD_X, right = r.x + r.w - PAD_X;
    if (d->box != 2) {   /* one of those its section's box ticks: a level in under that box (the band stays where the title's is, as every list has it) */
        x += KIT_CHILD_INDENT;
        kit_icon_checkbox(ui, x + 7, r.y + r.h / 2, d->box, kit_c(p->accent_fill), kit_c(d->hovered ? p->text_dim : p->check_border), kit_c(p->text_on_accent));
        x += 23;
    }
    if (d->has_tile) { kit_tile_paint(ui, &d->tile, (cui_rect){ x, roundf(r.y + (r.h - TILE) / 2), TILE, TILE }); x += TILE + 9; }
    if (d->current) { cui_draw_icon(ui, CUI_ICON_CHECK, (cui_rect){ right - 14, r.y + r.h / 2 - 7, 14, 14 }, 14, kit_c(p->accent)); right -= 22; test_ticks++; }
    float nw = fminf(cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, d->name, -1).width + 2, d->right[0] ? (right - x) * 0.62f : right - x);
    name_text(ui, d, x, top, line, nw);
    char fit[360];
    if (d->right[0] && right - x - nw > 40) {
        kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->right, right - x - nw - 16, true, fit, sizeof fit);
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, fit, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, top, line) }, kit_c(p->text_muted), fit, -1);
    }
    if (!d->line[0]) return;
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->line, right - x, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, top + line - 1, 17) }, kit_c(p->text_muted), fit, -1);
}

typedef struct { char name[YCS_NAME_CAP + 40], note[80], count[32]; int box; bool hovered, on, small; } head_paint;

static void paint_head(cui_ctx *ui, cui_rect r, void *user) {
    const head_paint *d = user;
    const kit_palette *p = kit_pal();
    if ((d->hovered && !d->small) || d->on) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->popup_hover));
    float x = r.x + PAD_X, right = r.x + r.w - PAD_X;
    if (d->box != 2) {
        kit_icon_checkbox(ui, x + 7, r.y + r.h / 2, d->box, kit_c(p->accent_fill), kit_c(d->hovered ? p->text_dim : p->check_border), kit_c(p->text_on_accent));
        x += 23;
    }
    if (d->count[0]) {
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->count, -1).width;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ right - w, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_muted), d->count, -1);
        right -= w + 10;
    }
    int font = d->box != 2 ? CUI_FONT_MEDIUM : CUI_FONT_BODY;
    float size = d->small ? KIT_FONT_SMALL : KIT_FONT;
    char fit[YCS_NAME_CAP + 40];
    kit_fit_text(ui, font, size, d->name, right - x, false, fit, sizeof fit);
    cui_draw_text(ui, font, size, (cui_vec2){ x, kit_text_top(ui, font, size, r.y, r.h) }, kit_c(d->small ? p->text_muted : p->text), fit, -1);
    x += cui_measure_text(ui, font, size, fit, -1).width + 10;
    if (d->note[0] && right - x > cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->note, -1).width)
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_muted), d->note, -1);
}

static void of_all(char *out, size_t cap, int on, int all) { if (on) yb_snprintf(out, cap, "%d / %d", on, all); else yb_snprintf(out, cap, "%d", all); }

/* ---- the list ---- */

static void fill_row(cui_ctx *ui, row_paint *d, const row *r, const char *query) {
    memset(d, 0, sizeof *d);
    d->box = 2;
    yb_snprintf(d->name, sizeof d->name, "%s", r->p ? (r->p->name ? r->p->name : "") : r->gone->name ? r->gone->name : "");
    yb_snprintf(d->query, sizeof d->query, "%s", query);
    d->faint = !r->p;
    if (r->p) { dock_plain_tile(ui, r->p, &d->tile, kit_c(kit_pal()->popup_bg)); d->has_tile = true; }
}

/* the keys: which row they are on, kept in view; the search's Enter takes it (true) */
static bool keys(cui_ctx *ui, ui_projpick_state *s, const listing *l, int ev, const char *scroll) {
    int was = s->at;
    if (ev & CUI_CHANGED) { s->at = s->query[0] ? 0 : -1; cui_scroll_jump(ui, scroll, 0); }
    else {
        if (cui_key_pressed(ui, CUI_KEY_DOWN)) s->at++;
        if (cui_key_pressed(ui, CUI_KEY_UP) && s->at > 0) s->at--;
    }
    if (s->at >= l->items) s->at = l->items - 1;
    if (s->at != was && s->at >= 0 && !(ev & CUI_CHANGED)) {
        cui_scroll_info si = cui_scroll_get(ui, scroll);
        int k = 0;
        for (int i = 0; i < l->nr; i++) {
            const row *r = &l->r[i];
            if ((!r->p && !r->gone) || k++ != s->at) continue;
            float top = i && !l->r[i - 1].p && !l->r[i - 1].gone ? l->r[i - 1].y : r->y;   /* (a section's first: its title too) */
            if (top < si.y) cui_scroll_jump(ui, scroll, top);
            else if (r->y + r->h > si.y + si.view_h) cui_scroll_jump(ui, scroll, r->y + r->h - si.view_h);
            break;
        }
    }
    return (ev & CUI_SUBMITTED) && s->at >= 0;
}

static void see(cui_ctx *ui, const listing *l, const char *scroll, int *first, int *last) {   /* the rows to build */
    cui_scroll_info si = cui_scroll_get(ui, scroll);
    float y = si.y - OVER, end = si.y + (si.view_h > 0 ? si.view_h : 480) + OVER;
    int a = 0, b = l->nr;
    while (a < l->nr && l->r[a].y + l->r[a].h < y) a++;
    while (b > a && l->r[b - 1].y > end) b--;
    *first = a;
    *last = b;
}

static bool click_row(cui_ctx *ui, const char *id, float h, cui_paint_fn paint, void *d, size_t size, int what, int64_t of) {
    cui_canvas_result r = kit_painted(ui, id, CUI_FILL, CUI_PX(h), paint, d, size);
    if (T.what == what && T.id == of) T.at = r.rect;
    if (kit_hovering(ui, id)) cui_set_cursor(ui, CUI_CURSOR_HAND);
    return r.clicked;
}

static bool sections_column(cui_ctx *ui, ui_projpick_state *s, const listing *l) {
    int64_t was = s->section;
    cui_scroll(ui, .id = "pick-sections", .width = CUI_PX(SIDE_W), .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .pad = 8, .gap = 1) {
            int all = 0, on = 0;
            for (int i = 0; i < l->ns; i++) { all += l->s[i].all; on += l->s[i].on; }
            for (int i = -1; i < l->ns; i++) {
                const section *x = i < 0 ? NULL : &l->s[i];
                if (x && !x->all) continue;
                head_paint d;
                memset(&d, 0, sizeof d);
                d.box = 2;
                yb_snprintf(d.name, sizeof d.name, "%s", x ? x->name : TR(projpick_all));
                of_all(d.count, sizeof d.count, x ? x->on : on, x ? x->all : all);
                d.on = s->section == (x ? x->key : UI_PROJPICK_ALL);
                cui_push_id_int(ui, i);
                d.hovered = kit_hovering(ui, "section");
                if (click_row(ui, "section", SIDE_ROW, paint_head, &d, sizeof d, UI_PROJPICK_SIDE, x ? x->key : UI_PROJPICK_ALL)) s->section = x ? x->key : UI_PROJPICK_ALL;
                cui_pop_id(ui);
            }
        }
    }
    return was != s->section;
}

static bool rows(cui_ctx *ui, ui_projpick_state *s, const listing *l, const ui_projpick_opts *o, bool enter, const char *q) {
    bool changed = false;
    int first, last, k = 0;
    see(ui, l, "pick-rows", &first, &last);
    cui_scroll(ui, .id = "pick-rows", .width = CUI_FILL, .height = CUI_FILL) {
        if (!l->nr) {
            cui_box(ui, .width = CUI_FILL, .pad_y = 36, .pad_x = 16) {
                bool searched = s->query[0] != 0;
                kit_text(ui, searched ? TRS(projpick_no_match, TS("q", s->query)) : s->only ? TR(projpick_none) : TR(space_empty), .tone = KIT_TONE_MUTED, .fill = true, .center = true);
            }
            continue;
        }
        cui_column(ui, .width = CUI_FILL, .pad_left = 8, .pad_right = 8) {
            if (first) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(l->r[first].y)) {}
            for (int i = 0; i < (enter ? l->nr : last); i++) {   /* (Enter: the row the keys are on may have been scrolled away) */
                const row *r = &l->r[i];
                bool title = !r->p && !r->gone;
                int nth = title ? -1 : k++;
                if ((i < first || i >= last) && (!enter || nth != s->at)) continue;
                const section *x = &l->s[r->s];
                if (title) {
                    head_paint d;
                    memset(&d, 0, sizeof d);
                    yb_snprintf(d.name, sizeof d.name, "%s", x->name);
                    d.box = !x->ticked ? -1 : x->ticked == x->shown ? 1 : 0;
                    of_all(d.count, sizeof d.count, x->on, x->all);
                    if (x->shown < x->all) TRF(d.note, sizeof d.note, projpick_here, TN("n", x->shown));
                    cui_push_id_int(ui, r->s);
                    d.hovered = kit_hovering(ui, "pick-section");
                    if (click_row(ui, "pick-section", r->h, paint_head, &d, sizeof d, UI_PROJPICK_HEAD, x->key)) {   /* those shown of it, all or none */
                        bool on = x->ticked < x->shown;
                        for (int j = i + 1; j < l->nr && (l->r[j].p || l->r[j].gone); j++) ui_projpick_tick(s, l->r[j].p ? l->r[j].p->id : l->r[j].gone->id, on);
                        changed = true;
                    }
                    cui_pop_id(ui);
                    test_built++;
                    continue;
                }
                int64_t id = r->p ? r->p->id : r->gone->id;
                bool on = ui_projpick_has(s, id);
                if (enter && nth == s->at) { ui_projpick_tick(s, id, !on); changed = true; on = !on; }
                if (i < first || i >= last) continue;
                row_paint d;
                fill_row(ui, &d, r, q);
                d.box = on ? 1 : -1;
                d.at = nth == s->at;
                const ui_space *in = r->p && o->folders && o->space >= 0 ? ui_space_get(ui_space_of(r->p)) : NULL;
                if (!r->p) yb_snprintf(d.right, sizeof d.right, "%s", TR(group_member_gone));
                else if (in && in->id != o->space) TRF(d.right, sizeof d.right, space_now_in, TS("name", in->name));   /* (ticked: it moves) */
                else if (r->p->group) TRF(d.right, sizeof d.right, space_projects, TN("n", r->p->nmembers));
                else ui_home_path(r->p->path, d.right, sizeof d.right);
                if (o->line && r->p) o->line(id, on, d.line, sizeof d.line);
                cui_push_id_int(ui, (int)id);
                d.hovered = kit_hovering(ui, "pick-project");
                if (click_row(ui, "pick-project", r->h, paint_row, &d, sizeof d, UI_PROJPICK_ROW, id)) { ui_projpick_tick(s, id, !on); changed = true; }
                cui_pop_id(ui);
                test_built++;
            }
            if (last < l->nr) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(l->h - l->r[last].y)) {}
            cui_gap(ui, 8);
        }
    }
    return changed;
}

bool ui_projpick_ex(cui_ctx *ui, const char *id, ui_projpick_state *s, const ui_projpick_opts *o) {
    listing l;
    memset(&l, 0, sizeof l);
    int *of = cui_frame_alloc(ui, sizeof *of * (size_t)(M.nprojects + 1));
    sort_out(ui, &l, of, o->folders || !ui_spaces_on(), o->groups, false, o->gone_of);
    bool page = o->height > 0, changed = false, there = s->section == UI_PROJPICK_ALL;
    int full = 0;
    for (int i = 0; i < l.ns; i++) there |= l.s[i].key == s->section;
    if (!there || page) s->section = UI_PROJPICK_ALL;
    char any[340] = "";
    for (int i = 0; o->line && i < M.nprojects && !any[0]; i++) if (of[i] >= 0) o->line(M.projects[i].id, ui_projpick_has(s, M.projects[i].id), any, sizeof any);
    lay_out(ui, &l, s, of, o->gone_of, HEAD_H, any[0] ? TALL_H : ROW_H);   /* (none has a second line: no room kept for it) */
    for (int i = 0; i < l.ns; i++) full += l.s[i].all > 0;
    test_rows = l.nr;
    test_built = test_ticks = 0;
    T.seen = T.at;
    T.at = (cui_rect){ 0 };
    char q[64];
    yb_snprintf(q, sizeof q, "%s", s->query);
    const kit_palette *p = kit_pal();
    cui_push_id(ui, id);
    float wide = cui_get_rect(ui, cui_make_id(ui, "picker")).w;   /* (0: not laid out yet) */
    cui_column(ui, .id = "picker", .width = CUI_FILL, .height = page ? CUI_FIT : CUI_FILL) {
        bool enter = false;
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_x = page ? 0 : KIT_DIALOG_PAD, .pad_top = page ? 0 : 12, .pad_bottom = page ? 8 : 10) {
            char chosen[48];
            TRF(chosen, sizeof chosen, projpick_only, TN("n", s->n));
            const char *ways[2] = { TR(projpick_all), chosen };
            if (T.what == UI_PROJPICK_FIELD) T.at = cui_get_rect(ui, cui_make_id(ui, "pick-field"));
            cui_box(ui, .id = "pick-field", .width = CUI_FILL) { enter = keys(ui, s, &l, kit_search_field(ui, "pick-search", s->query, sizeof s->query, TR(projpick_search), s->focus, NULL), "pick-rows"); }
            s->focus = false;
            if (kit_segmented(ui, "pick-only", ways, 2, &s->only)) { s->at = -1; cui_scroll_jump(ui, "pick-rows", 0); }
        }
        if (page) {
            float h = fminf(o->height, l.nr ? l.h + 8 : 92);
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(h), .bg = kit_c(p->inset), .radius = KIT_RADIUS_POPUP, .border = 1, .border_color = kit_c(p->popup_rule), .clip = true, .pad_top = 4)
                changed = rows(ui, s, &l, o, enter, q);
            cui_row(ui, .width = CUI_FILL, .pad_top = 6) { ui_projpick_count(ui, s); }
        } else {
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(1), .bg = kit_c(p->popup_rule)) {}
            cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH, .clip = true) {
                if (full > 1 && (wide <= 0 || wide >= SIDE_LEAST)) {
                    cui_box(ui, .width = CUI_PX(SIDE_W), .height = CUI_FILL, .bg = kit_c(p->inset)) { if (sections_column(ui, s, &l)) { s->at = -1; cui_request_redraw(ui); } }
                    cui_box(ui, .width = CUI_PX(1), .height = CUI_FILL, .bg = kit_c(p->popup_rule)) {}
                } else if (s->section != UI_PROJPICK_ALL) { s->section = UI_PROJPICK_ALL; cui_request_redraw(ui); }
                changed = rows(ui, s, &l, o, enter, q);
            }
        }
    }
    cui_pop_id(ui);
    return changed;
}

void ui_projpick_count(cui_ctx *ui, ui_projpick_state *s) {
    cui_row(ui, .width = CUI_FILL, .gap = 4, .align = CUI_ALIGN_CENTER) {
        char n[80];
        if (s->full) TRF(n, sizeof n, projpick_full, TN("n", s->cap));
        else if (s->n) TRF(n, sizeof n, space_chosen, TN("n", s->n));
        else yb_snprintf(n, sizeof n, "%s", TR(projpick_none));
        kit_text(ui, n, .small = true, .tone = s->full ? KIT_TONE_WARNING : KIT_TONE_MUTED, .nowrap = true);
        if (s->n && kit_link(ui, "pick-clear", TR(projpick_clear))) { s->n = 0; s->full = false; }
    }
}

/* ---- one of many ---- */

int64_t ui_projpick_one_ex(cui_ctx *ui, const char *id, ui_projpick_state *s, const ui_projpick_one_opts *o) {
    listing l;
    memset(&l, 0, sizeof l);
    int *of = cui_frame_alloc(ui, sizeof *of * (size_t)(M.nprojects + 1));
    s->section = UI_PROJPICK_ALL;
    s->only = 0;
    int64_t recent[RECENTS + 1];
    int nrec = 0, extra = 0;
    if (!s->query[0] && M.nprojects >= RECENTS_FROM) nrec = ui_recent_projects(recent, RECENTS + 1);
    for (int i = 0; i < nrec; i++) {   /* the last used but the one shown: it is ticked where it stands */
        const ui_project *p = model_project(recent[i]);
        if (p && recent[i] != o->cur && ui_project_plain(p) && extra < RECENTS) recent[extra++] = recent[i];
    }
    sort_out(ui, &l, of, !ui_spaces_on(), o->groups, o->bots, NULL);
    l.h = extra ? TITLE_H + (float)extra * ONE_H : 0;
    lay_out(ui, &l, s, of, NULL, TITLE_H, ONE_H);
    if (extra) {   /* first of all */
        int k = l.ns < SECTIONS ? l.ns++ : l.ns - 1;
        l.s[k] = (section){ .key = S_RECENT, .name = TR(projpick_recent) };
        memmove(&l.r[extra + 1], l.r, sizeof *l.r * (size_t)l.nr);
        l.r[0] = (row){ NULL, NULL, k, 0, TITLE_H };
        for (int i = 0; i < extra; i++) l.r[i + 1] = (row){ model_project(recent[i]), NULL, k, TITLE_H + (float)i * ONE_H, ONE_H };
        l.nr += extra + 1;
        l.items += extra;
    }
    test_rows = l.nr;
    test_built = test_ticks = 0;
    T.seen = T.at;
    T.at = (cui_rect){ 0 };
    char q[64];
    yb_snprintf(q, sizeof q, "%s", s->query);
    int64_t picked = 0;
    bool enter = false;
    cui_push_id(ui, id);
    for (int i = 0; s->focus && !extra && i < l.nr; i++)   /* opened: the one shown in view (with the last used on top those are) */
        if (l.r[i].p && l.r[i].p->id == o->cur) cui_scroll_jump(ui, "pick-one", fmaxf(l.r[i].y - 3 * ONE_H, 0));
    if (M.nprojects >= RECENTS_FROM || s->query[0]) {
        cui_box(ui, .width = CUI_FILL, .pad_bottom = 4) { enter = keys(ui, s, &l, kit_search_field(ui, "pick-search", s->query, sizeof s->query, TR(projpick_go_search), s->focus, NULL), "pick-one"); }
    }
    s->focus = false;
    float h = l.nr ? l.h : 68, most = o->max_height > 0 ? o->max_height : 420;
    int first, last, k = 0;
    see(ui, &l, "pick-one", &first, &last);
    cui_scroll(ui, .id = "pick-one", .width = CUI_FILL, .height = CUI_PX(fmaxf(2 * ONE_H, fminf(h, most)))) {
        if (!l.nr) {
            cui_box(ui, .width = CUI_FILL, .pad_y = 24, .pad_x = 10) kit_text(ui, s->query[0] ? TRS(projpick_no_match, TS("q", s->query)) : TR(space_empty), .tone = KIT_TONE_MUTED, .fill = true, .center = true);
            continue;
        }
        cui_column(ui, .width = CUI_FILL) {
            if (first) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(l.r[first].y)) {}
            for (int i = 0; i < (enter ? l.nr : last); i++) {
                const row *r = &l.r[i];
                int nth = r->p ? k++ : -1;
                if (enter && nth == s->at && r->p) picked = r->p->id;
                if (i < first || i >= last) continue;
                test_built++;
                cui_push_id_int(ui, i);
                if (!r->p) {
                    head_paint d;
                    memset(&d, 0, sizeof d);
                    d.box = 2;
                    d.small = true;
                    yb_snprintf(d.name, sizeof d.name, "%s", l.s[r->s].name);
                    kit_painted(ui, "pick-title", CUI_FILL, CUI_PX(r->h), paint_head, &d, sizeof d);
                } else {
                    row_paint d;
                    fill_row(ui, &d, r, q);
                    d.at = nth == s->at;
                    d.current = r->p->id == o->cur;
                    if (o->sums) ui_space_sum_text(&(ui_space_sum){ r->p->sum_running, r->p->sum_waiting, r->p->sum_review, r->p->sum_error, 1 }, d.right, sizeof d.right);
                    d.hovered = kit_hovering(ui, "pick-project");
                    if (click_row(ui, "pick-project", r->h, paint_row, &d, sizeof d, UI_PROJPICK_ROW, r->p->id)) picked = r->p->id;
                }
                cui_pop_id(ui);
            }
            if (last < l.nr) cui_box(ui, .width = CUI_FILL, .height = CUI_PX(l.h - l.r[last].y)) {}
        }
    }
    cui_pop_id(ui);
    return picked;
}

bool ui_project_item(cui_ctx *ui, const ui_project *p, const char *name, bool checked, bool disabled, const char *right) {
    kit_tile t;
    if (!p) return kit_menu_item(ui, name ? name : "", .icon = CUI_ICON_FOLDER, .checked = checked, .disabled = true, .shortcut = right);
    dock_plain_tile(ui, p, &t, kit_c(kit_pal()->popup_bg));
    return kit_menu_item(ui, p->name ? p->name : "", .tile = &t, .checked = checked, .disabled = disabled, .shortcut = right);
}
