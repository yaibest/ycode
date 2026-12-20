/* Bots in the window (batch 8, docs/design/roles/roles.md J4, J6, J7). Since 12-02 a role and a bot are one thing,
 * called a bot on screen ("role" in the code): RK_ROLES decoded again only when its version changes (ui_roles), the
 * settings' Bots page (each a row: on or off, its agent, edit, delete; "Add a bot…"), the bot's dialog (name, agent,
 * model, effort, speed, the most it may be allowed, background, good at, worktree, used in other threads, may be
 * called, may call others; its home: made when wanted, opened, its automations, taken down), and each agent's own
 * words as an implicit role (good at, may be called; "copy as a bot"). Changes go as CMD_ROLE (the home's as
 * CMD_BOT_*); the core owns the bots, roles.json and the homes. */
#include "ui/ui_internal.h"
#include "client/res.h"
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
    char agent_model[AGENT_CHOICES][200], agent_effort[AGENT_CHOICES][64];   /* its starting ones when sent work, "" its own default */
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
        yb_snprintf(x->id, sizeof x->id, "%s", yyjson_get_str(yyjson_obj_get(o, "id")) ? yyjson_get_str(yyjson_obj_get(o, "id")) : "");
        yb_snprintf(x->name, sizeof x->name, "%s", yyjson_get_str(yyjson_obj_get(o, "name")) ? yyjson_get_str(yyjson_obj_get(o, "name")) : "");
        yb_snprintf(x->agent, sizeof x->agent, "%s", yyjson_get_str(yyjson_obj_get(o, "agent")) ? yyjson_get_str(yyjson_obj_get(o, "agent")) : "");
        yb_snprintf(x->icon, sizeof x->icon, "%s", yyjson_get_str(yyjson_obj_get(o, "icon")) ? yyjson_get_str(yyjson_obj_get(o, "icon")) : "");
        x->color = (int)yyjson_get_int(yyjson_obj_get(o, "color"));
        if (x->color < 0 || x->color > KIT_BADGE_COLORS) x->color = 0;
        x->enabled = !yyjson_is_false(yyjson_obj_get(o, "enabled"));
        x->sessions = !yyjson_is_false(yyjson_obj_get(o, "sessions"));
        x->bot = !yyjson_is_false(yyjson_obj_get(o, "bot"));
    }
    yyjson_val *ag = yyjson_obj_get(root, "agents"), *k, *v;
    yyjson_obj_foreach(ag, i, n, k, v) {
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

static void paint_avatar_preview(cui_ctx *ui, cui_rect r, void *user) { ui_role_avatar(ui, user, r.x + r.w / 2, r.y + r.h / 2, r.w - 2); }

/* ---- the dialog ---- */
static struct {
    bool open, focus, editing;
    char id[33], name[65], model[200], effort[64], speed[64], mode[64], skill[600];
    char bg[BG_CAP];
    int agent, color;
    bool enabled, sessions, worktree, callable, dispatch, mark;   /* mark: its agent's mark as its avatar */
    bool bot;         /* 12-10: shown as a bot (a new one: as bots.enabled is); off, a plain role */
    bool model_free;  /* its model and effort may be changed by the one sending it work */
    char *raw;        /* editing: the bot's JSON as the core has it, saved back with the dialog's fields over it (its
                         skills, MCP and what this build does not know of kept) */
    bool unhome_ask;  /* "take its home down?" asked */
    /* J51: its home's unattended settings (sent with the dialog's Save, CMD_BOT_LIMITS) */
    bool un_auto, un_resume, auto_ask;   /* auto_ask: "turn auto mode on?" asked (it goes on only when said yes) */
    int un_turns, un_minutes, un_tokens_k;
    char un_ask[32 * 201];               /* the "still ask" lines, one a line (the core keeps 32 of 200 bytes) */
    char un_mode[65];                    /* 12-13: its agent's mode its unattended runs start in, "" none */
    bool un_token_set;                   /* a token cap was put in for auto mode (said under the field) */
    /* J55: the projects its home's threads may work in (sent with Save, CMD_BOT_PROJECTS) */
#define PJ_MAX 256                       /* as the core keeps (BOT_PROJECTS_MAX); past it no more are ticked */
    bool pj_all;
    int64_t pj_ids[PJ_MAX];
    int pj_n;
    char pj_query[64];
    bool test_bottom; /* self test: its body scrolled to the end */
} DL;

static struct { bool open; char id[33], name[65]; } DEL;   /* "delete it?" asked: a bot with a home */

static void dialog_open(const char *id) {
    free(DL.raw);
    memset(&DL, 0, sizeof DL);
    DL.open = DL.focus = true;
    DL.enabled = DL.sessions = DL.worktree = DL.callable = true;
    DL.bot = ui_bots_on();   /* (12-10: with bots off a new one is a plain role, and the core makes it no home) */
    if (!id) return;
    DL.editing = true;   /* the fields from the role as the core has it */
    const ui_res *r = ui_res_use((yc_rkey){ RK_ROLES, 0, 0, NULL }, YC_PRIO_VISIBLE);
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *o;
    size_t i, n;
    yyjson_arr_foreach(yyjson_obj_get(yyjson_doc_get_root(d), "roles"), i, n, o) {
        const char *rid = yyjson_get_str(yyjson_obj_get(o, "id"));
        if (!rid || strcmp(rid, id)) continue;
#define F(field, key) yb_snprintf(DL.field, sizeof DL.field, "%s", yyjson_get_str(yyjson_obj_get(o, key)) ? yyjson_get_str(yyjson_obj_get(o, key)) : "")
        F(id, "id"); F(name, "name"); F(model, "model"); F(effort, "effort"); F(speed, "speed"); F(mode, "mode"); F(skill, "skill"); F(bg, "background");
#undef F
        const char *ag = yyjson_get_str(yyjson_obj_get(o, "agent"));
        for (int k = 0, shown = 0; ag && k < M.nagents; k++) { if (M.agents[k].disabled) continue; if (!strcmp(M.agents[k].id, ag)) DL.agent = shown; shown++; }
        DL.enabled = !yyjson_is_false(yyjson_obj_get(o, "enabled"));
        DL.sessions = !yyjson_is_false(yyjson_obj_get(o, "sessions"));
        DL.bot = !yyjson_is_false(yyjson_obj_get(o, "bot"));
        DL.raw = yyjson_val_write(o, 0, NULL);
        DL.worktree = !yyjson_is_false(yyjson_obj_get(o, "worktree"));
        DL.callable = !yyjson_is_false(yyjson_obj_get(o, "callable"));
        DL.dispatch = yyjson_is_true(yyjson_obj_get(o, "dispatch"));
        DL.model_free = yyjson_is_true(yyjson_obj_get(o, "model_free"));
        DL.color = (int)yyjson_get_int(yyjson_obj_get(o, "color"));
        if (DL.color < 0 || DL.color > KIT_BADGE_COLORS) DL.color = 0;
        DL.mark = yyjson_get_str(yyjson_obj_get(o, "icon")) != NULL;
    }
    yyjson_doc_free(d);
    const ui_bot *hb = ui_bot_of_role(id);   /* J51: its home's unattended settings, as the core has them */
    yyjson_doc *ld = hb && hb->limits ? yyjson_read(hb->limits, strlen(hb->limits), 0) : NULL;
    yyjson_val *lo = yyjson_doc_get_root(ld);
    DL.un_auto = yyjson_is_true(yyjson_obj_get(lo, "auto"));
    DL.un_resume = yyjson_is_true(yyjson_obj_get(lo, "resume"));
    const char *um = yyjson_get_str(yyjson_obj_get(lo, "mode"));
    yb_snprintf(DL.un_mode, sizeof DL.un_mode, "%s", um ? um : "");
    DL.un_turns = (int)yyjson_get_int(yyjson_obj_get(lo, "turns"));
    DL.un_minutes = (int)yyjson_get_int(yyjson_obj_get(lo, "minutes"));
    DL.un_tokens_k = (int)yyjson_get_int(yyjson_obj_get(lo, "tokens_k"));
    size_t at = 0;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_obj_get(lo, "still_ask"), i, n, x)
        if (yyjson_is_str(x) && at + yyjson_get_len(x) + 2 < sizeof DL.un_ask) at += (size_t)yb_snprintf(DL.un_ask + at, sizeof DL.un_ask - at, "%s%s", at ? "\n" : "", yyjson_get_str(x));
    yyjson_val *pj = yyjson_obj_get(lo, "projects");   /* J55 */
    DL.pj_all = yyjson_is_true(yyjson_obj_get(pj, "all"));
    yyjson_arr_foreach(yyjson_obj_get(pj, "ids"), i, n, x) if (DL.pj_n < PJ_MAX && yyjson_get_sint(x) > 0) DL.pj_ids[DL.pj_n++] = yyjson_get_sint(x);
    yyjson_doc_free(ld);
}

/* J51: its home's unattended settings to the core (only when it has a home) */
static void limits_save(void) {
    const ui_bot *hb = DL.editing ? ui_bot_of_role(DL.id) : NULL;
    if (!hb) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *ask = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_bool(d, o, "auto", DL.un_auto);
    for (const char *p = DL.un_ask; *p;) {
        size_t n = strcspn(p, "\n");
        while (n && (p[n - 1] == ' ' || p[n - 1] == '\r')) n--;
        const char *s = p;
        while (n && *s == ' ') { s++; n--; }
        if (n) yyjson_mut_arr_add_strncpy(d, ask, s, n);
        p += strcspn(p, "\n");
        if (*p) p++;
    }
    yyjson_mut_obj_add_val(d, o, "still_ask", ask);
    yyjson_mut_obj_add_bool(d, o, "resume", DL.un_resume);
    yyjson_mut_obj_add_strcpy(d, o, "mode", DL.un_mode);
    yyjson_mut_obj_add_int(d, o, "turns", DL.un_turns);
    yyjson_mut_obj_add_int(d, o, "minutes", DL.un_minutes);
    yyjson_mut_obj_add_int(d, o, "tokens_k", DL.un_tokens_k);
    yc_msg *m = yc_msg_new(CMD_BOT_LIMITS);
    m->ver = (uint64_t)hb->id;
    m->s1 = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_core_send(m);
    yyjson_mut_doc *pd = yyjson_mut_doc_new(NULL);   /* J55: where it may work */
    yyjson_mut_val *po = yyjson_mut_obj(pd), *ids = yyjson_mut_arr(pd);
    yyjson_mut_doc_set_root(pd, po);
    yyjson_mut_obj_add_bool(pd, po, "all", DL.pj_all);
    for (int i = 0; i < DL.pj_n; i++) yyjson_mut_arr_add_sint(pd, ids, DL.pj_ids[i]);
    yyjson_mut_obj_add_val(pd, po, "ids", ids);
    yc_msg *pm = yc_msg_new(CMD_BOT_PROJECTS);
    pm->ver = (uint64_t)hb->id;
    pm->s1 = yyjson_mut_write(pd, 0, NULL);
    yyjson_mut_doc_free(pd);
    yc_core_send(pm);
}

static void home_short(const char *path, char *out, size_t cap);

/* J55: is that project ticked; tick or untick it */
static bool pj_on(int64_t id) { for (int i = 0; i < DL.pj_n; i++) if (DL.pj_ids[i] == id) return true; return false; }
static void pj_flip(int64_t id) {
    for (int i = 0; i < DL.pj_n; i++) if (DL.pj_ids[i] == id) { DL.pj_ids[i] = DL.pj_ids[--DL.pj_n]; return; }
    if (DL.pj_n < PJ_MAX) DL.pj_ids[DL.pj_n++] = id;
}

static bool pj_match(const ui_project *p, const char *q) {
    if (!*q) return true;
    size_t n = strlen(q);
    for (const char *s = p->name; s && *s; s++) if (!strncasecmp(s, q, n)) return true;
    for (const char *s = p->path; s && *s; s++) if (!strncasecmp(s, q, n)) return true;
    return false;
}

/* J55: "it may work in": every project, or those ticked (the projects added here, trusted then; not a bot's home), searchable,
 * the list virtualized */
#define PJ_ROW 30.0f
#define PJ_HIGH 240.0f   /* the list's height at most: past it it scrolls */
static void projects_section(cui_ctx *ui) {
    kit_text(ui, TR(role_projects), .small = true, .tone = KIT_TONE_MUTED);
    kit_text(ui, TR(role_projects_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        if (kit_switch(ui, "role-pj-all", DL.pj_all)) DL.pj_all = !DL.pj_all;
        kit_text(ui, TR(role_projects_all), .fill = true);
    }
    if (DL.pj_all) return;
    kit_search_field(ui, "role-pj-search", DL.pj_query, sizeof DL.pj_query, TR(role_projects_search), false, NULL);
    static int order[1024];   /* the projects shown, M.projects' indexes (as many as the list holds: past it left out) */
    int n = 0;
    for (int i = 0; i < M.nprojects && n < (int)(sizeof order / sizeof order[0]); i++)
        if (!M.projects[i].bot && pj_match(&M.projects[i], DL.pj_query)) order[n++] = i;
    if (!n) { kit_text(ui, TR(role_projects_none), .small = true, .tone = KIT_TONE_DIM, .fill = true); return; }
    float h = (float)n * PJ_ROW;
    if (h > PJ_HIGH) h = PJ_HIGH;
    int first = 0, last = 0;
    cui_virtual_list(ui, "role-pj", n, PJ_ROW, CUI_PX(h), &first, &last) {
        for (int k = first; k < last; k++) {
            const ui_project *p = &M.projects[order[k]];
            cui_push_id_int(ui, (int)p->id);
            cui_row(ui, .width = CUI_FILL, .height = CUI_PX(PJ_ROW), .gap = 8, .align = CUI_ALIGN_CENTER) {
                bool on = pj_on(p->id), was = on;
                kit_checkbox(ui, "pj", p->name ? p->name : "", &on);
                if (on != was) pj_flip(p->id);
                char where[200];
                home_short(p->path ? p->path : "", where, sizeof where);
                kit_text(ui, where, .small = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
            }
            cui_pop_id(ui);
        }
    }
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
    yb_snprintf(out + k, cap - k, "%s%x", k ? "-" : "role-", (unsigned)((unsigned long long)(yb_now() * 1000.0) & 0xffffu));
}

static void put_str(yyjson_mut_doc *d, yyjson_mut_val *o, const char *k, const char *v) {   /* "": none */
    yyjson_mut_obj_remove_key(o, k);
    if (v && *v) yyjson_mut_obj_add_strcpy(d, o, k, v);
}

static void put_bool(yyjson_mut_doc *d, yyjson_mut_val *o, const char *k, bool v) {
    yyjson_mut_obj_remove_key(o, k);
    yyjson_mut_obj_add_bool(d, o, k, v);
}

static void dialog_save(const char *agent_id) {
    if (!DL.id[0]) make_id(DL.name, DL.id, sizeof DL.id);
    limits_save();   /* J51 */
    yyjson_doc *rd = DL.raw ? yyjson_read(DL.raw, strlen(DL.raw), 0) : NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_val *ro = yyjson_doc_get_root(rd);
    yyjson_mut_val *o = yyjson_is_obj(ro) ? yyjson_val_mut_copy(d, ro) : yyjson_mut_obj(d);
    yyjson_doc_free(rd);
    yyjson_mut_doc_set_root(d, o);
    put_str(d, o, "id", DL.id);
    put_str(d, o, "name", DL.name);
    put_bool(d, o, "enabled", DL.enabled);
    if (agent_id) put_str(d, o, "agent", agent_id);
    struct { const char *k, *v; } s[] = { { "model", DL.model }, { "effort", DL.effort }, { "speed", DL.speed }, { "mode", DL.mode }, { "background", DL.bg }, { "skill", DL.skill } };
    for (size_t i = 0; i < sizeof s / sizeof s[0]; i++) put_str(d, o, s[i].k, s[i].v);
    put_bool(d, o, "worktree", DL.worktree);
    put_bool(d, o, "callable", DL.callable);
    put_bool(d, o, "dispatch", DL.dispatch);
    put_bool(d, o, "model_free", DL.model_free);
    put_bool(d, o, "sessions", DL.sessions);
    put_bool(d, o, "bot", DL.bot);   /* (turned on: the core makes its home unless it has one) */
    yyjson_mut_obj_remove_key(o, "color");
    if (DL.color > 0) yyjson_mut_obj_add_int(d, o, "color", DL.color);
    put_str(d, o, "icon", DL.mark ? agent_id : NULL);
    size_t n = 0;
    char *json = yyjson_mut_write(d, 0, &n);
    yyjson_mut_doc_free(d);
    yc_msg *m = yc_msg_new(CMD_ROLE);
    m->i1 = YC_ROLE_SET;
    m->blob = json;
    m->nblob = n;
    yc_core_send(m);
}

static void home_short(const char *path, char *out, size_t cap) {   /* "~/..." for the home folder, the middle cut past 60 */
    const char *home = yb_home_dir();
    size_t hn = home ? strlen(home) : 0;
    char full[1200];
    if (hn && !strncmp(path, home, hn) && path[hn] == '/') yb_snprintf(full, sizeof full, "~%s", path + hn);
    else yb_snprintf(full, sizeof full, "%s", path);
    size_t n = strlen(full);
    if (n <= 60) { yb_snprintf(out, cap, "%s", full); return; }
    yb_snprintf(out, cap, "%.*s\xe2\x80\xa6%s", (int)yb_utf8_cut(full, n, 24), full, full + yb_utf8_ceil(full, n, n - 32));
}

static void send_bot(int type, int64_t bot) { yc_msg *m = yc_msg_new(type); m->ver = (uint64_t)bot; yc_core_send(m); }

static void field_label(cui_ctx *ui, int tr);
static bool in_panel;   /* drawn in the bot page's panel (not the dialog): no "Open" (it is open) */
static bool in_panel_shown;   /* (the panel drew its fields this frame or before: it draws its own "turn auto mode on?") */

/* J7: its home, made when first wanted: its folder, its threads, its memory and automations */
static void un_mode_field(cui_ctx *ui);   /* below opt_field */
static void home_section(cui_ctx *ui) {
    kit_separator(ui);
    kit_text(ui, TR(role_home), .small = true, .tone = KIT_TONE_MUTED);
    const ui_bot *hb = ui_bot_of_role(DL.id);
    if (!hb) {
        kit_text(ui, TR(role_home_none), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        if (kit_button(ui, "role-home-make", TR(role_home_make), KIT_BUTTON_NEUTRAL, true)) {
            yc_msg *m = yc_msg_new(CMD_BOT_CREATE);
            m->s4 = yb_strdup(DL.id);
            yc_core_send(m);
        }
        return;
    }
    if (hb->project <= 0) { kit_text(ui, TR(role_home_making), .small = true, .tone = KIT_TONE_DIM, .fill = true); return; }
    char where[200];
    home_short(hb->folder ? hb->folder : "", where, sizeof where);
    kit_text(ui, where, .small = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
    cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_CENTER) {
        if (!in_panel && kit_link(ui, "home-open", TR(role_home_open))) { int64_t id = hb->id; DL.open = false; ui_settings_close(); ui_bot_page_open(id); }   /* its page */
        if (!in_panel && kit_link(ui, "home-autos", TR(role_home_autos))) { int64_t id = hb->id; DL.open = false; ui_settings_close(); ui_bot_automations(id); }
        char mem[80];   /* its memory (docs/design/bot/memory.md M3): the lines waiting for the owner counted */
        if (hb->mem_pending) TRF(mem, sizeof mem, role_home_memory_n, TN("n", hb->mem_pending));
        else yb_snprintf(mem, sizeof mem, "%s", TR(role_home_memory));
        if (!in_panel && kit_link(ui, "home-memory", mem)) { int64_t id = hb->id; DL.open = false; ui_settings_close(); ui_bot_memory(id); }
        if (!M.core.remote && kit_link(ui, "home-reveal", TR(role_home_reveal))) {   /* its files, Git: the folder in the file manager */
            yc_msg *m = yc_msg_new(CMD_REVEAL);
            m->s1 = yb_strdup(hb->folder ? hb->folder : "");
            yc_core_send(m);
        }
        if (kit_link(ui, "home-down", TR(role_home_down))) DL.unhome_ask = true;
    }
    ui_bot_channels_section(ui, hb->id);   /* bot step 3: its channels (botchannels.c), before the long settings */
    /* J51, J50: when nobody is there: auto mode (asked first), what it still asks, going on after a restart, the run's caps */
    kit_text(ui, TR(role_unattended), .small = true, .tone = KIT_TONE_MUTED);
    /* 12-13: the agent's own mode its unattended runs start in (a Codex sandbox, Claude's accept edits...); what it still
     * asks goes to auto mode below, or waits */
    un_mode_field(ui);
    kit_text(ui, TR(role_un_mode_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        if (kit_switch(ui, "role-auto", DL.un_auto)) { if (DL.un_auto) DL.un_auto = false; else DL.auto_ask = true; }
        kit_text(ui, TR(role_auto), .fill = true);
    }
    if (DL.un_token_set) {
        char said[160];
        TRF(said, sizeof said, role_auto_token_set, TN("n", DL.un_tokens_k));
        kit_text(ui, said, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
    }
    field_label(ui, TR_role_still_ask);
    kit_textarea(ui, "role-still-ask", DL.un_ask, sizeof DL.un_ask, .framed = true, .placeholder = TR(role_still_ask_hint));
    kit_text(ui, TR(role_still_ask_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        if (kit_switch(ui, "role-resume", DL.un_resume)) DL.un_resume = !DL.un_resume;
        kit_text(ui, TR(role_resume), .fill = true);
    }
    struct { int label; int *v; int max, step; const char *id; } caps[] = {
        { TR_role_cap_turns, &DL.un_turns, 1000, 5, "role-cap-turns" }, { TR_role_cap_minutes, &DL.un_minutes, 1440, 10, "role-cap-minutes" },
        { TR_role_cap_tokens, &DL.un_tokens_k, 100000000, 100, "role-cap-tokens" } };
    for (size_t i = 0; i < sizeof caps / sizeof caps[0]; i++)
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, yc_tr(caps[i].label), .fill = true);
            kit_stepper(ui, caps[i].id, caps[i].v, 0, caps[i].max, caps[i].step);
        }
    kit_text(ui, TR(role_caps_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    projects_section(ui);   /* J55 */
}

/* J51: "turn auto mode on?": what it will answer, under which cap; a token cap put in when none is set anywhere */
static void auto_confirm(cui_ctx *ui) {
    if (!DL.auto_ask) return;
    char title[200], desc[900];
    TRF(title, sizeof title, role_auto_title, TS("name", DL.name));
    TRF(desc, sizeof desc, role_auto_desc, TS("mode", DL.mode[0] ? DL.mode : TR(role_auto_mode_agent)));
    kit_dialog(ui, title, &DL.auto_ask, .width = 480, .description = desc) {
        kit_dialog_footer(ui) {
            if (kit_button(ui, "auto-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) DL.auto_ask = false;
            if (kit_button(ui, "auto-on", TR(role_auto_on), KIT_BUTTON_PRIMARY, true)) {
                DL.un_auto = true;
                DL.auto_ask = false;
                if (!DL.un_tokens_k && !ui_pref(PREF_RUN_TOKENS_K)) { DL.un_tokens_k = 1000; DL.un_token_set = true; }   /* (it needs one: J51) */
            }
        }
    }
}

static void field_label(cui_ctx *ui, int tr) { kit_text(ui, yc_tr(tr), .small = true, .tone = KIT_TONE_MUTED); }

/* J1: the model, the effort and the mode chosen from what a session of its agent reported last (RK_AGENTOPTS), a
 * typed field while it has reported none. Decoded again when the agent or the resource's version changes. */
#define OPT_CHOICES 64   /* each field's choices kept; past it the rest are left out (the field is still typed into then) */
enum { OPT_MODEL, OPT_EFFORT, OPT_MODE, OPT_KINDS };
typedef struct {
    char agent[129];
    uint64_t ver;
    int n[OPT_KINDS];
    bool more[OPT_KINDS];
    char value[OPT_KINDS][OPT_CHOICES][96], name[OPT_KINDS][OPT_CHOICES][96];
} opt_set;
static opt_set OP;                         /* the dialog's agent's */
static opt_set *ROW_OPTS[AGENT_CHOICES];   /* "agent itself" rows' (by M.agents' order), made when first shown */

static void opt_add(opt_set *os, int k, yyjson_val *x) {
    const char *v = yyjson_get_str(yyjson_obj_get(x, "value")), *nm = yyjson_get_str(yyjson_obj_get(x, "name"));
    if (!v) return;
    if (os->n[k] == OPT_CHOICES) { os->more[k] = true; return; }
    yb_snprintf(os->value[k][os->n[k]], sizeof os->value[0][0], "%s", v);
    yb_snprintf(os->name[k][os->n[k]], sizeof os->name[0][0], "%s", nm ? nm : v);
    os->n[k]++;
}

static void opts_into(opt_set *os, const char *agent) {
    const ui_res *r = agent && *agent ? ui_res_use((yc_rkey){ RK_AGENTOPTS, 0, 0, agent }, YC_PRIO_VISIBLE) : NULL;
    uint64_t ver = r && r->state == RS_READY ? r->ver : 0;
    if (!strcmp(os->agent, agent ? agent : "") && os->ver == ver) return;
    memset(os, 0, sizeof *os);
    yb_snprintf(os->agent, sizeof os->agent, "%s", agent ? agent : "");
    os->ver = ver;
    yyjson_doc *d = ver && r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    size_t i, n, j, m, q, qn;
    yyjson_val *o, *x, *y;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        const char *cat = yyjson_get_str(yyjson_obj_get(o, "category"));
        int k = !cat ? -1 : !strcmp(cat, "model") ? OPT_MODEL : !strcmp(cat, "thought_level") ? OPT_EFFORT : !strcmp(cat, "mode") ? OPT_MODE : -1;
        if (k < 0 || os->n[k]) continue;
        yyjson_arr_foreach(yyjson_obj_get(o, "options"), j, m, x) {   /* flat, or grouped as [{name, options: [...]}] */
            yyjson_val *sub = yyjson_obj_get(x, "options");
            if (yyjson_is_arr(sub)) yyjson_arr_foreach(sub, q, qn, y) opt_add(os, k, y);
            else opt_add(os, k, x);
        }
    }
    yyjson_doc_free(d);
}

static void opts_for(const char *agent) { opts_into(&OP, agent); }
static bool agent_skill_field(cui_ctx *ui, int i);
static char test_start_label[200];   /* self test: mock Claude's row's field as drawn last */
static void agent_words_send(const char *agent, const char *skill, bool callable, const char *model, const char *effort);
static bool agent_start_pick(cui_ctx *ui, int row, const char *agent, char *model, size_t mcap, char *effort, size_t ecap);

static const char *opt_name(const opt_set *os, int k, const char *value) {   /* its name as the agent gave it, else the value */
    for (int i = 0; i < os->n[k]; i++) if (!strcmp(os->value[k][i], value)) return os->name[k][i];
    return value;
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
            if (kit_menu_item(ui, OP.name[k][i], .checked = !strcmp(OP.value[k][i], buf))) yb_snprintf(buf, cap, "%s", OP.value[k][i]);
            cui_pop_id(ui);
        }
    }
}

static void un_mode_field(cui_ctx *ui) { opt_field(ui, "role-un-mode", TR_role_un_mode, OPT_MODE, DL.un_mode, sizeof DL.un_mode, TR(role_un_mode_hint)); }

/* the bot's fields, its home's section (editing): in its dialog or in the bot page's panel; the name's field's events */
static int role_fields(cui_ctx *ui, const char *const *labels, const char *const *ids, int n) {
    field_label(ui, TR_role_name);
    int f = kit_input(ui, "role-name", DL.name, sizeof DL.name, .framed = true, .autofocus = DL.focus, .placeholder = TR(role_name_hint));
    DL.focus = false;
    field_label(ui, TR_role_avatar);   /* (J1: its mark or first character, on a badge color) */
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
        ui_role preview = { .color = DL.color };
        yb_snprintf(preview.id, sizeof preview.id, "%s", DL.id[0] ? DL.id : DL.name);
        yb_snprintf(preview.name, sizeof preview.name, "%s", DL.name);
        if (DL.mark && n) yb_snprintf(preview.icon, sizeof preview.icon, "%s", ids[DL.agent]);
        cui_canvas(ui, "role-avatar", CUI_PX(24), CUI_PX(24), paint_avatar_preview, &preview, sizeof preview);
        char cur[48], item[48];
        if (DL.color) TRF(cur, sizeof cur, role_color_n, TN("n", DL.color));
        else yb_snprintf(cur, sizeof cur, "%s", TR(role_color_auto));
        cui_column(ui, .width = CUI_PX(200)) {
            kit_select_field(ui, "role-color", cur) {
                if (kit_menu_item(ui, TR(role_color_auto), .checked = DL.color == 0)) DL.color = 0;
                for (int c = 1; c <= KIT_BADGE_COLORS; c++) {
                    cui_push_id_int(ui, c);
                    TRF(item, sizeof item, role_color_n, TN("n", c));
                    if (kit_menu_item(ui, item, .badge = c, .checked = DL.color == c)) DL.color = c;
                    cui_pop_id(ui);
                }
            }
        }
        if (!in_panel) {
            if (kit_switch(ui, "role-mark", DL.mark)) DL.mark = !DL.mark;
            kit_text(ui, TR(role_use_mark), .fill = true);
        }
    }
    if (in_panel) cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {   /* (the panel is narrow: a row of its own) */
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
    /* the model, the effort, the most allowed: side by side; in the narrow panel one under another */
    for (int lay = (in_panel ? cui_column_begin(ui, &(cui_box){ .width = CUI_FILL, .gap = 8 }) : cui_row_begin(ui, &(cui_box){ .width = CUI_FILL, .gap = 10 }), 1); lay; lay = 0, cui_box_end(ui)) {
        opts_for(n ? ids[DL.agent] : NULL);
        cui_column(ui, .width = CUI_FILL, .gap = 4) { opt_field(ui, "role-model", TR_role_model, OPT_MODEL, DL.model, sizeof DL.model, TR(role_default_hint)); }
        cui_column(ui, .width = CUI_FILL, .gap = 4) { opt_field(ui, "role-effort", TR_role_effort, OPT_EFFORT, DL.effort, sizeof DL.effort, TR(role_default_hint)); }
        cui_column(ui, .width = CUI_FILL, .gap = 4) { opt_field(ui, "role-mode", TR_role_mode, OPT_MODE, DL.mode, sizeof DL.mode, TR(role_mode_hint)); }
    }
    field_label(ui, TR_role_background);
    kit_textarea(ui, "role-bg", DL.bg, sizeof DL.bg, .framed = true, .height = 140, .placeholder = TR(role_background_hint));
    field_label(ui, TR_role_skill);
    kit_input(ui, "role-skill", DL.skill, sizeof DL.skill, .framed = true, .placeholder = TR(role_skill_hint));
    if (ui_bots_on() && !in_panel)   /* 12-10: a bot or a plain role (in the bot page's panel it is one) */
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            if (kit_switch(ui, "role-bot", DL.bot)) DL.bot = !DL.bot;
            kit_text(ui, TR(role_bot), .fill = true);
        }
    struct { int label; bool *v; const char *id; } sw[] = { { TR_role_enabled, &DL.enabled, "role-on" }, { TR_role_sessions, &DL.sessions, "role-sessions" },
                                                             { TR_role_worktree, &DL.worktree, "role-wt" },
                                                             { TR_role_callable, &DL.callable, "role-callable" }, { TR_role_dispatch, &DL.dispatch, "role-dispatch" },
                                                             { TR_role_model_free, &DL.model_free, "role-model-free" } };
    for (size_t i = 0; i < sizeof sw / sizeof sw[0]; i++)
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            if (kit_switch(ui, sw[i].id, *sw[i].v)) *sw[i].v = !*sw[i].v;
            kit_text(ui, yc_tr(sw[i].label), .fill = true);
        }
    if (!DL.sessions && !(ui_bots_on() && DL.bot))   /* (used nowhere: neither elsewhere nor in a home shown) */
        kit_text(ui, TR(role_unused), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
    if (DL.editing && ui_bots_on() && DL.bot) home_section(ui);   /* (12-10: a plain role's home, if it has one, stays as it is) */
    return f;
}

static void unhome_confirm(cui_ctx *ui) {   /* "take its home down?" (asked from the dialog or the bot page's panel) */
    const ui_bot *hb = DL.unhome_ask ? ui_bot_of_role(DL.id) : NULL;
    if (DL.unhome_ask && !hb) DL.unhome_ask = false;
    if (DL.unhome_ask) {
        char title[160];
        TRF(title, sizeof title, role_home_down_title, TS("name", DL.name));
        kit_dialog(ui, title, &DL.unhome_ask, .width = 460, .description = TR(role_home_down_desc)) {
            kit_dialog_footer(ui) {
                if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) DL.unhome_ask = false;
                if (kit_button(ui, "Down", TR(role_home_down), KIT_BUTTON_DANGER, true)) { send_bot(CMD_BOT_DELETE, hb->id); DL.unhome_ask = false; }
            }
        }
    }
}

void ui_role_dialog(cui_ctx *ui) {
    if (!DL.open) { unhome_confirm(ui); if (!in_panel_shown) auto_confirm(ui); return; }
    const char *labels[AGENT_CHOICES], *ids[AGENT_CHOICES];
    int n = 0;
    for (int i = 0; i < M.nagents && n < AGENT_CHOICES; i++) {
        const ui_agent *a = &M.agents[i];
        if (a->disabled) continue;
        labels[n] = a->name ? a->name : a->id;
        ids[n++] = a->id;
    }
    if (DL.agent >= n) DL.agent = 0;
    bool bots = ui_bots_on();   /* (12-10: off, it is a role, named so) */
    kit_dialog(ui, yc_tr(DL.editing ? (bots ? TR_role_edit_title : TR_role_edit_title_plain) : (bots ? TR_role_new_title : TR_role_new_title_plain)), &DL.open,
               .width = 560, .description = yc_tr(bots ? TR_role_new_desc : TR_role_new_desc_plain)) {
        int f = role_fields(ui, labels, ids, n);
        if (DL.test_bottom) { cui_scroll_jump(ui, "kit-dialog-body", 1e7f); DL.test_bottom = false; }   /* (self test: its home in the shot) */
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) DL.open = false;
            bool can = DL.name[0] && n && !strpbrk(DL.name, "/.\\:@\"");
            if ((kit_button(ui, "Save", TR(role_save), KIT_BUTTON_PRIMARY, can) || (f & CUI_SUBMITTED)) && can) {
                dialog_save(ids[DL.agent]);
                DL.open = false;
            }
        }
    }
    unhome_confirm(ui);
    auto_confirm(ui);
}

/* the bot page's "Settings" (docs/design/bot/page.md P3): the bot's fields and its home, a row to save them */
void ui_role_panel(cui_ctx *ui, const char *role_id) {
    if (DL.open && strcmp(DL.id, role_id)) { kit_text(ui, TR(bot_autos_elsewhere), .small = true, .tone = KIT_TONE_DIM, .fill = true); return; }
    if (!DL.editing || strcmp(DL.id, role_id)) { dialog_open(role_id); DL.open = false; DL.focus = false; }
    const char *labels[AGENT_CHOICES], *ids[AGENT_CHOICES];
    int n = 0;
    for (int i = 0; i < M.nagents && n < AGENT_CHOICES; i++) {
        const ui_agent *a = &M.agents[i];
        if (a->disabled) continue;
        labels[n] = a->name ? a->name : a->id;
        ids[n++] = a->id;
    }
    if (DL.agent >= n) DL.agent = 0;
    in_panel = true;
    in_panel_shown = true;
    int f = role_fields(ui, labels, ids, n);
    in_panel = false;
    auto_confirm(ui);
    bool can = DL.name[0] && n && !strpbrk(DL.name, "/.\\:@\"");
    kit_actions(ui, false) {
        if ((kit_button(ui, "Save", TR(role_save), KIT_BUTTON_PRIMARY, can) || (f & CUI_SUBMITTED)) && can) dialog_save(ids[DL.agent]);
    }
}

static void delete_role(const char *id) {
    yc_msg *m = yc_msg_new(CMD_ROLE);
    m->i1 = YC_ROLE_DELETE;
    m->s1 = yb_strdup(id);
    yc_core_send(m);
}

void ui_role_delete_dialog(cui_ctx *ui) {   /* a bot with a home: asked first (its home goes with it) */
    if (!DEL.open) return;
    char title[160];
    TRF(title, sizeof title, role_delete_title, TS("name", DEL.name));
    kit_dialog(ui, title, &DEL.open, .width = 460, .description = TR(role_delete_home_desc)) {
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) DEL.open = false;
            if (kit_button(ui, "Delete", TR(role_delete), KIT_BUTTON_DANGER, true)) { delete_role(DEL.id); DEL.open = false; }
        }
    }
}

/* ---- the settings' Roles page ---- */
static char agent_words[AGENT_CHOICES][200];   /* the agents' "good at" being typed, by M.agents' order */
static uint64_t agent_words_ver;

void ui_roles_page(cui_ctx *ui) {
    const ui_role *roles;
    int n = ui_roles(&roles);
    bool bots = ui_bots_on();   /* (12-10: off, the page is the roles') */
    kit_section_begin(ui, yc_tr(bots ? TR_role_page_roles : TR_role_page_roles_plain));
    if (!n) kit_setting_empty(ui, yc_tr(bots ? TR_role_none : TR_role_none_plain));
    for (int i = 0; i < n; i++) {
        const ui_role *r = &roles[i];
        const ui_agent *a = model_agent(r->agent);
        cui_push_id_int(ui, i);
        char desc[300];   /* its agent, and why it cannot run now (not installed, switched off, a variable it needs) */
        if (!a) yb_snprintf(desc, sizeof desc, "%s", TR(role_agent_missing));
        else if (a->disabled) yb_snprintf(desc, sizeof desc, "%s \xc2\xb7 %s", a->name ? a->name : a->id, TR(role_agent_off));
        else if (!a->installed) yb_snprintf(desc, sizeof desc, "%s \xc2\xb7 %s", a->name ? a->name : a->id, TR(role_agent_not_installed));
        else if (!a->available && a->missing) TRF(desc, sizeof desc, role_agent_needs, TS("agent", a->name ? a->name : a->id), TS("var", a->missing));
        else yb_snprintf(desc, sizeof desc, "%s", a->name ? a->name : a->id);
        if (bots && !r->bot) { size_t dl = strlen(desc); yb_snprintf(desc + dl, sizeof desc - dl, " \xc2\xb7 %s", TR(role_not_bot)); }
        else if (bots && ui_bot_of_role(r->id)) { size_t dl = strlen(desc); yb_snprintf(desc + dl, sizeof desc - dl, " \xc2\xb7 %s", TR(role_has_home)); }
        if (!r->sessions) { size_t dl = strlen(desc); yb_snprintf(desc + dl, sizeof desc - dl, " \xc2\xb7 %s", TR(role_home_only)); }
        kit_avatar av;   /* J6: each row its avatar */
        ui_role_kit_avatar(r, &av);
        kit_setting_begin_ex(ui, "role", r->name, &(kit_setting_opts){ .description = desc, .avatar = &av });
        cui_row(ui, .gap = 12, .align = CUI_ALIGN_CENTER) {
            if (kit_link(ui, "edit", TR(role_edit))) dialog_open(r->id);
            if (kit_link(ui, "delete", TR(role_delete))) {
                if (!ui_bot_of_role(r->id)) delete_role(r->id);
                else { DEL.open = true; yb_snprintf(DEL.id, sizeof DEL.id, "%s", r->id); yb_snprintf(DEL.name, sizeof DEL.name, "%s", r->name); }
            }
        }
        kit_setting_end(ui);
        cui_pop_id(ui);
    }
    kit_section_end(ui);
    cui_gap(ui, 8);
    if (n < ROLES_SHOWN && kit_button(ui, "role-add", yc_tr(bots ? TR_role_add : TR_role_add_plain), KIT_BUTTON_NEUTRAL, true)) dialog_open(NULL);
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
            if (kit_link(ui, "copy", yc_tr(bots ? TR_role_copy_agent : TR_role_copy_agent_plain))) {   /* J7: an agent has no home of its own: a bot on it does */
                dialog_open(NULL);
                for (int k = 0, shown = 0; k < M.nagents; k++) { if (M.agents[k].disabled) continue; if (k == i) DL.agent = shown; shown++; }
                yb_snprintf(DL.skill, sizeof DL.skill, "%s", agent_words[i]);
            }
            flip = kit_switch(ui, "callable", callable);
        }
        kit_setting_end(ui);
        /* the two fields on a line of their own under its name, each half of it (beside the name they crowd it out in a
         * narrow window) */
        cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_left = KIT_SETTING_INSET, .pad_right = KIT_SETTING_INSET, .pad_bottom = 10) {
            cui_box(ui, .width = CUI_FILL) { changed |= agent_start_pick(ui, i, a->id, model, sizeof model, effort, sizeof effort); }
            cui_box(ui, .width = CUI_FILL) { changed |= agent_skill_field(ui, i); }
        }
        if (changed || flip) agent_words_send(a->id, agent_words[i], flip ? !callable : callable, model, effort);
        cui_pop_id(ui);
    }
    kit_section_end(ui);
}

static bool agent_skill_field(cui_ctx *ui, int i) {   /* what it is good at (the roster's line): sent when left or entered */
    int ev = kit_input(ui, "skill", agent_words[i], sizeof agent_words[i], .framed = true, .placeholder = TR(role_skill_hint));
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

/* the "agent itself" row's starting model and effort: one field ("Opus 5.5 · High", or the agent's default), its menu
 * the models then the efforts the agent last reported; none reported yet: said so. True when one was picked */
static bool start_pick_in(cui_ctx *ui, opt_set *os, const char *agent, char *model, size_t mcap, char *effort, size_t ecap);

static bool agent_start_pick(cui_ctx *ui, int row, const char *agent, char *model, size_t mcap, char *effort, size_t ecap) {
    if (row < 0 || row >= AGENT_CHOICES) return false;
    if (!ROW_OPTS[row] && !(ROW_OPTS[row] = calloc(1, sizeof *ROW_OPTS[row]))) abort();
    return start_pick_in(ui, ROW_OPTS[row], agent, model, mcap, effort, ecap);
}

/* P5b: the same field for an automation of a bot's (bots.c), its own set of the agent's choices */
bool ui_agent_start_pick(cui_ctx *ui, const char *agent, char *model, size_t mcap, char *effort, size_t ecap) {
    static opt_set *os;
    if (!os && !(os = calloc(1, sizeof *os))) abort();
    return start_pick_in(ui, os, agent, model, mcap, effort, ecap);
}

static bool start_pick_in(cui_ctx *ui, opt_set *os, const char *agent, char *model, size_t mcap, char *effort, size_t ecap) {
    opts_into(os, agent);
    char label[200];
    if (model[0] && effort[0]) yb_snprintf(label, sizeof label, "%s \xc2\xb7 %s", opt_name(os, OPT_MODEL, model), opt_name(os, OPT_EFFORT, effort));
    else if (model[0] || effort[0]) yb_snprintf(label, sizeof label, "%s", model[0] ? opt_name(os, OPT_MODEL, model) : opt_name(os, OPT_EFFORT, effort));
    else yb_snprintf(label, sizeof label, "%s", TR(role_default_hint));
    if (!strcmp(agent, "mock-claude")) yb_snprintf(test_start_label, sizeof test_start_label, "%s", label);   /* self test PICKMODEL */
    bool picked = false;
    kit_select_field(ui, "start", label) {
        static const struct { int k, title; } kinds[] = { { OPT_MODEL, TR_role_model }, { OPT_EFFORT, TR_role_effort } };
        for (size_t g = 0; g < sizeof kinds / sizeof kinds[0]; g++) {
            int k = kinds[g].k;
            char *buf = k == OPT_MODEL ? model : effort;
            size_t cap = k == OPT_MODEL ? mcap : ecap;
            cui_push_id_int(ui, (int)g);
            kit_menu_label(ui, yc_tr(kinds[g].title));
            if (kit_menu_item(ui, TR(role_default_hint), .checked = !buf[0])) { buf[0] = 0; picked = true; }
            for (int i = 0; i < os->n[k]; i++) {
                cui_push_id_int(ui, i);
                if (kit_menu_item(ui, os->name[k][i], .checked = !strcmp(os->value[k][i], buf))) { yb_snprintf(buf, cap, "%s", os->value[k][i]); picked = true; }
                cui_pop_id(ui);
            }
            bool listed = !buf[0];
            for (int i = 0; i < os->n[k] && !listed; i++) listed = !strcmp(os->value[k][i], buf);
            if (!listed) kit_menu_item(ui, buf, .checked = true, .disabled = true);   /* one it has not reported (now): as stored */
            cui_pop_id(ui);
        }
        if (!os->n[OPT_MODEL] && !os->n[OPT_EFFORT]) kit_menu_item(ui, TR(role_agent_no_choices), .disabled = true);
    }
    return picked;
}

/* self test */
void ui_role_test_save(const char *name, const char *agent, const char *background) {
    free(DL.raw);
    memset(&DL, 0, sizeof DL);
    DL.sessions = true;
    yb_snprintf(DL.name, sizeof DL.name, "%s", name);
    yb_snprintf(DL.bg, sizeof DL.bg, "%s", background);
    yb_snprintf(DL.mode, sizeof DL.mode, "ask");   /* (its ceiling: the mock's "auto" is above it) */
    DL.color = 3;   /* (its avatar's color, read back) */
    DL.enabled = DL.worktree = DL.callable = true;
    DL.bot = ui_bots_on();
    dialog_save(agent);
}
/* self test (J51): a bot may send work out on its own, as its dialog's switch would say; false while the roles are not here */
bool ui_role_test_dispatch(const char *id) {
    dialog_open(id);
    DL.open = false;
    if (!DL.name[0]) return false;
    DL.dispatch = true;
    const char *ids[AGENT_CHOICES];
    int n = 0;
    for (int i = 0; i < M.nagents && n < AGENT_CHOICES; i++) if (!M.agents[i].disabled) ids[n++] = M.agents[i].id;
    if (DL.agent >= n) return false;
    dialog_save(ids[DL.agent]);
    return true;
}
void ui_role_open(const char *id) { dialog_open(id); }
void ui_role_test_open(const char *id) { dialog_open(id); }
void ui_role_test_bottom(void) { DL.test_bottom = true; }
void ui_role_test_auto_ask(bool on) { DL.auto_ask = on; }   /* self test (J51): "turn auto mode on?" shown */
void ui_role_test_resave(const char *id, const char *name, bool sessions) {   /* as if edited in its dialog: renamed, used elsewhere or not */
    dialog_open(id);
    yyjson_doc *d = DL.raw ? yyjson_read(DL.raw, strlen(DL.raw), 0) : NULL;
    char agent[129];
    yb_snprintf(agent, sizeof agent, "%s", yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "agent")) ? yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "agent")) : "");
    yyjson_doc_free(d);
    yb_snprintf(DL.name, sizeof DL.name, "%s", name);
    DL.sessions = sessions;
    dialog_save(agent[0] ? agent : NULL);
    DL.open = false;
}
void ui_role_test_set_bot(const char *id, bool bot) {   /* 12-10: as if its dialog's "a bot" switch were flipped and saved */
    dialog_open(id);
    yyjson_doc *d = DL.raw ? yyjson_read(DL.raw, strlen(DL.raw), 0) : NULL;
    char agent[129];
    const char *ag = yyjson_get_str(yyjson_obj_get(yyjson_doc_get_root(d), "agent"));
    yb_snprintf(agent, sizeof agent, "%s", ag ? ag : "");
    yyjson_doc_free(d);
    DL.bot = bot;
    dialog_save(agent[0] ? agent : NULL);
    DL.open = false;
}
void ui_role_test_close(void) { DL.open = false; DL.auto_ask = false; }
int ui_role_test_choices(void) { return OP.n[OPT_MODEL]; }
const char *ui_role_test_start_label(void) { return test_start_label; }
