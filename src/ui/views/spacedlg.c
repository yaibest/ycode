/* The spaces' menus and dialogs (docs/design/product/spaces.md SP6): which space (the Dock's switch, the thread list's), a
 * project's "Move to space", a space's own items; a space made or its projects chosen (one dialog), renamed, and the
 * projects grouped by the folder they are in, looked over first. What is ticked is by project id: the list changing under
 * an open dialog moves nothing. */
#include "ui/ui_internal.h"
#include "ui/views/projpick.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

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

static struct {
    bool open, rename_open;
    int64_t space;             /* 0: a new one */
    char name[4 * YC_SPACE_NAME + 32];
    int64_t ids[YC_SPACE_IDS]; /* ticked; past them no more are */
    ui_projpick_state pick;    /* over them */
    int wait;                  /* asked: its answer's number, 0 none */
    char why[120];             /* the core's refusal */
} N;

void ui_space_new_open(int64_t project) {
    memset(&N, 0, sizeof N);
    ui_projpick_init(&N.pick, N.ids, YC_SPACE_IDS);
    if (project) ui_projpick_tick(&N.pick, project, true);
    N.open = true;
}

void ui_space_choose_open(int64_t space) {
    const ui_space *s = ui_space_get(space);
    if (!s) return;
    memset(&N, 0, sizeof N);
    N.space = space;
    ui_projpick_init(&N.pick, N.ids, YC_SPACE_IDS);
    N.pick.focus = true;
    for (int i = 0; i < M.nprojects; i++) if (ui_project_plain(&M.projects[i]) && M.projects[i].space == space) ui_projpick_tick(&N.pick, M.projects[i].id, true);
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

static void name_by_folder(void) {   /* no name typed, those ticked all of one folder: its name */
    char first[YCS_NAME_CAP] = "", name[YCS_NAME_CAP];
    for (int i = 0; i < N.pick.n; i++) {
        const ui_project *p = model_project(N.ids[i]);
        if (!p || !p->path) return;
        ycs_parent_name(p->path, name);
        if (i && strcmp(name, first)) return;
        yb_snprintf(first, sizeof first, "%s", name);
    }
    if (N.pick.n > 1) yb_snprintf(N.name, sizeof N.name, "%s", first);
}

static void projects_dialog(cui_ctx *ui) {
    char named[YCS_NAME_CAP] = "", title[YCS_NAME_CAP + 80];
    const ui_space *s = N.space ? ui_space_get(N.space) : NULL;
    if (N.open && N.space && !s) N.open = false;   /* (gone meanwhile) */
    if (s) TRF(title, sizeof title, space_choose_title, TS("name", s->name)); else yb_snprintf(title, sizeof title, "%s", TR(space_new_title));
    if (N.open) ui_projpick_escape(ui, &N.pick);
    kit_dialog(ui, title, &N.open, .size = KIT_DIALOG_PICK, .fill = true, .description = s ? NULL : TR(space_new_desc)) {
        const char *why = NULL;
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
            if (!s || N.why[0]) cui_column(ui, .width = CUI_FILL, .pad_x = KIT_DIALOG_PAD, .pad_top = 14, .gap = 6) {
                if (!s) {
                    if (kit_input(ui, "space-name", N.name, sizeof N.name, .framed = true, .autofocus = true, .placeholder = TR(space_name_hint)) & CUI_CHANGED) N.why[0] = 0;
                    why = name_problem(N.name, 0, named);
                }
                const char *say = N.why[0] ? N.why : why && N.name[0] ? why : NULL;
                if (say) kit_form_hint(ui, say, KIT_TONE_ERROR);
            }
            /* by the folder they are in: a space is mostly a folder's; the title of one ticks it whole */
            if (ui_projpick(ui, "space-projects", &N.pick, .folders = true, .space = N.space) && !s && !N.name[0]) name_by_folder();
        }
        kit_dialog_footer(ui) {
            ui_projpick_count(ui, &N.pick);
            if (kit_button(ui, "space-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) N.open = false;
            if (kit_button(ui, "space-ok", s ? TR(space_save) : TR(space_make), KIT_BUTTON_PRIMARY, !why && !N.wait)) {
                N.why[0] = 0;
                N.wait = s ? ui_space_set(N.space, N.ids, N.pick.n) : ui_space_new(named, N.ids, N.pick.n, 0, UI_SPACE_QUIET);
            }
        }
    }
}

static void rename_dialog(cui_ctx *ui) {
    kit_dialog(ui, TR(space_rename_title), &N.rename_open) {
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
    kit_dialog(ui, TR(space_tidy_title), &T.open, .size = KIT_DIALOG_PICK, .description = TR(space_tidy_desc)) {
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
                kit_text(ui, line, .small = true, .tone = T.g[g].on ? KIT_TONE_MUTED : KIT_TONE_MUTED, .fill = true, .anywhere = true);
                if (why) kit_text(ui, why, .small = true, .tone = KIT_TONE_ERROR, .fill = true);
            }
            cui_pop_id(ui);
        }
        int rest = tidy_names(-1, line, sizeof line);
        if (rest) {
            char head[96];
            TRF(head, sizeof head, space_tidy_rest, TN("n", rest));
            kit_separator(ui);
            kit_text(ui, head, .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            kit_text(ui, line, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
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
    if (n) *n = T.open ? T.ng : N.pick.n;
    return N.open ? 1 : N.rename_open ? 2 : T.open ? 3 : 0;
}
void ui_space_test_name(const char *name) { yb_snprintf(N.name, sizeof N.name, "%s", name); }
