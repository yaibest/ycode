/* The servers' dialogs (ui/servers.h; docs/servers.md): a server added or changed, the names of the ssh configuration
 * imported, a server deleted, which projects may use it, its note; and ssh's questions (EV_SRV_ASK: a fingerprint, a
 * password, a passphrase, a code), which come from any page and from an agent's command too. What is typed as an answer
 * is in one buffer here until it is sent, then zeroed. */
#include "ui/ui_internal.h"
#include "ui/servers.h"
#include "client/res.h"
#include "proto/link.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define ASKS 16   /* as many as the core lets open (ssh.h YC_SRV_ASKS); one more would push out the oldest */
#define PICK_ROW 24.0f
#define PICK_ROWS 10

static const char *str(yyjson_val *o, const char *k) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); return s ? s : ""; }

/* ---- a server chosen in a form ---- */

static struct { char query[128]; char open[40]; } PK;

static bool in(const char *s, const char *q) {
    size_t n = strlen(q);
    for (; *s; s++) {
        size_t k = 0;
        while (k < n && s[k] && (s[k] | 32) == (q[k] | 32)) k++;
        if (k == n) return true;
    }
    return !n;
}

static bool pick_field(cui_ctx *ui, const char *fid, char *id, size_t cap, const char *none, const char *not_id, bool no_jumps, bool home);
bool ui_server_field_home(cui_ctx *ui, const char *fid, char *id, size_t cap, const char *none) { return pick_field(ui, fid, id, cap, none, NULL, false, true); }
bool ui_server_field(cui_ctx *ui, const char *fid, char *id, size_t cap, const char *none, const char *not_id, bool no_jumps) { return pick_field(ui, fid, id, cap, none, not_id, no_jumps, false); }

static bool pick_field(cui_ctx *ui, const char *fid, char *id, size_t cap, const char *none, const char *not_id, bool no_jumps, bool home) {
    const ui_srv *s;
    int n = home ? ui_srv_home_list(&s) : ui_srv_list(&s, NULL);
    const ui_srv *cur = NULL;
    for (int i = 0; i < n && !cur; i++) if (!strcmp(s[i].id, id)) cur = &s[i];
    bool changed = false, open = false;
    kit_select_field(ui, fid, cur ? cur->name : id[0] ? TR(srv_why_no_host) : none ? none : TR(srv_form_jump_search)) {
        open = true;
        if (strcmp(PK.open, fid)) { yb_snprintf(PK.open, sizeof PK.open, "%s", fid); PK.query[0] = 0; }
        cui_box(ui, .width = CUI_FILL, .pad_left = 4, .pad_right = 4, .pad_bottom = 4) { kit_search_field(ui, "pick-search", PK.query, sizeof PK.query, TR(srv_form_jump_search), true, NULL); }
        int *rows = cui_frame_alloc(ui, sizeof *rows * (size_t)(n + 1)), nr = 0, first = 0, last = 0;
        if (none && !PK.query[0]) rows[nr++] = -1;
        for (int i = 0; i < n; i++) {
            if ((not_id && !strcmp(s[i].id, not_id)) || (no_jumps && s[i].jump[0] && !s[i].alias[0])) continue;
            if (in(s[i].name, PK.query) || in(s[i].login, PK.query) || in(s[i].group, PK.query)) rows[nr++] = i;
        }
        if (!nr) kit_menu_item(ui, TRS(srv_no_match, TS("q", PK.query)), .disabled = true);
        else {
            kit_menu_keep_check_column(ui);
            cui_virtual_list(ui, "pick-list", nr, PICK_ROW, CUI_PX((float)(nr < PICK_ROWS ? nr : PICK_ROWS) * PICK_ROW), &first, &last) {
                for (int k = first; k < last; k++) {
                    cui_push_id_int(ui, k);
                    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(PICK_ROW)) {
                        const ui_srv *x = rows[k] < 0 ? NULL : &s[rows[k]];
                        if (kit_menu_item(ui, x ? x->name : none, .checked = x ? !strcmp(x->id, id) : !id[0])) { yb_snprintf(id, cap, "%s", x ? x->id : ""); changed = true; }
                    }
                    cui_pop_id(ui);
                }
            }
        }
    }
    if (!open && !strcmp(PK.open, fid)) PK.open[0] = 0;
    return changed;
}

/* ---- "Connect to Server...": one chosen, its terminal opened ---- */

#define CONNECT_ROW 44.0f

static struct { bool open, focus, files; char query[128]; int at; } C;

void ui_server_connect_open(void) { memset(&C, 0, sizeof C); C.open = C.focus = true; }
void ui_server_files_choose(void) { ui_server_connect_open(); C.files = true; }

typedef struct { char name[256], login[400]; bool on, hovered; } connect_paint;

static void paint_connect(cui_ctx *ui, cui_rect r, void *user) {
    const connect_paint *c = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, r, c->on, c->on, c->hovered);
    char fit[400];
    float max = r.w - 36;
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, c->name, max, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ r.x + 18, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y + 4, 19) }, kit_c(p->text), fit, -1);
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, c->login, max, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ r.x + 18, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y + 23, 17) }, kit_c(p->text_muted), fit, -1);
}

static void connect_server_dialog(cui_ctx *ui) {
    if (!C.open) return;
    const ui_srv *s;
    int state, n = ui_srv_list(&s, &state), nr = 0, first, last;
    char go[24] = "";
    kit_dialog(ui, C.files ? TR(srv_files_title) : TR(srv_connect_title), &C.open, .width = 460) {
        int *rows = cui_frame_alloc(ui, sizeof *rows * (size_t)(n + 1));
        for (int i = 0; i < n; i++) if (in(s[i].name, C.query) || in(s[i].login, C.query) || in(s[i].group, C.query)) rows[nr++] = i;
        cui_column(ui, .width = CUI_FILL, .gap = 8) {
            int ev = kit_search_field(ui, "connect-search", C.query, sizeof C.query, TR(srv_search), C.focus, NULL);
            C.focus = false;
            if (ev & CUI_CHANGED) C.at = 0;
            if (cui_key_pressed(ui, CUI_KEY_DOWN)) C.at++;
            if (cui_key_pressed(ui, CUI_KEY_UP)) C.at--;
            if (C.at >= nr) C.at = nr - 1;
            if (C.at < 0) C.at = 0;
            if ((ev & CUI_SUBMITTED) && nr) yb_snprintf(go, sizeof go, "%s", s[rows[C.at]].id);
            if (state == UI_SRV_READY && !n) kit_text(ui, TR(srv_none), .tone = KIT_TONE_MUTED);
            else if (!nr && state != UI_SRV_LOADING) kit_text(ui, TRS(srv_no_match, TS("q", C.query)), .tone = KIT_TONE_MUTED);
            else cui_virtual_list(ui, "connect-list", nr, CONNECT_ROW, CUI_PX((float)(nr < 8 ? nr : 8) * CONNECT_ROW), &first, &last) {
                for (int k = first; k < last; k++) {
                    const ui_srv *x = &s[rows[k]];
                    connect_paint c = { .on = k == C.at };
                    yb_snprintf(c.name, sizeof c.name, "%s", x->name);
                    yb_snprintf(c.login, sizeof c.login, "%s", x->login);
                    cui_push_id(ui, x->id);
                    c.hovered = kit_hovering(ui, "row");
                    if (kit_painted(ui, "row", CUI_FILL, CUI_PX(CONNECT_ROW), paint_connect, &c, sizeof c).clicked) yb_snprintf(go, sizeof go, "%s", x->id);
                    cui_pop_id(ui);
                }
            }
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "no", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) C.open = false;
            if (kit_button(ui, "yes", C.files ? TR(srv_files_choose) : TR(srv_open_terminal), KIT_BUTTON_PRIMARY, nr > 0)) yb_snprintf(go, sizeof go, "%s", s[rows[C.at]].id);
        }
    }
    if (go[0]) { C.open = false; if (C.files) ui_srvfiles_open(go); else ui_server_terminal(go); }
}

/* ---- added, changed ---- */

static struct {
    bool open, focus, is_new;
    char id[24], alias[256], addr[700], name[256], key[YC_SSH_PATH], group[256], jump[24];
    char read_addr[700];       /* the address its key and jump were last taken from */
    int auth, tag;
} F;

static void new_id(char *out, size_t cap) {   /* the client's own (msg.h CMD_SRV): the clock in microseconds, and a count */
    static unsigned n;
    unsigned long long t = (unsigned long long)(yb_now() * 1e6) * 64 + (n++ & 63);
    char b[20];
    int k = 0;
    while (t && k < 18) { b[k++] = "0123456789abcdefghijklmnopqrstuvwxyz"[t % 36]; t /= 36; }
    yb_snprintf(out, cap, "c%.*s", k, b);
}

void ui_server_add_open(void) {
    memset(&F, 0, sizeof F);
    F.open = F.focus = F.is_new = true;
    new_id(F.id, sizeof F.id);
}

void ui_server_edit_open(const char *id) {
    const ui_res *r = ui_res_peek((yc_rkey){ RK_SERVER, 0, 0, id });
    yyjson_doc *d = r && r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
    yyjson_val *o = yyjson_doc_get_root(d);
    if (!o) return;
    memset(&F, 0, sizeof F);
    F.open = F.focus = true;
    yb_snprintf(F.id, sizeof F.id, "%s", id);
    yb_snprintf(F.alias, sizeof F.alias, "%s", str(o, "alias"));
    const char *user = str(o, "user"), *host = str(o, "host");
    int port = (int)yyjson_get_int(yyjson_obj_get(o, "port"));
    char p[16] = "";
    if (port) yb_snprintf(p, sizeof p, ":%d", port);
    bool v6 = strchr(host, ':') && p[0];
    yb_snprintf(F.addr, sizeof F.addr, "%s%s%s%s%s%s", user, *user ? "@" : "", v6 ? "[" : "", host, v6 ? "]" : "", p);
    yb_snprintf(F.read_addr, sizeof F.read_addr, "%s", F.addr);
    yb_snprintf(F.name, sizeof F.name, "%s", str(o, "name"));
    yb_snprintf(F.key, sizeof F.key, "%s", str(o, "key"));
    yb_snprintf(F.group, sizeof F.group, "%s", str(o, "group"));
    yb_snprintf(F.jump, sizeof F.jump, "%s", str(o, "jump"));
    F.auth = (int)yyjson_get_int(yyjson_obj_get(o, "auth"));
    F.tag = (int)yyjson_get_int(yyjson_obj_get(o, "tag"));
    yyjson_doc_free(d);
}

static void form_save(const yc_ssh_addr *a, bool and_test) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "id", F.id);
    if (!F.alias[0]) {
        yyjson_mut_obj_add_str(d, o, "user", a->user);
        yyjson_mut_obj_add_str(d, o, "host", a->host);
        yyjson_mut_obj_add_int(d, o, "port", a->port);
        yyjson_mut_obj_add_int(d, o, "auth", F.auth);
        yyjson_mut_obj_add_str(d, o, "key", F.auth == YC_SRV_AUTH_KEY ? F.key : "");
        yyjson_mut_obj_add_str(d, o, "jump", F.jump);
    }
    yyjson_mut_obj_add_str(d, o, "name", F.name);
    yyjson_mut_obj_add_str(d, o, "group", F.group);
    yyjson_mut_obj_add_int(d, o, "tag", F.tag);
    char *j = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (j) ui_srv_send(YC_SRV_SET, j, NULL);
    free(j);
    if (and_test) { ui_srv_send(YC_SRV_TEST, F.id, NULL); ui_servers_show(F.id); }
    F.open = false;
}

static void key_picked(const char *path, int64_t a, int64_t b) { (void)a; (void)b; yb_snprintf(F.key, sizeof F.key, "%s", path); }

/* the key and the jump server a pasted command has, taken over once; what has no place here said */
static void form_read(const yc_ssh_addr *a) {
    if (!strcmp(F.read_addr, F.addr)) return;
    yb_snprintf(F.read_addr, sizeof F.read_addr, "%s", F.addr);
    if (a->key[0]) { yb_snprintf(F.key, sizeof F.key, "%s", a->key); F.auth = YC_SRV_AUTH_KEY; }
    if (!a->jump[0]) return;
    const ui_srv *s;
    int n = ui_srv_list(&s, NULL);
    for (int i = 0; i < n; i++) if (!strcmp(s[i].name, a->jump) || !strcmp(s[i].login, a->jump) || !strcmp(s[i].alias, a->jump)) yb_snprintf(F.jump, sizeof F.jump, "%s", s[i].id);
}

static void label(cui_ctx *ui, const char *s) { kit_text(ui, s, .small = true, .tone = KIT_TONE_MUTED); }
static void hint(cui_ctx *ui, const char *s, int tone) { kit_text(ui, s, .small = true, .tone = tone, .fill = true, .anywhere = true); }

static void form_dialog(cui_ctx *ui) {
    if (!F.open) return;
    yc_ssh_addr a;
    bool ok = yc_ssh_addr_read(F.addr, &a) || F.alias[0];
    if (ok && !F.alias[0]) form_read(&a);
    char title[300];
    if (F.is_new) yb_snprintf(title, sizeof title, "%s", TR(srv_add_title)); else TRF(title, sizeof title, srv_edit_title, TS("name", F.name));
    kit_dialog(ui, title, &F.open, .width = 520) {
        int ev = 0;
        cui_column(ui, .width = CUI_FILL, .gap = 6) {
            if (F.alias[0]) { char s[500]; TRF(s, sizeof s, srv_form_address_config, TS("name", F.alias)); hint(ui, s, KIT_TONE_MUTED); }
            else {
                label(ui, TR(srv_form_address));
                ev |= kit_input(ui, "srv-addr", F.addr, sizeof F.addr, .framed = true, .autofocus = F.focus, .placeholder = TR(srv_form_address_hint));
                char s[600];
                if (!F.addr[strspn(F.addr, " ")]) hint(ui, TR(srv_form_address_example), KIT_TONE_DIM);
                else if (!ok) hint(ui, TR(srv_form_address_bad), KIT_TONE_WARNING);
                else {
                    char port[8];
                    yb_snprintf(port, sizeof port, "%d", a.port ? a.port : 22);
                    TRF(s, sizeof s, srv_form_address_read, TS("user", a.user[0] ? a.user : TR(srv_form_address_user)), TS("host", a.host), TS("port", port));
                    hint(ui, s, KIT_TONE_DIM);
                }
                bool lost = ok && a.jump[0] && !F.jump[0];   /* (its -J is no server here) */
                if (ok && (a.unknown[0] || lost)) {
                    char w[700];
                    yb_snprintf(w, sizeof w, "%s%s%s%s", a.unknown, a.unknown[0] && lost ? " " : "", lost ? "-J " : "", lost ? a.jump : "");
                    TRF(s, sizeof s, srv_form_address_unknown, TS("words", w));
                    hint(ui, s, KIT_TONE_WARNING);
                }
            }
            cui_gap(ui, 4);
            label(ui, TR(srv_form_name));
            ev |= kit_input(ui, "srv-name", F.name, sizeof F.name, .framed = true, .autofocus = F.focus && F.alias[0], .placeholder = ok && !F.alias[0] && a.host[0] ? a.host : TR(srv_form_name_hint));
            F.focus = false;
            if (!F.alias[0]) {
                cui_gap(ui, 4);
                label(ui, TR(srv_form_auth));
                const char *auths[3] = { TR(srv_form_auth_auto), TR(srv_form_auth_password), TR(srv_form_auth_key) };
                const char *descs[3] = { TR(srv_form_auth_auto_desc), TR(srv_form_auth_password_desc), TR(srv_form_auth_key_desc) };
                kit_segmented(ui, "srv-auth", auths, 3, &F.auth);
                hint(ui, descs[F.auth], KIT_TONE_DIM);
                if (F.auth == YC_SRV_AUTH_KEY) cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                    cui_box(ui, .width = CUI_FILL) { kit_input(ui, "srv-key", F.key, sizeof F.key, .framed = true, .placeholder = "~/.ssh/id_ed25519"); }
                    if (!M.env[0] && kit_button(ui, "srv-key-pick", TR(srv_form_key_choose), KIT_BUTTON_NEUTRAL, true)) ui_pick(&(ui_pick_opts){ .kind = UI_PICK_OPEN, .title = TR(srv_form_key), .here = true }, key_picked);
                }
                cui_gap(ui, 4);
                label(ui, TR(srv_form_jump));
                ui_server_field(ui, "srv-jump", F.jump, sizeof F.jump, TR(srv_form_jump_none), F.id, true);
            }
            cui_gap(ui, 4);
            label(ui, TR(srv_form_group));
            ev |= kit_input(ui, "srv-group", F.group, sizeof F.group, .framed = true, .placeholder = TR(srv_group_none));
            cui_gap(ui, 4);
            label(ui, TR(srv_form_tag));
            const char *tags[3] = { TR(srv_tag_none), TR(srv_tag_test), TR(srv_tag_production) };
            kit_segmented(ui, "srv-tag", tags, 3, &F.tag);
            hint(ui, TR(srv_form_tag_desc), KIT_TONE_DIM);
        }
        bool can = ok && (F.alias[0] || F.auth != YC_SRV_AUTH_KEY || F.key[0]);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "cancel", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) F.open = false;
            if (F.is_new) {
                if (kit_button(ui, "save", TR(srv_form_save_only), KIT_BUTTON_NEUTRAL, can)) form_save(&a, false);
                if (kit_button(ui, "save-test", TR(srv_form_save_test), KIT_BUTTON_PRIMARY, can) || (can && (ev & CUI_SUBMITTED))) form_save(&a, true);
            } else if (kit_button(ui, "save", TR(srv_form_save), KIT_BUTTON_PRIMARY, can) || (can && (ev & CUI_SUBMITTED))) form_save(&a, false);
        }
    }
}

void ui_server_test_form(const char *address, const char *name, const char *group, int auth, int tag) {
    yb_snprintf(F.addr, sizeof F.addr, "%s", address);
    yb_snprintf(F.name, sizeof F.name, "%s", name);
    yb_snprintf(F.group, sizeof F.group, "%s", group);
    F.auth = auth;
    F.tag = tag;
}
void ui_server_test_save(bool and_test) { yc_ssh_addr a; if (F.open && yc_ssh_addr_read(F.addr, &a)) form_save(&a, and_test); }

static void D_close(void);

/* ---- imported ---- */

#define CONF_MAX 2000   /* the core lists no more (YC_SSHCONF_NAMES) */
#define CONF_ROW 44.0f

static struct { bool open, fresh; unsigned char off[CONF_MAX]; int listed; } I;

void ui_server_import_open(void) { memset(&I, 0, sizeof I); I.open = I.fresh = true; }

static int import_chosen(yyjson_val *names, bool send) {
    yyjson_mut_doc *d = send ? yyjson_mut_doc_new(NULL) : NULL;
    yyjson_mut_val *a = d ? yyjson_mut_arr(d) : NULL;
    if (d) yyjson_mut_doc_set_root(d, a);
    size_t i, n;
    yyjson_val *x;
    int k = 0;
    yyjson_arr_foreach(names, i, n, x) {
        if (i >= CONF_MAX) break;
        if (I.off[i] || yyjson_get_bool(yyjson_obj_get(x, "have"))) continue;
        k++;
        if (a) yyjson_mut_arr_add_str(d, a, str(x, "name"));
    }
    if (!d) return k;
    char *j = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (j) ui_srv_send(YC_SRV_IMPORT, j, NULL);
    free(j);
    return k;
}

static void conf_row(cui_ctx *ui, yyjson_val *x, int i, bool look) {
    const char *name = str(x, "name");
    bool have = yyjson_get_bool(yyjson_obj_get(x, "have")), on = !have && !I.off[i];
    char words[700] = "";
    int tone = KIT_TONE_MUTED;
    if (look) {   /* what ssh says it is: asked for the rows in view only */
        const ui_res *r = ui_res_use((yc_rkey){ RK_SSHADDR, 0, 0, name }, YC_PRIO_VISIBLE);
        yyjson_doc *d = r->blob ? yyjson_read(r->blob, r->n, 0) : NULL;
        yyjson_val *o = yyjson_doc_get_root(d);
        if (str(o, "error")[0]) { yb_snprintf(words, sizeof words, "%s", str(o, "error")); tone = KIT_TONE_WARNING; }
        else if (o) {
            size_t k = (size_t)yb_snprintf(words, sizeof words, "%s", str(o, "login"));
            if (str(o, "jump")[0] && k + 4 < sizeof words) k += (size_t)yb_snprintf(words + k, sizeof words - k, " \xc2\xb7 %s", TRS(srv_via, TS("jump", str(o, "jump"))));
            if (str(o, "proxy")[0] && k + 4 < sizeof words) { yb_snprintf(words + k, sizeof words - k, " \xc2\xb7 %s", TRS(srv_import_proxy, TS("cmd", str(o, "proxy")))); tone = KIT_TONE_WARNING; }
        }
        yyjson_doc_free(d);
    }
    cui_push_id_int(ui, i);
    cui_row(ui, .width = CUI_FILL, .height = CUI_PX(CONF_ROW), .align = CUI_ALIGN_CENTER, .gap = 8, .pad_left = 12, .pad_right = 12) {
        cui_column(ui, .width = CUI_FILL, .gap = 0) {
            if (have) kit_text(ui, name, .tone = KIT_TONE_DIM, .nowrap = true, .fill = true);
            else if (kit_checkbox(ui, "on", name, &on)) I.off[i] = !on;
            if (words[0]) cui_row(ui, .width = CUI_FILL, .pad_left = have ? 0 : 20) { kit_text(ui, words, .small = true, .tone = tone, .nowrap = true, .fill = true); }
        }
        if (have) kit_text(ui, TR(srv_import_have), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
    }
    cui_pop_id(ui);
}

static void import_dialog(cui_ctx *ui) {
    if (!I.open) return;
    yyjson_val *c = ui_srv_conf(), *names = yyjson_obj_get(c, "names");
    if (I.fresh) { ui_res_refresh(ui_rkey(RK_SSHCONF, 0)); I.fresh = false; }   /* (the file may have changed since) */
    int n = (int)yyjson_arr_size(names), more = (int)yyjson_get_int(yyjson_obj_get(c, "more"));
    if (n > CONF_MAX) n = CONF_MAX;
    I.listed = n;
    bool exec = yyjson_get_bool(yyjson_obj_get(c, "match_exec"));
    char title[700], path[600];
    ui_home_short(str(c, "path"), path, sizeof path);
    TRF(title, sizeof title, srv_import_title, TS("path", path[0] ? path : "~/.ssh/config"));
    kit_dialog(ui, title, &I.open, .width = 560, .description = TR(srv_import_desc)) {
        cui_column(ui, .width = CUI_FILL, .gap = 8) {
            if (!c) { const ui_res *r = ui_res_use(ui_rkey(RK_SSHCONF, 0), YC_PRIO_VISIBLE); kit_skeleton(ui, "conf-loading", 5, CONF_ROW, 12, KIT_AT_ONCE(r->loading_since)); }
            else if (!n) kit_text(ui, TRS(srv_import_none, TS("path", path)), .tone = KIT_TONE_MUTED, .fill = true);
            else {
                /* its own scroll: as tall as its rows, at most what the window leaves */
                float most = cui_viewport_size(ui).y - 330, h = (float)n * CONF_ROW;
                if (most < 3 * CONF_ROW) most = 3 * CONF_ROW;
                if (most > 420) most = 420;
                if (h > most) h = most;
                int first = 0, last = 0;
                cui_column(ui, .width = CUI_FILL, .bg = kit_c(kit_pal()->group_bg), .radius = KIT_RADIUS_CARD, .clip = true) {
                    cui_virtual_list(ui, "conf-list", n, CONF_ROW, CUI_PX(h), &first, &last) {
                        for (int k = first; k < last; k++) conf_row(ui, yyjson_arr_get(names, (size_t)k), k, !exec);
                    }
                }
            }
            if (exec) hint(ui, TR(srv_import_exec), KIT_TONE_WARNING);   /* (then no address is looked up: `ssh -G` would run them) */
            if (more) hint(ui, TRS(srv_import_more, TN("n", more)), KIT_TONE_WARNING);
            if (n) hint(ui, TR(srv_import_off), KIT_TONE_DIM);
        }
        int chosen = import_chosen(names, false);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "cancel", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) I.open = false;
            if (kit_button(ui, "go", TRS(srv_import_go, TN("n", chosen)), KIT_BUTTON_PRIMARY, chosen > 0)) { import_chosen(names, true); I.open = false; }
        }
    }
}

void ui_server_test_close(void) { F.open = I.open = C.open = false; D_close(); }
int ui_server_test_import(bool go) {
    if (go && I.open) { import_chosen(yyjson_obj_get(ui_srv_conf(), "names"), true); I.open = false; }
    return I.listed;
}

/* ---- deleted, its projects, its note, its rules ---- */

static struct { bool del, projects, note, rules, focus; char id[24], name[256], text[2100]; } D;

static void D_close(void) { D.del = D.projects = D.note = D.rules = false; }
static void about(const char *id) {
    const ui_srv *s = ui_srv_find(id);
    yb_snprintf(D.id, sizeof D.id, "%s", id);
    yb_snprintf(D.name, sizeof D.name, "%s", s ? s->name : "");
}
void ui_server_delete_open(const char *id) { about(id); D.del = true; }
void ui_server_projects_open(const char *id) { about(id); D.projects = true; }
void ui_server_rules_open(const char *id) { about(id); D.rules = true; }
void ui_server_note_open(const char *id) {
    about(id);
    yb_snprintf(D.text, sizeof D.text, "%s", str(ui_srv_detail(id, NULL), "note"));
    D.note = D.focus = true;
}

static void delete_dialog(cui_ctx *ui) {
    if (!D.del) return;
    char title[320];
    TRF(title, sizeof title, srv_delete_title, TS("name", D.name));
    kit_dialog(ui, title, &D.del, .width = 420, .description = TR(srv_delete_desc)) {
        kit_dialog_footer(ui) {
            if (kit_button(ui, "no", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) D.del = false;
            if (kit_button(ui, "yes", TR(srv_delete_yes), KIT_BUTTON_DANGER, true)) {
                ui_srv_send(YC_SRV_DELETE, D.id, NULL);
                D.del = false;
                if (ui_servers_shown()) ui_servers_show(NULL);
            }
        }
    }
}

static void rules_dialog(cui_ctx *ui) {
    if (!D.rules) return;
    kit_dialog(ui, TR(srv_rules_title), &D.rules, .width = 420, .description = TRS(srv_rules_desc, TS("name", D.name))) {
        kit_dialog_footer(ui) {
            if (kit_button(ui, "no", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) D.rules = false;
            if (kit_button(ui, "yes", TR(srv_rules_clear), KIT_BUTTON_DANGER, true)) {
                char j[80];
                yb_snprintf(j, sizeof j, "{\"id\":\"%s\",\"rules\":[]}", D.id);
                ui_srv_send(YC_SRV_SET, j, NULL);
                D.rules = false;
            }
        }
    }
}

static void projects_send(yyjson_val *had, int64_t flip, bool on) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *a;
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "id", D.id);
    a = yyjson_mut_obj_add_arr(d, o, "projects");
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(had, i, n, x) if (yyjson_get_sint(x) != flip) yyjson_mut_arr_add_sint(d, a, yyjson_get_sint(x));
    if (on) yyjson_mut_arr_add_sint(d, a, flip);
    char *j = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (j) ui_srv_send(YC_SRV_SET, j, NULL);
    free(j);
}

static void projects_dialog(cui_ctx *ui) {
    if (!D.projects) return;
    bool gone = false;
    yyjson_val *had = yyjson_obj_get(ui_srv_detail(D.id, &gone), "projects"), *x;
    if (gone) { D.projects = false; return; }
    char title[320];
    TRF(title, sizeof title, srv_projects_title, TS("name", D.name));
    kit_dialog(ui, title, &D.projects, .width = 440, .description = TR(srv_projects_desc)) {
        cui_column(ui, .width = CUI_FILL, .gap = 4) {
            int shown = 0;
            for (int i = 0; i < M.nprojects; i++) {   /* (a person's projects: tens) */
                const ui_project *p = &M.projects[i];
                if (p->bot) continue;
                bool on = false;
                size_t k, n;
                yyjson_arr_foreach(had, k, n, x) on |= yyjson_get_sint(x) == p->id;
                cui_push_id_int(ui, (int)p->id);
                if (kit_checkbox(ui, "on", p->name, &on)) projects_send(had, p->id, on);
                cui_pop_id(ui);
                shown++;
            }
            if (!shown) kit_text(ui, TR(srv_projects_empty), .tone = KIT_TONE_MUTED);
        }
        kit_dialog_footer(ui) { if (kit_button(ui, "done", TR(env_done), KIT_BUTTON_PRIMARY, true)) D.projects = false; }
    }
}

static void note_dialog(cui_ctx *ui) {
    if (!D.note) return;
    char title[320];
    TRF(title, sizeof title, srv_note_title, TS("name", D.name));
    kit_dialog(ui, title, &D.note, .width = 480) {
        kit_textarea(ui, "srv-note", D.text, sizeof D.text, .framed = true, .autofocus = D.focus, .height = 132, .placeholder = TR(srv_note_none));
        D.focus = false;
        hint(ui, TR(srv_note_desc), strlen(D.text) > 2000 ? KIT_TONE_WARNING : KIT_TONE_DIM);
        kit_dialog_footer(ui) {
            if (kit_button(ui, "no", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) D.note = false;
            if (kit_button(ui, "yes", TR(srv_form_save), KIT_BUTTON_PRIMARY, strlen(D.text) <= 2000)) { ui_srv_set_str(D.id, "note", D.text); D.note = false; }
        }
    }
}

/* ---- ssh's questions ---- */

typedef struct { int seq, kind; bool home; char *text; yyjson_doc *doc; } ask;
static ask asks[ASKS];
static int nasks;
static struct { int seq; bool home; char answer[1024]; bool keep; } A;   /* the one shown */

static void ask_drop(int i) {
    free(asks[i].text);
    yyjson_doc_free(asks[i].doc);
    memmove(asks + i, asks + i + 1, sizeof *asks * (size_t)(--nasks - i));
}

void ui_srv_ask_arrived(const yc_msg *m) {
    bool home = !yc_link_remote_on() || m->from == YC_FROM_HOME;   /* this computer's core, or the remote environment's: each numbers its own */
    for (int i = 0; i < nasks; i++) if (asks[i].seq == m->seq && asks[i].home == home) { ask_drop(i); break; }
    if (!m->i2) return;
    if (nasks == ASKS) ask_drop(0);
    asks[nasks++] = (ask){ .seq = m->seq, .home = home, .kind = m->i1, .text = yb_strdup(m->s2 ? m->s2 : ""), .doc = m->s3 ? yyjson_read(m->s3, strlen(m->s3), 0) : NULL };
}
void ui_srv_asks_forget(void) {   /* (this computer's stand whichever is current) */
    for (int i = nasks - 1; i >= 0; i--) if (!asks[i].home) ask_drop(i);
    if (!nasks) memset(&A, 0, sizeof A);
}
int ui_srv_asks(void) { return nasks; }

static void ask_answer(const char *s, bool keep) {
    yc_msg *m = yc_msg_new(CMD_SRV_ANSWER);
    m->seq = asks[0].seq;
    m->i1 = s != NULL;
    m->i2 = keep;
    m->s1 = s ? yb_strdup(s) : NULL;
    (asks[0].home ? yc_home_send : yc_core_send)(m);
    memset(A.answer, 0, sizeof A.answer);
    ask_drop(0);
}

static void ask_row(cui_ctx *ui, const char *name, const char *value) {
    cui_row(ui, .width = CUI_FILL, .gap = 12, .align = CUI_ALIGN_CENTER) {
        cui_box(ui, .width = CUI_PX(64)) { kit_text(ui, name, .small = true, .tone = KIT_TONE_MUTED); }
        kit_text(ui, value, .small = true, .mono = true, .fill = true, .anywhere = true);
    }
}

static void quoted(cui_ctx *ui, const char *text) {   /* the server's or an agent's words, in a box of their own: a long one scrolls in it */
    cui_scroll_info si = cui_scroll_get(ui, "ask-quote");
    float h = si.content_h > 0 ? si.content_h : 40;
    if (h > 120) h = 120;
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(h), .bg = kit_c(kit_pal()->group_bg), .radius = KIT_RADIUS_ROW) {
        cui_scroll(ui, .id = "ask-quote", .width = CUI_FILL, .height = CUI_FILL) { cui_box(ui, .width = CUI_FILL, .pad = 10) kit_text(ui, text, .small = true, .mono = true, .fill = true, .anywhere = true); }
    }
}

static void ask_dialog(cui_ctx *ui) {
    if (!nasks) return;
    const ask *a = &asks[0];
    yyjson_val *o = yyjson_doc_get_root(a->doc);
    if (A.seq != a->seq || A.home != a->home) { memset(A.answer, 0, sizeof A.answer); A.seq = a->seq; A.home = a->home; A.keep = a->kind != YC_SSH_ASK_SUDO; }
    const char *name = str(o, "server"), *conv = str(o, "title"), *cmd = str(o, "command");
    bool hostkey = a->kind == YC_SSH_ASK_HOSTKEY, phrase = a->kind == YC_SSH_ASK_PASSPHRASE, password = a->kind == YC_SSH_ASK_PASSWORD, sudo = a->kind == YC_SSH_ASK_SUDO;
    char title[320], who[800];
    if (hostkey) TRF(title, sizeof title, srv_ask_hostkey_title, TS("name", name));
    else if (password) TRF(title, sizeof title, srv_ask_password_title, TS("name", name));
    else if (sudo) TRF(title, sizeof title, srv_ask_sudo_title, TS("name", name));
    else if (phrase) yb_snprintf(title, sizeof title, "%s", TR(srv_ask_phrase_title));
    else TRF(title, sizeof title, srv_ask_other_title, TS("name", name));
    if (password && str(o, "user")[0]) yb_snprintf(who, sizeof who, "%s@%s", str(o, "user"), str(o, "host"));   /* (whose it is: a jump server's too) */
    else yb_snprintf(who, sizeof who, "%s", hostkey && str(o, "host")[0] ? str(o, "host") : str(o, "login"));
    bool open = true, yes = false, no = false;
    kit_dialog(ui, title, &open, .width = 480) {
        cui_column(ui, .width = CUI_FILL, .gap = 10) {
            if (conv[0] && cmd[0]) { kit_text(ui, sudo ? TRS(srv_ask_sudo_agent, TS("title", conv)) : TRS(srv_ask_for_agent, TS("title", conv)), .small = true, .tone = KIT_TONE_MUTED, .fill = true); quoted(ui, cmd); }
            if (hostkey) {
                kit_text(ui, TR(srv_ask_hostkey_desc), .tone = KIT_TONE_MUTED, .fill = true);
                char box[700];
                yb_snprintf(box, sizeof box, "%s\n%s\n%s", who, str(o, "type"), str(o, "print")[0] ? str(o, "print") : a->text);
                cui_box(ui, .width = CUI_FILL, .pad = 12, .bg = kit_c(kit_pal()->group_bg), .radius = KIT_RADIUS_ROW) {
                    cui_selectable(ui, "print") { kit_text(ui, box, .mono = true, .small = true, .fill = true, .anywhere = true); }
                }
            } else {
                if (password || phrase || sudo) ask_row(ui, phrase ? TR(srv_ask_key) : TR(srv_ask_account), phrase ? str(o, "path") : who);
                if (!password && !phrase && a->text[0] && (!sudo || strcmp(a->text, "[sudo]"))) quoted(ui, a->text);
                if (yyjson_get_bool(yyjson_obj_get(o, "again"))) kit_text(ui, TR(srv_ask_again), .small = true, .tone = KIT_TONE_WARNING);
                label(ui, phrase ? TR(srv_ask_phrase) : password || sudo ? TR(srv_ask_password) : TR(srv_ask_answer));
                cui_push_id_int(ui, a->seq);   /* (the next question's field takes the keyboard anew) */
                if (kit_input(ui, "srv-answer", A.answer, sizeof A.answer, .framed = true, .autofocus = true, .password = true) & CUI_SUBMITTED) yes = true;
                cui_pop_id(ui);
                if (password || phrase || sudo) kit_checkbox(ui, "keep", sudo ? TR(srv_ask_sudo_keep) : TR(srv_ask_keep), &A.keep);
                if (sudo) kit_text(ui, TR(srv_ask_sudo_note), .small = true, .tone = KIT_TONE_DIM, .fill = true);
            }
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "no", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) no = true;
            if (kit_button(ui, "yes", hostkey ? TR(srv_ask_hostkey_ok) : password ? TR(srv_ask_login) : TR(srv_ask_go), KIT_BUTTON_PRIMARY, hostkey || A.answer[0])) yes = true;
        }
    }
    if (yes && (hostkey || A.answer[0])) ask_answer(hostkey ? "yes" : A.answer, (password || phrase || sudo) && A.keep);
    else if (no || !open) ask_answer(NULL, false);
}

int ui_srv_test_ask(char *out, size_t cap) {
    if (!nasks) return 0;
    if (out) yb_snprintf(out, cap, "%s", asks[0].text);
    return asks[0].kind;
}
void ui_srv_test_answer(const char *s, bool keep) { if (nasks) ask_answer(s, keep); }

void ui_server_dialogs(cui_ctx *ui) {
    connect_server_dialog(ui);
    form_dialog(ui);
    import_dialog(ui);
    projects_dialog(ui);
    note_dialog(ui);
    rules_dialog(ui);
    delete_dialog(ui);
    ask_dialog(ui);
}
