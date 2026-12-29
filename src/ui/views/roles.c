/* Roles in the window (batch 21, docs/design/bot/assistant.md BT10; docs/design/roles/roles.md): RK_ROLES decoded again only when
 * its version changes (ui_roles: the roles, then the bots, whose record is the same: "bot:<n>"), their avatars, the settings'
 * Roles page (each a row: its agent, edit, delete; three to begin with while there are none), the role's card (name, when to
 * call it, how it goes about it, what it runs on, its permission, whether the agents may call it, more), and each agent's own
 * words as an implicit role (good at, may be called; "copy as a role"). Changes go as CMD_ROLE; the core owns roles.json. A
 * bot's settings are botsettings.c's. */
#include "ui/ui_internal.h"
#include "ui/views/roleform.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define ROLES_SHOWN 64     /* YC_ROLES_MAX; and as many bots (YC_BOTS_MAX) */
#define AGENT_CHOICES 64

static struct {
    uint64_t ver;
    ui_role roles[ROLES_SHOWN * 2];
    int n, nroles;                          /* the roles first */
    char agent_skill[AGENT_CHOICES][200];   /* the agents' own words, as the core has them */
    bool agent_callable[AGENT_CHOICES];
    char agent_model[AGENT_CHOICES][200], agent_effort[AGENT_CHOICES][64];   /* its starting ones when sent work, "" its own default */
    char agent_id[AGENT_CHOICES][128];
    int nagents;
} RL;

static void take(yyjson_val *arr, bool bot) {
    yyjson_val *o;
    size_t i, n;
    int most = RL.n + ROLES_SHOWN;
    if (yyjson_is_arr(arr)) yyjson_arr_foreach(arr, i, n, o) {
        if (RL.n == most) break;
        ui_role *x = &RL.roles[RL.n++];
        memset(x, 0, sizeof *x);
        const char *s;
        yb_snprintf(x->id, sizeof x->id, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "id"))) ? s : "");
        yb_snprintf(x->name, sizeof x->name, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "name"))) ? s : "");
        yb_snprintf(x->agent, sizeof x->agent, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "agent"))) ? s : "");
        yb_snprintf(x->icon, sizeof x->icon, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "icon"))) ? s : "");
        x->color = (int)yyjson_get_int(yyjson_obj_get(o, "color"));
        if (x->color < 0 || x->color > KIT_BADGE_COLORS) x->color = 0;
        x->bot = bot;
    }
}

static void decode(const ui_res *r) {
    if (!r->blob || r->ver == RL.ver) return;
    RL.ver = r->ver;
    RL.n = RL.nagents = 0;
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    yyjson_val *root = yyjson_doc_get_root(d);
    take(yyjson_obj_get(root, "roles"), false);
    RL.nroles = RL.n;
    take(yyjson_obj_get(root, "bots"), true);
    size_t i, n;
    yyjson_val *ag = yyjson_obj_get(root, "agents"), *k, *v;
    if (yyjson_is_obj(ag)) yyjson_obj_foreach(ag, i, n, k, v) {
        if (RL.nagents == AGENT_CHOICES) break;
        yb_snprintf(RL.agent_id[RL.nagents], sizeof RL.agent_id[0], "%s", yyjson_get_str(k));
        const char *sk = yyjson_get_str(yyjson_obj_get(v, "skill"));
        yb_snprintf(RL.agent_skill[RL.nagents], sizeof RL.agent_skill[0], "%s", sk ? sk : "");
        RL.agent_callable[RL.nagents] = !yyjson_is_false(yyjson_obj_get(v, "callable"));
        const char *md = yyjson_get_str(yyjson_obj_get(v, "model")), *ef = yyjson_get_str(yyjson_obj_get(v, "effort"));
        yb_snprintf(RL.agent_model[RL.nagents], sizeof RL.agent_model[0], "%s", md ? md : "");
        yb_snprintf(RL.agent_effort[RL.nagents], sizeof RL.agent_effort[0], "%s", ef ? ef : "");
        RL.nagents++;
    }
    yyjson_doc_free(d);
}

int ui_roles(const ui_role **out) {   /* the roles, not the bots */
    decode(ui_res_use((yc_rkey){ RK_ROLES, 0, 0, NULL }, YC_PRIO_VISIBLE));
    *out = RL.roles;
    return RL.nroles;
}

int ui_who(const ui_role **out) {   /* the roles, then (bots on) the bots: everyone an "@" may name but the agents */
    int n = ui_roles(out);
    return ui_bots_on() ? RL.n : n;
}

const ui_role *ui_role_find(const char *id) {
    if (!id) return NULL;
    if (!strncmp(id, "role:", 5)) id += 5;
    const ui_role *r;
    ui_roles(&r);
    for (int i = 0; i < RL.n; i++) if (!strcmp(r[i].id, id)) return &r[i];   /* (a bot's too, bots off or on: its threads show it) */
    return NULL;
}

static int avatar_color(const char *id, int color) {   /* 0..KIT_BADGE_COLORS-1 */
    if (color > 0) return (color - 1) % KIT_BADGE_COLORS;
    unsigned h = 2166136261u;
    for (const char *c = id; c && *c; c++) h = (h ^ (unsigned char)*c) * 16777619u;
    return (int)(h % KIT_BADGE_COLORS);
}

static int avatars_drawn;   /* self test */
int ui_role_test_avatars(bool reset) { int n = avatars_drawn; if (reset) avatars_drawn = 0; return n; }

void ui_role_kit_avatar(const ui_role *r, kit_avatar *out) {   /* its avatar as kit draws it (chips, menus, rows) */
    memset(out, 0, sizeof *out);
    out->on = true;
    out->color = avatar_color(r->id, r->color);
    const char *brand = r->icon[0] ? model_agent_brand(r->icon) : NULL;
    if (brand) yb_snprintf(out->brand, sizeof out->brand, "%s", brand);
    const unsigned char *p = (const unsigned char *)r->name;   /* its name's first character (a whole UTF-8 sequence), a Latin letter in capitals */
    if (*p) {
        int len = *p < 0x80 ? 1 : *p < 0xE0 ? 2 : *p < 0xF0 ? 3 : 4, k = 0;
        for (; k < len && p[k] && k < (int)sizeof out->glyph - 1; k++) out->glyph[k] = (char)p[k];
        out->glyph[k] = 0;
        if (out->glyph[0] >= 'a' && out->glyph[0] <= 'z') out->glyph[0] = (char)(out->glyph[0] - 32);
    }
}

void ui_role_avatar(cui_ctx *ui, const ui_role *r, float cx, float cy, float d) {
    avatars_drawn++;
    kit_avatar a;
    ui_role_kit_avatar(r, &a);
    kit_paint_avatar(ui, &a, cx, cy, d);
}

/* ---- the role's card ---- */
static struct {
    bool open, focus, editing, more, test_bottom;   /* test_bottom: self test, its body scrolled to the end */
    rf_form f;
} DL;

static void dialog_open(const char *id) {
    rf_clear(&DL.f);
    DL.open = DL.focus = true;
    DL.editing = DL.more = DL.test_bottom = false;
    if (id) DL.editing = rf_load(&DL.f, id);
}

void ui_role_dialog(cui_ctx *ui) {
    if (!DL.open) return;
    rf_form *f = &DL.f;
    kit_dialog(ui, yc_tr(DL.editing ? TR_role_edit_title : TR_role_new_title), &DL.open, .width = 560, .description = TR(role_new_desc)) {
        rf_label(ui, TR_role_name);
        int ev = rf_name(ui, f, DL.focus, TR(role_name_hint));
        DL.focus = false;
        rf_label(ui, TR_role_skill);
        kit_input(ui, "role-skill", f->skill, sizeof f->skill, .framed = true, .placeholder = TR(role_skill_hint));
        rf_label(ui, TR_role_background);
        kit_textarea(ui, "role-bg", f->bg, sizeof f->bg, .framed = true, .height = 140, .placeholder = TR(role_background_hint));
        rf_label(ui, TR_role_runs_on);
        rf_runs_on(ui, f, true, false);
        kit_text(ui, TR(role_runs_on_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        rf_label(ui, TR_role_mode);
        rf_mode(ui, "role-mode", f->agent, f->mode, sizeof f->mode, TR(role_mode_same), false);
        kit_text(ui, TR(role_mode_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            if (kit_switch(ui, "role-callable", f->callable)) f->callable = !f->callable;
            kit_text(ui, TR(role_callable), .fill = true);
        }
        if (rf_more(ui, "role-more", &DL.more)) {
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                if (kit_switch(ui, "role-wt", f->worktree)) f->worktree = !f->worktree;
                kit_text(ui, TR(role_worktree), .fill = true);
            }
            rf_lists(ui, f, model_current_root());
            rf_more_end(ui);
        }
        if (DL.test_bottom) { cui_scroll_jump(ui, "kit-dialog-body", 1e7f); DL.test_bottom = false; }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) DL.open = false;
            bool can = rf_name_ok(f->name);
            if ((kit_button(ui, "Save", TR(role_save), KIT_BUTTON_PRIMARY, can) || (ev & CUI_SUBMITTED)) && can) { rf_send(f); DL.open = false; }
        }
    }
}

static void delete_role(const char *id) {
    yc_msg *m = yc_msg_new(CMD_ROLE);
    m->i1 = YC_ROLE_DELETE;
    m->s1 = yb_strdup(id);
    yc_core_send(m);
}

/* three to begin with, while there are none: picked, the card filled in with it, saved when the person says so */
static const struct { int name, skill, bg; const char *mode; bool worktree; int note; } STARTERS[] = {
    { TR_role_t_review, TR_role_t_review_skill, TR_role_t_review_bg, "read-only", false, TR_role_t_read_note },
    { TR_role_t_build, TR_role_t_build_skill, TR_role_t_build_bg, "", true, TR_role_t_build_note },
    { TR_role_t_look, TR_role_t_look_skill, TR_role_t_look_bg, "read-only", false, TR_role_t_read_note },
};

static void starter_open(int i) {
    dialog_open(NULL);
    rf_form *f = &DL.f;
    yb_snprintf(f->name, sizeof f->name, "%s", yc_tr(STARTERS[i].name));
    yb_snprintf(f->skill, sizeof f->skill, "%s", yc_tr(STARTERS[i].skill));
    yb_snprintf(f->bg, sizeof f->bg, "%s", yc_tr(STARTERS[i].bg));
    yb_snprintf(f->mode, sizeof f->mode, "%s", STARTERS[i].mode);
    f->worktree = STARTERS[i].worktree;
    f->color = i + 1;
}

static void starters(cui_ctx *ui) {
    for (int i = 0; i < (int)(sizeof STARTERS / sizeof STARTERS[0]); i++) {
        cui_push_id_int(ui, 2000 + i);
        ui_role look = { .color = i + 1 };
        yb_snprintf(look.name, sizeof look.name, "%s", yc_tr(STARTERS[i].name));
        kit_avatar av;
        ui_role_kit_avatar(&look, &av);
        char desc[400];
        yb_snprintf(desc, sizeof desc, "%s %s", yc_tr(STARTERS[i].skill), yc_tr(STARTERS[i].note));
        kit_setting_begin_ex(ui, "starter", yc_tr(STARTERS[i].name), &(kit_setting_opts){ .description = desc, .avatar = &av });
        if (kit_link(ui, "use", TR(role_t_use))) starter_open(i);
        kit_setting_end(ui);
        cui_pop_id(ui);
    }
}

/* ---- the settings' Roles page ---- */
static char agent_words[AGENT_CHOICES][200];   /* the agents' "good at" being typed, by M.agents' order */
static uint64_t agent_words_ver;

static bool agent_skill_field(cui_ctx *ui, int i);
static void agent_words_send(const char *agent, const char *skill, bool callable, const char *model, const char *effort);

void ui_roles_page(cui_ctx *ui) {
    const ui_role *roles;
    int n = ui_roles(&roles);
    kit_section_begin(ui, TR(role_page_roles));
    if (!RL.ver && ui_res_wait(ui, ui_res_use((yc_rkey){ RK_ROLES, 0, 0, NULL }, YC_PRIO_VISIBLE), "roles-wait", 3, 44, KIT_SETTING_INSET)) {}
    else if (!n) { kit_section_note(ui, TR(role_none)); starters(ui); }
    for (int i = 0; i < n; i++) {
        const ui_role *r = &roles[i];
        const ui_agent *a = r->agent[0] ? model_agent(r->agent) : NULL;
        cui_push_id_int(ui, i);
        char desc[300];   /* its agent, and why it cannot run now (not installed, switched off, a variable it needs) */
        if (!r->agent[0]) yb_snprintf(desc, sizeof desc, "%s", TR(role_agent_same));
        else if (!a) yb_snprintf(desc, sizeof desc, "%s", TR(role_agent_missing));
        else if (a->disabled) yb_snprintf(desc, sizeof desc, "%s \xc2\xb7 %s", a->name ? a->name : a->id, TR(role_agent_off));
        else if (!a->installed) yb_snprintf(desc, sizeof desc, "%s \xc2\xb7 %s", a->name ? a->name : a->id, TR(role_agent_not_installed));
        else if (!a->available && a->missing) TRF(desc, sizeof desc, role_agent_needs, TS("agent", a->name ? a->name : a->id), TS("var", a->missing));
        else yb_snprintf(desc, sizeof desc, "%s", a->name ? a->name : a->id);
        kit_avatar av;   /* J6: each row its avatar */
        ui_role_kit_avatar(r, &av);
        kit_setting_begin_ex(ui, "role", r->name, &(kit_setting_opts){ .description = desc, .avatar = &av });
        cui_row(ui, .gap = 12, .align = CUI_ALIGN_CENTER) {
            if (kit_link(ui, "edit", TR(role_edit))) dialog_open(r->id);
            if (kit_link(ui, "delete", TR(role_delete))) cui_popover_open(ui, "delete-ask");
            if (kit_confirm(ui, "delete-ask", .title = TRS(role_remove_title, TS("name", r->name)), .description = TR(role_remove_desc), .action = TR(role_delete))) delete_role(r->id);
        }
        kit_setting_end(ui);
        cui_pop_id(ui);
    }
    kit_section_end(ui);
    cui_gap(ui, 8);
    if (n < ROLES_SHOWN && kit_button(ui, "role-add", TR(role_add), KIT_BUTTON_NEUTRAL, true)) dialog_open(NULL);
    cui_gap(ui, 16);
    /* each agent an implicit role: what it is good at, for the roster; whether it may be called */
    kit_section_begin(ui, TR(role_page_agents));
    kit_section_note(ui, TR(role_agent_desc));
    if (agent_words_ver != RL.ver) {   /* the core's words, again when they change */
        agent_words_ver = RL.ver;
        for (int i = 0; i < M.nagents && i < AGENT_CHOICES; i++) {
            agent_words[i][0] = 0;
            for (int k = 0; k < RL.nagents; k++) if (!strcmp(RL.agent_id[k], M.agents[i].id)) yb_snprintf(agent_words[i], sizeof agent_words[i], "%s", RL.agent_skill[k]);
        }
    }
    for (int i = 0; i < M.nagents && i < AGENT_CHOICES; i++) {
        const ui_agent *a = &M.agents[i];
        if (a->disabled) continue;
        bool callable = true;
        int rl = -1;
        for (int k = 0; k < RL.nagents; k++) if (!strcmp(RL.agent_id[k], a->id)) { callable = RL.agent_callable[k]; rl = k; }
        cui_push_id_int(ui, 1000 + i);
        /* the model and effort it starts with when sent work (one menu: its models, then its efforts); its roster line */
        char model[200], effort[64];
        yb_snprintf(model, sizeof model, "%s", rl >= 0 ? RL.agent_model[rl] : "");
        yb_snprintf(effort, sizeof effort, "%s", rl >= 0 ? RL.agent_effort[rl] : "");
        bool changed = false, flip = false;
        kit_setting_begin_ex(ui, "agent", a->name ? a->name : a->id, &(kit_setting_opts){ .description = a->detail });
        cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
            if (kit_link(ui, "copy", TR(role_copy_agent))) {
                dialog_open(NULL);
                yb_snprintf(DL.f.agent, sizeof DL.f.agent, "%s", a->id);
                yb_snprintf(DL.f.skill, sizeof DL.f.skill, "%s", agent_words[i]);
            }
            flip = kit_switch(ui, "callable", callable);
        }
        kit_setting_end(ui);
        /* the two fields on a line of their own under its name, each half of it (beside the name they crowd it out in a
         * narrow window) */
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_left = KIT_SETTING_INSET, .pad_right = KIT_SETTING_INSET, .pad_bottom = 10) {
            cui_box(ui, .width = CUI_FILL) { changed |= ui_agent_start_pick(ui, a->id, model, sizeof model, effort, sizeof effort); }
            cui_box(ui, .width = CUI_FILL) { changed |= agent_skill_field(ui, i); }
        }
        if (changed || flip) agent_words_send(a->id, agent_words[i], flip ? !callable : callable, model, effort);
        cui_pop_id(ui);
    }
    kit_section_end(ui);
}

static bool agent_skill_field(cui_ctx *ui, int i) {   /* what it is good at (the roster's line): sent when left or entered */
    int ev = kit_input(ui, "skill", agent_words[i], sizeof agent_words[i], .framed = true, .placeholder = TR(role_words_hint));
    return (ev & (CUI_SUBMITTED | CUI_BLURRED)) != 0;
}

/* an agent's own words (YC_ROLE_AGENT): what it is good at, whether it may be called, the model and effort it starts with */
static void agent_words_send(const char *agent, const char *skill, bool callable, const char *model, const char *effort) {
    yc_msg *m = yc_msg_new(CMD_ROLE);
    m->i1 = YC_ROLE_AGENT;
    m->s1 = yb_strdup(agent);
    m->s2 = yb_strdup(skill);
    m->s3 = yb_strdup(model);
    m->s4 = yb_strdup(effort);
    m->i2 = callable;
    yc_core_send(m);
}

/* self test */
void ui_role_test_save(const char *name, const char *agent, const char *background) {
    static rf_form f;
    rf_clear(&f);
    yb_snprintf(f.name, sizeof f.name, "%s", name);
    yb_snprintf(f.agent, sizeof f.agent, "%s", agent);
    yb_snprintf(f.bg, sizeof f.bg, "%s", background);
    yb_snprintf(f.mode, sizeof f.mode, "ask");   /* (its ceiling: the mock's "auto" is above it) */
    f.color = 3;   /* (its avatar's color, read back) */
    rf_send(&f);
}
void ui_role_test_open(const char *id) { dialog_open(id); }
void ui_role_test_more(void) { DL.more = true; }
void ui_role_test_bottom(void) { DL.test_bottom = true; }
void ui_role_test_resave(const char *id, const char *name) {   /* as if renamed in its card */
    static rf_form f;
    if (!rf_load(&f, id)) return;
    yb_snprintf(f.name, sizeof f.name, "%s", name);
    rf_send(&f);
}
bool ui_role_test_starter(int i, bool save) {   /* self test: the card as filled in by that starter (save: sent); false none */
    if (i < 0 || i >= (int)(sizeof STARTERS / sizeof STARTERS[0])) return false;
    if (save) { rf_send(&DL.f); DL.open = false; return true; }
    starter_open(i);
    return true;
}
void ui_role_test_close(void) { DL.open = false; }
int ui_role_test_choices(void) { return rf_test_choices(); }
