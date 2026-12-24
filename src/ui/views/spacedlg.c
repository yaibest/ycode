/* The spaces' menus and dialogs (docs/design/product/spaces.md SP6): which space (the Dock's switch, the thread list's), a
 * project's "Move to space", a space's own items; a space made or its projects chosen (one dialog), renamed, and the
 * projects grouped by the folder they are in, looked over first. What is ticked is by project id: the list changing under
 * an open dialog moves nothing. */
#include "ui/ui_internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define ROW_H 30.0f
#define LIST_MOST 330.0f       /* the projects' list, then it scrolls */
#define DLG_REST 330.0f        /* the dialog without it, the window's edges and the footer's room among them */
#define CHIPS 12               /* folders to tick at once; past them by hand */
#define TIDY_LINE 24           /* projects named in a group's line; past them "+N" */

/* a name as typed, its ends trimmed; what is wrong with it, NULL nothing */
const char *ui_name_problem(const char *typed, char out[YCS_NAME_CAP]) {
    const char *a = typed, *e = typed + strlen(typed);
    while (*a == ' ' || *a == '\t') a++;
    while (e > a && (e[-1] == ' ' || e[-1] == '\t')) e--;
    size_t n = (size_t)(e - a);
    bool bad = !n || n >= YCS_NAME_CAP;
    for (size_t i = 0; i < n && !bad; i++) bad = (unsigned char)a[i] < 32 || a[i] == 127;
    if (bad) { out[0] = 0; return TR(space_name_bad); }
    memcpy(out, a, n);
    out[n] = 0;
    return ycs_chars(out) > YC_SPACE_NAME ? TR(space_name_bad) : NULL;
}

static const char *name_problem(const char *typed, int64_t not_space, char out[YCS_NAME_CAP]) {
    const char *bad = ui_name_problem(typed, out);
    if (bad) return bad;
    for (int i = 0; i < M.nspaces; i++) if (M.spaces[i].id != not_space && ycs_same_name(M.spaces[i].name, out)) return TR(space_name_taken);
    return NULL;
}

/* ---- menus ---- */

int ui_space_choice_menu(cui_ctx *ui, int64_t shown, bool all, int64_t *space) {
    ui_space_sum sums[YC_SPACES_MAX + 1], every = { 0 };
    ui_space_sums(sums);
    int picked = UI_PICKED_NONE;
    char at[120];
    for (int i = 0; i <= M.nspaces; i++) {
        every.running += sums[i].running; every.waiting += sums[i].waiting; every.review += sums[i].review; every.errors += sums[i].errors;
        every.projects += sums[i].projects;
    }
    #define SUM_AT(s) (ui_space_sum_text((s), at, sizeof at), yb_snprintf(at + strlen(at), sizeof at - strlen(at), at[0] ? "  ·  %d" : "%d", (s)->projects), at)
    if (all) {
        if (kit_menu_item(ui, TR(space_all), .checked = shown == UI_SPACES_ALL, .shortcut = SUM_AT(&every))) { *space = UI_SPACES_ALL; picked = UI_PICKED_ITEM; }
        kit_menu_separator(ui);
    }
    for (int i = 0; i < M.nspaces; i++) {
        cui_push_id_int(ui, (int)M.spaces[i].id);
        if (kit_menu_item(ui, M.spaces[i].name, .checked = shown == M.spaces[i].id, .shortcut = SUM_AT(&sums[i]))) { *space = M.spaces[i].id; picked = UI_PICKED_ITEM; }
        cui_pop_id(ui);
    }
    if (sums[M.nspaces].projects && kit_menu_item(ui, TR(space_none), .checked = !shown, .shortcut = SUM_AT(&sums[M.nspaces]))) { *space = 0; picked = UI_PICKED_ITEM; }
    #undef SUM_AT
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(space_new), .icon = CUI_ICON_PLUS)) { ui_space_new_open(0); return UI_PICKED_DIALOG; }
    if (shown > 0 && ui_space_get(shown)) {
        kit_menu_separator(ui);
        kit_menu_label(ui, ui_space_get(shown)->name);
        int p = ui_space_manage_menu(ui, shown, false);
        if (p) { *space = shown; return p; }
    }
    return picked;
}

int ui_space_manage_menu(cui_ctx *ui, int64_t space, bool inline_name) {
    int picked = UI_PICKED_NONE;
    if (kit_menu_item(ui, TR(space_rename), .icon = CUI_ICON_PENCIL)) {
        if (inline_name) return UI_PICKED_NAME;
        ui_space_rename_open(space);
        picked = UI_PICKED_DIALOG;
    }
    if (kit_menu_item(ui, TR(space_choose), .icon = CUI_ICON_LIST_CHECKS)) { ui_space_choose_open(space); picked = UI_PICKED_DIALOG; }
    if (kit_menu_item(ui, TR(space_disband), .icon = CUI_ICON_X)) { ui_space_disband(space); picked = UI_PICKED_ITEM; }
    return picked;
}

int ui_space_project_menu(cui_ctx *ui, const ui_project *p) {
    if (!M.spaces_known || !ui_project_plain(p)) return UI_PICKED_NONE;
    int picked = UI_PICKED_NONE;
    int64_t in = ui_space_of(p);
    kit_menu_separator(ui);
    if (ui_spaces_on()) kit_menu_label(ui, TR(space_move_to));
    for (int i = 0; i < M.nspaces; i++) {
        cui_push_id_int(ui, (int)M.spaces[i].id);
        if (kit_menu_item(ui, M.spaces[i].name, .checked = in == M.spaces[i].id) && in != M.spaces[i].id) { ui_project_to_space(p->id, M.spaces[i].id, 0); picked = UI_PICKED_ITEM; }
        cui_pop_id(ui);
    }
    if (kit_menu_item(ui, TR(space_new), .icon = CUI_ICON_PLUS)) { ui_space_new_open(p->id); picked = UI_PICKED_DIALOG; }
    if (in && kit_menu_item(ui, TR(space_take_out), .icon = CUI_ICON_LOG_OUT)) { ui_project_to_space(p->id, 0, 0); picked = UI_PICKED_ITEM; }
    return picked;
}

int64_t ui_space_beside(const char *path) {
    if (!ui_spaces_on() || !M.nprojects) return 0;
    const char **paths = malloc(sizeof *paths * (size_t)M.nprojects);
    int64_t *in = malloc(sizeof *in * (size_t)M.nprojects);
    if (!paths || !in) abort();
    int n = 0;
    for (int i = 0; i < M.nprojects; i++) if (ui_project_plain(&M.projects[i]) && M.projects[i].path) { in[n] = ui_space_of(&M.projects[i]); paths[n++] = M.projects[i].path; }
    int64_t s = ycs_beside(path, paths, in, n);
    free(paths); free(in);
    return s;
}

void ui_space_field(cui_ctx *ui, const char *id, int64_t *space) {
    const ui_space *cur = ui_space_get(*space);
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, TR(space_put_in), .nowrap = true);
        cui_box(ui, .width = CUI_FILL) kit_select_field(ui, id, cur ? cur->name : TR(space_put_none)) {
            if (kit_menu_item(ui, TR(space_put_none), .checked = !cur)) *space = 0;
            for (int i = 0; i < M.nspaces; i++) {
                cui_push_id_int(ui, (int)M.spaces[i].id);
                if (kit_menu_item(ui, M.spaces[i].name, .checked = cur && M.spaces[i].id == cur->id)) *space = M.spaces[i].id;
                cui_pop_id(ui);
            }
        }
    }
}

/* ---- a space made, its projects chosen ---- */

typedef struct { char name[YCS_NAME_CAP]; int64_t *ids; int n; } folder_chip;

static struct {
    bool open, rename_open;
    int64_t space;             /* 0: a new one */
    char name[4 * YC_SPACE_NAME + 32], filter[80];
    int64_t ids[YC_SPACE_IDS]; /* ticked; past them no more are */
    int n;
    int wait;                  /* asked: its answer's number, 0 none */
    char why[120];             /* the core's refusal */
} N;

static int ticked(int64_t id) { for (int i = 0; i < N.n; i++) if (N.ids[i] == id) return i; return -1; }
static void tick(int64_t id, bool on) {
    int at = ticked(id);
    if (on && at < 0 && N.n < YC_SPACE_IDS) N.ids[N.n++] = id;
    if (!on && at >= 0) N.ids[at] = N.ids[--N.n];
}

void ui_space_new_open(int64_t project) {
    memset(&N, 0, sizeof N);
    if (project) tick(project, true);
    N.open = true;
}

void ui_space_choose_open(int64_t space) {
    const ui_space *s = ui_space_get(space);
    if (!s) return;
    memset(&N, 0, sizeof N);
    N.space = space;
    for (int i = 0; i < M.nprojects; i++) if (ui_project_plain(&M.projects[i]) && M.projects[i].space == space) tick(M.projects[i].id, true);
    N.open = true;
}

void ui_space_rename_open(int64_t space) {
    const ui_space *s = ui_space_get(space);
    if (!s) return;
    memset(&N, 0, sizeof N);
    N.space = space;
    yb_snprintf(N.name, sizeof N.name, "%s", s->name);
    N.rename_open = true;
}

typedef struct { char name[160], right[YCS_NAME_CAP + 160]; bool on, hovered; int color; } pick_row;
static void paint_pick_row(cui_ctx *ui, cui_rect r, void *user) {
    const pick_row *d = user;
    const kit_palette *p = kit_pal();
    kit_item_band(ui, r, false, false, d->hovered);
    float cy = r.y + r.h / 2, bs = 14;
    cui_rect box = { r.x + 8, roundf(cy - bs / 2), bs, bs };
    if (d->on) { cui_draw_rect(ui, box, CUI_CORNERS(4), kit_c(p->accent)); cui_draw_icon(ui, CUI_ICON_CHECK, box, 11, kit_c(p->popup_bg)); }
    else cui_draw_rect_border(ui, box, CUI_CORNERS(4), (cui_color){ 0 }, kit_c(p->text_dim), 1);
    float x = box.x + bs + 10, w = r.x + r.w - 10 - x;
    char fit[256];
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, d->name, w * 0.62f, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) }, kit_c(p->text), fit, -1);
    float nw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, fit, -1).width + 14;
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, d->right, w - nw, true, fit, sizeof fit);
    float rw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, fit, -1).width;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + r.w - 10 - rw, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim), fit, -1);
}

/* the projects in the Dock's order grouped by the folder they are in, for the chips: every one, in a space or not */
static int folders(cui_ctx *ui, folder_chip *out, int cap) {
    int n = 0;
    const char **paths = cui_frame_alloc(ui, sizeof *paths * (size_t)(M.nprojects + 1));
    int64_t *ids = cui_frame_alloc(ui, sizeof *ids * (size_t)(M.nprojects + 1));
    int *of = cui_frame_alloc(ui, sizeof *of * (size_t)(M.nprojects + 1));
    bool *in = cui_frame_alloc(ui, sizeof *in * (size_t)(M.nprojects + 1));
    for (int i = 0; i < M.nprojects; i++) if (ui_project_plain(&M.projects[i])) { ids[n] = M.projects[i].id; in[n] = false; paths[n++] = M.projects[i].path; }
    ycs_group g[CHIPS];
    int k = ycs_tidy(paths, in, n, NULL, 0, of, g, cap < CHIPS ? cap : CHIPS);
    for (int c = 0; c < k; c++) {
        yb_snprintf(out[c].name, sizeof out[c].name, "%s", g[c].name);
        out[c].ids = cui_frame_alloc(ui, sizeof(int64_t) * (size_t)(g[c].count + 1));
        out[c].n = 0;
        for (int i = 0; i < n; i++) if (of[i] == c) out[c].ids[out[c].n++] = ids[i];
    }
    return k;
}

bool ui_holds(const char *s, const char *q) {   /* (ASCII case aside) */
    size_t n = strlen(q);
    if (!n) return true;
    for (; s && *s; s++) if (!strncasecmp(s, q, n)) return true;
    return false;
}

static void answered(void) {   /* the core's word on what was asked */
    int result = 0;
    int64_t space = 0;
    if (!N.wait || !ui_space_answer(N.wait, &result, &space)) return;
    N.wait = 0;
    if (result != YC_SPACE_OK) { yb_snprintf(N.why, sizeof N.why, "%s", ui_space_refusal(result)); return; }
    if (N.open && !N.space) ui_space_open_ask(space);   /* (the Dock opens what was made: an empty one, to drag projects in) */
    N.open = N.rename_open = false;
}

static void projects_dialog(cui_ctx *ui) {
    char named[YCS_NAME_CAP] = "", title[YCS_NAME_CAP + 80], ok[64];
    const ui_space *s = N.space ? ui_space_get(N.space) : NULL;
    if (N.open && N.space && !s) N.open = false;   /* (gone meanwhile) */
    if (s) TRF(title, sizeof title, space_choose_title, TS("name", s->name)); else yb_snprintf(title, sizeof title, "%s", TR(space_new_title));
    kit_dialog(ui, title, &N.open, .width = 460, .description = s ? NULL : TR(space_new_desc)) {
        const char *why = NULL;
        if (!s) {
            int f = kit_input(ui, "space-name", N.name, sizeof N.name, .framed = true, .autofocus = true, .placeholder = TR(space_name_hint));
            if (f & CUI_CHANGED) N.why[0] = 0;
            why = name_problem(N.name, 0, named);
        }
        folder_chip chips[CHIPS];
        int nc = folders(ui, chips, CHIPS);
        if (nc) cui_row(ui, .width = CUI_FILL, .wrap = true, .gap = 6, .align = CUI_ALIGN_CENTER) {   /* a folder's all at once */
            for (int c = 0; c < nc; c++) {
                bool all = true;
                for (int i = 0; i < chips[c].n; i++) all &= ticked(chips[c].ids[i]) >= 0;
                char label[YCS_NAME_CAP + 16];
                yb_snprintf(label, sizeof label, "%s  %d", chips[c].name, chips[c].n);
                cui_push_id_int(ui, c);
                if (kit_checkbox(ui, "space-folder", label, &all)) {
                    for (int i = 0; i < chips[c].n; i++) tick(chips[c].ids[i], all);
                    if (!s && !N.name[0] && all) yb_snprintf(N.name, sizeof N.name, "%s", chips[c].name);   /* (no name typed: the folder's) */
                }
                cui_pop_id(ui);
            }
        }
        kit_search_field(ui, "space-filter", N.filter, sizeof N.filter, TR(space_filter), s != NULL, NULL);
        const ui_project **rows = cui_frame_alloc(ui, sizeof *rows * (size_t)(M.nprojects + 1));
        int n = 0, first = 0, last = 0;
        for (int i = 0; i < M.nprojects; i++) {
            const ui_project *p = &M.projects[i];
            if (ui_project_plain(p) && (ui_holds(p->name, N.filter) || ui_holds(p->path, N.filter))) rows[n++] = p;
        }
        float room = fmaxf(3 * ROW_H, fminf(LIST_MOST, cui_viewport_size(ui).y - DLG_REST - (nc > 4 ? 28 : 0)));
        if (!n) cui_box(ui, .width = CUI_FILL, .pad_y = 12) { kit_text(ui, TR(space_no_match), .small = true, .tone = KIT_TONE_DIM); }
        else cui_virtual_list(ui, "space-projects", n, ROW_H, CUI_PX(fminf(room, n * ROW_H)), &first, &last) {
            for (int i = first; i < last; i++) {
                const ui_project *p = rows[i];
                pick_row d;
                memset(&d, 0, sizeof d);
                yb_snprintf(d.name, sizeof d.name, "%s", p->name ? p->name : "");
                const ui_space *in = ui_space_get(ui_space_of(p));
                if (in && in->id != N.space) TRF(d.right, sizeof d.right, space_now_in, TS("name", in->name));   /* (ticked: it moves) */
                else ui_home_path(p->path, d.right, sizeof d.right);
                d.on = ticked(p->id) >= 0;
                cui_push_id_int(ui, (int)p->id);
                d.hovered = kit_hovering(ui, "space-project");
                if (kit_painted(ui, "space-project", CUI_FILL, CUI_PX(ROW_H), paint_pick_row, &d, sizeof d).clicked) { tick(p->id, !d.on); }
                if (d.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
                cui_pop_id(ui);
            }
        }
        const char *say = N.why[0] ? N.why : why && N.name[0] ? why : NULL;
        if (say) kit_text(ui, say, .small = true, .tone = KIT_TONE_ERROR, .fill = true);
        TRF(ok, sizeof ok, space_chosen, TN("n", N.n));
        kit_dialog_footer(ui) {
            kit_text(ui, ok, .small = true, .tone = KIT_TONE_DIM, .fill = true);
            if (kit_button(ui, "space-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) N.open = false;
            if (kit_button(ui, "space-ok", s ? TR(space_save) : TR(space_make), KIT_BUTTON_PRIMARY, !why && !N.wait)) {
                N.why[0] = 0;
                N.wait = s ? ui_space_set(N.space, N.ids, N.n) : ui_space_new(named, N.ids, N.n, 0, UI_SPACE_QUIET);
            }
        }
    }
}

static void rename_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(space_rename_title), &N.rename_open, .width = 360) {
        char named[YCS_NAME_CAP];
        int f = kit_input(ui, "space-rename", N.name, sizeof N.name, .framed = true, .autofocus = true);
        if (f & CUI_CHANGED) N.why[0] = 0;
        const char *why = name_problem(N.name, N.space, named), *say = N.why[0] ? N.why : why && N.name[0] ? why : NULL;
        if (say) kit_text(ui, say, .small = true, .tone = KIT_TONE_ERROR, .fill = true);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "space-rename-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) N.rename_open = false;
            if ((kit_button(ui, "space-rename-ok", TR(common_rename), KIT_BUTTON_PRIMARY, !why && !N.wait) || (f & CUI_SUBMITTED)) && !why && !N.wait)
                N.wait = ui_space_rename(N.space, named, UI_SPACE_QUIET);
        }
    }
}

/* ---- the projects grouped by the folder they are in ---- */

typedef struct { char name[4 * YC_SPACE_NAME + 32]; bool on; int count; } tidy_group;
static struct {
    bool open;
    int64_t *ids;              /* the projects in no space as it opened, each one's group (-1: stays with none) */
    int *of;
    int n;
    tidy_group g[YC_SPACES_MAX];
    int ng;
} T;

/* what there is to group: the projects in no space. T filled when `keep`; how many groups */
static int tidy_groups(bool keep) {
    if (!M.spaces_known || M.nspaces >= YC_SPACES_MAX || !M.nprojects) return 0;
    size_t cap = (size_t)M.nprojects;
    const char **paths = malloc(sizeof *paths * cap), *taken[YC_SPACES_MAX];
    int64_t *ids = malloc(sizeof *ids * cap);
    int *of = malloc(sizeof *of * cap), n = 0;
    bool *in = malloc(sizeof *in * cap);
    if (!paths || !ids || !of || !in) abort();
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *p = &M.projects[i];
        if (!ui_project_plain(p) || ui_space_of(p)) continue;
        ids[n] = p->id; in[n] = false; paths[n++] = p->path;
    }
    for (int i = 0; i < M.nspaces; i++) taken[i] = M.spaces[i].name;
    ycs_group g[YC_SPACES_MAX];
    int k = ycs_tidy(paths, in, n, taken, M.nspaces, of, g, YC_SPACES_MAX - M.nspaces);
    free(paths); free(in);
    if (!keep) { free(ids); free(of); return k; }
    free(T.ids); free(T.of);
    memset(&T, 0, sizeof T);
    T.ids = ids; T.of = of; T.n = n; T.ng = k;
    for (int i = 0; i < k; i++) { yb_snprintf(T.g[i].name, sizeof T.g[i].name, "%s", g[i].name); T.g[i].on = true; T.g[i].count = g[i].count; }
    return k;
}

bool ui_space_tidy_can(void) { return tidy_groups(false) > 0; }
void ui_space_tidy_open(void) { T.open = tidy_groups(true) > 0; }

/* names of a group's projects (g -1: those that stay with none), as one line of text; how many */
static int tidy_names(int g, char *out, size_t cap) {
    size_t at = 0;
    int n = 0;
    out[0] = 0;
    for (int i = 0; i < T.n; i++) {
        bool none = T.of[i] < 0 || !T.g[T.of[i]].on;
        if (g < 0 ? !none : T.of[i] != g) continue;
        const ui_project *p = model_project(T.ids[i]);
        if (!p) continue;
        if (n++ < TIDY_LINE && at + 1 < cap) at += (size_t)yb_snprintf(out + at, cap - at, at ? "  ·  %s" : "%s", p->name ? p->name : "");
        if (at >= cap) at = cap - 1;
    }
    if (n > TIDY_LINE) yb_snprintf(out + at, cap - at, "  +%d", n - TIDY_LINE);
    return n;
}

static void tidy_make(void) {   /* the groups ticked, each a space (their names looked at already) */
    int64_t *ids = malloc(sizeof *ids * (size_t)(T.n + 1));
    if (!ids) abort();
    for (int g = 0; g < T.ng; g++) {
        if (!T.g[g].on) continue;
        char named[YCS_NAME_CAP];
        int n = 0;
        name_problem(T.g[g].name, 0, named);
        for (int i = 0; i < T.n; i++) if (T.of[i] == g) ids[n++] = T.ids[i];
        ui_space_new(named, ids, n, 0, UI_SPACE_SAY);
    }
    free(ids);
    T.open = false;
}
void ui_space_test_tidy_ok(void) { tidy_make(); }

static void tidy_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(space_tidy_title), &T.open, .width = 520, .description = TR(space_tidy_desc)) {
        bool bad = false;
        int on = 0;
        char line[1600];
        for (int g = 0; g < T.ng; g++) {   /* (as many as spaces there can be; the dialog scrolls) */
            char named[YCS_NAME_CAP];
            const char *why = T.g[g].on ? name_problem(T.g[g].name, 0, named) : NULL;
            for (int k = 0; k < T.ng && T.g[g].on && !why; k++) if (k != g && T.g[k].on && ycs_same_name(T.g[k].name, T.g[g].name)) why = TR(space_name_taken);
            bad |= why != NULL;
            on += T.g[g].on;
            cui_push_id_int(ui, g);
            cui_column(ui, .width = CUI_FILL, .gap = 4, .pad_bottom = 6) {
                cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                    char count[64];
                    TRF(count, sizeof count, space_projects, TN("n", T.g[g].count));
                    kit_checkbox(ui, "tidy-on", count, &T.g[g].on);
                    cui_box(ui, .width = CUI_FILL) { kit_input(ui, "tidy-name", T.g[g].name, sizeof T.g[g].name, .framed = true, .disabled = !T.g[g].on); }
                }
                tidy_names(g, line, sizeof line);
                kit_text(ui, line, .small = true, .tone = T.g[g].on ? KIT_TONE_MUTED : KIT_TONE_DIM, .fill = true, .anywhere = true);
                if (why) kit_text(ui, why, .small = true, .tone = KIT_TONE_ERROR, .fill = true);
            }
            cui_pop_id(ui);
        }
        int rest = tidy_names(-1, line, sizeof line);
        if (rest) {
            char head[96];
            TRF(head, sizeof head, space_tidy_rest, TN("n", rest));
            kit_separator(ui);
            kit_text(ui, head, .small = true, .tone = KIT_TONE_DIM, .fill = true);
            kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .fill = true, .anywhere = true);
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "tidy-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) T.open = false;
            char ok[96];
            TRF(ok, sizeof ok, space_tidy_ok, TN("n", on));
            if (kit_button(ui, "tidy-ok", ok, KIT_BUTTON_PRIMARY, on && !bad)) {
                tidy_make();
            }
        }
    }
}

bool ui_space_dialog_open(void) { return N.open || N.rename_open || T.open; }

void ui_space_dialogs(cui_ctx *ui) {
    answered();
    projects_dialog(ui);
    rename_dialog(ui);
    tidy_dialog(ui);
}

/* self test: the dialog open: 1 a new space's or its projects', 2 a name's, 3 by folder; how many ticked, or groups */
int ui_space_test_dialog(int *n) {
    if (n) *n = T.open ? T.ng : N.n;
    return N.open ? 1 : N.rename_open ? 2 : T.open ? 3 : 0;
}
void ui_space_test_name(const char *name) { yb_snprintf(N.name, sizeof N.name, "%s", name); }
