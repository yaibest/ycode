/* A bot's settings (batch 21, docs/design/bot/assistant.md BT8), in its page's panel: its name and avatar; who it is; what it runs
 * on; its permission; the projects it works in; who can reach it (its channels: botchannels.c, each change at once); whether it
 * has a look by itself (BR7); more: a
 * run's caps, going on after a restart, the skills and MCP servers it is held to, and, when it has not full access, auto mode
 * and what is still asked. Save, outside the scroll, sends its record (CMD_ROLE, "bot:<n>"), its limits (CMD_BOT_LIMITS) and
 * its projects (CMD_BOT_PROJECTS). Changed elsewhere meanwhile (its agent in the header, itself): taken again unless edited. */
#include "ui/ui_internal.h"
#include "ui/views/roleform.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define PJ_MAX 256         /* as the core keeps (BOT_PROJECTS_MAX); past it no more are ticked */
#define ASK_CAP (32 * 201) /* the "still ask" lines (the core keeps 32 of 200 bytes) */

typedef struct {
    rf_form f;
    bool automatic, resume, look;
    int turns, minutes, tokens_k;
    char ask[ASK_CAP], mode[65];
    bool pj_all;
    int64_t pj_ids[PJ_MAX];
    int pj_n;
} edits;

static struct {
    int64_t bot;
    uint64_t ver;              /* RK_ROLES' as looked at last */
    char *limits;              /* the bot's limits as looked at last */
    edits e, base;             /* as edited; as last taken or sent (compared: anything to save) */
    char *base_text;           /* the same said as it would be sent (a version of the core's come: edited, or to be taken again) */
    bool more, auto_ask, token_set, del_ask;
    char pj_query[64];
    double wait_since;         /* placeholders since, 0 none: the roles are here, this bot's own not yet */
    int test_scroll;           /* self test: frames its body is kept at its end */
} BS;

/* ---- taken and sent ---- */
static char *limits_json(void) {
    const edits *e = &BS.e;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *ask = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_bool(d, o, "auto", e->automatic);
    for (const char *p = e->ask; *p;) {
        size_t n = strcspn(p, "\n"), len = n;
        const char *s = p;
        while (len && (s[len - 1] == ' ' || s[len - 1] == '\r')) len--;
        while (len && *s == ' ') { s++; len--; }
        if (len) yyjson_mut_arr_add_strncpy(d, ask, s, len);
        p += n;
        if (*p) p++;
    }
    yyjson_mut_obj_add_val(d, o, "still_ask", ask);
    yyjson_mut_obj_add_bool(d, o, "resume", e->resume);
    yyjson_mut_obj_add_bool(d, o, "look", e->look);
    yyjson_mut_obj_add_strcpy(d, o, "mode", e->mode);
    yyjson_mut_obj_add_int(d, o, "turns", e->turns);
    yyjson_mut_obj_add_int(d, o, "minutes", e->minutes);
    yyjson_mut_obj_add_int(d, o, "tokens_k", e->tokens_k);
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return s;
}

static char *projects_json(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *ids = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_bool(d, o, "all", BS.e.pj_all);
    for (int i = 0; i < BS.e.pj_n; i++) yyjson_mut_arr_add_sint(d, ids, BS.e.pj_ids[i]);
    yyjson_mut_obj_add_val(d, o, "ids", ids);
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return s;
}

static char *said(void) {
    char *r = rf_json(&BS.e.f, NULL), *l = limits_json(), *p = projects_json(), *s = yb_printf("%s\n%s\n%s", r, l, p);
    free(r); free(l); free(p);
    return s;
}

static void rebase(void) {   /* what is there now is what was taken or sent */
    memcpy(&BS.base, &BS.e, sizeof BS.base);   /* (whole, padding too: it is compared; its raw never followed) */
    free(BS.base_text);
    BS.base_text = said();
}

static bool take(const ui_bot *b) {   /* the core's into the fields; false: its record is not here yet */
    edits *e = &BS.e;
    if (!b->role || !rf_load(&e->f, b->role)) return false;
    yyjson_doc *d = b->limits ? yyjson_read(b->limits, strlen(b->limits), 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d), *arr, *x;
    size_t i, n, at = 0;
    e->automatic = yyjson_is_true(yyjson_obj_get(o, "auto"));
    e->resume = yyjson_is_true(yyjson_obj_get(o, "resume"));
    e->look = yyjson_is_true(yyjson_obj_get(o, "look"));
    const char *m = yyjson_get_str(yyjson_obj_get(o, "mode"));
    yb_snprintf(e->mode, sizeof e->mode, "%s", m && strcmp(m, "full") ? m : "");   /* ("full": as none said) */
    e->turns = (int)yyjson_get_int(yyjson_obj_get(o, "turns"));
    e->minutes = (int)yyjson_get_int(yyjson_obj_get(o, "minutes"));
    e->tokens_k = (int)yyjson_get_int(yyjson_obj_get(o, "tokens_k"));
    e->ask[0] = 0;
    arr = yyjson_obj_get(o, "still_ask");
    if (yyjson_is_arr(arr)) yyjson_arr_foreach(arr, i, n, x)
        if (yyjson_is_str(x) && at + yyjson_get_len(x) + 2 < sizeof e->ask) at += (size_t)yb_snprintf(e->ask + at, sizeof e->ask - at, "%s%s", at ? "\n" : "", yyjson_get_str(x));
    yyjson_val *pj = yyjson_obj_get(o, "projects");
    e->pj_all = !pj || yyjson_is_true(yyjson_obj_get(pj, "all"));   /* (never chosen: every project, BT3) */
    e->pj_n = 0;
    arr = yyjson_obj_get(pj, "ids");
    if (yyjson_is_arr(arr)) yyjson_arr_foreach(arr, i, n, x) if (e->pj_n < PJ_MAX && yyjson_get_sint(x) > 0) e->pj_ids[e->pj_n++] = yyjson_get_sint(x);
    yyjson_doc_free(d);
    rebase();
    return true;
}

static bool sync(const ui_bot *b) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_ROLES, 0, 0, NULL }, YC_PRIO_VISIBLE);
    bool other = BS.bot != b->id;
    if (other) { bool more = BS.more; BS.bot = 0; BS.more = more; BS.auto_ask = BS.del_ask = BS.token_set = false; BS.pj_query[0] = 0; }
    const char *lim = b->limits ? b->limits : "";
    if (!other && r->ver == BS.ver && BS.limits && !strcmp(BS.limits, lim)) return true;
    if (!other) {   /* something of the core's changed: taken, unless there are edits here */
        char *now = said();
        bool edited = strcmp(now, BS.base_text) != 0;
        free(now);
        if (edited) { BS.ver = r->ver; yb_replace(&BS.limits, lim); return true; }
    }
    if (!take(b)) return false;
    BS.bot = b->id;
    BS.ver = r->ver;
    yb_replace(&BS.limits, lim);
    return true;
}

static void save(void) {
    rf_send(&BS.e.f);
    yc_msg *m = yc_msg_new(CMD_BOT_LIMITS);
    m->ver = (uint64_t)BS.bot;
    m->s1 = limits_json();
    yc_core_send(m);
    m = yc_msg_new(CMD_BOT_PROJECTS);
    m->ver = (uint64_t)BS.bot;
    m->s1 = projects_json();
    yc_core_send(m);
    rebase();
}

/* ---- the projects it works in (J55): all, or those ticked (added and trusted here; not a bot's own folder) ---- */
#define PJ_ROW 30.0f
#define PJ_HIGH 240.0f   /* the list's height at most: past it it scrolls */

static bool pj_on(int64_t id) { for (int i = 0; i < BS.e.pj_n; i++) if (BS.e.pj_ids[i] == id) return true; return false; }
static void pj_flip(int64_t id) {
    edits *e = &BS.e;
    for (int i = 0; i < e->pj_n; i++) if (e->pj_ids[i] == id) { e->pj_ids[i] = e->pj_ids[--e->pj_n]; return; }
    if (e->pj_n < PJ_MAX) e->pj_ids[e->pj_n++] = id;
}

static bool holds(const char *s, const char *q) {
    size_t n = strlen(q);
    for (; s && *s; s++) if (!strncasecmp(s, q, n)) return true;
    return false;
}

static void home_short(const char *path, char *out, size_t cap) {   /* "~/..." for the home folder, the middle cut past 60 */
    const char *home = yb_home_dir();
    size_t hn = home ? strlen(home) : 0;
    char full[1200];
    if (hn && !strncmp(path, home, hn) && path[hn] == '/') yb_snprintf(full, sizeof full, "~%s", path + hn);
    else yb_snprintf(full, sizeof full, "%s", path);
    size_t n = strlen(full);
    if (n <= 60) yb_snprintf(out, cap, "%s", full);
    else yb_snprintf(out, cap, "%.*s\xe2\x80\xa6%s", (int)yb_utf8_cut(full, n, 24), full, full + yb_utf8_ceil(full, n, n - 32));
}

static void projects_field(cui_ctx *ui) {
    rf_label(ui, TR_role_projects);
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        if (kit_switch(ui, "bs-pj-all", BS.e.pj_all)) BS.e.pj_all = !BS.e.pj_all;
        kit_text(ui, TR(role_projects_all), .fill = true);
    }
    kit_text(ui, TR(role_projects_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    if (BS.e.pj_all) return;
    kit_search_field(ui, "bs-pj-search", BS.pj_query, sizeof BS.pj_query, TR(role_projects_search), false, NULL);
    static int order[1024];   /* the projects shown, M.projects' indexes (as many as the list holds: past it left out) */
    int n = 0;
    for (int i = 0; i < M.nprojects && n < (int)(sizeof order / sizeof order[0]); i++)
        if (!M.projects[i].bot && (!BS.pj_query[0] || holds(M.projects[i].name, BS.pj_query) || holds(M.projects[i].path, BS.pj_query))) order[n++] = i;
    if (!n) { kit_text(ui, TR(role_projects_none), .small = true, .tone = KIT_TONE_DIM, .fill = true); return; }
    float h = (float)n * PJ_ROW;
    if (h > PJ_HIGH) h = PJ_HIGH;
    int first = 0, last = 0;
    cui_virtual_list(ui, "bs-pj", n, PJ_ROW, CUI_PX(h), &first, &last) {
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

/* ---- more ---- */
static void switch_row(cui_ctx *ui, const char *id, int label, bool *v) {
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
        if (kit_switch(ui, id, *v)) *v = !*v;
        kit_text(ui, yc_tr(label), .fill = true);
    }
}

static void more(cui_ctx *ui, const ui_bot *b) {
    edits *e = &BS.e;
    struct { int label; int *v; int max, step; const char *id; } caps[] = {
        { TR_role_cap_turns, &e->turns, 1000, 5, "bs-cap-turns" }, { TR_role_cap_minutes, &e->minutes, 1440, 10, "bs-cap-minutes" },
        { TR_role_cap_tokens, &e->tokens_k, 100000000, 100, "bs-cap-tokens" } };
    for (size_t i = 0; i < sizeof caps / sizeof caps[0]; i++)
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, yc_tr(caps[i].label), .fill = true);
            kit_stepper(ui, caps[i].id, caps[i].v, 0, caps[i].max, caps[i].step);
        }
    kit_text(ui, TR(role_caps_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    switch_row(ui, "bs-resume", TR_role_resume, &e->resume);
    if (e->mode[0]) {   /* J51: not full access: what its mode asks, YCode may answer when nobody is there */
        kit_separator(ui);
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            if (kit_switch(ui, "bs-auto", e->automatic)) { if (e->automatic) e->automatic = false; else BS.auto_ask = true; }
            kit_text(ui, TR(role_auto), .fill = true);
        }
        if (BS.token_set) {
            char s[160];
            TRF(s, sizeof s, role_auto_token_set, TN("n", e->tokens_k));
            kit_text(ui, s, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
        }
        rf_label(ui, TR_role_still_ask);
        kit_textarea(ui, "bs-still-ask", e->ask, sizeof e->ask, .framed = true, .placeholder = TR(role_still_ask_hint));
        kit_text(ui, TR(role_still_ask_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
    }
    kit_separator(ui);
    const ui_project *p = model_project(b->project);
    rf_lists(ui, &e->f, p ? p->root : model_current_root());
    kit_separator(ui);
    char where[200];
    home_short(b->folder ? b->folder : "", where, sizeof where);
    kit_text(ui, where, .small = true, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
    cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_CENTER) {
        if (!M.core.remote && kit_link(ui, "bs-reveal", TR(bot_reveal))) {   /* its files, Git: the folder in the file manager */
            yc_msg *m = yc_msg_new(CMD_REVEAL);
            m->s1 = yb_strdup(b->folder ? b->folder : "");
            yc_core_send(m);
        }
        if (kit_link(ui, "bs-move", TR(bot_move))) ui_bot_move_ask(b->id);
        if (kit_link(ui, "bs-delete", TR(bot_delete))) BS.del_ask = true;
    }
}

void ui_bot_settings(cui_ctx *ui, const ui_bot *b) {
    if (!sync(b)) {
        cui_box(ui, .width = CUI_FILL, .pad = 14) {
            if (!ui_res_wait(ui, ui_res_use((yc_rkey){ RK_ROLES, 0, 0, NULL }, YC_PRIO_VISIBLE), "bs-wait", 6, 40, 0)) {   /* (here, but not this bot's yet: the next version has it) */
                if (!BS.wait_since) BS.wait_since = KIT_AT_ONCE(cui_time(ui));
                kit_skeleton(ui, "bs-wait", 6, 40, 0, BS.wait_since);
            }
        }
        return;
    }
    BS.wait_since = 0;
    edits *e = &BS.e;
    int ev = 0;
    cui_scroll(ui, .id = "bs-scroll", .width = CUI_FILL, .height = CUI_FILL) {
        if (BS.test_scroll > 0) { BS.test_scroll--; cui_scroll_jump(ui, "bs-scroll", 1e7f); }
        cui_column(ui, .width = CUI_FILL, .pad = 14, .gap = 10) {
            ev = rf_name(ui, &e->f, false, TR(bot_name_hint));
            rf_label(ui, TR_bot_soul);
            kit_textarea(ui, "bs-bg", e->f.bg, sizeof e->f.bg, .framed = true, .height = 120, .placeholder = TR(bot_soul_hint));
            rf_label(ui, TR_role_runs_on);
            rf_runs_on(ui, &e->f, false, true);
            rf_label(ui, TR_bot_permission);
            rf_mode(ui, "bs-mode", e->f.agent, e->mode, sizeof e->mode, TR(bot_full_access), true);
            kit_text(ui, yc_tr(e->mode[0] ? TR_bot_permission_asks : TR_bot_permission_full), .small = true, .tone = KIT_TONE_DIM, .fill = true);
            projects_field(ui);
            ui_bot_channels_section(ui, b->id);
            ui_bot_skills_section(ui, b);
            rf_label(ui, TR_botlook_title);
            switch_row(ui, "bs-look", TR_botlook_switch, &e->look);
            kit_text(ui, TR(botlook_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
            if (rf_more(ui, "bs-more", &BS.more)) { more(ui, b); rf_more_end(ui); }
        }
    }
    kit_separator(ui);
    cui_row(ui, .width = CUI_FILL, .pad_x = 14, .pad_y = 8, .align = CUI_ALIGN_CENTER) {   /* (outside the scroll: always in view) */
        bool can = rf_name_ok(e->f.name) && e->f.agent[0], edited = memcmp(e, &BS.base, sizeof *e) != 0;
        cui_box(ui, .width = CUI_FILL) { if (edited) kit_text(ui, TR(bot_settings_edited), .small = true, .tone = KIT_TONE_DIM, .nowrap = true); }
        if ((kit_button(ui, "bs-save", TR(role_save), KIT_BUTTON_PRIMARY, can && edited) || (ev & CUI_SUBMITTED)) && can && edited) save();
    }
}

/* "turn auto mode on?" (J51): what it will answer, under which cap; a token cap put in when none is set anywhere. "Delete it?" */
void ui_bot_settings_dialogs(cui_ctx *ui) {
    const ui_bot *b = BS.auto_ask || BS.del_ask ? model_bot(BS.bot) : NULL;
    if (!b) { BS.auto_ask = BS.del_ask = false; return; }
    char title[200];
    if (BS.auto_ask) {
        TRF(title, sizeof title, role_auto_title, TS("name", b->name ? b->name : ""));
        kit_dialog(ui, title, &BS.auto_ask, .width = 480, .description = TR(role_auto_desc)) {
            kit_dialog_footer(ui) {
                if (kit_button(ui, "auto-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) BS.auto_ask = false;
                if (kit_button(ui, "auto-on", TR(role_auto_on), KIT_BUTTON_PRIMARY, true)) {
                    BS.e.automatic = true;
                    BS.auto_ask = false;
                    if (!BS.e.tokens_k && !ui_pref(PREF_RUN_TOKENS_K)) { BS.e.tokens_k = 1000; BS.token_set = true; }   /* (it needs one: J51) */
                }
            }
        }
    }
    if (BS.del_ask) {
        TRF(title, sizeof title, role_delete_title, TS("name", b->name ? b->name : ""));
        kit_dialog(ui, title, &BS.del_ask, .width = 460, .description = TR(bot_delete_desc)) {
            kit_dialog_footer(ui) {
                if (kit_button(ui, "del-cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) BS.del_ask = false;
                if (kit_button(ui, "del-go", TR(role_delete), KIT_BUTTON_DANGER, true)) {
                    yc_msg *m = yc_msg_new(CMD_BOT_DELETE);
                    m->ver = (uint64_t)b->id;
                    yc_core_send(m);
                    BS.del_ask = false;
                }
            }
        }
    }
}

/* self test */
bool ui_bot_settings_test_look(int64_t bot, bool on) { if (BS.bot != bot) return false; BS.e.look = on; save(); return true; }
void ui_bot_settings_test(bool more_open, bool auto_ask, bool del_ask) { BS.more = more_open; BS.auto_ask = auto_ask; BS.del_ask = del_ask; }
void ui_bot_settings_test_bottom(void) { BS.test_scroll = 20; }
bool ui_bot_settings_test_save(int64_t bot, const char *name, const char *persona) {   /* as if typed and saved; false: not shown yet */
    if (BS.bot != bot) return false;
    if (name) yb_snprintf(BS.e.f.name, sizeof BS.e.f.name, "%s", name);
    if (persona) yb_snprintf(BS.e.f.bg, sizeof BS.e.f.bg, "%s", persona);
    save();
    return true;
}
