/* Roles in the window (batch 8 step 1, docs/design/roles/roles.md J4, J6): RK_ROLES decoded again only when its
 * version changes (ui_roles), the settings' Roles page (each role a row: on or off, its agent, edit, delete; "Add a
 * role…"), the role's dialog (name, agent, model, effort, speed, the most it may be allowed, background, good at,
 * worktree, may be called, may call others), and each agent's own words as an implicit role (good at, may be called).
 * Changes go as CMD_ROLE; the core owns the roles and roles.json. */
#include "ui/ui_internal.h"
#include "ui/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define ROLES_SHOWN 64     /* YC_ROLES_MAX */
#define AGENT_CHOICES 64
#define BG_CAP (16u << 10) /* YC_ROLE_BG_MAX */

static struct {
    uint64_t ver;
    ui_role roles[ROLES_SHOWN];
    int n;
    char agent_skill[AGENT_CHOICES][200];   /* the agents' own words, as the core has them */
    bool agent_callable[AGENT_CHOICES];
    char agent_id[AGENT_CHOICES][128];
    int nagents;
} RL;

static void decode(const ui_res *r) {
    if (!r->blob || r->ver == RL.ver) return;
    RL.ver = r->ver;
    RL.n = RL.nagents = 0;
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    yyjson_val *root = yyjson_doc_get_root(d), *o;
    size_t i, n;
    yyjson_arr_foreach(yyjson_obj_get(root, "roles"), i, n, o) {
        if (RL.n == ROLES_SHOWN) break;
        ui_role *x = &RL.roles[RL.n++];
        memset(x, 0, sizeof *x);
        snprintf(x->id, sizeof x->id, "%s", yyjson_get_str(yyjson_obj_get(o, "id")) ? yyjson_get_str(yyjson_obj_get(o, "id")) : "");
        snprintf(x->name, sizeof x->name, "%s", yyjson_get_str(yyjson_obj_get(o, "name")) ? yyjson_get_str(yyjson_obj_get(o, "name")) : "");
        snprintf(x->agent, sizeof x->agent, "%s", yyjson_get_str(yyjson_obj_get(o, "agent")) ? yyjson_get_str(yyjson_obj_get(o, "agent")) : "");
        snprintf(x->icon, sizeof x->icon, "%s", yyjson_get_str(yyjson_obj_get(o, "icon")) ? yyjson_get_str(yyjson_obj_get(o, "icon")) : "");
        x->color = (int)yyjson_get_int(yyjson_obj_get(o, "color"));
        if (x->color < 0 || x->color > YC_BADGE_COLORS) x->color = 0;
        x->enabled = !yyjson_is_false(yyjson_obj_get(o, "enabled"));
    }
    yyjson_val *ag = yyjson_obj_get(root, "agents"), *k, *v;
    yyjson_obj_foreach(ag, i, n, k, v) {
        if (RL.nagents == AGENT_CHOICES) break;
        snprintf(RL.agent_id[RL.nagents], sizeof RL.agent_id[0], "%s", yyjson_get_str(k));
        const char *sk = yyjson_get_str(yyjson_obj_get(v, "skill"));
        snprintf(RL.agent_skill[RL.nagents], sizeof RL.agent_skill[0], "%s", sk ? sk : "");
        RL.agent_callable[RL.nagents] = !yyjson_is_false(yyjson_obj_get(v, "callable"));
        RL.nagents++;
    }
    yyjson_doc_free(d);
}

int ui_roles(const ui_role **out) {
    decode(ui_res_use((yc_rkey){ RK_ROLES, 0, 0, NULL }, YC_PRIO_VISIBLE));
    *out = RL.roles;
    return RL.n;
}

const ui_role *ui_role_find(const char *id) {
    if (!id) return NULL;
    if (!strncmp(id, "role:", 5)) id += 5;
    const ui_role *r;
    int n = ui_roles(&r);
    for (int i = 0; i < n; i++) if (!strcmp(r[i].id, id)) return &r[i];
    return NULL;
}

static int avatar_color(const char *id, int color) {   /* 0..YC_BADGE_COLORS-1 */
    if (color > 0) return (color - 1) % YC_BADGE_COLORS;
    unsigned h = 2166136261u;
    for (const char *c = id; c && *c; c++) h = (h ^ (unsigned char)*c) * 16777619u;
    return (int)(h % YC_BADGE_COLORS);
}

static int avatars_drawn;   /* self test */
int ui_role_test_avatars(bool reset) { int n = avatars_drawn; if (reset) avatars_drawn = 0; return n; }

void ui_role_kit_avatar(const ui_role *r, kit_avatar *out) {   /* its avatar as kit draws it (chips, menus, rows) */
    memset(out, 0, sizeof *out);
    out->on = true;
    out->color = avatar_color(r->id, r->color);
    const char *brand = r->icon[0] ? model_agent_brand(r->icon) : NULL;
    if (brand) snprintf(out->brand, sizeof out->brand, "%s", brand);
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

static void paint_avatar_preview(cui_ctx *ui, cui_rect r, void *user) { ui_role_avatar(ui, user, r.x + r.w / 2, r.y + r.h / 2, r.w - 2); }

/* ---- the dialog ---- */
static struct {
    bool open, focus, editing;
    char id[33], name[65], model[200], effort[64], speed[64], mode[64], skill[600];
    char bg[BG_CAP];
    int agent, color;
    bool enabled, worktree, callable, dispatch, mark;   /* mark: its agent's mark as its avatar */
    uint64_t asked;   /* the role's full text asked for (editing): RK_ROLES's version it came from */
} DL;

static void dialog_open(const char *id) {
    memset(&DL, 0, sizeof DL);
    DL.open = DL.focus = true;
    DL.enabled = DL.worktree = DL.callable = true;
    if (!id) return;
    DL.editing = true;   /* the fields from the role as the core has it */
    const ui_res *r = ui_res_use((yc_rkey){ RK_ROLES, 0, 0, NULL }, YC_PRIO_VISIBLE);
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *o;
    size_t i, n;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "roles"), i, n, o) {
        const char *rid = yyjson_get_str(yyjson_obj_get(o, "id"));
        if (!rid || strcmp(rid, id)) continue;
#define F(field, key) snprintf(DL.field, sizeof DL.field, "%s", yyjson_get_str(yyjson_obj_get(o, key)) ? yyjson_get_str(yyjson_obj_get(o, key)) : "")
        F(id, "id"); F(name, "name"); F(model, "model"); F(effort, "effort"); F(speed, "speed"); F(mode, "mode"); F(skill, "skill"); F(bg, "background");
#undef F
        const char *ag = yyjson_get_str(yyjson_obj_get(o, "agent"));
        for (int k = 0, shown = 0; ag && k < M.nagents; k++) { if (M.agents[k].disabled) continue; if (!strcmp(M.agents[k].id, ag)) DL.agent = shown; shown++; }
        DL.enabled = !yyjson_is_false(yyjson_obj_get(o, "enabled"));
        DL.worktree = !yyjson_is_false(yyjson_obj_get(o, "worktree"));
        DL.callable = !yyjson_is_false(yyjson_obj_get(o, "callable"));
        DL.dispatch = yyjson_is_true(yyjson_obj_get(o, "dispatch"));
        DL.color = (int)yyjson_get_int(yyjson_obj_get(o, "color"));
        if (DL.color < 0 || DL.color > YC_BADGE_COLORS) DL.color = 0;
        DL.mark = yyjson_get_str(yyjson_obj_get(o, "icon")) != NULL;
    }
    yyjson_doc_free(d);
}

static void make_id(const char *name, char *out, size_t cap) {   /* "Code reviewer" -> "code-reviewer-<n>" */
    size_t k = 0;
    for (const char *p = name; *p && k + 1 < cap && k < 24; p++) {
        char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[k++] = c;
        else if (c >= 'A' && c <= 'Z') out[k++] = (char)(c | 32);
        else if (k && out[k - 1] != '-') out[k++] = '-';
    }
    while (k && out[k - 1] == '-') k--;
    snprintf(out + k, cap - k, "%s%x", k ? "-" : "role-", (unsigned)((unsigned long long)(yc_now() * 1000.0) & 0xffffu));
}

static void dialog_save(const char *agent_id) {
    if (!DL.id[0]) make_id(DL.name, DL.id, sizeof DL.id);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "id", DL.id);
    yyjson_mut_obj_add_str(d, o, "name", DL.name);
    yyjson_mut_obj_add_bool(d, o, "enabled", DL.enabled);
    if (agent_id) yyjson_mut_obj_add_str(d, o, "agent", agent_id);
    struct { const char *k, *v; } s[] = { { "model", DL.model }, { "effort", DL.effort }, { "speed", DL.speed }, { "mode", DL.mode }, { "background", DL.bg }, { "skill", DL.skill } };
    for (size_t i = 0; i < sizeof s / sizeof s[0]; i++) if (s[i].v[0]) yyjson_mut_obj_add_str(d, o, s[i].k, s[i].v);
    yyjson_mut_obj_add_bool(d, o, "worktree", DL.worktree);
    yyjson_mut_obj_add_bool(d, o, "callable", DL.callable);
    yyjson_mut_obj_add_bool(d, o, "dispatch", DL.dispatch);
    if (DL.color > 0) yyjson_mut_obj_add_int(d, o, "color", DL.color);
    if (DL.mark && agent_id) yyjson_mut_obj_add_str(d, o, "icon", agent_id);
    size_t n = 0;
    char *json = yyjson_mut_write(d, 0, &n);
    yyjson_mut_doc_free(d);
    yc_msg *m = yc_msg_new(CMD_ROLE);
    m->i1 = YC_ROLE_SET;
    m->blob = json;
    m->nblob = n;
    yc_core_send(m);
}

static void field_label(cui_ctx *ui, int tr) { kit_text(ui, yc_tr(tr), .small = true, .tone = KIT_TONE_MUTED); }

/* J1: the model, the effort and the mode chosen from what a session of its agent reported last (RK_AGENTOPTS), a
 * typed field while it has reported none. Decoded again when the agent or the resource's version changes. */
#define OPT_CHOICES 64   /* each field's choices kept; past it the rest are left out (the field is still typed into then) */
enum { OPT_MODEL, OPT_EFFORT, OPT_MODE, OPT_KINDS };
static struct {
    char agent[129];
    uint64_t ver;
    int n[OPT_KINDS];
    bool more[OPT_KINDS];
    char value[OPT_KINDS][OPT_CHOICES][96], name[OPT_KINDS][OPT_CHOICES][96];
} OP;

static void opt_add(int k, yyjson_val *x) {
    const char *v = yyjson_get_str(yyjson_obj_get(x, "value")), *nm = yyjson_get_str(yyjson_obj_get(x, "name"));
    if (!v) return;
    if (OP.n[k] == OPT_CHOICES) { OP.more[k] = true; return; }
    snprintf(OP.value[k][OP.n[k]], sizeof OP.value[0][0], "%s", v);
    snprintf(OP.name[k][OP.n[k]], sizeof OP.name[0][0], "%s", nm ? nm : v);
    OP.n[k]++;
}

static void opts_for(const char *agent) {
    const ui_res *r = agent && *agent ? ui_res_use((yc_rkey){ RK_AGENTOPTS, 0, 0, agent }, YC_PRIO_VISIBLE) : NULL;
    uint64_t ver = r && r->state == RS_READY ? r->ver : 0;
    if (!strcmp(OP.agent, agent ? agent : "") && OP.ver == ver) return;
    memset(&OP, 0, sizeof OP);
    snprintf(OP.agent, sizeof OP.agent, "%s", agent ? agent : "");
    OP.ver = ver;
    yyjson_doc *d = ver && r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    size_t i, n, j, m, q, qn;
    yyjson_val *o, *x, *y;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *cat = yyjson_get_str(yyjson_obj_get(o, "category"));
        int k = !cat ? -1 : !strcmp(cat, "model") ? OPT_MODEL : !strcmp(cat, "thought_level") ? OPT_EFFORT : !strcmp(cat, "mode") ? OPT_MODE : -1;
        if (k < 0 || OP.n[k]) continue;
        yyjson_arr_foreach(yyjson_obj_get(o, "options"), j, m, x) {   /* flat, or grouped as [{name, options: [...]}] */
            yyjson_val *sub = yyjson_obj_get(x, "options");
            if (yyjson_is_arr(sub)) yyjson_arr_foreach(sub, q, qn, y) opt_add(k, y);
            else opt_add(k, x);
        }
    }
    yyjson_doc_free(d);
}

/* a field: a menu of the agent's choices and its default, or typed */
static void opt_field(cui_ctx *ui, const char *id, int label, int k, char *buf, size_t cap, const char *hint) {
    field_label(ui, label);
    if (!OP.n[k] || OP.more[k]) { kit_input(ui, id, buf, cap, .framed = true, .placeholder = hint); return; }
    const char *shown = TR(role_default_hint);
    for (int i = 0; i < OP.n[k] && buf[0]; i++) if (!strcmp(OP.value[k][i], buf)) shown = OP.name[k][i];
    if (buf[0] && shown == TR(role_default_hint)) shown = buf;   /* one it has not reported (now, or ever): as written */
    kit_select_field(ui, id, shown) {
        if (kit_menu_item(ui, TR(role_default_hint), .checked = !buf[0])) buf[0] = 0;
        for (int i = 0; i < OP.n[k]; i++) {
            cui_push_id_int(ui, i);
            if (kit_menu_item(ui, OP.name[k][i], .checked = !strcmp(OP.value[k][i], buf))) snprintf(buf, cap, "%s", OP.value[k][i]);
            cui_pop_id(ui);
        }
    }
}

void ui_role_dialog(cui_ctx *ui) {
    if (!DL.open) return;
    const char *labels[AGENT_CHOICES], *ids[AGENT_CHOICES];
    int n = 0;
    for (int i = 0; i < M.nagents && n < AGENT_CHOICES; i++) {
        const ui_agent *a = &M.agents[i];
        if (a->disabled) continue;
        labels[n] = a->name ? a->name : a->id;
        ids[n++] = a->id;
    }
    if (DL.agent >= n) DL.agent = 0;
    kit_dialog(ui, DL.editing ? TR(role_edit_title) : TR(role_new_title), &DL.open, .width = 560, .description = TR(role_new_desc)) {
        field_label(ui, TR_role_name);
        int f = kit_input(ui, "role-name", DL.name, sizeof DL.name, .framed = true, .autofocus = DL.focus, .placeholder = TR(role_name_hint));
        DL.focus = false;
        field_label(ui, TR_role_avatar);   /* (J1: its mark or first character, on a badge color) */
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
            ui_role preview = { .color = DL.color };
            snprintf(preview.id, sizeof preview.id, "%s", DL.id[0] ? DL.id : DL.name);
            snprintf(preview.name, sizeof preview.name, "%s", DL.name);
            if (DL.mark && n) snprintf(preview.icon, sizeof preview.icon, "%s", ids[DL.agent]);
            cui_canvas(ui, "role-avatar", CUI_PX(24), CUI_PX(24), paint_avatar_preview, &preview, sizeof preview);
            char cur[48], item[48];
            if (DL.color) TRF(cur, sizeof cur, role_color_n, TN("n", DL.color));
            else snprintf(cur, sizeof cur, "%s", TR(role_color_auto));
            cui_column(ui, .width = CUI_PX(200)) {
                kit_select_field(ui, "role-color", cur) {
                    if (kit_menu_item(ui, TR(role_color_auto), .checked = DL.color == 0)) DL.color = 0;
                    for (int c = 1; c <= YC_BADGE_COLORS; c++) {
                        cui_push_id_int(ui, c);
                        TRF(item, sizeof item, role_color_n, TN("n", c));
                        if (kit_menu_item(ui, item, .badge = c, .checked = DL.color == c)) DL.color = c;
                        cui_pop_id(ui);
                    }
                }
            }
            if (kit_switch(ui, "role-mark", DL.mark)) DL.mark = !DL.mark;
            kit_text(ui, TR(role_use_mark), .fill = true);
        }
        field_label(ui, TR_role_agent);
        if (n) kit_select_field(ui, "role-agent", labels[DL.agent]) {
            for (int i = 0; i < n; i++) {
                cui_push_id_int(ui, i);
                if (kit_menu_item(ui, labels[i], .brand = ids[i], .checked = i == DL.agent)) DL.agent = i;
                cui_pop_id(ui);
            }
        }
        cui_row(ui, .width = CUI_FILL, .gap = 10) {
            opts_for(n ? ids[DL.agent] : NULL);
            cui_column(ui, .width = CUI_FILL, .gap = 4) { opt_field(ui, "role-model", TR_role_model, OPT_MODEL, DL.model, sizeof DL.model, TR(role_default_hint)); }
            cui_column(ui, .width = CUI_FILL, .gap = 4) { opt_field(ui, "role-effort", TR_role_effort, OPT_EFFORT, DL.effort, sizeof DL.effort, TR(role_default_hint)); }
            cui_column(ui, .width = CUI_FILL, .gap = 4) { opt_field(ui, "role-mode", TR_role_mode, OPT_MODE, DL.mode, sizeof DL.mode, TR(role_mode_hint)); }
        }
        field_label(ui, TR_role_background);
        kit_textarea(ui, "role-bg", DL.bg, sizeof DL.bg, .framed = true, .height = 140, .placeholder = TR(role_background_hint));
        field_label(ui, TR_role_skill);
        kit_input(ui, "role-skill", DL.skill, sizeof DL.skill, .framed = true, .placeholder = TR(role_skill_hint));
        struct { int label; bool *v; const char *id; } sw[] = { { TR_role_enabled, &DL.enabled, "role-on" }, { TR_role_worktree, &DL.worktree, "role-wt" },
                                                                 { TR_role_callable, &DL.callable, "role-callable" }, { TR_role_dispatch, &DL.dispatch, "role-dispatch" } };
        for (size_t i = 0; i < sizeof sw / sizeof sw[0]; i++)
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                if (kit_switch(ui, sw[i].id, *sw[i].v)) *sw[i].v = !*sw[i].v;
                kit_text(ui, yc_tr(sw[i].label), .fill = true);
            }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) DL.open = false;
            bool can = DL.name[0] && n && !strpbrk(DL.name, "/.\\:@\"");
            if ((kit_button(ui, "Save", TR(role_save), KIT_BUTTON_PRIMARY, can) || (f & CUI_SUBMITTED)) && can) {
                dialog_save(ids[DL.agent]);
                DL.open = false;
            }
        }
    }
}

/* ---- the settings' Roles page ---- */
static char agent_words[AGENT_CHOICES][200];   /* the agents' "good at" being typed, by M.agents' order */
static uint64_t agent_words_ver;

void ui_roles_page(cui_ctx *ui) {
    const ui_role *roles;
    int n = ui_roles(&roles);
    kit_section_begin(ui, TR(role_page_roles));
    if (!n) kit_text(ui, TR(role_none), .tone = KIT_TONE_DIM, .fill = true);
    for (int i = 0; i < n; i++) {
        const ui_role *r = &roles[i];
        const ui_agent *a = model_agent(r->agent);
        cui_push_id_int(ui, i);
        char desc[300];   /* its agent, and why it cannot run now (not installed, switched off, a variable it needs) */
        if (!a) snprintf(desc, sizeof desc, "%s", TR(role_agent_missing));
        else if (a->disabled) snprintf(desc, sizeof desc, "%s \xc2\xb7 %s", a->name ? a->name : a->id, TR(role_agent_off));
        else if (!a->installed) snprintf(desc, sizeof desc, "%s \xc2\xb7 %s", a->name ? a->name : a->id, TR(role_agent_not_installed));
        else if (!a->available && a->missing) TRF(desc, sizeof desc, role_agent_needs, TS("agent", a->name ? a->name : a->id), TS("var", a->missing));
        else snprintf(desc, sizeof desc, "%s", a->name ? a->name : a->id);
        kit_avatar av;   /* J6: each row its avatar */
        ui_role_kit_avatar(r, &av);
        kit_setting_begin_ex(ui, "role", r->name, &(kit_setting_opts){ .description = desc, .avatar = &av });
        cui_row(ui, .gap = 12, .align = CUI_ALIGN_CENTER) {
            if (kit_link(ui, "edit", TR(role_edit))) dialog_open(r->id);
            if (kit_link(ui, "delete", TR(role_delete))) {
                yc_msg *m = yc_msg_new(CMD_ROLE);
                m->i1 = YC_ROLE_DELETE;
                m->s1 = yc_strdup(r->id);
                yc_core_send(m);
            }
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
    kit_text(ui, TR(role_agent_desc), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    cui_gap(ui, 4);
    if (agent_words_ver != RL.ver) {   /* the core's words, again when they change */
        agent_words_ver = RL.ver;
        for (int i = 0; i < M.nagents && i < AGENT_CHOICES; i++) {
            agent_words[i][0] = 0;
            for (int k = 0; k < RL.nagents; k++) if (!strcmp(RL.agent_id[k], M.agents[i].id)) snprintf(agent_words[i], sizeof agent_words[i], "%s", RL.agent_skill[k]);
        }
    }
    for (int i = 0; i < M.nagents && i < AGENT_CHOICES; i++) {
        const ui_agent *a = &M.agents[i];
        if (a->disabled) continue;
        bool callable = true;
        for (int k = 0; k < RL.nagents; k++) if (!strcmp(RL.agent_id[k], a->id)) callable = RL.agent_callable[k];
        cui_push_id_int(ui, 1000 + i);
        kit_setting_begin_ex(ui, "agent", a->name ? a->name : a->id, &(kit_setting_opts){ .description = a->detail });
        cui_row(ui, .gap = 10, .align = CUI_ALIGN_CENTER) {
            cui_box(ui, .width = CUI_PX(220)) {
                int ev = kit_input(ui, "skill", agent_words[i], sizeof agent_words[i], .framed = true, .placeholder = TR(role_skill_hint));
                if (ev & (CUI_SUBMITTED | CUI_BLURRED)) {
                    yc_msg *m = yc_msg_new(CMD_ROLE);
                    m->i1 = YC_ROLE_AGENT;
                    m->s1 = yc_strdup(a->id);
                    m->s2 = yc_strdup(agent_words[i]);
                    m->i2 = callable;
                    yc_core_send(m);
                }
            }
            if (kit_switch(ui, "callable", callable)) {
                yc_msg *m = yc_msg_new(CMD_ROLE);
                m->i1 = YC_ROLE_AGENT;
                m->s1 = yc_strdup(a->id);
                m->s2 = yc_strdup(agent_words[i]);
                m->i2 = !callable;
                yc_core_send(m);
            }
        }
        kit_setting_end(ui);
        cui_pop_id(ui);
    }
    kit_section_end(ui);
}

/* self test */
void ui_role_test_save(const char *name, const char *agent, const char *background) {
    memset(&DL, 0, sizeof DL);
    snprintf(DL.name, sizeof DL.name, "%s", name);
    snprintf(DL.bg, sizeof DL.bg, "%s", background);
    snprintf(DL.mode, sizeof DL.mode, "ask");   /* (its ceiling: the mock's "auto" is above it) */
    DL.color = 3;   /* (its avatar's color, read back) */
    DL.enabled = DL.worktree = DL.callable = true;
    dialog_save(agent);
}
void ui_role_test_open(const char *id) { dialog_open(id); }
void ui_role_test_close(void) { DL.open = false; }
int ui_role_test_choices(void) { return OP.n[OPT_MODEL]; }
