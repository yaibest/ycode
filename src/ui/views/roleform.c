/* The fields a role's card and a bot's settings share (roleform.h): a record of RK_ROLES read into them and written back over
 * what the core has; an agent's models, efforts and modes as a session of it reported them last (RK_AGENTOPTS); the skills
 * and MCP servers there are (RK_SKILLS, RK_MCP), to tick. */
#include "ui/views/roleform.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

void rf_label(cui_ctx *ui, int tr) { kit_text(ui, yc_tr(tr), .small = true, .tone = KIT_TONE_MUTED); }

/* ---- the record ---- */
void rf_clear(rf_form *f) {
    free(f->raw);
    memset(f, 0, sizeof *f);
    f->worktree = f->callable = true;
}

static void take_str(char *out, size_t cap, yyjson_val *o, const char *k) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); yb_snprintf(out, cap, "%s", s ? s : ""); }

static void take_list(rf_list *l, yyjson_val *o, const char *k) {
    yyjson_val *arr = yyjson_obj_get(o, k), *x;
    size_t i, n;
    if (yyjson_is_arr(arr)) yyjson_arr_foreach(arr, i, n, x) if (yyjson_is_str(x) && l->n < RF_LIST_MAX) yb_snprintf(l->name[l->n++], sizeof l->name[0], "%s", yyjson_get_str(x));
    l->only = l->n > 0;
}

bool rf_load(rf_form *f, const char *id) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_ROLES, 0, 0, NULL }, YC_PRIO_VISIBLE);
    yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *arr = yyjson_obj_get(yyjson_doc_get_root(d), strncmp(id, "bot:", 4) ? "roles" : "bots"), *o, *it = NULL;
    size_t i, n;
    if (yyjson_is_arr(arr)) yyjson_arr_foreach(arr, i, n, o) if (yyjson_equals_str(yyjson_obj_get(o, "id"), id)) it = o;
    if (it) {
        rf_clear(f);
        take_str(f->id, sizeof f->id, it, "id"); take_str(f->name, sizeof f->name, it, "name"); take_str(f->agent, sizeof f->agent, it, "agent");
        take_str(f->model, sizeof f->model, it, "model"); take_str(f->effort, sizeof f->effort, it, "effort"); take_str(f->speed, sizeof f->speed, it, "speed");
        take_str(f->mode, sizeof f->mode, it, "mode"); take_str(f->skill, sizeof f->skill, it, "skill"); take_str(f->bg, sizeof f->bg, it, "background");
        f->worktree = !yyjson_is_false(yyjson_obj_get(it, "worktree"));
        f->callable = !yyjson_is_false(yyjson_obj_get(it, "callable"));
        f->mcp_only = yyjson_is_true(yyjson_obj_get(it, "mcp_only"));
        f->color = (int)yyjson_get_int(yyjson_obj_get(it, "color"));
        if (f->color < 0 || f->color > KIT_BADGE_COLORS) f->color = 0;
        f->mark = yyjson_get_str(yyjson_obj_get(it, "icon")) != NULL;
        take_list(&f->skills, it, "skills");
        take_list(&f->mcp, it, "mcp");
        f->raw = yyjson_val_write(it, 0, NULL);
    }
    yyjson_doc_free(d);
    return it != NULL;
}

static void put_str(yyjson_mut_doc *d, yyjson_mut_val *o, const char *k, const char *v) {   /* "": none */
    yyjson_mut_obj_remove_key(o, k);
    if (v && *v) yyjson_mut_obj_add_strcpy(d, o, k, v);
}

static void put_bool(yyjson_mut_doc *d, yyjson_mut_val *o, const char *k, bool v) {
    yyjson_mut_obj_remove_key(o, k);
    yyjson_mut_obj_add_bool(d, o, k, v);
}

static void put_list(yyjson_mut_doc *d, yyjson_mut_val *o, const char *k, const rf_list *l) {
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (int i = 0; l->only && i < l->n; i++) yyjson_mut_arr_add_strcpy(d, arr, l->name[i]);
    yyjson_mut_obj_remove_key(o, k);
    yyjson_mut_obj_add_val(d, o, k, arr);
}

char *rf_json(const rf_form *f, size_t *n) {
    yyjson_doc *rd = f->raw ? yyjson_read(f->raw, strlen(f->raw), 0) : NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_val *ro = yyjson_doc_get_root(rd);
    yyjson_mut_val *o = yyjson_is_obj(ro) ? yyjson_val_mut_copy(d, ro) : yyjson_mut_obj(d);
    yyjson_doc_free(rd);
    yyjson_mut_doc_set_root(d, o);
    const struct { const char *k, *v; } s[] = { { "id", f->id }, { "name", f->name }, { "agent", f->agent }, { "model", f->model }, { "effort", f->effort }, { "speed", f->speed },
                                                { "mode", f->mode }, { "background", f->bg }, { "skill", f->skill }, { "icon", f->mark ? f->agent : NULL } };
    for (size_t i = 0; i < sizeof s / sizeof s[0]; i++) put_str(d, o, s[i].k, s[i].v);
    put_bool(d, o, "worktree", f->worktree);
    put_bool(d, o, "callable", f->callable);
    put_bool(d, o, "mcp_only", f->mcp_only);
    put_list(d, o, "skills", &f->skills);
    put_list(d, o, "mcp", &f->mcp);
    yyjson_mut_obj_remove_key(o, "color");
    if (f->color > 0) yyjson_mut_obj_add_int(d, o, "color", f->color);
    char *json = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return json;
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

void rf_send(rf_form *f) {
    if (!f->id[0]) make_id(f->name, f->id, sizeof f->id);
    yc_msg *m = yc_msg_new(CMD_ROLE);
    m->i1 = YC_ROLE_SET;
    m->blob = rf_json(f, &m->nblob);
    yc_core_send(m);
}

bool rf_name_ok(const char *name) { return name[0] && !strpbrk(name, "/.\\:@\""); }   /* (YC_ROLE_NAME's rule: an @'s word) */

/* ---- what an agent offers ---- */
#define OPT_CHOICES 64   /* each field's choices kept; past it the rest are left out */
enum { OPT_MODEL, OPT_EFFORT, OPT_MODE, OPT_KINDS };
typedef struct {
    char agent[129];
    uint64_t ver;
    int n[OPT_KINDS];
    bool full[OPT_CHOICES];   /* of the modes: asks for nothing (the core says) */
    char mode[96];            /* the mode it starts with, "" not known */
    char value[OPT_KINDS][OPT_CHOICES][96], name[OPT_KINDS][OPT_CHOICES][96];
} opt_set;
static opt_set *SETS[RF_AGENTS];   /* one an agent asked about, decoded again when its resource's version changes; past them the last is reused */

static void opt_add(opt_set *os, int k, yyjson_val *x) {
    const char *v = yyjson_get_str(yyjson_obj_get(x, "value")), *nm = yyjson_get_str(yyjson_obj_get(x, "name"));
    if (!v || os->n[k] == OPT_CHOICES) return;
    if (k == OPT_MODE) os->full[os->n[k]] = yyjson_is_true(yyjson_obj_get(x, "full"));
    yb_snprintf(os->value[k][os->n[k]], sizeof os->value[0][0], "%s", v);
    yb_snprintf(os->name[k][os->n[k]], sizeof os->name[0][0], "%s", nm ? nm : v);
    os->n[k]++;
}

static opt_set *opts_of(const char *agent) {
    int at = 0;
    while (at < RF_AGENTS - 1 && SETS[at] && strcmp(SETS[at]->agent, agent)) at++;
    if (!SETS[at] && !(SETS[at] = calloc(1, sizeof *SETS[at]))) abort();
    opt_set *os = SETS[at];
    const ui_res *r = *agent ? ui_res_use((yc_rkey){ RK_AGENTOPTS, 0, 0, agent }, YC_PRIO_VISIBLE) : NULL;
    uint64_t ver = r && r->state == RS_READY ? r->ver : 0;
    if (!strcmp(os->agent, agent) && os->ver == ver) return os;
    memset(os, 0, sizeof *os);
    yb_snprintf(os->agent, sizeof os->agent, "%s", agent);
    os->ver = ver;
    yyjson_doc *d = ver && r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(d), *o, *x, *y;
    size_t i, n, j, m, q, qn;
    if (yyjson_is_arr(root)) yyjson_arr_foreach(root, i, n, o) {
        const char *cat = yyjson_get_str(yyjson_obj_get(o, "category"));
        int k = !cat ? -1 : !strcmp(cat, "model") ? OPT_MODEL : !strcmp(cat, "thought_level") ? OPT_EFFORT : !strcmp(cat, "mode") ? OPT_MODE : -1;
        yyjson_val *list = yyjson_obj_get(o, "options");
        if (k < 0 || os->n[k] || !yyjson_is_arr(list)) continue;
        const char *now = yyjson_get_str(yyjson_obj_get(o, "currentValue"));
        if (k == OPT_MODE && now) yb_snprintf(os->mode, sizeof os->mode, "%s", now);
        yyjson_arr_foreach(list, j, m, x) {   /* flat, or grouped as [{name, options: [...]}] */
            yyjson_val *sub = yyjson_obj_get(x, "options");
            if (yyjson_is_arr(sub)) yyjson_arr_foreach(sub, q, qn, y) opt_add(os, k, y);
            else opt_add(os, k, x);
        }
    }
    yyjson_doc_free(d);
    return os;
}

static const char *opt_name(const opt_set *os, int k, const char *value) {   /* its name as the agent gave it, else the value */
    for (int i = 0; i < os->n[k]; i++) if (!strcmp(os->value[k][i], value)) return yc_tr_core_rot(os->name[k][i]);
    return value;
}

static char test_start_label[200];   /* self test: mock Claude's field as drawn last */
const char *ui_role_test_start_label(void) { return test_start_label; }
static int test_choices;
int rf_test_choices(void) { return test_choices; }

/* an agent's starting model and effort: one field ("Opus 5.5 · High", or the agent's default), its menu the models then the
 * efforts the agent last reported; none reported yet: said so. True when one was picked */
bool ui_agent_start_pick(cui_ctx *ui, const char *agent, char *model, size_t mcap, char *effort, size_t ecap) {
    const opt_set *os = opts_of(agent);
    test_choices = os->n[OPT_MODEL];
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
            bool listed = !buf[0];
            for (int i = 0; i < os->n[k]; i++) {
                cui_push_id_int(ui, i);
                bool on = !strcmp(os->value[k][i], buf);
                listed |= on;
                if (kit_menu_item(ui, yc_tr_core_rot(os->name[k][i]), .checked = on)) { yb_snprintf(buf, cap, "%s", os->value[k][i]); picked = listed = true; }
                cui_pop_id(ui);
            }
            if (!listed) kit_menu_item(ui, buf, .checked = true, .disabled = true);   /* one it has not reported (now): as stored */
            cui_pop_id(ui);
        }
        if (!os->n[OPT_MODEL] && !os->n[OPT_EFFORT]) kit_menu_item(ui, TR(role_agent_no_choices), .disabled = true);
    }
    return picked;
}

/* ---- the fields ---- */
static void paint_avatar_button(cui_ctx *ui, cui_rect r, void *user) { ui_role_avatar(ui, user, r.x + r.w / 2, r.y + r.h / 2, r.w - 2); }

int rf_name(cui_ctx *ui, rf_form *f, bool focus, const char *hint) {
    int ev = 0;
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER) {
        ui_role look = { .color = f->color };
        yb_snprintf(look.id, sizeof look.id, "%s", f->id[0] ? f->id : f->name);
        yb_snprintf(look.name, sizeof look.name, "%s", f->name);
        if (f->mark) yb_snprintf(look.icon, sizeof look.icon, "%s", f->agent);
        cui_box(ui) {   /* (the popover opens under it) */
            if (kit_painted(ui, "rf-avatar", CUI_PX(28), CUI_PX(28), paint_avatar_button, &look, sizeof look).clicked) cui_popover_toggle(ui, "rf-looks");
            if (kit_hovering(ui, "rf-avatar")) cui_set_cursor(ui, CUI_CURSOR_HAND);
            kit_tooltip(ui, TR(role_avatar_tip), 0);
            kit_menu(ui, "rf-looks", .width = 200) {
                char item[48];
                if (kit_menu_item(ui, TR(role_color_auto), .checked = f->color == 0)) f->color = 0;
                for (int c = 1; c <= KIT_BADGE_COLORS; c++) {
                    cui_push_id_int(ui, c);
                    TRF(item, sizeof item, role_color_n, TN("n", c));
                    if (kit_menu_item(ui, item, .badge = c, .checked = f->color == c)) f->color = c;
                    cui_pop_id(ui);
                }
                kit_menu_separator(ui);
                if (kit_menu_item(ui, TR(role_use_mark), .brand = f->agent, .checked = f->mark, .disabled = !f->agent[0])) f->mark = !f->mark;
            }
        }
        cui_box(ui, .width = CUI_FILL) { ev = kit_input(ui, "rf-name", f->name, sizeof f->name, .framed = true, .autofocus = focus, .placeholder = hint); }
    }
    return ev;
}

static void agent_field(cui_ctx *ui, rf_form *f, bool same) {
    const ui_agent *a = f->agent[0] ? model_agent(f->agent) : NULL;
    const char *shown = a ? (a->name ? a->name : a->id) : f->agent[0] ? f->agent : same ? TR(role_agent_same) : TR(common_no_agent);
    kit_select_field(ui, "rf-agent", shown) {
        const char *pick = NULL;
        if (same && kit_menu_item(ui, TR(role_agent_same), .checked = !f->agent[0])) pick = "";
        for (int i = 0, k = 0; i < M.nagents && k < RF_AGENTS; i++) {
            const ui_agent *x = &M.agents[i];
            if (x->disabled) continue;
            k++;
            cui_push_id_int(ui, i);
            if (kit_menu_item(ui, x->name ? x->name : x->id, .brand = x->id, .checked = !strcmp(x->id, f->agent))) pick = x->id;
            cui_pop_id(ui);
        }
        if (pick && strcmp(pick, f->agent)) {
            yb_snprintf(f->agent, sizeof f->agent, "%s", pick);
            f->model[0] = f->effort[0] = f->speed[0] = f->mode[0] = 0;   /* (the last one's names) */
            if (!*pick) f->mark = false;
        }
    }
}

void rf_runs_on(cui_ctx *ui, rf_form *f, bool same, bool narrow) {
    for (int lay = (narrow ? cui_column_begin(ui, &(cui_box){ .width = CUI_FILL, .gap = 8 }) : cui_row_begin(ui, &(cui_box){ .width = CUI_FILL, .gap = 10 }), 1); lay; lay = 0, cui_box_end(ui)) {
        cui_box(ui, .width = CUI_FILL) { agent_field(ui, f, same); }
        if (f->agent[0]) cui_box(ui, .width = CUI_FILL) { ui_agent_start_pick(ui, f->agent, f->model, sizeof f->model, f->effort, sizeof f->effort); }
    }
}

const char *rf_mode_name(const char *agent, const char *mode) { return opt_name(opts_of(agent), OPT_MODE, mode); }
bool rf_mode_any(const char *agent) { return *agent && opts_of(agent)->n[OPT_MODE] > 0; }

const char *rf_mode_start(const char *agent) { return opts_of(agent)->mode; }

int rf_mode_asks(const char *agent, const char *mode) {
    const opt_set *os = opts_of(agent);
    const char *m = *mode ? mode : os->mode;
    for (int i = 0; *m && i < os->n[OPT_MODE]; i++) if (!strcmp(os->value[OPT_MODE][i], m)) return !os->full[i];
    return -1;
}

/* a role with no agent of its own: three widths by names every agent's are measured by (the core's MODES): on the agent it
 * turns out to run on, its mode as wide (yc_role_mode_on) */
static const struct { const char *value; int name; } WIDTHS[] = { { "read-only", TR_role_mode_read }, { "ask", TR_role_mode_ask }, { "acceptEdits", TR_role_mode_edit } };

static void width_field(cui_ctx *ui, const char *id, char *mode, size_t cap, const char *none_label) {
    const char *shown = mode[0] ? mode : none_label;
    for (size_t i = 0; i < sizeof WIDTHS / sizeof WIDTHS[0]; i++) if (!strcmp(WIDTHS[i].value, mode)) shown = yc_tr(WIDTHS[i].name);
    kit_select_field(ui, id, shown) {
        if (kit_menu_item(ui, none_label, .checked = !mode[0])) mode[0] = 0;
        for (size_t i = 0; i < sizeof WIDTHS / sizeof WIDTHS[0]; i++) {
            cui_push_id_int(ui, (int)i);
            if (kit_menu_item(ui, yc_tr(WIDTHS[i].name), .checked = !strcmp(WIDTHS[i].value, mode))) yb_snprintf(mode, cap, "%s", WIDTHS[i].value);
            cui_pop_id(ui);
        }
    }
}

void rf_mode(cui_ctx *ui, const char *id, const char *agent, char *mode, size_t cap, const char *none_label, bool full_is_none) {
    if (!*agent) { width_field(ui, id, mode, cap, none_label); return; }
    const opt_set *os = opts_of(agent);
    if (full_is_none && mode[0]) for (int i = 0; i < os->n[OPT_MODE]; i++) if (os->full[i] && !strcmp(os->value[OPT_MODE][i], mode)) { mode[0] = 0; break; }
    kit_select_field(ui, id, mode[0] ? opt_name(os, OPT_MODE, mode) : none_label) {
        if (kit_menu_item(ui, none_label, .checked = !mode[0])) mode[0] = 0;
        bool listed = !mode[0];
        for (int i = 0; i < os->n[OPT_MODE]; i++) {
            if (full_is_none && os->full[i]) continue;
            cui_push_id_int(ui, i);
            bool on = !strcmp(os->value[OPT_MODE][i], mode);
            listed |= on;
            if (kit_menu_item(ui, yc_tr_core_rot(os->name[OPT_MODE][i]), .checked = on)) { yb_snprintf(mode, cap, "%s", os->value[OPT_MODE][i]); listed = true; }
            cui_pop_id(ui);
        }
        if (!listed) kit_menu_item(ui, mode, .checked = true, .disabled = true);
        if (!os->n[OPT_MODE]) kit_menu_item(ui, TR(role_mode_no_choices), .disabled = true);
    }
}

/* ---- the skills and MCP servers it is held to ---- */
#define KNOWN_MAX 512          /* the names there are to tick (YC_SKILLS_MAX): past them left out */
#define LIST_ROW 28.0f
#define LIST_HIGH 196.0f       /* a list's height at most: past it it scrolls */
typedef struct { int kind; int64_t root; uint64_t ver; char (*name)[97]; int n; } known_set;
static known_set KN[2] = { { .kind = RK_SKILLS }, { .kind = RK_MCP } };

static int by_name(const void *a, const void *b) { return strcmp(a, b); }

static const known_set *known(int which, int64_t root) {   /* sorted, each once; decoded again when its version changes */
    known_set *k = &KN[which];
    const ui_res *r = ui_res_use((yc_rkey){ k->kind, root, 0, NULL }, YC_PRIO_VISIBLE);
    if (!r->blob || (k->root == root && k->ver == r->ver)) return k;
    k->root = root;
    k->ver = r->ver;
    k->n = 0;
    if (!k->name && !(k->name = calloc(KNOWN_MAX, sizeof *k->name))) abort();
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    yyjson_val *arr = yyjson_obj_get(yyjson_doc_get_root(d), which ? "library" : "skills"), *o;
    size_t i, n;
    if (yyjson_is_arr(arr)) yyjson_arr_foreach(arr, i, n, o) {
        const char *s = yyjson_get_str(yyjson_obj_get(o, "name"));
        if (s && *s && k->n < KNOWN_MAX) yb_snprintf(k->name[k->n++], sizeof k->name[0], "%s", s);
    }
    yyjson_doc_free(d);
    yb_qsort(k->name, (size_t)k->n, sizeof *k->name, by_name);
    int out = 0;
    for (int j = 0; j < k->n; j++) if (!out || strcmp(k->name[out - 1], k->name[j])) { if (out != j) memcpy(k->name[out], k->name[j], sizeof *k->name); out++; }
    k->n = out;
    return k;
}

static int ticked(const rf_list *l, const char *name) { for (int i = 0; i < l->n; i++) if (!strcmp(l->name[i], name)) return i; return -1; }

static bool matches(const char *s, const char *q) {
    size_t n = strlen(q);
    if (!n) return true;
    for (; *s; s++) if (!strncasecmp(s, q, n)) return true;
    return false;
}

static void one_list(cui_ctx *ui, rf_list *l, int which, int64_t root) {
    static const int only_tr[2] = { TR_role_skills_only, TR_role_mcp_only }, none_tr[2] = { TR_role_skills_none, TR_role_mcp_none };
    cui_push_id_int(ui, 7000 + which);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        if (kit_switch(ui, "only", l->only)) l->only = !l->only;
        kit_text(ui, yc_tr(only_tr[which]), .fill = true);
    }
    if (l->only) {
        const known_set *k = known(which, root);
        static const char *rows[KNOWN_MAX + RF_LIST_MAX];
        int n = 0;
        for (int i = 0; i < l->n; i++)   /* ticked and not there (now): first, to be unticked */
            if (!k->n || !bsearch(l->name[i], k->name, (size_t)k->n, sizeof *k->name, by_name)) rows[n++] = l->name[i];
        for (int i = 0; i < k->n; i++) if (matches(k->name[i], l->query)) rows[n++] = k->name[i];
        if (k->n > 8) kit_search_field(ui, "find", l->query, sizeof l->query, TR(role_list_search), false, NULL);
        if (!n) kit_text(ui, yc_tr(none_tr[which]), .small = true, .tone = KIT_TONE_DIM, .fill = true);
        float h = (float)n * LIST_ROW;
        int first = 0, last = 0, flip = -1;
        if (n) cui_virtual_list(ui, "names", n, LIST_ROW, CUI_PX(h > LIST_HIGH ? LIST_HIGH : h), &first, &last) {
            for (int i = first; i < last; i++) {
                cui_push_id_int(ui, i);
                cui_row(ui, .width = CUI_FILL, .height = CUI_PX(LIST_ROW), .align = CUI_ALIGN_CENTER, .clip = true) {
                    bool on = ticked(l, rows[i]) >= 0, was = on;
                    kit_checkbox(ui, "it", rows[i], &on);
                    if (on != was) flip = i;
                }
                cui_pop_id(ui);
            }
        }
        if (flip >= 0) {   /* (after the rows: one of the list's own names may move) */
            int at = ticked(l, rows[flip]);
            if (at >= 0) { memmove(l->name[at], l->name[at + 1], (size_t)(l->n - at - 1) * sizeof l->name[0]); l->n--; }
            else if (l->n < RF_LIST_MAX) yb_snprintf(l->name[l->n++], sizeof l->name[0], "%s", rows[flip]);
        }
        if (!l->n && k->n) kit_text(ui, TR(role_list_empty), .small = true, .tone = KIT_TONE_WARNING, .fill = true);
    }
    cui_pop_id(ui);
}

void rf_lists(cui_ctx *ui, rf_form *f, int64_t root) {
    one_list(ui, &f->skills, 0, root);
    one_list(ui, &f->mcp, 1, root);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        if (kit_switch(ui, "rf-mcp-only", f->mcp_only)) f->mcp_only = !f->mcp_only;
        kit_text(ui, TR(role_mcp_not_own), .fill = true);
    }
}

bool rf_more(cui_ctx *ui, const char *id, bool *open) {
    float fold;
    if (kit_group(ui, id, *open, &fold, .title = TR(role_more), .box = KIT_NO_BOX, .flush = true) == KIT_HIT_ROW) *open = !*open;
    char body[48];
    yb_snprintf(body, sizeof body, "%s-body", id);
    float h = cui_get_rect(ui, cui_make_id(ui, body)).h;   /* (as laid out last: its own height, whatever is unfolded in it) */
    if (!kit_fold_begin(ui, fold, *open, h > 0 ? h : 200)) return false;
    cui_column_begin(ui, &(cui_box){ .id = body, .width = CUI_FILL, .gap = 10, .pad_left = KIT_LEVEL_PAD(0) });
    return true;
}
void rf_more_end(cui_ctx *ui) { cui_box_end(ui); kit_fold_end(ui); }
