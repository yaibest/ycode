/* The settings' Skills page (batch 8 step 4, docs/design/roles/skills.md J30): every skill on disk (the shared
 * folder, each agent's, the project's), who sees it (its agents' marks), a link or not. RK_SKILLS for the folder the
 * window is on, decoded again only when its version changes; the search over names and descriptions and the agent
 * filter above the list (outside its scroll), the list built only where it is seen (cui_virtual_list). */
#include "ui/ui_internal.h"
#include "ui/res.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define SKILLS_SHOWN 512   /* YC_SKILLS_MAX */
#define SKILL_ROW 46.0f

typedef struct { char name[96], desc[300], path[300], agents[160]; bool link; } skill_row;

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
    const char *home = getenv("HOME");
    size_t hn = home ? strlen(home) : 0;
    char full[1200];
    if (hn && !strncmp(path, home, hn) && path[hn] == '/') snprintf(full, sizeof full, "~%s", path + hn);
    else snprintf(full, sizeof full, "%s", path);
    size_t n = strlen(full);
    if (n <= 60) snprintf(out, cap, "%s", full);
    else snprintf(out, cap, "%.24s\xe2\x80\xa6%s", full, full + n - 32);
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
        snprintf(x->name, sizeof x->name, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "name"))) ? s : "");
        snprintf(x->desc, sizeof x->desc, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "description"))) ? s : "");
        home_short((s = yyjson_get_str(yyjson_obj_get(o, "path"))) ? s : "", x->path, sizeof x->path);
        snprintf(x->agents, sizeof x->agents, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "agents"))) ? s : "");
        x->link = yyjson_is_true(yyjson_obj_get(o, "link"));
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
    snprintf(key, sizeof key, "%llu\t%s\t%d", (unsigned long long)SK.ver, SK.query, SK.agent);
    if (!strcmp(key, SK.shown_key)) return;
    snprintf(SK.shown_key, sizeof SK.shown_key, "%s", key);
    SK.nshown = 0;
    const char *aid = SK.agent >= 0 && SK.agent < M.nagents ? M.agents[SK.agent].id : NULL;
    for (int i = 0; i < SK.n; i++) {
        const skill_row *x = &SK.rows[i];
        if (aid && !has_agent(x->agents, aid)) continue;
        if (SK.query[0] && !icontains(x->name, SK.query) && !icontains(x->desc, SK.query)) continue;
        SK.shown[SK.nshown++] = i;
    }
}

static void skill_line(cui_ctx *ui, const skill_row *x) {
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(SKILL_ROW), .gap = 10, .align = CUI_ALIGN_CENTER, .pad_x = 8) {
        cui_column(ui, .width = CUI_FILL, .gap = 2) {
            kit_text(ui, x->name, .medium = true, .nowrap = true, .fill = true);
            char sub[640];
            snprintf(sub, sizeof sub, "%s%s%s", x->desc, x->desc[0] ? " \xc2\xb7 " : "", x->path);
            kit_text(ui, sub, .small = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
        }
        char copy[160];   /* who sees it: their marks */
        snprintf(copy, sizeof copy, "%s", x->agents);
        int k = 0;
        for (char *tok = strtok(copy, ","); tok && k < 6; tok = strtok(NULL, ","), k++) {   /* (marks only: the text keeps its room) */
            cui_push_id_int(ui, k);
            kit_chip(ui, "who", .label = "", .brand = tok, .inert = true);
            cui_pop_id(ui);
        }
        if (x->link) kit_text(ui, TR(skills_link), .small = true, .tone = KIT_TONE_DIM);
    }
}

void ui_skills_page(cui_ctx *ui) {
    int64_t root = model_current_root();
    const ui_res *r = ui_res_use((yc_rkey){ RK_SKILLS, root, 0, NULL }, YC_PRIO_VISIBLE);
    if (root != SK.root) { SK.root = root; SK.ver = 0; }
    decode(r);
    kit_text(ui, TR(skills_page_desc), .small = true, .tone = KIT_TONE_DIM, .fill = true);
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
    if (!r->blob) { kit_skeleton(ui, "skills-wait", 6, SKILL_ROW, 0, KIT_AT_ONCE(cui_time(ui))); return; }
    filter();
    if (!SK.nshown) { kit_text(ui, SK.n ? TR(skills_none_match) : TR(skills_none), .tone = KIT_TONE_DIM, .fill = true); return; }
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
    if (SK.more) kit_text(ui, TRS(skills_more, TN("n", SK.more)), .small = true, .tone = KIT_TONE_DIM);
}

int ui_skills_test(void) { return SK.n; }   /* self test: the skills listed */
