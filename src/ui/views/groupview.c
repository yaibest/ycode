/* A project group on screen (plan 26 step 3, docs/design/group/group.md PG2, PG5, PG6): made and changed in one dialog; its
 * items in a project's menus; which member the search is on; the strip over the message box, the
 * members with uncommitted changes. */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "ui/views/projpick.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STRIP_ROOM 64.0f       /* what the strip keeps for "+N" */

static struct {
    bool open;
    int64_t group;             /* 0: a new one */
    char name[4 * YC_SPACE_NAME + 32];
    int64_t ids[YC_GROUP_MEMBERS];   /* its members, in the order ticked */
    ui_projpick_state pick;    /* over them */
    int wait;                  /* asked: its answer's number, 0 none */
    char why[400];
} G;

void ui_group_new_open(int64_t project) {
    memset(&G, 0, sizeof G);
    ui_projpick_init(&G.pick, G.ids, YC_GROUP_MEMBERS);
    const ui_project *p = model_project(project);
    if (p && !p->bot && !p->group) ui_projpick_tick(&G.pick, project, true);
    G.open = true;
}

void ui_group_edit_open(int64_t group) {
    const ui_project *g = model_project(group);
    if (!g || !g->group) return;
    memset(&G, 0, sizeof G);
    ui_projpick_init(&G.pick, G.ids, YC_GROUP_MEMBERS);
    G.pick.focus = true;
    G.group = group;
    yb_snprintf(G.name, sizeof G.name, "%s", g->name ? g->name : "");
    for (int i = 0; i < g->nmembers; i++) ui_projpick_tick(&G.pick, g->members[i].id, true);
    G.open = true;
}

bool ui_group_dialog_open(void) { return G.open; }

/* what each project is, a line (RK_INTROS); "" not known */
static void what_is(int64_t id, char *out, size_t cap) {
    out[0] = 0;
    const ui_res *r = ui_res_use((yc_rkey){ RK_INTROS, 0, 0, NULL }, YC_PRIO_VISIBLE);
    char want[32];
    int n = yb_snprintf(want, sizeof want, "%lld\t", (long long)id);
    for (const char *s = r->blob; s && *s;) {
        const char *nl = strchr(s, '\n');
        size_t len = nl ? (size_t)(nl - s) : strlen(s);
        if (len > (size_t)n && !memcmp(s, want, (size_t)n)) { yb_snprintf(out, cap, "%.*s", (int)yb_utf8_cut(s + n, len - (size_t)n, cap - 1), s + n); return; }
        s = nl ? nl + 1 : NULL;
    }
}

/* a member whose folder git does not know: what is changed in it cannot be taken back (TF1) */
static bool no_git(const ui_project *p) {
    const ui_res *r = p->root ? ui_res_use(ui_rkey(RK_GITSTATUS, p->root), YC_PRIO_PREFETCH) : NULL;
    return r && r->state == RS_ERROR && r->error && strstr(r->error, "core-not-git");
}

static const char *refusal(int result, const char *said, char *out, size_t cap) {
    switch (result) {
    case YC_GROUP_BAD_NAME: return TR(space_name_bad);
    case YC_GROUP_FULL: TRF(out, cap, group_full, TN("n", YC_GROUPS_MAX)); return out;
    case YC_GROUP_MANY: TRF(out, cap, group_many, TN("n", YC_GROUP_MEMBERS)); return out;
    case YC_GROUP_NONE: return TR(group_none);
    case YC_GROUP_GONE: return TR(group_gone);
    default: TRF(out, cap, group_failed, TS("why", said)); return out;
    }
}

static void answered(void) {
    int result = 0;
    int64_t id = 0;
    const char *said = "";
    if (!G.wait || !ui_group_answer(G.wait, &result, &id, &said)) return;
    G.wait = 0;
    if (result != YC_GROUP_OK) { char b[sizeof G.why]; yb_snprintf(G.why, sizeof G.why, "%s", refusal(result, said, b, sizeof b)); return; }
    if (!G.group && model_project(id)) {   /* the one made: gone to, ready to be told what to do */
        ui_open_project(id);
        if (ui_lay()->list_spaces) ui_thread_list_locate(id);
    }
    G.open = false;
}

static void send(const char *named) {
    if (G.wait) return;
    G.why[0] = 0;
    G.wait = ui_group_send(G.group ? YC_GROUP_SET : YC_GROUP_NEW, G.group, named, G.ids, G.pick.n, 0);
}

static void member_line(int64_t id, bool on, char *out, size_t cap) {
    const ui_project *p = model_project(id);
    if (p && on && no_git(p)) yb_snprintf(out, cap, "%s", TR(group_no_git));
    else what_is(id, out, cap);
}

void ui_group_dialog(cui_ctx *ui) {
    answered();
    const ui_project *g = G.group ? model_project(G.group) : NULL;
    if (G.open && G.group && !g) G.open = false;   /* (deleted meanwhile) */
    char named[YCS_NAME_CAP] = "";
    if (G.open) ui_projpick_escape(ui, &G.pick);
    kit_dialog(ui, G.group ? TR(group_edit_title) : TR(group_new_title), &G.open, .size = KIT_DIALOG_PICK, .fill = true, .description = TR(group_desc)) {
        const char *bad = NULL, *say = NULL;
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
            cui_column(ui, .width = CUI_FILL, .pad_x = KIT_DIALOG_PAD, .pad_top = 14, .gap = 6) {
                if (kit_input(ui, "group-name", G.name, sizeof G.name, .framed = true, .autofocus = !G.group, .placeholder = TR(group_name_hint)) & CUI_CHANGED) G.why[0] = 0;
                bad = ui_name_problem(G.name, named);
                say = G.why[0] ? G.why : bad && G.name[0] ? bad : NULL;
                if (say) kit_form_hint(ui, say, KIT_TONE_ERROR);
            }
            if (ui_projpick(ui, "group-projects", &G.pick, .gone_of = g, .line = member_line)) G.why[0] = 0;
        }
        kit_dialog_footer(ui) {
            ui_projpick_count(ui, &G.pick);
            if (kit_button(ui, "group-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) G.open = false;
            if (kit_button(ui, "group-ok", G.group ? TR(space_save) : TR(space_make), KIT_BUTTON_PRIMARY, !bad && G.pick.n && !G.wait)) send(named);
        }
    }
}

/* ---- a project's menu items: its list of work; what it is, or its members; a group made with it ---- */

int ui_group_project_menu(cui_ctx *ui, const ui_project *p) {
    if (p->bot) return UI_PICKED_NONE;
    int picked = UI_PICKED_NONE;
    if (ui_lead_menu_item(ui)) { ui_lead_open(p->id); picked = UI_PICKED_ITEM; }
    if (p->group) {
        if (kit_menu_item(ui, TR(group_members_menu), .icon = CUI_ICON_FOLDER)) { ui_group_edit_open(p->id); picked = UI_PICKED_DIALOG; }
        return picked;
    }
    if (kit_menu_item(ui, TR(intro_menu), .icon = CUI_ICON_INFO)) { ui_intro_open(p->id); picked = UI_PICKED_DIALOG; }
    if (kit_menu_item(ui, TR(group_new), .icon = CUI_ICON_PACKAGE)) { ui_group_new_open(p->id); picked = UI_PICKED_DIALOG; }
    return picked;
}

const char *ui_remove_text(const ui_project *p) { return p && p->group ? TR(group_delete) : TR(sidebar_remove_project); }

/* ---- which member the views are on ---- */

static int changed_in(const ui_project *p, int prio) { return p && p->root ? model_git_status(p->root, prio)->n : 0; }

void ui_group_where(cui_ctx *ui) {
    ui_project *g = ui_group_in_front();
    if (!g || !g->nmembers) return;
    const ui_project *at = ui_group_view_member(g);
    cui_box(ui, .width = CUI_FILL, .pad_x = 8, .pad_bottom = 6) kit_select_field(ui, "group-where", at ? at->name : TR(group_own_folder)) {
        for (int i = 0; i < g->nmembers; i++) {
            const ui_project *p = model_project(g->members[i].id);
            char n[24] = "";
            int k = changed_in(p, YC_PRIO_VISIBLE);
            if (k) yb_snprintf(n, sizeof n, "%d", k);
            cui_push_id_int(ui, (int)g->members[i].id);
            if (ui_project_item(ui, p, g->members[i].name, p && p == at, false, n)) g->view_member = p->id;
            cui_pop_id(ui);
        }
        kit_menu_separator(ui);
        if (kit_menu_item(ui, TR(group_own_folder), .icon = CUI_ICON_FOLDER, .checked = !at)) g->view_member = UI_GROUP_OWN;
    }
}

/* ---- the strip ---- */

static int strip_said, strip_more;   /* self test: members shown last frame, those in "+N" */
int ui_group_test_strip(int *more) { *more = strip_more; return strip_said; }

void ui_group_show_changes(cui_ctx *ui, ui_project *g, const ui_project *p) {
    g->view_member = p->id;
    ui_group_roots_unfold();
    if (ui_lay()->views_in_panel) ui_panel_show_view(VIEW_GIT);
    else { ui_set_view(ui, VIEW_GIT); M.sidebar_shown = true; }
    ui_load_root_changes(p->root);
}

void ui_group_strip(cui_ctx *ui, const ui_thread *t, float width) {
    strip_said = strip_more = 0;
    ui_project *g = t->parent || t->worktree ? NULL : model_project(t->project);
    if (!g || !g->group || t->is_draft) return;   /* (a blank page lists the members itself: ui_group_idle) */
    const ui_project *ps[YC_GROUP_MEMBERS];
    int ns[YC_GROUP_MEMBERS], n = 0;
    for (int i = 0; i < g->nmembers; i++) {
        const ui_project *p = model_project(g->members[i].id);
        int k = changed_in(p, YC_PRIO_BACKGROUND);
        if (k) { ps[n] = p; ns[n++] = k; }
    }
    if (!n) return;
    const char *head = TR(group_changed);
    float room = width - cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, head, -1).width - 8;
    room -= cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, TR(group_commit), -1).width + 26;
    cui_row(ui, .width = CUI_FILL, .gap = 6, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, head, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        int i = 0;
        for (; i < n; i++) {
            char label[80], name[56], tip[300];
            kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, ps[i]->name ? ps[i]->name : "", 150, false, name, sizeof name);
            yb_snprintf(label, sizeof label, "%s %d", name, ns[i]);
            float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, label, -1).width + 26;
            if (w > room - (i + 1 < n ? STRIP_ROOM : 0)) break;
            room -= w;
            TRF(tip, sizeof tip, group_changed_tip, TN("n", ns[i]), TS("name", ps[i]->name));
            cui_push_id_int(ui, (int)ps[i]->id);
            if (kit_chip(ui, "group-changed", .label = label, .tip = tip)) ui_group_show_changes(ui, g, ps[i]);
            cui_pop_id(ui);
        }
        strip_said = i;
        strip_more = n - i;
        char more[24];
        yb_snprintf(more, sizeof more, "+%d", n - i);
        if (i < n) kit_dropdown(ui, "group-changed-more", .label = more, .placement = CUI_PLACE_TOP_START, .width = 260)
            for (; i < n; i++) {
                char k[24];
                yb_snprintf(k, sizeof k, "%d", ns[i]);
                cui_push_id_int(ui, (int)ps[i]->id);
                if (kit_menu_item(ui, ps[i]->name ? ps[i]->name : "", .shortcut = k)) ui_group_show_changes(ui, g, ps[i]);
                cui_pop_id(ui);
            }
        if (kit_chip(ui, "group-commit", .label = TR(group_commit), .tip = TR(group_commit_tip))) ui_group_commit_open(g->id, t->id);
    }
}

/* self test */
void ui_group_test_name(const char *s) { yb_snprintf(G.name, sizeof G.name, "%s", s); }
void ui_group_test_filter(const char *s) { yb_snprintf(G.pick.query, sizeof G.pick.query, "%s", s); }
void ui_group_test_tick(int64_t id, bool on) { ui_projpick_tick(&G.pick, id, on); }
void ui_group_test_ok(void) { char named[YCS_NAME_CAP]; if (!ui_name_problem(G.name, named) && G.pick.n) send(named); }
void ui_group_test_close(void) { G.open = false; }
int ui_group_test_dialog(const char **why) { if (why) *why = G.why; return G.open ? G.pick.n : -1; }
void ui_group_test_show(cui_ctx *ui, int64_t group, int64_t member) { ui_project *g = model_project(group); const ui_project *p = model_project(member); if (g && p) ui_group_show_changes(ui, g, p); }
