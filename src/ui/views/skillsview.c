/* The settings' Skills page (batch 8 step 4, docs/design/roles/skills.md J30): every skill on disk (the shared
 * folder, each agent's, the project's), who sees it (its agents' marks), a link or not. RK_SKILLS for the folder the
 * window is on, decoded again only when its version changes; the search over names and descriptions and the agent
 * filter above the list (outside its scroll), the list built only where it is seen (cui_virtual_list). */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define SKILLS_SHOWN 512   /* YC_SKILLS_MAX */
#define SKILL_ROW 46.0f

typedef struct { char name[96], desc[300], path[300], full[1024], agents[160], reported[160], source[64]; bool link, ours, off, scanned; } skill_row;

static struct {
    uint64_t ver;
    int64_t root;
    skill_row *rows;
    int n, more;
    char query[96];
    int agent;          /* the filter: -1 all, else M.agents' index */
    int shown[SKILLS_SHOWN], nshown;
    char shown_key[160];
} SK = { .agent = -1 };

static void home_short(const char *path, char *out, size_t cap) {
    const char *home = yb_home_dir();
    size_t hn = home ? strlen(home) : 0;
    char full[1200];
    if (hn && !strncmp(path, home, hn) && path[hn] == '/') yb_snprintf(full, sizeof full, "~%s", path + hn);
    else yb_snprintf(full, sizeof full, "%s", path);
    size_t n = strlen(full);
    if (n <= 60) yb_snprintf(out, cap, "%s", full);
    else yb_snprintf(out, cap, "%.*s\xe2\x80\xa6%s", (int)yb_utf8_cut(full, n, 24), full, full + yb_utf8_ceil(full, n, n - 32));
}

static void decode(const ui_res *r) {
    if (!r->blob || r->ver == SK.ver) return;
    SK.ver = r->ver;
    if (!SK.rows && !(SK.rows = calloc(SKILLS_SHOWN, sizeof *SK.rows))) abort();
    SK.n = 0;
    SK.shown_key[0] = 0;   /* (the filtered list again) */
    yyjson_doc *d = yyjson_read(r->blob, r->n, 0);
    yyjson_val *root = yyjson_doc_get_root(d), *o;
    size_t i, n;
    yyjson_arr_foreach(yyjson_obj_get(root, "skills"), i, n, o) {
        if (SK.n == SKILLS_SHOWN) break;
        skill_row *x = &SK.rows[SK.n++];
        const char *s;
        yb_snprintf(x->name, sizeof x->name, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "name"))) ? s : "");
        yb_snprintf(x->desc, sizeof x->desc, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "description"))) ? s : "");
        home_short((s = yyjson_get_str(yyjson_obj_get(o, "path"))) ? s : "", x->path, sizeof x->path);
        yb_snprintf(x->full, sizeof x->full, "%s", s ? s : "");
        x->ours = yyjson_is_true(yyjson_obj_get(o, "ours"));
        yb_snprintf(x->agents, sizeof x->agents, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "agents"))) ? s : "");
        x->link = yyjson_is_true(yyjson_obj_get(o, "link"));
        x->off = yyjson_is_true(yyjson_obj_get(o, "off"));   /* J32 */
        yb_snprintf(x->reported, sizeof x->reported, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "reported"))) ? s : "");   /* J30: who said it has it */
        yb_snprintf(x->source, sizeof x->source, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "source"))) ? s : "");
        x->scanned = (s = yyjson_get_str(yyjson_obj_get(o, "dirs"))) && *s;   /* found in a folder (not only an agent's report) */
    }
    SK.more = (int)yyjson_get_int(yyjson_obj_get(root, "more"));
    yyjson_doc_free(d);
}

static bool icontains(const char *s, const char *q) {   /* (strcasestr is not everywhere) */
    size_t n = strlen(q);
    for (; *s; s++) if (!strncasecmp(s, q, n)) return true;
    return false;
}

static bool has_agent(const char *list, const char *id) {
    size_t n = strlen(id);
    for (const char *p = list; (p = strstr(p, id)); p += n) if ((p == list || p[-1] == ',') && (p[n] == ',' || !p[n])) return true;
    return false;
}

static void filter(void) {   /* the rows the search and the filter keep, again only when they change */
    char key[160];
    yb_snprintf(key, sizeof key, "%llu\t%s\t%d", (unsigned long long)SK.ver, SK.query, SK.agent);
    if (!strcmp(key, SK.shown_key)) return;
    yb_snprintf(SK.shown_key, sizeof SK.shown_key, "%s", key);
    SK.nshown = 0;
    const char *aid = SK.agent >= 0 && SK.agent < M.nagents ? M.agents[SK.agent].id : NULL;
    for (int i = 0; i < SK.n; i++) {
        const skill_row *x = &SK.rows[i];
        if (aid && !has_agent(x->agents, aid)) continue;
        if (SK.query[0] && !icontains(x->name, SK.query) && !icontains(x->desc, SK.query)) continue;
        SK.shown[SK.nshown++] = i;
    }
}

static void add_button(cui_ctx *ui);

static void skill_line(cui_ctx *ui, const skill_row *x) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(SKILL_ROW), .gap = 10, .align = CUI_ALIGN_CENTER, .pad_x = 8) {
        cui_column(ui, .width = CUI_FILL, .gap = 2) {
            kit_text(ui, x->name, .medium = true, .nowrap = true, .fill = true);
            char sub[640], rep[200] = "";
            if (x->reported[0]) {   /* J30: the agents that said they have it (one only an agent knows: no folder here) */
                char names[120] = "", copy[160];
                yb_snprintf(copy, sizeof copy, "%s", x->reported);
                for (char *tok = strtok(copy, ","); tok; tok = strtok(NULL, ",")) {
                    const ui_agent *a = model_agent(tok);
                    size_t k = strlen(names);
                    yb_snprintf(names + k, sizeof names - k, "%s%s", k ? ", " : "", a && a->name ? a->name : tok);
                }
                if (x->source[0]) TRF(rep, sizeof rep, skills_reported_from, TS("who", names), TS("source", x->source));
                else TRF(rep, sizeof rep, skills_reported_by, TS("who", names));
            }
            yb_snprintf(sub, sizeof sub, "%s%s%s%s%s", x->desc, x->desc[0] && (x->path[0] || rep[0]) ? " \xc2\xb7 " : "", x->path, x->path[0] && rep[0] ? " \xc2\xb7 " : "", rep);
            kit_text(ui, sub, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true);
        }
        char copy[160];   /* who sees it: their marks */
        yb_snprintf(copy, sizeof copy, "%s", x->agents);
        int k = 0;
        for (char *tok = strtok(copy, ","); tok && k < 6; tok = strtok(NULL, ","), k++) {   /* (marks only: the text keeps its room) */
            cui_push_id_int(ui, k);
            kit_chip(ui, "who", .label = "", .brand = tok, .inert = true);
            cui_pop_id(ui);
        }
        if (x->link) kit_text(ui, TR(skills_link), .small = true, .tone = KIT_TONE_MUTED);
        if (!M.core.remote && x->full[0] && kit_icon_button(ui, CUI_ICON_FOLDER_OPEN, TR(storage_show))) ui_cmd(CMD_REVEAL, 0, 0, x->full, NULL, 0, 0);
        if (x->ours && kit_icon_button(ui, CUI_ICON_REFRESH_CW, TR(skills_update))) {   /* git pull, its diff shown first (a folder copied in: refused, said) */
            yc_msg *m = yc_msg_new(CMD_SKILL);
            m->i1 = YC_SKILL_UPDATE;
            m->s1 = yb_strdup(x->name);
            yc_core_send(m);
        }
        if (x->ours && kit_icon_button(ui, CUI_ICON_TRASH_2, TR(skills_remove))) cui_popover_open(ui, "remove-ask");   /* only ycode's own (and its links) */
        if (x->ours && kit_confirm(ui, "remove-ask", .title = TRS(skills_remove_title, TS("name", x->name)), .description = TR(skills_remove_desc), .action = TR(skills_remove))) {
            yc_msg *m = yc_msg_new(CMD_SKILL);
            m->i1 = YC_SKILL_REMOVE;
            m->s1 = yb_strdup(x->name);
            yc_core_send(m);
        }
        if (kit_switch(ui, "on", !x->off)) ui_skill_test_enable(x->name, x->off);   /* J32: for every session from now on */
    }
}

/* ---- J31: adding one (its source, where), its confirmation (its SKILL.md, its files: scripts marked, where it goes) ---- */
#define STAGED_FILES 300
static struct {
    bool add_open, focus, project;
    int role;                          /* J33: 0 everyone, else the roles' index + 1 (its own folder) */
    char source[1024];
    bool staged;                       /* one waits for its confirmation */
    bool update;                       /* it is an update: md its diff, files the ones it changes */
    bool replace_links;                /* the "#link" lines' links (a Claude folder's, pointing elsewhere) replaced: unticked first */
    char tmp[1024], name[96], where[1024], *md;
    char *files;                       /* "path \t 1" lines */
} AD;

void ui_skill_staged(const yc_msg *m) {
    free(AD.md); free(AD.files);
    AD.staged = true;
    AD.update = m->i2 == 1;
    yb_snprintf(AD.tmp, sizeof AD.tmp, "%s", m->s1 ? m->s1 : "");
    yb_snprintf(AD.name, sizeof AD.name, "%s", m->s2 ? m->s2 : "");
    yb_snprintf(AD.where, sizeof AD.where, "%s", m->s4 ? m->s4 : "");
    AD.md = yb_strdup(m->s3 ? m->s3 : "");
    AD.files = m->blob ? yb_strndup(m->blob, m->nblob) : yb_strdup("");
    AD.replace_links = false;
}

static void confirm(bool install) {
    if (AD.update && !install) { AD.staged = false; return; }   /* (an update not wanted: nothing to take back) */
    yc_msg *m = yc_msg_new(CMD_SKILL);
    m->i1 = AD.update ? YC_SKILL_UPDATE_APPLY : install ? YC_SKILL_INSTALL : YC_SKILL_DISCARD;
    m->s1 = yb_strdup(AD.tmp);
    m->i2 = install && AD.replace_links;   /* J31: the links elsewhere replaced, as ticked */
    yc_core_send(m);
    AD.staged = false;
}

void ui_skill_dialogs(cui_ctx *ui) {
    if (AD.add_open) {
        kit_dialog(ui, TR(skills_add_title), &AD.add_open, .size = KIT_DIALOG_FORM, .description = TR(skills_add_desc)) {
            int f = kit_input(ui, "skill-source", AD.source, sizeof AD.source, .framed = true, .autofocus = AD.focus, .placeholder = TR(skills_add_hint));
            AD.focus = false;
            const ui_role *roles;
            int nr = ui_who(&roles);   /* (a bot has skills of its own as a role has) */
            if (AD.role > nr) AD.role = 0;
            if (!AD.role && kit_form_switch(ui, "skill-project", TR(skills_add_project), NULL, AD.project)) AD.project = !AD.project;
            if (nr) cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {   /* J33: only a role's, a bot's */
                kit_text(ui, TR(skills_add_for), .fill = true);
                const char *labels[33];
                int k = 0;
                labels[k++] = TR(skills_add_everyone);
                for (int i = 0; i < nr && k < 33; i++) labels[k++] = roles[i].name;
                kit_select(ui, "skill-role", labels, k, &AD.role, 200);
            }
            kit_dialog_footer(ui) {
                if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) AD.add_open = false;
                if ((kit_button(ui, "Fetch", TR(skills_add_fetch), KIT_BUTTON_PRIMARY, AD.source[0] != 0) || (f & CUI_SUBMITTED)) && AD.source[0]) {
                    ui_skill_test_add_for(AD.source, !AD.role && AD.project, AD.role && AD.role <= nr ? roles[AD.role - 1].id : NULL);
                    AD.add_open = false;
                }
            }
        }
    }
    if (!AD.staged) return;
    bool open = true;
    char title[160];
    if (AD.update) TRF(title, sizeof title, skills_update_title, TS("name", AD.name));
    else TRF(title, sizeof title, skills_confirm_title, TS("name", AD.name));
    kit_dialog(ui, title, &open, .size = KIT_DIALOG_WIDE, .fill = true, .description = AD.update ? TR(skills_update_desc) : TR(skills_confirm_desc)) {
        cui_scroll(ui, .id = "skill-md", .width = CUI_FILL, .height = CUI_FILL, .fade_edges = true) {   /* what it says; beside it, what it puts where */
            cui_column(ui, .width = CUI_FILL, .gap = 8, .pad_x = KIT_DIALOG_PAD, .pad_y = 16) {
                kit_text(ui, AD.update ? TR(skills_update_diff) : "SKILL.md", .small = true, .medium = true);
                kit_text(ui, AD.md, .small = true, .mono = true, .fill = true);
            }
        }
        cui_box(ui, .width = CUI_PX(1), .height = CUI_FILL, .bg = kit_c(kit_pal()->popup_rule)) {}
        cui_scroll(ui, .id = "skill-files", .width = CUI_PX(KIT_DIALOG_SIDE), .height = CUI_FILL, .fade_edges = true) cui_column(ui, .width = CUI_FILL, .gap = 8, .pad_x = KIT_DIALOG_PAD, .pad_y = 16) {
        char where[1200];
        if (AD.update) TRF(where, sizeof where, skills_update_where, TS("path", AD.where));
        else TRF(where, sizeof where, skills_confirm_where, TS("path", AD.where));
        kit_text(ui, where, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
        kit_text(ui, AD.update ? TR(skills_update_files) : TR(skills_confirm_files), .small = true, .medium = true);
        int scripts = 0, k = 0, links = 0;
        for (const char *p = AD.files; p && *p && k < STAGED_FILES; k++) {   /* the scripts first: they are what an agent may run */
            const char *e = strchr(p, '\n');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            if (n > 6 && !strncmp(p, "#link\t", 6)) { k--; links++; p = e ? e + 1 : p + n; continue; }   /* (below) */
            if (n > 2 && p[n - 1] == '1') {   /* a script: marked */
                char nm[340];
                yb_snprintf(nm, sizeof nm, "%s  %.*s", TR(skills_script), (int)(n - 2 < 300 ? n - 2 : 300), p);
                cui_push_id_int(ui, k);
                kit_text(ui, nm, .small = true, .mono = true, .tone = KIT_TONE_WARNING);
                cui_pop_id(ui);
                scripts++;
            }
            p = e ? e + 1 : p + n;
        }
        int others = k - scripts;
        if (others > 0) kit_text(ui, TRS(skills_confirm_others, TN("n", others)), .small = true, .tone = KIT_TONE_MUTED);
        for (const char *p = AD.files; links && p && *p;) {   /* a same-named link in a Claude folder pointing elsewhere: replace it? */
            const char *e = strchr(p, '\n');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            if (n > 6 && !strncmp(p, "#link\t", 6)) {
                char line[1200], at[600] = "", to[600] = "";
                yb_snprintf(line, sizeof line, "%.*s", (int)(n - 6 < sizeof line - 1 ? n - 6 : sizeof line - 1), p + 6);
                char *tab = strchr(line, '\t');
                if (tab) { *tab = 0; home_short(line, at, sizeof at); home_short(tab + 1, to, sizeof to); }
                char txt[1400];
                TRF(txt, sizeof txt, skills_link_elsewhere, TS("at", at), TS("to", to));
                kit_text(ui, txt, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
            }
            p = e ? e + 1 : p + n;
        }
        if (links) kit_checkbox(ui, "replace-links", TR(skills_replace_links), &AD.replace_links);
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) confirm(false);
            if (kit_button(ui, "Install", AD.update ? TR(skills_update_apply) : TR(skills_install), KIT_BUTTON_PRIMARY, true)) confirm(true);
        }
    }
    if (!open && AD.staged) confirm(false);   /* (closed: not installed) */
}

/* self test */
void ui_skill_test_add(const char *source, bool project) { ui_skill_test_add_for(source, project, NULL); }
void ui_skill_test_enable(const char *name, bool on) {
    yc_msg *m = yc_msg_new(CMD_SKILL);
    m->i1 = YC_SKILL_ENABLE;
    m->s1 = yb_strdup(name);
    m->i2 = on;
    yc_core_send(m);
}
bool ui_skill_test_row(const char *name, char *reported, size_t cap, bool *folder) {   /* self test: a row of the table, who reported it */
    for (int i = 0; i < SK.n; i++)
        if (!strcmp(SK.rows[i].name, name)) { yb_snprintf(reported, cap, "%s", SK.rows[i].reported); *folder = SK.rows[i].full[0] != 0; return true; }
    return false;
}
bool ui_skill_test_off(const char *name) { for (int i = 0; i < SK.n; i++) if (!strcmp(SK.rows[i].name, name)) return SK.rows[i].off; return false; }
void ui_skill_test_add_for(const char *source, bool project, const char *role) {
    yc_msg *m = yc_msg_new(CMD_SKILL);
    m->i1 = YC_SKILL_STAGE;
    m->s1 = yb_strdup(source);
    m->s2 = role ? yb_strdup(role) : NULL;
    m->i2 = project;
    m->ver = (uint64_t)model_current_root();
    yc_core_send(m);
}
const char *ui_skill_test_update_diff(void) { return AD.staged && AD.update ? AD.md : NULL; }   /* self test: an update offered, its diff */
bool ui_skill_test_staged(char *name, size_t cap) { if (AD.staged) yb_snprintf(name, cap, "%s", AD.name); return AD.staged; }
void ui_skill_test_confirm(bool install) { if (AD.staged) confirm(install); }
int ui_skill_test_links_asked(void) {   /* self test: the staged one's "#link" lines (links elsewhere asked about) */
    int n = 0;
    for (const char *p = AD.staged ? AD.files : NULL; p && (p = strstr(p, "#link\t")); p += 6) n++;
    return n;
}
void ui_skill_test_replace_links(bool on) { AD.replace_links = on; }

void ui_skills_page(cui_ctx *ui) {
    int64_t root = model_current_root();
    const ui_res *r = ui_res_use((yc_rkey){ RK_SKILLS, root, 0, NULL }, YC_PRIO_VISIBLE);
    if (root != SK.root) { SK.root = root; SK.ver = 0; }
    decode(r);
    kit_text(ui, TR(skills_page_desc), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    cui_gap(ui, 8);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {   /* (outside the list's scroll: always seen) */
        cui_box(ui, .width = CUI_FILL) { kit_search_field(ui, "skills-search", SK.query, sizeof SK.query, TR(skills_search), false, NULL); }
        cui_box(ui, .width = CUI_PX(180)) {
            const char *label = SK.agent >= 0 && SK.agent < M.nagents && M.agents[SK.agent].name ? M.agents[SK.agent].name : TR(skills_all_agents);
            kit_select_field(ui, "skills-agent", label) {
                if (kit_menu_item(ui, TR(skills_all_agents), .checked = SK.agent < 0)) SK.agent = -1;
                for (int i = 0; i < M.nagents; i++) {
                    if (M.agents[i].disabled) continue;
                    cui_push_id_int(ui, i);
                    if (kit_menu_item(ui, M.agents[i].name ? M.agents[i].name : M.agents[i].id, .brand = M.agents[i].id, .checked = SK.agent == i)) SK.agent = i;
                    cui_pop_id(ui);
                }
            }
        }
    }
    cui_gap(ui, 8);
    add_button(ui);
    cui_gap(ui, 8);
    if (ui_res_wait(ui, r, "skills-wait", 6, SKILL_ROW, 0)) return;
    filter();
    if (!SK.nshown) { kit_text(ui, SK.n ? TR(skills_none_match) : TR(skills_none), .tone = KIT_TONE_MUTED, .fill = true); return; }
    float h = (float)SK.nshown * SKILL_ROW;
    if (h > 520) h = 520;   /* (as high as its rows, at most this: the page scrolls around it) */
    int first = 0, last = 0;
    cui_virtual_list(ui, "skills", SK.nshown, SKILL_ROW, CUI_PX(h), &first, &last) {
        for (int k = first; k < last; k++) {
            cui_push_id_int(ui, k);
            skill_line(ui, &SK.rows[SK.shown[k]]);
            cui_pop_id(ui);
        }
    }
    if (SK.more) kit_text(ui, TRS(skills_more, TN("n", SK.more)), .small = true, .tone = KIT_TONE_MUTED);
}

static void add_button(cui_ctx *ui) { if (kit_button(ui, "skill-add", TR(skills_add), KIT_BUTTON_NEUTRAL, true)) { AD.add_open = AD.focus = true; AD.source[0] = 0; } }

int ui_skills_test(void) {   /* self test: the skills listed from the folders (an agent's report alone: not counted, J30) */
    int n = 0;
    for (int i = 0; i < SK.n; i++) n += SK.rows[i].scanned;
    return n;
}
