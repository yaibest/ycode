/* The settings' MCP page (batch 8 step 5, docs/design/roles/mcp.md J40, J46): ycode's own servers (on or off, edit,
 * delete, "add a server"), the ones Claude Code configured itself (each importable into ycode's), the repository's
 * .mcp.json (shown only: the CLI reads it). RK_MCP for the folder the window is on, decoded again only when its version
 * changes; the values of variables and headers never come here (masked: "•••" keeps them when a server is saved). */
#include "ui/ui_internal.h"
#include "client/res.h"
#include "proto/link.h"
#include "proto/envname.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>
#include <cui/cui_app.h>   /* cui_app_open_url (J45: the login page, when the person asks) */

#define MASK "\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2"

static struct {
    uint64_t ver;
    int64_t root;
    yyjson_doc *doc;
    int nlib, nclaude, nrepo;
    int ncodex_shown;   /* self test: Codex's own rows built last frame (J43) */
} MP;

static struct {
    bool open, focus, http, editing, wrong;
    char name[64], command[512], url[512], args[1024];
    kit_pair_list env, headers;
} ED;

static void decode(const ui_res *r) {
    if (!r->blob || r->ver == MP.ver) return;
    MP.ver = r->ver;
    yyjson_doc_free(MP.doc);
    MP.doc = yyjson_read(r->blob, r->n, 0);
    yyjson_val *root = yyjson_doc_get_root(MP.doc);
    MP.nlib = (int)yyjson_arr_size(yyjson_obj_get(root, "library"));
    MP.nclaude = (int)yyjson_arr_size(yyjson_obj_get(root, "claude"));
    MP.nrepo = (int)yyjson_arr_size(yyjson_obj_get(root, "repo"));
}

static void seen_of(const char *name, char *out, size_t cap) {   /* J42: " · ready 5m" as a session saw it last */
    yyjson_val *x = yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(MP.doc), "seen"), name ? name : "");
    const char *st = yyjson_get_str(yyjson_obj_get(x, "status")), *err = yyjson_get_str(yyjson_obj_get(x, "error"));
    size_t k = strlen(out);
    if (!st || k + 4 >= cap) return;
    char when[32];
    ui_ago(yyjson_get_sint(yyjson_obj_get(x, "at")), time(NULL), when, sizeof when);
    yb_snprintf(out + k, cap - k, " \xc2\xb7 %s %s%s%s", yc_tr_core_rot(st), when, err ? " \xc2\xb7 " : "", err ? yc_tr_core_rot(err) : "");   /* (a test's: message ids) */
}

static void what_of(yyjson_val *o, char *out, size_t cap) {   /* "stdio · python3 -m x" / "http · https://…" */
    const char *t = yyjson_get_str(yyjson_obj_get(o, "transport")), *c = yyjson_get_str(yyjson_obj_get(o, "command")), *u = yyjson_get_str(yyjson_obj_get(o, "url"));
    size_t k = (size_t)yb_snprintf(out, cap, "%s \xc2\xb7 %s", t ? t : "?", c ? c : u ? u : "");
    yyjson_val *a, *x;
    size_t i, n;
    a = yyjson_obj_get(o, "args");
    yyjson_arr_foreach(a, i, n, x) if (k + 2 < cap) k += (size_t)yb_snprintf(out + k, cap - k, " %s", yyjson_get_str(x) ? yyjson_get_str(x) : "");
}

static void edit_clear(void) { kit_pairs_clear(&ED.env); kit_pairs_clear(&ED.headers); memset(&ED, 0, sizeof ED); }

static void edit_open(yyjson_val *o) {
    edit_clear();
    ED.open = ED.focus = true;
    if (!o) return;
    ED.editing = true;
    const char *s;
    yb_snprintf(ED.name, sizeof ED.name, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "name"))) ? s : "");
    yb_snprintf(ED.command, sizeof ED.command, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "command"))) ? s : "");
    yb_snprintf(ED.url, sizeof ED.url, "%s", (s = yyjson_get_str(yyjson_obj_get(o, "url"))) ? s : "");
    ED.http = (s = yyjson_get_str(yyjson_obj_get(o, "transport"))) && !strcmp(s, "http");
    yyjson_val *x;
    size_t i, n, k = 0;
    yyjson_arr_foreach(yyjson_obj_get(o, "args"), i, n, x) k += (size_t)yb_snprintf(ED.args + k, sizeof ED.args - k, "%s%s", k ? " " : "", yyjson_get_str(x) ? yyjson_get_str(x) : "");
    yyjson_arr_foreach(yyjson_obj_get(o, "env"), i, n, x) kit_pairs_add_kept(&ED.env, yyjson_get_str(x), "");   /* (their values are the core's) */
    yyjson_arr_foreach(yyjson_obj_get(o, "headers"), i, n, x) kit_pairs_add_kept(&ED.headers, yyjson_get_str(x), "");
}

static void pairs_into(yyjson_mut_doc *d, yyjson_mut_val *o, const char *key, const kit_pair_list *l) {
    yyjson_mut_val *m = yyjson_mut_obj(d);
    for (int i = 0; i < l->n; i++) {
        const kit_pair *p = l->v[i];
        const char *v = p->value + strspn(p->value, " ");   /* (a header typed "Name: value") */
        if (p->name[0]) yyjson_mut_obj_add(m, yyjson_mut_strcpy(d, p->name), yyjson_mut_strcpy(d, kit_pair_kept(p) ? MASK : v));
    }
    yyjson_mut_obj_add_val(d, o, key, m);
}

static void edit_save(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *a = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "name", ED.name);
    yyjson_mut_obj_add_str(d, o, "transport", ED.http ? "http" : "stdio");
    if (ED.http) yyjson_mut_obj_add_str(d, o, "url", ED.url);
    else yyjson_mut_obj_add_str(d, o, "command", ED.command);
    char copy[1024];
    yb_snprintf(copy, sizeof copy, "%s", ED.args);
    for (char *tok = strtok(copy, " "); tok; tok = strtok(NULL, " ")) yyjson_mut_arr_add_strcpy(d, a, tok);
    yyjson_mut_obj_add_val(d, o, "args", a);
    pairs_into(d, o, "env", &ED.env);
    pairs_into(d, o, "headers", &ED.headers);
    size_t n = 0;
    char *json = yyjson_mut_write(d, 0, &n);
    yyjson_mut_doc_free(d);
    yc_msg *m = yc_msg_new(CMD_MCP);
    m->i1 = YC_MCP_SET;
    m->blob = json;
    m->nblob = n;
    yc_core_send(m);
}

static bool header_secret(const char *name, const char *value) { return ui_pair_secret(name, value) && !strstr(value, "${"); }   /* ("Bearer ${X}") */

void ui_mcp_dialog(cui_ctx *ui) {
    if (!ED.open) return;
    kit_dialog(ui, ED.editing ? TR(mcp_edit_title) : TR(mcp_add_title), &ED.open, .size = KIT_DIALOG_LONG, .description = TR(mcp_add_desc)) {
        int f = 0;
        kit_dialog_main(ui) {
            kit_form(ui, TR(mcp_name), NULL) f = kit_input(ui, "mcp-name", ED.name, sizeof ED.name, .framed = true, .autofocus = ED.focus, .disabled = ED.editing, .placeholder = "github");
            ED.focus = false;
            if (ED.http) {
                kit_form(ui, TR(mcp_url), NULL) kit_input(ui, "mcp-url", ED.url, sizeof ED.url, .framed = true, .placeholder = "https://…/mcp");
                kit_form(ui, TR(mcp_headers), NULL)
                    kit_pairs(ui, "mcp-headers", &ED.headers, .sep = ':', .hints = "Authorization: Bearer ${GITHUB_TOKEN}", .any_case = true, .valid = yc_env_name_ok, .secret = header_secret, .most = YC_MCP_PAIRS, .wrong = &ED.wrong);
            } else {
                kit_form(ui, TR(mcp_command), NULL) kit_input(ui, "mcp-command", ED.command, sizeof ED.command, .framed = true, .placeholder = "npx");
                kit_form(ui, TR(mcp_args), NULL) kit_input(ui, "mcp-args", ED.args, sizeof ED.args, .framed = true, .placeholder = "-y @modelcontextprotocol/server-filesystem .");
                kit_form(ui, TR(mcp_env), NULL) kit_pairs(ui, "mcp-env", &ED.env, .hints = "TOKEN=${MY_TOKEN}", .valid = yc_env_name_ok, .secret = ui_pair_secret, .most = YC_MCP_PAIRS, .wrong = &ED.wrong);
            }
        }
        kit_dialog_side(ui) {
            const char *hows[2] = { TR(mcp_how_command), TR(mcp_how_url) };
            int how = ED.http;
            kit_form(ui, TR(mcp_how), ED.http ? TR(mcp_how_url_desc) : TR(mcp_how_command_desc)) if (kit_segmented(ui, "mcp-http", hows, 2, &how)) ED.http = how == 1;
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "Cancel", TR(common_cancel), KIT_BUTTON_GHOST, true)) ED.open = false;
            bool can = !ED.wrong && ED.name[0] && (ED.http ? ED.url[0] != 0 : ED.command[0] != 0);
            if ((kit_button(ui, "Save", TR(role_save), KIT_BUTTON_PRIMARY, can) || (f & CUI_SUBMITTED)) && can) { edit_save(); ED.open = false; }
        }
    }
    if (!ED.open) edit_clear();   /* (a key typed is not left behind) */
}

static void library_rows(cui_ctx *ui, yyjson_val *arr) {
    yyjson_val *o;
    size_t i, n;
    yyjson_arr_foreach(arr, i, n, o) {
        const char *name = yyjson_get_str(yyjson_obj_get(o, "name"));
        char what[800];
        what_of(o, what, sizeof what);
        if (yyjson_is_true(yyjson_obj_get(o, "from_claude"))) { size_t k = strlen(what); yb_snprintf(what + k, sizeof what - k, " \xc2\xb7 %s", TR(mcp_from_claude)); }
        seen_of(name, what, sizeof what);
        bool on = !yyjson_is_false(yyjson_obj_get(o, "enabled"));
        cui_push_id_int(ui, (int)i);
        kit_setting_begin_ex(ui, "srv", name ? name : "?", &(kit_setting_opts){ .description = what });
        cui_row(ui, .gap = 12, .align = CUI_ALIGN_CENTER) {
            if (kit_link(ui, "test", TR(mcp_test))) {   /* ycode connects to it once (mcptest.c): the outcome in the row's line */
                yc_msg *m = yc_msg_new(CMD_MCP);
                m->i1 = YC_MCP_TEST;
                m->s1 = yb_strdup(name);
                yc_core_send(m);
            }
            if (kit_icon_button(ui, CUI_ICON_PENCIL, TR(role_edit))) edit_open(o);
            if (kit_icon_button(ui, CUI_ICON_TRASH_2, TR(role_delete))) cui_popover_open(ui, "delete-ask");
            if (kit_confirm(ui, "delete-ask", .title = TRS(mcp_delete_title, TS("name", name ? name : "?")), .description = TR(mcp_delete_desc), .action = TR(role_delete))) {
                yc_msg *m = yc_msg_new(CMD_MCP);
                m->i1 = YC_MCP_DELETE;
                m->s1 = yb_strdup(name);
                yc_core_send(m);
            }
            if (kit_switch(ui, "on", on)) {
                yc_msg *m = yc_msg_new(CMD_MCP);
                m->i1 = YC_MCP_ENABLE;
                m->s1 = yb_strdup(name);
                m->i2 = !on;
                yc_core_send(m);
            }
        }
        kit_setting_end(ui);
        cui_pop_id(ui);
    }
}

static void own_switch(cui_ctx *ui, const char *cli, const char *name, bool off) {   /* J43: in ycode's sessions, or not */
    if (!name) return;
    kit_text(ui, TR(mcp_in_sessions), .small = true, .tone = KIT_TONE_MUTED, .nowrap = true);   /* (what the switch is: not the import beside it) */
    if (!kit_switch(ui, "on", !off)) return;
    yc_msg *m = yc_msg_new(CMD_MCP);
    m->i1 = YC_MCP_OWN;
    m->s1 = yb_strdup(cli);
    m->s2 = yb_strdup(name);
    m->i2 = off;   /* (off now: on) */
    yc_core_send(m);
}

/* J45: a Codex server's login, as RK_MCP's "login" says: on its way (its address to open, or to copy), done, failed */
static int login_rows_shown;   /* self test: a login's state shown last frame (2 the address) */
static void login_state(cui_ctx *ui, const char *name) {
    yyjson_val *lg = yyjson_obj_get(yyjson_doc_get_root(MP.doc), "login");
    const char *who = yyjson_get_str(yyjson_obj_get(lg, "name")), *url = yyjson_get_str(yyjson_obj_get(lg, "url")), *err = yyjson_get_str(yyjson_obj_get(lg, "error"));
    if (!name || !who || strcmp(who, name)) return;
    int st = (int)yyjson_get_int(yyjson_obj_get(lg, "state"));
    cui_row(ui, .width = CUI_FILL, .gap = 10, .align = CUI_ALIGN_CENTER, .pad_x = 12, .pad_bottom = 6) {
        if (st == YC_MCP_LOGIN_STARTING) { kit_text(ui, TR(mcp_login_starting), .small = true, .tone = KIT_TONE_MUTED, .fill = true); login_rows_shown = 1; }
        else if (st == YC_MCP_LOGIN_WAITING && url) {   /* the person opens it (the window does not) */
            char line[600];   /* the address itself, cut to the row (the whole one copied) */
            yb_snprintf(line, sizeof line, "%s %s", TR(mcp_login_open), url);
            kit_text(ui, line, .small = true, .fill = true, .nowrap = true);
            if (kit_link(ui, "login-open", TR(mcp_login_open_page))) cui_app_open_url(url);
            if (kit_icon_button(ui, CUI_ICON_COPY, TR(mcp_login_copy))) cui_set_clipboard_text(ui, url);
            if (kit_link(ui, "login-cancel", TR(common_cancel))) { yc_msg *m = yc_msg_new(CMD_MCP); m->i1 = YC_MCP_LOGIN_CANCEL; yc_core_send(m); }
            login_rows_shown = 2;
        } else if (st == YC_MCP_LOGIN_DONE) { kit_text(ui, TR(mcp_login_done), .small = true, .tone = KIT_TONE_ADDED, .fill = true); login_rows_shown = 3; }
        else if (st == YC_MCP_LOGIN_FAILED) {
            char line[400];
            yb_snprintf(line, sizeof line, "%s%s%s", TR(mcp_login_failed), err ? " " : "", err ? yc_tr_core_rot(err) : "");
            kit_text(ui, line, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
            login_rows_shown = 4;
        }
    }
    int port = M.core.remote && st == YC_MCP_LOGIN_WAITING ? ui_login_callback_port(url) : 0;
    if (port) cui_row(ui, .width = CUI_FILL, .pad_x = 12, .pad_bottom = 6) {   /* its way back is the remote machine's localhost */
        char note[400];
        TRF(note, sizeof note, mcp_login_remote, TN("port", port));
        kit_text(ui, note, .small = true, .tone = KIT_TONE_WARNING, .fill = true);
    }
}

static void others_rows(cui_ctx *ui, yyjson_val *arr, bool importable, const char *project) {
    yyjson_val *o;
    size_t i, n;
    yyjson_arr_foreach(arr, i, n, o) {
        const char *name = yyjson_get_str(yyjson_obj_get(o, "name"));
        char what[800];
        what_of(o, what, sizeof what);
        seen_of(name, what, sizeof what);
        cui_push_id_int(ui, 2000 + (int)i);
        kit_setting_begin_ex(ui, "own", name ? name : "?", &(kit_setting_opts){ .description = what });
        if (importable && yyjson_is_true(yyjson_obj_get(o, "in_ycode"))) kit_text(ui, TR(mcp_in_ycode), .small = true, .tone = KIT_TONE_MUTED);
        else if (importable && kit_link(ui, "import", TR(mcp_import))) {
            yc_msg *m = yc_msg_new(CMD_MCP);
            m->i1 = YC_MCP_IMPORT;
            m->s1 = yb_strdup(name);
            m->s2 = yb_strdup(yyjson_get_str(yyjson_obj_get(o, "file")));
            m->s3 = project ? yb_strdup(project) : NULL;
            yc_core_send(m);
        }
        if (importable) own_switch(ui, "claude", name, yyjson_is_true(yyjson_obj_get(o, "off")));   /* (Claude's own: the repository's are not) */
        kit_setting_end(ui);
        const char *tr = yyjson_get_str(yyjson_obj_get(o, "transport"));   /* J45: one Claude says needs a login: how (its stream-json has no flow) */
        const char *st = name ? yyjson_get_str(yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(MP.doc), "seen"), name), "status")) : NULL;
        if (importable && tr && !strcmp(tr, "http") && st && strstr(st, "auth"))
            cui_row(ui, .width = CUI_FILL, .pad_x = 12, .pad_bottom = 6) { kit_text(ui, TR(mcp_claude_login_hint), .small = true, .tone = KIT_TONE_MUTED, .fill = true); }
        cui_pop_id(ui);
    }
}

void ui_mcp_page(cui_ctx *ui) {
    MP.ncodex_shown = 0;
    login_rows_shown = 0;
    int64_t root = model_current_root();
    if (root != MP.root) { MP.root = root; MP.ver = 0; }
    const ui_res *r = ui_res_use((yc_rkey){ RK_MCP, root, 0, NULL }, YC_PRIO_VISIBLE);
    decode(r);
    kit_text(ui, TR(mcp_page_desc), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    cui_gap(ui, 8);
    if (ui_res_wait(ui, r, "mcp-wait", 4, 48, 0) || !MP.doc) return;
    yyjson_val *root_v = yyjson_doc_get_root(MP.doc);
    const char *project = yyjson_get_str(yyjson_obj_get(root_v, "project"));
    kit_section_begin(ui, TR(mcp_library));
    if (!MP.nlib) kit_setting_empty(ui, TR(mcp_none));
    library_rows(ui, yyjson_obj_get(root_v, "library"));
    kit_section_end(ui);
    cui_gap(ui, 8);
    if (kit_button(ui, "mcp-add", TR(mcp_add), KIT_BUTTON_NEUTRAL, true)) edit_open(NULL);
    if (MP.nclaude) {
        cui_gap(ui, 16);
        kit_section_begin(ui, TR(mcp_claude_own));
        others_rows(ui, yyjson_obj_get(root_v, "claude"), true, project);
        kit_section_end(ui);
        kit_text(ui, TR(mcp_claude_off_note), .small = true, .tone = KIT_TONE_MUTED, .fill = true);   /* J43: what turning one off does */
    }
    yyjson_val *cx = yyjson_obj_get(root_v, "codex");   /* J43: Codex's own (its config.toml) */
    if (yyjson_arr_size(cx)) {
        cui_gap(ui, 16);
        kit_section_begin(ui, TR(mcp_codex_own));
        yyjson_val *o;
        size_t i, n;
        yyjson_arr_foreach(cx, i, n, o) {
            const char *name = yyjson_get_str(yyjson_obj_get(o, "name"));
            char what[800];
            yb_snprintf(what, sizeof what, "%s", TR(mcp_codex_where));
            seen_of(name, what, sizeof what);
            cui_push_id_int(ui, 3000 + (int)i);
            kit_setting_begin_ex(ui, "codex-own", name ? name : "?", &(kit_setting_opts){ .description = what });
            if (yyjson_is_true(yyjson_obj_get(o, "http")) && kit_link(ui, "login", TR(mcp_login))) {   /* J45: through Codex itself */
                yc_msg *m = yc_msg_new(CMD_MCP);
                m->i1 = YC_MCP_LOGIN;
                m->s1 = yb_strdup(yyjson_get_str(yyjson_obj_get(o, "agent")));
                m->s2 = yb_strdup(name);
                yc_core_send(m);
            }
            own_switch(ui, "codex", name, yyjson_is_true(yyjson_obj_get(o, "off")));
            kit_setting_end(ui);
            login_state(ui, name);
            cui_pop_id(ui);
            MP.ncodex_shown++;
        }
        kit_section_end(ui);
        kit_text(ui, TR(mcp_codex_off_note), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    }
    if (MP.nclaude || yyjson_arr_size(cx)) kit_text(ui, TR(mcp_acp_off_note), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
    if (MP.nrepo) {
        cui_gap(ui, 16);
        kit_section_begin(ui, TR(mcp_repo));
        others_rows(ui, yyjson_obj_get(root_v, "repo"), false, NULL);
        kit_section_end(ui);
    }
}

/* self test */
int ui_mcp_test(int *claude) { *claude = MP.nclaude; return MP.nlib; }
int ui_mcp_test_codex(void) { return MP.ncodex_shown; }
int ui_mcp_test_login(void) { return login_rows_shown; }
bool ui_mcp_test_http(const char *name) {   /* J45: Codex's own server flagged as http (it may need a login) */
    yyjson_val *o;
    size_t i, n;
    yyjson_arr_foreach(MP.doc ? yyjson_obj_get(yyjson_doc_get_root(MP.doc), "codex") : NULL, i, n, o)
        if (name && yyjson_get_str(yyjson_obj_get(o, "name")) && !strcmp(yyjson_get_str(yyjson_obj_get(o, "name")), name)) return yyjson_is_true(yyjson_obj_get(o, "http"));
    return false;
}   /* J45: 1 starting, 2 the address shown, 3 done, 4 failed */
void ui_mcp_test_login_start(const char *agent, const char *name) {
    yc_msg *m = yc_msg_new(CMD_MCP);
    m->i1 = YC_MCP_LOGIN;
    m->s1 = yb_strdup(agent);
    m->s2 = yb_strdup(name);
    yc_core_send(m);
}
bool ui_mcp_test_own_off(const char *cli, const char *name) {   /* J43: that CLI's own server shown off */
    yyjson_val *o;
    size_t i, n;
    yyjson_arr_foreach(MP.doc ? yyjson_obj_get(yyjson_doc_get_root(MP.doc), cli) : NULL, i, n, o)
        if (name && yyjson_get_str(yyjson_obj_get(o, "name")) && !strcmp(yyjson_get_str(yyjson_obj_get(o, "name")), name)) return yyjson_is_true(yyjson_obj_get(o, "off"));
    return false;
}
void ui_mcp_test_own_set(const char *cli, const char *name, bool on) {
    yc_msg *m = yc_msg_new(CMD_MCP);
    m->i1 = YC_MCP_OWN;
    m->s1 = yb_strdup(cli);
    m->s2 = yb_strdup(name);
    m->i2 = on;
    yc_core_send(m);
}
const char *ui_mcp_test_seen(const char *name) { return MP.doc ? yyjson_get_str(yyjson_obj_get(yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(MP.doc), "seen"), name), "status")) : NULL; }
kit_pair_list *ui_mcp_test_form(const char *name, const char *url, bool *wrong) {
    if (name) { ED.http = true; yb_snprintf(ED.name, sizeof ED.name, "%s", name); yb_snprintf(ED.url, sizeof ED.url, "%s", url); }
    *wrong = ED.wrong;
    return &ED.headers;
}
void ui_mcp_test_add_args(const char *name, const char *command, const char *args) {
    edit_clear();
    yb_snprintf(ED.name, sizeof ED.name, "%s", name);
    yb_snprintf(ED.command, sizeof ED.command, "%s", command);
    yb_snprintf(ED.args, sizeof ED.args, "%s", args);
    edit_save();
}

void ui_mcp_test_add(const char *name, const char *command, const char *env) {
    edit_clear();
    yb_snprintf(ED.name, sizeof ED.name, "%s", name);
    yb_snprintf(ED.command, sizeof ED.command, "%s", command);
    kit_pairs_add_lines(&ED.env, env, '=');
    edit_save();
}
