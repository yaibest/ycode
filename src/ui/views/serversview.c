/* The settings' "Servers" (docs/servers.md; docs/design/remote/servers.md SV12): the servers of the machine the window's
 * core runs on, in groups that fold, only the rows in view built; one's details in the same place (the connection, what
 * agents may do, the last things done); and what was done on them, a page at a time. No server is looked at in the
 * background: a row says when it was reached last, not whether it is up. The data is RK_SERVERS, RK_SERVER and RK_SRVLOG;
 * changes are CMD_SRV. */
#include "ui/ui_internal.h"
#include "ui/servers.h"
#include "client/res.h"
#include "proto/link.h"
#include "os/trash.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define SRV_MAX 512            /* the core keeps no more (YC_SRV_MAX) */
#define PAD 20.0f              /* the settings' body's side (settingsview.c BODY_PAD) */
#define GAP 16.0f              /* between two sections (settingsview.c GROUP_GAP) */
#define INSET KIT_SETTING_INSET
#define GROUP_H 40.0f          /* a group's name, the first row of its box: a setting's height */
#define ROW_H 54.0f
#define LOG_H 34.0f
#define LOG_PAGES 20           /* pages of the activity shown at most; past them the search narrows it */
#define NARROW 560.0f          /* a body narrower than this drops the lesser columns */

static struct {
    char shown[24], shown_name[256];   /* the details' */
    char query[128];
    char folded[32][64];       /* closed groups, by name; a 33rd opens the oldest */
    int nfolded;
    int rows;                  /* self test: built last frame */
    float jump;                /* self test: the details scrolled there */
} V;

static struct {
    char query[128];
    char server[24];
    int status;                /* 0 all, else a YC_SRVLOG_* */
    int pages;
    int64_t open;              /* the row opened, 0 none */
    int64_t only;              /* this row alone (ui_srvlog_show_row), 0 all of them */
    bool test_back;
    float open_h;              /* its details' height, as last laid out */
    int rows, open_test;
} L = { .pages = 1, .open_test = -1 };

/* ---- the read model ---- */

typedef struct { ui_srv v[SRV_MAX]; int n; yyjson_doc *doc; uint64_t ver; bool broken; } srv_list;
static srv_list here, home;    /* the current environment's (RK_SERVERS), this computer's (RK_HOME_SERVERS) */

static const char *str(yyjson_val *o, const char *k) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); return s ? s : ""; }
static int num(yyjson_val *o, const char *k) { return (int)yyjson_get_int(yyjson_obj_get(o, k)); }

static int list_read(srv_list *l, int rk, const ui_srv **out, int *state) {
    const ui_res *r = ui_res_use(ui_rkey(rk, 0), YC_PRIO_VISIBLE);
    if (r->blob && r->state == RS_READY && (r->ver != l->ver || !l->doc)) {
        yyjson_doc_free(l->doc);
        l->doc = yyjson_read(r->blob, r->n, 0);
        l->ver = r->ver;
        yyjson_val *root = yyjson_doc_get_root(l->doc), *o;
        l->broken = yyjson_get_bool(yyjson_obj_get(root, "broken"));
        l->n = 0;
        size_t i, n;
        yyjson_arr_foreach(yyjson_obj_get(root, "servers"), i, n, o) {
            if (l->n == SRV_MAX) break;
            l->v[l->n++] = (ui_srv){ .id = str(o, "id"), .name = str(o, "name"), .alias = str(o, "alias"), .login = str(o, "login"), .key = str(o, "key"),
                                     .jump = str(o, "jump"), .group = str(o, "group"), .auth = num(o, "auth"), .tag = num(o, "tag"), .level = num(o, "level"),
                                     .projects = num(o, "projects"), .test = num(o, "test"), .password = yyjson_get_bool(yyjson_obj_get(o, "password")),
                                     .last_at = yyjson_get_sint(yyjson_obj_get(o, "last_at")) };
        }
    }
    if (!r->blob && r->state != RS_READY) { l->n = 0; l->ver = 0; }   /* (another environment's: not shown as this one's) */
    if (state) *state = !r->blob ? UI_SRV_LOADING : l->broken ? UI_SRV_BROKEN : UI_SRV_READY;
    *out = l->v;
    return l->n;
}

int ui_srv_list(const ui_srv **out, int *state) { return list_read(&here, RK_SERVERS, out, state); }
int ui_srv_home_list(const ui_srv **out) { return list_read(&home, RK_HOME_SERVERS, out, NULL); }

const ui_srv *ui_srv_find(const char *id) {
    for (int i = 0; id && i < here.n; i++) if (!strcmp(here.v[i].id, id)) return &here.v[i];
    return NULL;
}

void ui_srv_send(int op, const char *s1, const char *s2) { ui_cmd(CMD_SRV, 0, 0, s1, s2, op, 0); }

static void send_field(const char *id, const char *key, yyjson_mut_val *(*value)(yyjson_mut_doc *, const void *), const void *v) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "id", id);
    yyjson_mut_obj_add_val(d, o, key, value(d, v));
    char *j = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (j) ui_srv_send(YC_SRV_SET, j, NULL);
    free(j);
}
static yyjson_mut_val *v_int(yyjson_mut_doc *d, const void *v) { return yyjson_mut_int(d, *(const int *)v); }
static yyjson_mut_val *v_bool(yyjson_mut_doc *d, const void *v) { return yyjson_mut_bool(d, *(const bool *)v); }
static yyjson_mut_val *v_str(yyjson_mut_doc *d, const void *v) { return yyjson_mut_str(d, v); }
void ui_srv_set_int(const char *id, const char *key, int v) { send_field(id, key, v_int, &v); }
void ui_srv_set_bool(const char *id, const char *key, bool v) { send_field(id, key, v_bool, &v); }
void ui_srv_set_str(const char *id, const char *key, const char *v) { send_field(id, key, v_str, v); }

yyjson_val *ui_srv_detail(const char *id, bool *gone) {
    static yyjson_doc *doc;
    static uint64_t ver;
    static char whose[24];
    const ui_res *r = ui_res_use((yc_rkey){ RK_SERVER, 0, 0, id }, YC_PRIO_VISIBLE);
    if (gone) *gone = r->state == RS_ERROR && !r->retrying;
    if (!r->blob) return NULL;
    if (r->ver != ver || strcmp(whose, id)) {
        yyjson_doc_free(doc);
        doc = yyjson_read(r->blob, r->n, 0);
        ver = r->ver;
        yb_snprintf(whose, sizeof whose, "%s", id);
    }
    return yyjson_doc_get_root(doc);
}

yyjson_val *ui_srv_conf(void) {
    static yyjson_doc *doc;
    static uint64_t ver;
    const ui_res *r = ui_res_use(ui_rkey(RK_SSHCONF, 0), YC_PRIO_VISIBLE);
    if (!r->blob) return NULL;
    if (r->ver != ver || !doc) { yyjson_doc_free(doc); doc = yyjson_read(r->blob, r->n, 0); ver = r->ver; }
    return yyjson_doc_get_root(doc);
}

/* ---- words ---- */

void ui_srv_time(int64_t at, char *out, size_t cap) {
    time_t now = time(NULL);
    struct tm t, n;
    yb_localtime((time_t)at, &t);
    yb_localtime(now, &n);
    strftime(out, cap, t.tm_year != n.tm_year ? "%Y-%m-%d" : t.tm_yday != n.tm_yday ? "%m-%d %H:%M" : "%H:%M", &t);
}

static const char *level_name(int l) {
    return l == YC_SRV_LEVEL_ASK ? TR(srv_level_ask) : l == YC_SRV_LEVEL_READ ? TR(srv_level_read) : l == YC_SRV_LEVEL_ALL ? TR(srv_level_all) : TR(srv_level_off);
}
static const char *tag_name(int t) { return t == YC_SRV_TAG_TEST ? TR(srv_tag_test) : t == YC_SRV_TAG_PRODUCTION ? TR(srv_tag_production) : ""; }

/* "deploy@10.0.0.2:22 · key login · via bastion · last connected 09:12" */
static void row_words(const ui_srv *s, char *out, size_t cap) {
    char when[32], how[200];
    bool same = s->alias[0] && !strcmp(s->login, s->alias);   /* (an imported one's address is its alias, often its name too: said once) */
    if (s->alias[0] && !strcmp(s->name, s->alias)) yb_snprintf(how, sizeof how, "%s", TR(srv_from_config));
    else if (s->alias[0]) TRF(how, sizeof how, srv_how_config, TS("name", s->alias));
    else yb_snprintf(how, sizeof how, "%s", s->auth == YC_SRV_AUTH_PASSWORD ? TR(srv_how_password) : s->auth == YC_SRV_AUTH_KEY ? TR(srv_how_key) : TR(srv_how_auto));
    size_t k = (size_t)yb_snprintf(out, cap, "%s%s%s", same ? "" : s->login, same ? "" : " \xc2\xb7 ", how);
    if (s->jump[0] && k + 8 < cap) k += (size_t)yb_snprintf(out + k, cap - k, " \xc2\xb7 %s", TRS(srv_via, TS("jump", s->jump)));
    if (k + 8 >= cap) return;
    if (s->last_at) { ui_srv_time(s->last_at, when, sizeof when); yb_snprintf(out + k, cap - k, " \xc2\xb7 %s", TRS(srv_last, TS("when", when))); }
    else yb_snprintf(out + k, cap - k, " \xc2\xb7 %s", TR(srv_never));
}

/* ---- a row ---- */

typedef struct { char name[256], words[700], agent[120], tag[40]; bool ruled, grouped, hovered, production, warn; float keep; } srv_paint;

/* a row in a section's box (kit_section: its color, line and corners), under a rule from its text on unless it is the
 * first; what lights up under the pointer stays clear of the rules */
static void paint_ground(cui_ctx *ui, cui_rect r, float text_x, bool ruled, bool hovered) {
    if (ruled) cui_draw_rect(ui, (cui_rect){ text_x, r.y, r.x + r.w - INSET - text_x, 1 }, CUI_CORNERS(0), kit_c(kit_pal()->popup_rule));
    kit_row_band(ui, (cui_rect){ r.x, r.y + 3, r.w, r.h - 5 }, false, false, hovered);
}

static void line_at(cui_ctx *ui, const char *s, float size, kit_color c, float x, float y, float h, float max) {
    char fit[900];
    kit_fit_text(ui, CUI_FONT_BODY, size, s, max, false, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, size, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, size, y, h) }, kit_c(c), fit, -1);
}

static void paint_srv(cui_ctx *ui, cui_rect r, void *user) {
    const srv_paint *s = user;
    const kit_palette *p = kit_pal();
    float right = r.x + r.w - s->keep, x = s->grouped ? kit_level_x(kit_band_of(r), 1) : r.x + INSET, top = r.y + 8;   /* (a level in from its group's name) */
    paint_ground(ui, r, x, s->ruled, s->hovered);
    if (s->agent[0] && r.w >= NARROW - 40) {   /* what agents may do, at the right */
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, s->agent, -1).width, most = r.w * 0.34f;
        if (w > most) w = most;
        right -= w;
        line_at(ui, s->agent, KIT_FONT_SMALL, s->warn ? p->warning : p->text_muted, right, r.y, r.h, w + 1);
        right -= 16;
    }
    float tw = s->tag[0] ? cui_measure_text(ui, CUI_FONT_BODY, 11, s->tag, -1).width + 12 : 0, max = right - x - (tw ? tw + 8 : 0);
    char fit[300];
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, s->name, max, true, fit, sizeof fit);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ x, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, top, 20) }, kit_c(p->text), fit, -1);
    if (tw) {
        float tx = x + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, fit, -1).width + 8;
        kit_color c = s->production ? p->warning : p->text_muted;
        cui_draw_rect(ui, (cui_rect){ tx, top + 2, tw, 16 }, CUI_CORNERS(8), kit_c(kit_alpha(c, 0.14f)));
        cui_draw_text(ui, CUI_FONT_BODY, 11, (cui_vec2){ tx + 6, kit_text_top(ui, CUI_FONT_BODY, 11, top + 2, 16) }, kit_c(c), s->tag, -1);
    }
    line_at(ui, s->words, KIT_FONT_SMALL, p->text_muted, x, top + 20, 18, right - x);
}

void ui_server_terminal(const char *id) {
    const ui_srv *s = ui_srv_find(id);
    int64_t root = ui_term_root();
    if (!s) return;
    if (!root) { yb_replace(&M.toast_text, TR(srv_term_no_project)); M.toast_tone = 0; return; }
    if (ui_term_open_server(root, s->id, s->name)) ui_settings_close();
}

static void srv_row(cui_ctx *ui, const ui_srv *s, bool grouped, bool ruled) {
    srv_paint g = { .grouped = grouped, .ruled = ruled, .production = s->tag == YC_SRV_TAG_PRODUCTION, .keep = 78 };
    yb_snprintf(g.name, sizeof g.name, "%s", s->name);
    yb_snprintf(g.tag, sizeof g.tag, "%s", tag_name(s->tag));
    row_words(s, g.words, sizeof g.words);
    bool on = s->level != YC_SRV_LEVEL_OFF;   /* (said of those agents may use: the others are as they were added) */
    g.warn = on && !s->projects;
    if (!on) g.agent[0] = 0;
    else if (g.warn) yb_snprintf(g.agent, sizeof g.agent, "%s", TR(srv_agent_no_project));
    else TRF(g.agent, sizeof g.agent, srv_agent_level, TS("level", level_name(s->level)));
    char id[24];
    yb_snprintf(id, sizeof id, "%s", s->id);
    cui_push_id(ui, id);
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(ROW_H)) {
        g.hovered = kit_hovering(ui, "row");
        if (kit_painted(ui, "row", CUI_FILL, CUI_PX(ROW_H), paint_srv, &g, sizeof g).clicked) ui_servers_show(id);
        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_END, .pad_right = INSET - 6, .gap = 2) {
            if (kit_icon_button(ui, CUI_ICON_SQUARE_TERMINAL, TR(srv_open_terminal))) ui_server_terminal(id);
            kit_dropdown(ui, "more", .icon = CUI_ICON_ELLIPSIS, .tip = TR(srv_menu), .placement = CUI_PLACE_BOTTOM_END, .width = 190) {
                if (kit_menu_item(ui, TR(srv_open_detail))) ui_servers_show(id);
                if (kit_menu_item(ui, TR(srv_open_files))) ui_srvfiles_open(id);
                if (kit_menu_item(ui, TR(srv_test))) { ui_servers_show(id); ui_srv_send(YC_SRV_TEST, id, NULL); }
                kit_menu_separator(ui);
                if (kit_menu_item(ui, TR(srv_delete_item), .danger = true, .disabled = here.broken)) ui_server_delete_open(id);
            }
        }
    }
    cui_pop_id(ui);
    V.rows++;
}

/* ---- the list ---- */

static bool has(const char *s, const char *q) {
    size_t n = strlen(q);
    for (; *s; s++) {
        size_t k = 0;
        while (k < n && s[k] && ((s[k] >= 'A' && s[k] <= 'Z') ? s[k] | 32 : s[k]) == ((q[k] >= 'A' && q[k] <= 'Z') ? q[k] | 32 : q[k])) k++;
        if (k == n) return true;
    }
    return !n;
}

static int folded_at(const char *g) { for (int i = 0; i < V.nfolded; i++) if (!strncmp(V.folded[i], g, sizeof V.folded[i] - 1)) return i; return -1; }
static void fold_flip(const char *g) {
    int at = folded_at(g);
    if (at >= 0) { memmove(V.folded + at, V.folded + at + 1, sizeof V.folded[0] * (size_t)(--V.nfolded - at)); return; }
    if (V.nfolded == 32) { memmove(V.folded, V.folded + 1, sizeof V.folded[0] * 31); V.nfolded--; }
    yb_snprintf(V.folded[V.nfolded++], sizeof V.folded[0], "%s", g);
}

/* n rows of h from y in the view (from, to): those in it built, the others' place kept */
static void window_of(float y, float h, int n, float from, float to, int *a, int *b) {
    *a = (int)((from - y) / h) - 2;
    *b = (int)((to - y) / h) + 3;
    if (*a < 0) *a = 0;
    if (*b > n) *b = n;
    if (*b < *a) *b = *a = *a > n ? n : *a;
}

static void empty_page(cui_ctx *ui) {
    yyjson_val *c = ui_srv_conf();
    int n = 0;
    size_t i, max;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_obj_get(c, "names"), i, max, x) n += !yyjson_get_bool(yyjson_obj_get(x, "have"));
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER, .gap = 14, .pad = PAD) {
        cui_box(ui, .width = CUI_FILL, .max_width = 460) { kit_empty(ui, TR(srv_none), CUI_ICON_SERVER, TR(srv_none_desc), NULL); }
        cui_row(ui, .gap = 8, .wrap = true, .justify = CUI_JUSTIFY_CENTER) {
            if (n && kit_button(ui, "import", TRS(srv_none_import, TS("path", "~/.ssh/config"), TN("n", n)), KIT_BUTTON_PRIMARY, true)) ui_server_import_open();
            if (kit_button(ui, "add", TR(srv_none_add), n ? KIT_BUTTON_NEUTRAL : KIT_BUTTON_PRIMARY, true)) ui_server_add_open();
        }
    }
}

static void list_page(cui_ctx *ui) {
    const ui_srv *s;
    int state, n = ui_srv_list(&s, &state);
    if (state == UI_SRV_READY && !n) { empty_page(ui); return; }
    cui_row(ui, .width = CUI_FILL, .pad_left = PAD, .pad_right = PAD, .pad_bottom = 12) {
        cui_push_id(ui, "own-search");   /* (the settings window has a search field of its own) */
        kit_search_field(ui, "srv-search", V.query, sizeof V.query, TR(srv_search), false, NULL);
        cui_pop_id(ui);
    }
    if (state == UI_SRV_LOADING) {
        const ui_res *r = ui_res_use(ui_rkey(RK_SERVERS, 0), YC_PRIO_VISIBLE);
        cui_column(ui, .width = CUI_FILL, .pad_left = PAD, .pad_right = PAD) { ui_res_wait(ui, r, "servers-loading", 6, ROW_H, 12); }
        return;
    }
    if (state == UI_SRV_BROKEN) cui_column(ui, .width = CUI_FILL, .pad_left = PAD, .pad_right = PAD, .pad_bottom = 8) { kit_alert(ui, TR(srv_broken), NULL, KIT_TONE_ERROR); }
    static int hit[SRV_MAX];
    int nh = 0;
    const char *q = V.query + strspn(V.query, " ");
    for (int i = 0; i < n; i++) if (has(s[i].name, q) || has(s[i].login, q) || has(s[i].alias, q) || has(s[i].group, q)) hit[nh++] = i;
    cui_scroll_info si = cui_scroll_get(ui, "servers-list");
    float from = si.y - 40, to = si.y + (si.view_h > 0 ? si.view_h : 800) + 40, y = 0;
    cui_scroll(ui, .id = "servers-list", .width = CUI_FILL, .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .pad_left = PAD, .pad_right = PAD, .pad_bottom = 24) {
            if (!nh) kit_section(ui, NULL) kit_setting_empty(ui, TRS(srv_no_match, TS("q", q)));
            bool grouped = n && (s[0].group[0] || s[n - 1].group[0]);   /* (by group: none named, one box with no name over it) */
            for (int a = 0; a < nh;) {
                int b = a;
                const char *name = s[hit[a]].group;
                while (b < nh && !strcmp(s[hit[b]].group, name)) b++;
                bool open = !grouped || q[0] || folded_at(name) < 0;
                char count[16], gid[80];
                yb_snprintf(count, sizeof count, "%d", b - a);
                yb_snprintf(gid, sizeof gid, "group-%.60s", name);
                float fold = 1;
                float h = 0;
                kit_section(ui, NULL) {
                    if (grouped) {
                        if (kit_group(ui, gid, open, &fold, .title = name[0] ? name : TR(srv_group_none), .count = count, .box = KIT_NO_BOX, .height = GROUP_H) && !q[0]) fold_flip(name);
                        y += GROUP_H;
                    }
                    h = (float)(b - a) * ROW_H * fold;
                    if (h > 0.5f) {
                        int va, vb;
                        window_of(y, ROW_H, b - a, from, to < y + h ? to : y + h, &va, &vb);
                        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(h), .clip = true) {
                            if (va) cui_gap(ui, (float)va * ROW_H);
                            for (int k = va; k < vb; k++) srv_row(ui, &s[hit[a + k]], grouped, grouped || k > 0);
                            if (vb < b - a) cui_gap(ui, (float)(b - a - vb) * ROW_H);
                        }
                    }
                }
                cui_gap(ui, GAP);
                y += h + GAP;
                a = b;
            }
        }
    }
}

/* ---- what was done: a row, and its details ---- */

static const char *status_word(yyjson_val *o, bool *bad) {
    int st = num(o, "status"), ex = num(o, "exit");
    *bad = st == YC_SRVLOG_FAILED || st == YC_SRVLOG_REFUSED || (st == YC_SRVLOG_DONE && ex);
    if (st == YC_SRVLOG_RUNNING) return TR(srvlog_running);
    if (st == YC_SRVLOG_FAILED) return TR(srvlog_is_failed);
    if (st == YC_SRVLOG_STOPPED) return TR(srvlog_is_stopped);
    if (st == YC_SRVLOG_REFUSED) return TR(srvlog_is_refused);
    if (st == YC_SRVLOG_UNKNOWN) return TR(srvlog_unknown);
    return ex ? TRS(srvlog_exit, TN("n", ex)) : TR(srvlog_ok);
}

static void what_word(yyjson_val *o, char *out, size_t cap) {
    const char *t = str(o, "text");
    char line[400];
    yb_clean_line(line, sizeof line, t, strlen(t), sizeof line - 1);
    switch (num(o, "kind")) {
    case YC_SRVLOG_TEST: yb_snprintf(out, cap, "%s", TR(srvlog_kind_test)); break;
    case YC_SRVLOG_UPLOAD: TRF(out, cap, srvlog_kind_upload, TS("what", line)); break;
    case YC_SRVLOG_DOWNLOAD: TRF(out, cap, srvlog_kind_download, TS("what", line)); break;
    case YC_SRVLOG_LIST: TRF(out, cap, srvlog_kind_list, TS("what", line)); break;
    case YC_SRVLOG_FILE: TRF(out, cap, srvlog_kind_file, TS("what", line)); break;
    case YC_SRVLOG_INPUT: TRF(out, cap, srvlog_kind_input, TS("what", line)); break;
    case YC_SRVLOG_TERMINAL: yb_snprintf(out, cap, "%s", TR(srvlog_kind_terminal)); break;
    case YC_SRVLOG_LINK: yb_snprintf(out, cap, "%s", TR(srvlog_kind_link)); break;
    default: yb_snprintf(out, cap, "%s%s", yyjson_get_int(yyjson_obj_get(o, "sudo")) ? "sudo " : "", line);
    }
}

static const char *by_word(yyjson_val *o, bool brief) {
    int by = num(o, "by");
    if (!yyjson_get_sint(yyjson_obj_get(o, "thread"))) return TR(srvlog_by_you);
    if (by == YC_SRVLOG_BY_PERSON) return brief ? TR(srvlog_by_you_short) : TR(srvlog_by_person);
    if (by == YC_SRVLOG_BY_READONLY) return brief ? TR(srvlog_by_rule_short) : TR(srvlog_by_readonly);
    if (by == YC_SRVLOG_BY_RULE) return brief ? TR(srvlog_by_rule_short) : TR(srvlog_by_rule);
    if (by == YC_SRVLOG_BY_LEVEL) return brief ? TR(srvlog_by_level_short) : TR(srvlog_by_level);
    return TR(srvlog_by_nobody);
}

typedef struct { char when[32], name[128], what[460], by[64], result[64], took[32]; bool ruled, hovered, bad, mono, here; } log_paint;

static void paint_log(cui_ctx *ui, cui_rect r, void *user) {
    const log_paint *g = user;
    const kit_palette *p = kit_pal();
    paint_ground(ui, r, r.x + INSET, g->ruled, g->hovered);
    bool wide = r.w >= NARROW - 40;
    float x = r.x + INSET, end = r.x + r.w - INSET;
    line_at(ui, g->when, KIT_FONT_SMALL, p->text_dim, x, r.y, r.h, 78);
    x += 84;
    if (!g->here) { float w = wide ? 116 : 84; line_at(ui, g->name, KIT_FONT_SMALL, p->text_muted, x, r.y, r.h, w - 10); x += w; }
    if (wide) {   /* (numbers: their ends under one another) */
        float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, g->took, -1).width;
        line_at(ui, g->took, KIT_FONT_SMALL, p->text_dim, end - (w < 48 ? w : 48), r.y, r.h, 49);
        end -= 56;
    }
    end -= 74;
    line_at(ui, g->result, KIT_FONT_SMALL, g->bad ? p->error : p->text_muted, end, r.y, r.h, 72);
    end -= 8;
    if (wide) { end -= 80; line_at(ui, g->by, KIT_FONT_SMALL, p->text_dim, end, r.y, r.h, 78); end -= 8; }
    char fit[470];
    cui_font f = g->mono ? CUI_FONT_MONO : CUI_FONT_BODY;
    kit_fit_text(ui, f, KIT_FONT_SMALL, g->what, end - x, false, fit, sizeof fit);
    cui_draw_text(ui, f, KIT_FONT_SMALL, (cui_vec2){ x, kit_text_top(ui, f, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text), fit, -1);
}

static void took_text(int ms, char *out, size_t cap) {
    if (ms < 10000) yb_snprintf(out, cap, "%.1f s", ms / 1000.0);
    else kit_duration_text(out, cap, ms / 1000);
}

/* an opened row's: whose, where, its output's two ends (the row by itself: RK_SRVLOG "id=") */
static const char *output(cui_ctx *ui, const char *s) {   /* without the empty lines at its end */
    size_t n = strlen(s), k = n;
    while (k && (s[k - 1] == '\n' || s[k - 1] == '\r')) k--;
    if (k == n) return s;
    char *c = cui_frame_strdup(ui, s);
    c[k] = 0;
    return c;
}

static void log_detail(cui_ctx *ui, yyjson_val *row) {
    static yyjson_doc *doc;
    static uint64_t ver;
    static int64_t whose;
    char path[40], meta[900];
    int64_t id = yyjson_get_sint(yyjson_obj_get(row, "id"));
    yb_snprintf(path, sizeof path, "id=%lld", (long long)id);
    const ui_res *r = ui_res_use((yc_rkey){ RK_SRVLOG, 0, 0, path }, YC_PRIO_VISIBLE);
    if (r->blob && (r->ver != ver || whose != id)) { yyjson_doc_free(doc); doc = yyjson_read(r->blob, r->n, 0); ver = r->ver; whose = id; }
    yyjson_val *o = r->blob && whose == id ? yyjson_arr_get(yyjson_obj_get(yyjson_doc_get_root(doc), "rows"), 0) : NULL;
    const char *title = str(row, "title"), *cwd = str(row, "cwd"), *note = str(row, "note");
    size_t k = (size_t)yb_snprintf(meta, sizeof meta, "%s \xc2\xb7 %s", str(row, "name"), str(row, "login"));
    if (title[0]) k += (size_t)yb_snprintf(meta + k, sizeof meta - k, " \xc2\xb7 %s", TRS(srvlog_in_thread, TS("title", title)));
    k += (size_t)yb_snprintf(meta + k, sizeof meta - k, " \xc2\xb7 %s", by_word(row, false));
    if (cwd[0]) yb_snprintf(meta + k, sizeof meta - k, " \xc2\xb7 %s", cwd);
    const kit_palette *p = kit_pal();
    cui_column(ui, .id = "log-detail", .width = CUI_FILL, .pad_left = INSET + KIT_CHILD_INDENT, .pad_right = INSET, .pad_bottom = 12, .gap = 6) {
        int64_t from = yyjson_get_sint(yyjson_obj_get(row, "thread"));
        cui_row(ui, .width = CUI_FILL, .gap = 10) {
            kit_text(ui, meta, .small = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
            if (from > 0 && model_thread(from) && (kit_link(ui, "log-thread", TR(srvlog_to_thread)) || L.test_back)) {   /* plan 25 OT11: to the row that did it */
                L.test_back = false;
                ui_settings_close();
                ui_own_go(from, "log", id);
            }
        }
        if (note[0]) kit_text(ui, yc_tr_core_rot(note), .small = true, .tone = KIT_TONE_WARNING, .fill = true, .anywhere = true);
        cui_scroll_info si = cui_scroll_get(ui, "log-out");
        float h = si.content_h > 0 ? si.content_h : 60;
        if (h > 240) h = 240;
        cui_box(ui, .width = CUI_FILL, .bg = kit_c(p->editor_bg), .border = 1, .border_color = kit_c(p->popup_rule), .radius = KIT_RADIUS_FIELD, .height = CUI_PX(h)) {
            cui_scroll(ui, .id = "log-out", .width = CUI_FILL, .height = CUI_FILL) {
                cui_column(ui, .width = CUI_FILL, .pad = 10, .gap = 6) {
                    cui_selectable(ui, "log-sel", .gap = 6) {
                        kit_text(ui, str(row, "text"), .small = true, .mono = true, .fill = true, .anywhere = true);
                        if (!o) cui_gap(ui, 18);   /* (its output on the way: a moment) */
                        else {
                            const char *head = output(ui, str(o, "head")), *tail = output(ui, str(o, "tail"));
                            if (head[0]) kit_text(ui, head, .small = true, .mono = true, .fill = true, .anywhere = true, .tone = KIT_TONE_MUTED);
                            if (tail[0]) {
                                char bytes[40];
                                yb_snprintf(bytes, sizeof bytes, "%.1f KB", (double)yyjson_get_sint(yyjson_obj_get(o, "bytes")) / 1024.0);
                                kit_text(ui, TRS(srvlog_cut, TS("bytes", bytes)), .small = true, .tone = KIT_TONE_MUTED);
                                kit_text(ui, tail, .small = true, .mono = true, .fill = true, .anywhere = true, .tone = KIT_TONE_MUTED);
                            }
                            if (!head[0] && !tail[0] && num(row, "status") != YC_SRVLOG_RUNNING) kit_text(ui, TR(srvlog_no_output), .small = true, .tone = KIT_TONE_MUTED);
                        }
                    }
                }
            }
        }
    }
}

/* one row (and what is under it when it is open): its height */
static float log_row(cui_ctx *ui, yyjson_val *o, bool ruled, bool here) {
    int64_t id = yyjson_get_sint(yyjson_obj_get(o, "id"));
    bool open = L.open == id;
    log_paint g = { .ruled = ruled, .here = here, .mono = num(o, "kind") == YC_SRVLOG_EXEC };
    ui_srv_time(yyjson_get_sint(yyjson_obj_get(o, "at")), g.when, sizeof g.when);
    yb_snprintf(g.name, sizeof g.name, "%s", str(o, "name"));
    what_word(o, g.what, sizeof g.what);
    yb_snprintf(g.by, sizeof g.by, "%s", by_word(o, true));
    yb_snprintf(g.result, sizeof g.result, "%s", status_word(o, &g.bad));
    if (num(o, "status") != YC_SRVLOG_RUNNING && num(o, "status") != YC_SRVLOG_REFUSED) took_text(num(o, "ms"), g.took, sizeof g.took);
    char key[32];
    yb_snprintf(key, sizeof key, "log-%lld", (long long)id);
    cui_push_id(ui, key);
    g.hovered = kit_hovering(ui, "row");
    float fold = kit_fold_progress(ui, "fold", open), h = LOG_H;
    if (kit_painted(ui, "row", CUI_FILL, CUI_PX(LOG_H), paint_log, &g, sizeof g).clicked) { L.open = open ? 0 : id; if (!open) L.open_h = 0; }
    if (fold > 0.01f) {   /* (closing: still there, less of it) */
        cui_rect d = cui_get_rect(ui, cui_make_id(ui, "log-detail"));
        if (d.h > 0) L.open_h = d.h;
        float full = L.open_h > 0 ? L.open_h : 120;
        if (fold < 1) { cui_box(ui, .width = CUI_FILL, .height = CUI_PX(full * fold), .clip = true) log_detail(ui, o); h += full * fold; }
        else { log_detail(ui, o); h += full; }
    }
    cui_pop_id(ui);
    L.rows++;
    return h;
}

static yyjson_val *log_page(int page, const char *path, bool *more, const ui_res **res) {
    static struct { yyjson_doc *doc; uint64_t ver; char path[300]; } C[LOG_PAGES + 1];   /* (the last: a server's details' own) */
    int slot = page < 0 ? LOG_PAGES : page;
    const ui_res *r = ui_res_use((yc_rkey){ RK_SRVLOG, 0, page < 0 ? 0 : page, path }, YC_PRIO_VISIBLE);
    if (res) *res = r;
    if (!r->blob) return NULL;
    if (r->ver != C[slot].ver || strcmp(C[slot].path, path) || !C[slot].doc) {
        yyjson_doc_free(C[slot].doc);
        C[slot].doc = yyjson_read(r->blob, r->n, 0);
        C[slot].ver = r->ver;
        yb_snprintf(C[slot].path, sizeof C[slot].path, "%s", path);
    }
    yyjson_val *root = yyjson_doc_get_root(C[slot].doc);
    if (more) *more = yyjson_get_bool(yyjson_obj_get(root, "more"));
    return yyjson_obj_get(root, "rows");
}

void ui_srvlog_show(const char *id) {
    yb_snprintf(L.server, sizeof L.server, "%s", id ? id : "");
    L.query[0] = 0;
    L.status = 0;
    L.pages = 1;
    L.open = L.only = 0;
    ui_settings_open(SET_PAGE_SRVLOG);
}

void ui_srvlog_show_row(int64_t log) {
    ui_srvlog_show(NULL);
    L.only = log;
}

void ui_srvlog_page(cui_ctx *ui) {
    L.rows = 0;
    const ui_srv *s;
    int state;
    ui_srv_list(&s, &state);
    static char was[300];
    char path[300], server[24];
    yb_snprintf(server, sizeof server, "%s", L.server);
    if (L.only) cui_row(ui, .width = CUI_FILL, .pad_left = PAD, .pad_right = PAD, .pad_bottom = 12) {   /* (no filters over one) */
        if (kit_link(ui, "srvlog-all", TR(srv_log_all))) L.only = 0;
    }
    else cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_left = PAD, .pad_right = PAD, .pad_bottom = 12) {
        cui_push_id(ui, "own-search");   /* (the settings window has a search field of its own) */
        kit_search_field(ui, "srvlog-search", L.query, sizeof L.query, TR(srvlog_search), false, NULL);
        cui_pop_id(ui);
        cui_box(ui, .width = CUI_PX(150)) { ui_server_field(ui, "srvlog-server", L.server, sizeof L.server, TR(srvlog_all_servers), NULL, false); }
        const char *results[4] = { TR(srvlog_all_results), TR(srvlog_failed), TR(srvlog_refused), TR(srvlog_stopped) };
        static const int VALUE[4] = { 0, YC_SRVLOG_FAILED, YC_SRVLOG_REFUSED, YC_SRVLOG_STOPPED };
        int at = 0;
        for (int i = 0; i < 4; i++) if (VALUE[i] == L.status) at = i;
        cui_box(ui, .width = CUI_PX(120)) {   /* (a field, as the one beside it) */
            if (kit_select_field_begin(ui, "srvlog-status", results[at])) {
                for (int i = 0; i < 4; i++) if (kit_menu_item(ui, results[i], .checked = i == at)) L.status = VALUE[i];
                kit_menu_end(ui);
            }
        }
    }
    size_t k = 0;
    path[0] = 0;
    if (L.only) yb_snprintf(path, sizeof path, "id=%lld", (long long)L.only);
    else if (L.server[0]) k += (size_t)yb_snprintf(path + k, sizeof path - k, "server=%s", L.server);
    if (!L.only && L.query[strspn(L.query, " ")]) k += (size_t)yb_snprintf(path + k, sizeof path - k, "%sq=%s", k ? "\x1f" : "", L.query + strspn(L.query, " "));
    if (!L.only && L.status) yb_snprintf(path + k, sizeof path - k, "%sstatus=%d", k ? "\x1f" : "", L.status);
    if (strcmp(path, was)) { yb_snprintf(was, sizeof was, "%s", path); L.pages = 1; L.open = L.only; cui_scroll_jump(ui, "srvlog-list", 0); }
    bool more = false;
    const ui_res *r = NULL;
    yyjson_val *first = log_page(0, path, &more, &r);
    if (!first) {
        cui_column(ui, .width = CUI_FILL, .pad_left = PAD, .pad_right = PAD) { ui_res_wait(ui, r, "srvlog-loading", 8, LOG_H, 12); }
        return;
    }
    cui_scroll_info si = cui_scroll_get(ui, "srvlog-list");
    float from = si.y - 200, to = si.y + (si.view_h > 0 ? si.view_h : 800) + 200, y = 0;
    cui_scroll(ui, .id = "srvlog-list", .width = CUI_FILL, .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .pad_left = PAD, .pad_right = PAD, .pad_bottom = 24) {
            if (!yyjson_arr_size(first)) { kit_section(ui, NULL) kit_setting_empty(ui, path[0] ? TR(srvlog_no_match) : TR(srvlog_none)); }
            else kit_section(ui, NULL) {
                for (int pg = 0; pg < L.pages; pg++) {
                    bool pmore = false;
                    yyjson_val *rows = pg ? log_page(pg, path, &pmore, NULL) : first, *o;
                    if (!pg) pmore = more;
                    if (!rows) { cui_gap(ui, LOG_H * YC_SRVLOG_PAGE); break; }   /* (on its way: its place) */
                    more = pmore;
                    size_t i, n;
                    float skipped = 0;
                    yyjson_arr_foreach(rows, i, n, o) {
                        bool open = L.open && yyjson_get_sint(yyjson_obj_get(o, "id")) == L.open;
                        float h = LOG_H + (open ? (L.open_h > 0 ? L.open_h : 120) : 0);
                        if (L.open_test >= 0 && !pg && (int)i == L.open_test) { L.open = yyjson_get_sint(yyjson_obj_get(o, "id")); L.open_test = -1; }   /* self test */
                        if (y + h < from || y > to) { skipped += h; y += h; continue; }
                        if (skipped > 0) { cui_gap(ui, skipped); skipped = 0; }
                        y += log_row(ui, o, pg || i, false);
                    }
                    if (skipped > 0) cui_gap(ui, skipped);
                    if (!pmore) break;
                }
            }
            cui_gap(ui, 10);
            if (more && L.pages < LOG_PAGES) cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
                if (kit_button(ui, "srvlog-more", TR(srvlog_more), KIT_BUTTON_GHOST, true)) L.pages++;
            }
            kit_text(ui, TR(srvlog_note), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        }
    }
}

/* ---- one server ---- */

const char *ui_servers_shown(void) { return V.shown[0] ? V.shown_name : NULL; }
void ui_servers_show(const char *id) {
    yb_snprintf(V.shown, sizeof V.shown, "%s", id ? id : "");
    const ui_srv *s = ui_srv_find(id);
    yb_snprintf(V.shown_name, sizeof V.shown_name, "%s", s ? s->name : "");
    L.open = 0;
}

const char *ui_srv_why(int why) {
    switch (why) {
    case YC_SSH_DENIED: return TR(srv_why_denied);
    case YC_SSH_HOSTKEY: return TR(srv_why_hostkey);
    case YC_SSH_HOSTKEY_CHANGED: return TR(srv_why_hostkey_changed);
    case YC_SSH_NO_HOST: return TR(srv_why_no_host);
    case YC_SSH_NO_ANSWER: return TR(srv_why_no_answer);
    case YC_SSH_LOST: return TR(srv_why_lost);
    case YC_SSH_NO_PROGRAM: return TR(srv_why_no_program);
    case YC_SSH_CONFIG: return TR(srv_why_config);
    case YC_SSH_CANCELLED: return TR(srv_why_cancelled);
    case YC_SSH_DEADLINE: return TR(srv_why_deadline);
    }
    return NULL;
}

static void state_line(cui_ctx *ui, yyjson_val *o) {
    yyjson_val *t = yyjson_obj_get(o, "test");
    int state = num(t, "state");
    char line[500], when[32];
    if (state == YC_SRV_TEST_CONNECTING) { kit_loader(ui, KIT_LOADER_DOTS, 12); kit_text(ui, TR(srv_state_connecting), .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true); return; }
    if (state == YC_SRV_TEST_OK) {
        char took[32];
        took_text(num(t, "ms"), took, sizeof took);
        int sudo = num(t, "sudo");
        TRF(line, sizeof line, srv_state_ok, TS("time", took));
        size_t k = strlen(line);
        if (sudo && k + 4 < sizeof line) yb_snprintf(line + k, sizeof line - k, " \xc2\xb7 %s", sudo == 1 ? TR(srv_state_sudo_none) : sudo == 2 ? TR(srv_state_sudo_asks) : TR(srv_state_sudo_free));
        k = strlen(line);
        if (str(t, "os")[0] && k + 4 < sizeof line) yb_snprintf(line + k, sizeof line - k, " \xc2\xb7 %s", str(t, "os"));   /* (the long one last: cut first) */
        kit_text(ui, line, .tone = KIT_TONE_ADDED, .nowrap = true, .fill = true);
        return;
    }
    if (state == YC_SRV_TEST_FAILED) {
        const char *w = ui_srv_why(num(t, "why"));
        TRF(line, sizeof line, srv_state_failed, TS("why", w ? w : yc_tr_core_rot(str(t, "line"))));
        kit_text(ui, line, .tone = KIT_TONE_ERROR, .nowrap = true, .fill = true);
        return;
    }
    int64_t at = yyjson_get_sint(yyjson_obj_get(o, "last_at"));
    if (at) { ui_srv_time(at, when, sizeof when); kit_text(ui, TRS(srv_last, TS("when", when)), .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true); }
    else kit_text(ui, TR(srv_never), .tone = KIT_TONE_MUTED, .nowrap = true, .fill = true);
}

/* a choice of a few: at the row's right as every setting's, under its name and words when that leaves them too little */
static void choice_row(cui_ctx *ui, const char *id, const char *label, const char *desc, const char *const *labels, int n, int *at, bool *changed) {
    float room = cui_scroll_get(ui, "server-detail").view_w - 2 * PAD - 2 * INSET;
    cui_push_id(ui, id);
    float w = cui_get_rect(ui, cui_make_id(ui, "seg")).w;   /* (as laid out last, the same in both places) */
    cui_pop_id(ui);
    bool under = room > 0 && room - w < 240;
    kit_setting_begin_ex(ui, id, label, &(kit_setting_opts){ .description = desc });
    if (!under) *changed = kit_segmented_in(ui, "seg", labels, n, at, 560);
    kit_setting_end(ui);
    if (!under) return;
    cui_push_id(ui, id);
    cui_row(ui, .width = CUI_FILL, .pad_left = INSET, .pad_right = INSET, .pad_bottom = 12) { *changed = kit_segmented_in(ui, "seg", labels, n, at, room < 560 ? room : 560); }
    cui_pop_id(ui);
}

static void connection_part(cui_ctx *ui, yyjson_val *o, const char *id) {
    const char *alias = str(o, "alias"), *jump = str(o, "jump_name"), *jnow = str(o, "jump_now");
    char desc[1300];
    kit_section(ui, TR(srv_group_connection)) {
        if (alias[0]) {
            TRF(desc, sizeof desc, srv_from_config_desc, TS("name", alias));
            kit_setting_begin_ex(ui, "from", TR(srv_from_config), &(kit_setting_opts){ .description = desc });
            const char *path = str(ui_srv_conf(), "path");
            if (!M.env[0] && path[0] && kit_icon_button(ui, CUI_ICON_FOLDER_OPEN, TR(srv_open_config))) yb_reveal(path);
            kit_setting_end(ui);
        }
        size_t k = (size_t)yb_snprintf(desc, sizeof desc, "%s", str(o, "login"));
        if (jump[0] || (alias[0] && jnow[0])) yb_snprintf(desc + k, sizeof desc - k, " \xc2\xb7 %s", TRS(srv_via, TS("jump", jump[0] ? jump : jnow)));
        kit_setting_begin_ex(ui, "address", TR(srv_address), &(kit_setting_opts){ .description = desc });
        if (kit_icon_button(ui, CUI_ICON_PENCIL, TR(srv_edit))) ui_server_edit_open(id);
        kit_setting_end(ui);
        if (alias[0] && str(o, "proxy_now")[0]) {
            TRF(desc, sizeof desc, srv_proxy, TS("cmd", str(o, "proxy_now")));
            kit_section_note(ui, desc);
        }
        int auth = num(o, "auth");
        const char *key = alias[0] ? str(o, "key_now") : str(o, "key");
        bool pw = yyjson_get_bool(yyjson_obj_get(o, "password"));
        if (pw) yb_snprintf(desc, sizeof desc, "%s", TR(srv_password_kept));
        else if (auth == YC_SRV_AUTH_PASSWORD) yb_snprintf(desc, sizeof desc, "%s", TR(srv_login_password));
        else if (key[0] && (auth == YC_SRV_AUTH_KEY || alias[0])) TRF(desc, sizeof desc, srv_login_key, TS("path", key));
        else yb_snprintf(desc, sizeof desc, "%s", TR(srv_login_auto));
        kit_setting_begin_ex(ui, "login", TR(srv_login), &(kit_setting_opts){ .description = desc });
        if (pw && kit_link(ui, "forget", TR(srv_forget))) ui_srv_send(YC_SRV_FORGET, id, NULL);
        kit_setting_end(ui);
        const char *print = str(o, "keyprint");
        kit_setting_begin_ex(ui, "print", TR(srv_fingerprint), &(kit_setting_opts){ .description = print[0] ? print : TR(srv_fingerprint_none) });
        if (print[0]) kit_copy_button(ui, "copy", print);
        kit_setting_end(ui);
    }
}

static void agent_part(cui_ctx *ui, yyjson_val *o, const char *id) {
    int level = num(o, "level"), tag = num(o, "tag");
    bool production = tag == YC_SRV_TAG_PRODUCTION, changed = false;
    kit_section(ui, TR(srv_group_agent)) {
        const char *levels[YC_SRV_LEVELS] = { TR(srv_level_off), TR(srv_level_ask), TR(srv_level_read), TR(srv_level_all) };
        const char *descs[YC_SRV_LEVELS] = { TR(srv_level_off_desc), TR(srv_level_ask_desc), TR(srv_level_read_desc), TR(srv_level_all_desc) };
        int at = level;
        choice_row(ui, "level", TR(srv_agent_level_title), descs[level < YC_SRV_LEVELS ? level : 0], levels, YC_SRV_LEVELS, &at, &changed);
        if (changed) {
            if (production && at == YC_SRV_LEVEL_ALL) { yb_replace(&M.toast_text, TR(srv_level_no_all)); M.toast_tone = 0; }
            else ui_srv_set_int(id, "level", at);
        }
        if (level != YC_SRV_LEVEL_OFF) {
            char names[600] = "";
            size_t i, n, k = 0;
            yyjson_val *x;
            yyjson_arr_foreach(yyjson_obj_get(o, "projects"), i, n, x) {
                const ui_project *p = model_project(yyjson_get_sint(x));
                if (p && k + 4 < sizeof names) k += (size_t)yb_snprintf(names + k, sizeof names - k, "%s%s", k ? ", " : "", p->name);
            }
            kit_setting_begin_ex(ui, "projects", TR(srv_projects), &(kit_setting_opts){ .description = names[0] ? names : TR(srv_projects_none) });
            if (kit_link(ui, "choose", TR(srv_projects_choose))) ui_server_projects_open(id);
            kit_setting_end(ui);
            bool sudo = yyjson_get_bool(yyjson_obj_get(o, "sudo_ask")), write = yyjson_get_bool(yyjson_obj_get(o, "write_ask"));
            kit_setting_begin_ex(ui, "sudo", TR(srv_sudo_ask), &(kit_setting_opts){ .description = TR(srv_sudo_ask_desc) });
            if (kit_switch(ui, "on", sudo)) ui_srv_set_bool(id, "sudo_ask", !sudo);
            kit_setting_end(ui);
            kit_setting_begin_ex(ui, "write", TR(srv_write_ask), &(kit_setting_opts){ 0 });
            if (kit_switch(ui, "on", write)) ui_srv_set_bool(id, "write_ask", !write);
            kit_setting_end(ui);
            char rules[1200] = "";
            k = 0;
            yyjson_arr_foreach(yyjson_obj_get(o, "rules"), i, n, x) {   /* (64 at most; what does not fit is counted by its end) */
                char one[200];
                const char *c = yyjson_get_str(x);
                const char *in = strchr(c, '\x1f');   /* (its folder after it) */
                size_t cn = in ? (size_t)(in - c) : strlen(c);
                yb_clean_line(one, sizeof one, c, cn, in ? 120 : sizeof one - 1);
                if (in) { size_t at = strlen(one); yb_snprintf(one + at, sizeof one - at, "  (%s)", in + 1); }
                if (k + 220 < sizeof rules) k += (size_t)yb_snprintf(rules + k, sizeof rules - k, "%s%s", k ? "\n" : "", one);
                else { yb_snprintf(rules + k, sizeof rules - k, "\n+%d", (int)(n - i)); break; }
            }
            kit_setting_begin_ex(ui, "rules", TR(srv_rules), &(kit_setting_opts){ .description = production ? TR(srv_rules_production) : rules[0] ? rules : TR(srv_rules_none) });
            if (rules[0] && kit_icon_button(ui, CUI_ICON_TRASH_2, TR(srv_rules_clear))) ui_server_rules_open(id);
            kit_setting_end(ui);
            int off = (int)yyjson_arr_size(yyjson_obj_get(o, "off"));   /* "not in this conversation", said in a request's card */
            if (off) {
                kit_setting_begin_ex(ui, "off", TR(srv_off), &(kit_setting_opts){ .description = TRS(srv_off_desc, TN("n", off)) });
                if (kit_link(ui, "on-again", TR(srv_off_clear))) { char j[80]; yb_snprintf(j, sizeof j, "{\"id\":\"%s\",\"off\":[]}", id); ui_srv_send(YC_SRV_SET, j, NULL); }
                kit_setting_end(ui);
            }
            const char *note = str(o, "note");
            kit_setting_begin_ex(ui, "note", TR(srv_note), &(kit_setting_opts){ .description = note[0] ? note : TR(srv_note_none) });
            if (kit_icon_button(ui, CUI_ICON_PENCIL, note[0] ? TR(srv_edit) : TR(srv_note_add))) ui_server_note_open(id);
            kit_setting_end(ui);
        }
        const char *owns[2] = { TR(srv_own_tell), TR(srv_own_refuse) };
        at = num(o, "own_ssh") == YC_SRV_OWN_REFUSE;
        choice_row(ui, "own", TR(srv_own_ssh), TR(srv_own_ssh_desc), owns, 2, &at, &changed);
        if (changed) ui_srv_set_int(id, "own_ssh", at ? YC_SRV_OWN_REFUSE : YC_SRV_OWN_TELL);
    }
}

static void recent_part(cui_ctx *ui, const char *id) {
    char path[40];
    yb_snprintf(path, sizeof path, "server=%s", id);
    yyjson_val *rows = log_page(-1, path, NULL, NULL), *o;
    size_t i, n, shown = yyjson_arr_size(rows) < 3 ? yyjson_arr_size(rows) : 3;
    kit_section_head_begin(ui, TR(srv_group_recent));
    if (shown && kit_link(ui, "all", TR(srv_log_all))) ui_srvlog_show(id);
    kit_section_head_end(ui);
    if (!rows) cui_gap(ui, LOG_H);
    else if (!shown) kit_setting_empty(ui, TR(srvlog_none));
    else yyjson_arr_foreach(rows, i, n, o) { if (i >= 3) break; log_row(ui, o, i > 0, true); }
    kit_section_end(ui);
}

static void detail_page(cui_ctx *ui) {
    char id[24];
    yb_snprintf(id, sizeof id, "%s", V.shown);
    bool gone = false;
    yyjson_val *o = ui_srv_detail(id, &gone);
    if (gone) { V.shown[0] = 0; return; }
    if (o) yb_snprintf(V.shown_name, sizeof V.shown_name, "%s", str(o, "name"));
    yyjson_val *t = yyjson_obj_get(o, "test");
    bool going = num(t, "state") == YC_SRV_TEST_CONNECTING;
    cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER, .pad_left = PAD - 6, .pad_right = PAD, .pad_bottom = 10) {
        if (kit_icon_button(ui, CUI_ICON_CHEVRON_LEFT, TR(srv_back))) V.shown[0] = 0;
        if (o) state_line(ui, o); else cui_box(ui, .width = CUI_FILL) {}
        if (kit_button(ui, "test", going ? TR(srv_test_stop) : TR(srv_test), KIT_BUTTON_NEUTRAL, o != NULL)) ui_srv_send(going ? YC_SRV_STOP : YC_SRV_TEST, id, NULL);
        if (kit_button(ui, "files", TR(srv_open_files), KIT_BUTTON_NEUTRAL, o != NULL)) ui_srvfiles_open(id);
        if (kit_button(ui, "terminal", TR(srv_open_terminal), KIT_BUTTON_PRIMARY, o != NULL)) ui_server_terminal(id);
    }
    cui_push_id(ui, id);
    if (V.jump > 0) { cui_scroll_jump(ui, "server-detail", V.jump); V.jump = 0; }
    cui_scroll(ui, .id = "server-detail", .width = CUI_FILL, .height = CUI_FILL) {
        cui_column(ui, .width = CUI_FILL, .pad_left = PAD, .pad_right = PAD, .pad_bottom = 24, .gap = GAP) {
            if (!o) {
                const ui_res *r = ui_res_use((yc_rkey){ RK_SERVER, 0, 0, id }, YC_PRIO_VISIBLE);
                ui_res_wait(ui, r, "server-loading", 8, 54, 12);
            } else {
                if (num(t, "state") == YC_SRV_TEST_FAILED && num(t, "why") == YC_SSH_HOSTKEY_CHANGED) {
                    char host[300], desc[900];
                    const char *h = str(o, "host_now")[0] ? str(o, "host_now") : str(o, "host");
                    int port = num(o, "port_now");
                    if (port && port != 22) yb_snprintf(host, sizeof host, "\"[%s]:%d\"", h, port); else yb_snprintf(host, sizeof host, "%s", h);
                    TRF(desc, sizeof desc, srv_changed_desc, TS("print", str(t, "print")), TS("host", host));
                    kit_alert(ui, TR(srv_changed_title), desc, KIT_TONE_ERROR);
                } else if (num(t, "state") == YC_SRV_TEST_FAILED && str(t, "line")[0] && ui_srv_why(num(t, "why"))) {   /* ssh's own words */
                    kit_text(ui, str(t, "line"), .small = true, .mono = true, .tone = KIT_TONE_MUTED, .fill = true, .anywhere = true);
                }
                connection_part(ui, o, id);
                agent_part(ui, o, id);
                recent_part(ui, id);
                kit_section(ui, NULL) {
                    kit_setting_begin_ex(ui, "delete", TR(srv_delete_row), &(kit_setting_opts){ .description = TR(srv_delete_row_desc) });
                    if (kit_button(ui, "go", TR(srv_delete_item), KIT_BUTTON_DANGER, !here.broken)) ui_server_delete_open(id);
                    kit_setting_end(ui);
                }
            }
        }
    }
    cui_pop_id(ui);
}

void ui_servers_actions(cui_ctx *ui) {
    const ui_srv *s;
    int state, n = ui_srv_list(&s, &state);
    if (state == UI_SRV_READY && !n) return;   /* (the empty page has them, larger) */
    if (kit_button(ui, "import", TR(srv_import), KIT_BUTTON_NEUTRAL, state == UI_SRV_READY)) ui_server_import_open();
    if (kit_button(ui, "add", TR(srv_add), KIT_BUTTON_PRIMARY, state == UI_SRV_READY)) ui_server_add_open();
}

void ui_servers_page(cui_ctx *ui) {
    V.rows = 0;
    if (V.shown[0]) { const ui_srv *s; ui_srv_list(&s, NULL); detail_page(ui); }
    else list_page(ui);
}

void ui_servers_test_scroll(float y) { V.jump = y; }
int ui_servers_test_rows(void) { return V.rows; }
int ui_srvlog_test_rows(void) { return L.rows; }
void ui_srvlog_test_open(int row) { L.open_test = row; }
int ui_srvlog_test_only(void) { return L.only && L.open == L.only && L.rows == 1; }
void ui_srvlog_test_back(void) { L.test_back = true; }
