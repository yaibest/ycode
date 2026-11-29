/* "Import sessions" (research/ycode-竞品差距与借鉴.html 8): the sessions Claude Code and Codex kept
 * themselves (RK_IMPORTS, the core reads the files), newest first, searchable by title and folder; one
 * imported becomes a thread whose next message goes on with that session. A session whose folder is no
 * project yet asks for the folder's trust first (actions.c), as adding a project does. */
#include "ui/ui_internal.h"
#include "ui/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define IMPORT_ROWS 200   /* the core lists at most as many (import_scan.c IMPORT_LIST) */

typedef struct { const char *agent, *session, *folder, *title, *file; int64_t mtime, thread; } import_row;

static struct {
    bool open;
    char query[128];
    import_row rows[IMPORT_ROWS];
    char *text;            /* the rows point into it */
    int n;
    uint64_t ver;
    int64_t imported;      /* self test: the last one asked for */
} V;

void ui_import_open(void) { V.open = true; V.query[0] = 0; }
void ui_import_open_set(bool open) { V.open = open; }
int64_t ui_import_marked(const char *session) {   /* self test: the thread a listed session was imported as, 0 none */
    for (int i = 0; i < V.n; i++) if (!strcmp(V.rows[i].session, session)) return V.rows[i].thread;
    return -1;
}
bool ui_import_is_open(void) { return V.open; }

static void parse(const ui_res *r) {
    if (r->ver == V.ver && V.text) return;
    V.ver = r->ver;
    free(V.text);
    V.text = r->blob ? yc_strdup(r->blob) : NULL;
    V.n = 0;
    for (char *line = V.text; line && *line && V.n < IMPORT_ROWS;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *f[7];
        int k = 0;
        for (char *s = line; k < 7; k++) {
            f[k] = s;
            char *tab = strchr(s, '\t');
            if (!tab) { k++; break; }
            *tab = 0;
            s = tab + 1;
        }
        if (k == 7) V.rows[V.n++] = (import_row){ f[0], f[1], f[3], f[4], f[5], atoll(f[2]), atoll(f[6]) };
        line = nl ? nl + 1 : NULL;
    }
}

static bool has(const char *s, const char *q) {
    size_t n = strlen(q);
    for (; *s; s++) {
        size_t k = 0;
        while (k < n && s[k] && (s[k] | 32) == (q[k] | 32)) k++;
        if (k == n) return true;
    }
    return !n;
}

/* the project for a folder: its own, else the nearest one holding it (as the core picks) */
static const ui_project *project_for(const char *folder) {
    const ui_project *best = NULL;
    size_t best_len = 0;
    for (int i = 0; i < M.nprojects; i++) {
        const ui_project *p = &M.projects[i];
        size_t n = strlen(p->path);
        if (!strncmp(folder, p->path, n) && (folder[n] == 0 || folder[n] == '/') && n > best_len) { best = p; best_len = n; }
    }
    return best;
}

void ui_import_send(const char *file, const char *agent, const char *folder, const char *session) {
    yc_msg *m = yc_msg_new(CMD_IMPORT_THREAD);
    m->s1 = yc_strdup(file);
    m->s2 = yc_strdup(agent);
    m->s3 = yc_strdup(folder);
    m->s4 = yc_strdup(session);
    yc_core_send(m);
}

static void import(const import_row *r) {
    const ui_project *p = project_for(r->folder);
    if (!p) { ui_trust_then_import(r->folder, r->file, r->agent, r->session); return; }   /* the folder trusted first */
    M.select_next_new = p->id;   /* the thread it becomes is shown */
    ui_import_send(r->file, r->agent, r->folder, r->session);
    V.imported++;
}

/* self test: the newest listed imported, as its button */
int ui_import_test(bool go) {
    const ui_res *r = ui_res_peek(ui_rkey(RK_IMPORTS, 0));
    if (r && r->state == RS_READY) parse(r);
    if (go && V.n) import(&V.rows[0]);
    return V.n;
}

static void ago(int64_t then, char *out, size_t cap) {
    long d = (long)(time(NULL) - then);
    if (then <= 0) out[0] = 0;
    else if (d < 60) snprintf(out, cap, "%s", TR(sidebar_ago_now));
    else if (d < 3600) TRF(out, cap, sidebar_ago_minutes, TN("n", d / 60));
    else if (d < 86400) TRF(out, cap, sidebar_ago_hours, TN("n", d / 3600));
    else if (d < 7 * 86400) TRF(out, cap, sidebar_ago_days, TN("n", d / 86400));
    else TRF(out, cap, sidebar_ago_weeks, TN("n", d / (7 * 86400)));
}

#define IMPORT_ROW_H 52.0f     /* a row: its title and its folder and age */
#define IMPORT_ROWS_MAX 4096   /* rows matched for the list (the core lists 200) */

static void row(cui_ctx *ui, const import_row *r, int i) {
    cui_push_id_int(ui, i);
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_x = 8, .pad_y = 6) {
        const ui_agent *a = model_agent(r->agent);
        kit_chip(ui, "agent", .label = a ? a->name : r->agent, .brand = r->agent, .inert = true);
        cui_column(ui, .width = CUI_FILL, .gap = 2) {
            kit_text(ui, r->title[0] ? r->title : r->session, .medium = true, .nowrap = true, .fill = true);
            char when[48], meta[1200];
            ago(r->mtime, when, sizeof when);
            snprintf(meta, sizeof meta, "%s  ·  %s", r->folder, when);
            kit_text(ui, meta, .small = true, .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true);
        }
        if (r->thread > 0) {
            if (kit_button(ui, "open", TR(import_open), KIT_BUTTON_GHOST, true)) { ui_select_thread(r->thread); V.open = false; }
        } else if (kit_button(ui, "import", TR(import_one), KIT_BUTTON_NEUTRAL, true)) import(r);
    }
    cui_pop_id(ui);
}

void ui_import_dialog(cui_ctx *ui) {
    if (!V.open) return;
    const ui_res *r = ui_res_use(ui_rkey(RK_IMPORTS, 0), YC_PRIO_VISIBLE);
    if (r->state == RS_READY) parse(r);
    kit_modal(ui, "import", &V.open, .width = 640, .height = 560) {
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 16, .gap = 10) {
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER) {
                kit_text(ui, TR(import_title), .medium = true, .fill = true);
                if (kit_tool(ui, "import-close", KIT_TOOL_CLOSE, false, true, 0, TR(settings_close), UI_BUTTON, UI_BUTTON)) V.open = false;
            }
            kit_text(ui, TR(import_desc), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
            kit_search_field(ui, "import-search", V.query, sizeof V.query, TR(import_search), true, NULL);
            if (r->state != RS_READY && !V.text) {
                kit_skeleton(ui, "import-loading", 6, 40, 0, KIT_AT_ONCE(r->loading_since));
            } else if (!V.n) {
                kit_empty(ui, TR(import_none), NULL, TR(import_none_desc), NULL);
            } else {
                /* only the rows in view built (cui_virtual_list), over the ones the search keeps */
                static int match[IMPORT_ROWS_MAX];
                int nm = 0, first = 0, last = 0;
                for (int i = 0; i < V.n && nm < IMPORT_ROWS_MAX; i++)
                    if (has(V.rows[i].title, V.query) || has(V.rows[i].folder, V.query)) match[nm++] = i;
                if (!nm) kit_text(ui, TR(import_no_match), .small = true, .tone = KIT_TONE_MUTED);
                else cui_virtual_list(ui, "import-list", nm, IMPORT_ROW_H, CUI_FILL, &first, &last) {
                    for (int k = first; k < last; k++)
                        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(IMPORT_ROW_H)) { row(ui, &V.rows[match[k]], match[k]); }
                }
            }
        }
    }
}
