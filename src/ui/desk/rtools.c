/* rtools.h: one environment's engine (client/rtools.h), its files' page and its ports, kept over a switch of the environment (at
 * most ENVS of them, the one used longest ago gone first): what was being moved goes on when it is come back to, and its
 * ports are listened on again. While another environment is current its connection is not there: nothing moves and
 * nothing is listened on. The ports are this computer's to remember ("ui.remotePorts" of its settings, by environment). */
#include "ui/desk/rtools.h"
#ifdef YC_HAVE_TOOLS
#include <ykit/kit.h>
#include "ui/ui_internal.h"
#include "ui/desk/desk.h"
#include "ui/desk/rtools_desk.h"
#include "ui/env.h"
#include "ui/lang/tr.h"
#include "ui/settings.h"
#include "client/link_npf.h"
#include "client/rtools.h"
#include "os/wake.h"
#include "proto/link.h"
#include "proto/route.h"
#include "base/util.h"
#include "yremote/os/files.h"
#include "yremote/proto/lists.h"
#include "yremote/ui/files_page.h"
#include "yremote/ui/ports_card.h"
#include "yremote/viewer/local_fs.h"
#include <cui/cui_app.h>
#include <uv.h>
#include <stdlib.h>
#include <string.h>
#ifdef small
#undef small
#endif

#define ENVS 4
#define FOLLOWED 16               /* tasks begun outside the page (a drop, a menu), whose end is said */
#define OPEN_WAIT 8.0             /* a port that is not listened on after this long: said, the link not opened */
#define ANSWER_WAIT 30.0          /* after the link was opened: this long a port nobody listens on there is said */
#define PORTS_JSON_MAX (32u << 10)

void yc_link_ssh_tools(void (*on)(const yc_msg *m));   /* ui/link_ssh.c */

typedef struct {
    char env[24];                 /* "" free */
    int who;                      /* its place, the local engine's number for it */
    yc_rtools *t;
    yr_files *files;
    yr_ports *ports;
    double used;
    struct { uint32_t id; bool out, seen; } followed[FOLLOWED];   /* seen: in the engine's list by now (its thread puts it there) */
    int nfollowed;
} renv;

static struct {
    bool inited;
    uv_mutex_t lock;              /* cur: read by the connection's thread */
    yc_rtools *cur;
    renv e[ENVS];
    yr_local_fs *local;
    bool live, can;               /* the current environment's connection greeted this window; its core has CMD_TOOLS */
    bool page;
    int tab;
    /* a localhost link: asked about, then waited for, then watched */
    struct { bool ask; char env[24], url[2048], scheme[8], rest[1800]; uint16_t port, local; } link;
    struct { int step; /* 1 until it listens, 2 opened */ char env[24], url[2048]; uint16_t port, local; double since; uint32_t whys; } go;
    int shown_toast;              /* kit_toast_action's: its button opens the page */
    char last_url[256], said[400];   /* (self tests) */
} G;

/* ---- the connection's side ---- */

static void on_tools(const yc_msg *m) {   /* the connection's thread */
    uv_mutex_lock(&G.lock);
    if (G.cur) yc_rtools_event(G.cur, m);
    uv_mutex_unlock(&G.lock);
}

/* (sent only while it is live: between ui_rtools_hello and ui_rtools_down the remote link is there) */
static bool t_send(void *u, yc_msg *m) { (void)u; yc_core_send(m); return true; }
static void t_fs(void *u, const yr_fs_reply *r) { yr_files_reply(((renv *)u)->files, true, r); yb_wake_ui(); }
static void t_news(void *u) { (void)u; yb_wake_ui(); }
static void l_fs(void *u, int who, const yr_fs_reply *r) { (void)u; if (G.e[who].files) yr_files_reply(G.e[who].files, false, r); yb_wake_ui(); }

/* ---- the ports kept ---- */

static int ports_all(yr_ports_kept *l) {
    int n = 0;
    const char *j = ui_pref_remote_ports();
    if (j && *j) yr_ports_parse(j, strlen(j), l, YR_PORTS_TARGETS, &n);
    return n;
}

static void ports_keep(const yr_ports_kept *k) {
    yr_ports_kept *l = yb_calloc(YR_PORTS_TARGETS, sizeof *l);
    int n = yr_ports_put(l, ports_all(l), YR_PORTS_TARGETS, k);
    char *j = yb_malloc(PORTS_JSON_MAX);
    ui_pref_set_remote_ports(n && yr_ports_json(l, n, j, PORTS_JSON_MAX) ? j : NULL);
    free(j);
    free(l);
}

/* ---- an environment's ---- */

static renv *find(const char *env) {
    for (int i = 0; *env && i < ENVS; i++) if (!strcmp(G.e[i].env, env)) return &G.e[i];
    return NULL;
}
static renv *now(void) { return G.inited && M.env[0] ? find(M.env) : NULL; }

static void let_go(renv *e) {
    if (!e->env[0]) return;
    yr_ports_tools(e->ports, (yr_tools_ref){ 0 }, false);
    yr_files_tools(e->files, (yr_tools_ref){ 0 });
    yc_rtools_close(e->t);
    e->t = NULL;
    yr_ports_free(e->ports);
    e->ports = NULL;
    yr_local_fs_gone(G.local, e->who);
    yr_files_reset(e->files);     /* (kept for the place's next one: an answer of this computer's may be on its way) */
    e->nfollowed = 0;
    e->env[0] = 0;
}

static renv *make(const char *env) {   /* (this computer's settings are here: ui_rtools_hello) */
    renv *e = find(env);
    if (e) { e->used = yb_now(); return e; }
    for (int i = 0; i < ENVS && !e; i++) if (!G.e[i].env[0]) e = &G.e[i];
    for (int busy = 0; busy < 2 && !e; busy++)   /* the one used longest ago; one that still has something to move after the others */
        for (int i = 0; i < ENVS; i++)
            if ((busy || !yr_files_running(yr_tools_of(yc_rtools_engine(G.e[i].t)))) && (!e || G.e[i].used < e->used)) e = &G.e[i];
    let_go(e);
    e->who = (int)(e - G.e);
    if (!G.local) G.local = yr_local_fs_open(l_fs, NULL);
    if (!e->files) e->files = yr_files_new(G.local, e->who);
    yc_rtools_cfg c = { .send = t_send, .fs = t_fs, .tasks = t_news, .fwd = t_news, .u = e };
    e->t = yc_rtools_open(&c);
    yr_files_tools(e->files, yr_tools_of(yc_rtools_engine(e->t)));
    yr_ports_kept *l = yb_calloc(YR_PORTS_TARGETS, sizeof *l), k;
    memset(&k, 0, sizeof k);
    yb_snprintf(k.target, sizeof k.target, "%s", env);
    for (int i = 0, n = ports_all(l); i < n; i++) if (!strcmp(l[i].target, env)) k = l[i];
    free(l);
    e->ports = yr_ports_new(&k);
    yr_ports_only_it(e->ports);
    yb_snprintf(e->env, sizeof e->env, "%s", env);
    e->used = yb_now();
    return e;
}

void ui_rtools_init(void) {
    if (G.inited) return;
    if (uv_mutex_init(&G.lock)) abort();
    yc_desk_ident_set();
    G.inited = true;
    yc_link_ssh_tools(on_tools);
    yc_link_npf_tools(on_tools);
}

void ui_rtools_quit(void) {   /* (the links are stopped: yc_core_stop) */
    if (!G.inited) return;
    ui_rtools_down();
    for (int i = 0; i < ENVS; i++) let_go(&G.e[i]);
    yr_local_fs_close(G.local);
    G.local = NULL;
    for (int i = 0; i < ENVS; i++) { yr_files_free(G.e[i].files); G.e[i].files = NULL; }
    G.inited = false;
}

static bool scope_ok(void) { return M.core.scope != YC_SCOPE_VIEW; }

void ui_rtools_hello(const yc_msg *m) {
    if (!G.inited || !M.env[0] || !M.core.remote) return;
    ui_rtools_down();             /* (another connection than the last: its channels are gone) */
    renv *e = make(M.env);
    G.can = (m->seq & YC_CAP_TOOLS) != 0;
    G.live = true;
    uv_mutex_lock(&G.lock);
    G.cur = e->t;
    uv_mutex_unlock(&G.lock);
    yc_rtools_link(e->t, true, G.can, M.core.scope);
}

void ui_rtools_down(void) {
    if (!G.inited || !G.live) return;
    G.live = false;
    uv_mutex_lock(&G.lock);
    yc_rtools *t = G.cur;
    G.cur = NULL;
    uv_mutex_unlock(&G.lock);
    if (t) yc_rtools_link(t, false, false, 0);
}

void ui_rtools_forget(const char *env) {
    renv *e = G.inited ? find(env) : NULL;
    if (e && !(G.live && !strcmp(M.env, env))) let_go(e);
    yr_ports_kept k;
    memset(&k, 0, sizeof k);
    yb_snprintf(k.target, sizeof k.target, "%s", env);
    const char *j = ui_pref_remote_ports();
    if (j && strstr(j, env)) ports_keep(&k);
}

/* ---- what can be done now ---- */

bool ui_rtools_has(void) { return G.inited && M.env[0] != 0; }

const char *ui_rtools_no(void) {
    if (!ui_rtools_has() || !G.live) return "";     /* (not known yet: the page says it is being connected to) */
    return !G.can ? TR(rtools_no_old) : !scope_ok() ? TR(rtools_no_scope) : "";
}
static const char *no_more(void) { return !G.can ? TR(rtools_no_old_more) : TR(rtools_no_scope_more); }

static const char *env_name(void) { const struct ui_env *e = ui_env_now(); return e && e->name[0] ? e->name : "?"; }

bool ui_rtools_shown(void) { return G.page && ui_rtools_has(); }
void ui_rtools_leave(void) { G.page = false; }
void ui_rtools_open(int tab) {
    if (!ui_rtools_has()) return;
    if (tab == RTOOLS_FILES || tab == RTOOLS_PORTS) G.tab = tab;
    ui_desk_page_off();
    G.page = true;
}

/* ---- files begun outside the page ---- */

static void say(const char *text, int tone) { yb_replace(&M.toast_text, text); M.toast_tone = tone; yb_snprintf(G.said, sizeof G.said, "%s", text); }
static void say_bad(const char *text) { say(text, 2); }

static void follow(renv *e, uint32_t id, bool out) {
    if (e->nfollowed == FOLLOWED) { memmove(e->followed, e->followed + 1, sizeof e->followed[0] * (FOLLOWED - 1)); e->nfollowed--; }
    e->followed[e->nfollowed].id = id;
    e->followed[e->nfollowed].seen = false;
    e->followed[e->nfollowed++].out = out;
}

static bool begin(const char *const *paths, int n, const char *dir, bool out) {
    renv *e = now();
    const char *no = ui_rtools_no();
    if (!e || no[0] || n < 1) {
        say_bad(no[0] ? no : TR(rtools_wait));
        return false;
    }
    yr_tools *t = yc_rtools_engine(e->t);
    uint32_t id = out ? yr_tools_put(t, paths, n, dir) : yr_tools_get(t, paths, n, dir);
    const char *base = yr_fs_base(paths[0]);
    char what[300], line[512];
    if (n > 1) TRF(what, sizeof what, rtools_and_more, TS("name", base), TN("n", n));
    else yb_snprintf(what, sizeof what, "%s", base);
    if (!id) TRF(line, sizeof line, rtools_too_many, TS("what", what));
    else if (out) TRF(line, sizeof line, rtools_putting, TS("what", what), TS("name", env_name()));
    else TRF(line, sizeof line, rtools_getting, TS("what", what));
    if (!id || !ui_rtools_shown() || G.tab != RTOOLS_FILES) say(line, id ? 0 : 2);   /* (the page lists it: a toast would lie over its buttons) */
    if (id) follow(e, id, out);
    return id != 0;
}

bool ui_rtools_put(const char *const *paths, int n, const char *dir) { return begin(paths, n, dir, true); }
bool ui_rtools_get(const char *const *paths, int n) {
    char dir[1024];
    yr_downloads_dir(dir, sizeof dir);
    return begin(paths, n, dir, false);
}

/* the ones begun outside the page: ended, or waiting for the person: said, with the way to the page */
static void follow_frame(cui_ctx *ui, renv *e) {
    if (!e->nfollowed) return;
    static yr_task_info l[YR_TASKS_KEEP];
    int n = yr_tasks_list(yr_tools_tasks(yc_rtools_engine(e->t)), l, YR_TASKS_KEEP);
    for (int i = e->nfollowed - 1; i >= 0; i--) {
        const yr_task_info *k = NULL;
        for (int j = 0; j < n && !k; j++) if (l[j].id == e->followed[i].id) k = &l[j];
        if (k) e->followed[i].seen = true;
        else if (!e->followed[i].seen) continue;
        if (k && k->state != YR_TK_ASK && k->state != YR_TK_DONE && k->state != YR_TK_FAILED && k->state != YR_TK_STOPPED) continue;
        bool out = e->followed[i].out;
        memmove(&e->followed[i], &e->followed[i + 1], sizeof e->followed[0] * (size_t)(e->nfollowed - i - 1));
        e->nfollowed--;
        if (!k || k->state == YR_TK_STOPPED || ui_rtools_shown()) continue;   /* (the page shows it) */
        char line[400];
        if (k->state == YR_TK_ASK) TRF(line, sizeof line, rtools_there_already, TN("n", k->conflicts));
        else if (k->state == YR_TK_FAILED || k->failed) TRF(line, sizeof line, rtools_not_all, TS("what", k->name));
        else if (out) TRF(line, sizeof line, rtools_put_done, TN("n", k->files), TS("name", env_name()));
        else TRF(line, sizeof line, rtools_get_done, TN("n", k->files));
        yb_snprintf(G.said, sizeof G.said, "%s", line);
        if (k->state == YR_TK_DONE && !k->failed) kit_toast(ui, line, 1);
        else G.shown_toast = kit_toast_action(ui, line, NULL, TR(rtools_look), 12);
    }
    if (G.shown_toast && kit_toast_clicked(ui, G.shown_toast)) { G.shown_toast = 0; ui_rtools_open(RTOOLS_FILES); }
}

/* ---- a link to that machine's own address ---- */

typedef struct { char scheme[8]; int port; const char *rest; } own_addr;

static bool own_address(const char *url, own_addr *a) {
    memset(a, 0, sizeof *a);
    bool s = !strncasecmp(url, "https://", 8);
    if (!s && strncasecmp(url, "http://", 7)) return false;
    yb_snprintf(a->scheme, sizeof a->scheme, "%s", s ? "https" : "http");
    const char *h = url + (s ? 8 : 7), *e = h + strcspn(h, "/?#");
    static const char *const NAMES[] = { "localhost", "127.0.0.1", "[::1]", "0.0.0.0", "[::]" };
    const char *p = NULL;
    for (size_t i = 0; i < sizeof NAMES / sizeof *NAMES && !p; i++) {
        size_t n = strlen(NAMES[i]);
        if ((size_t)(e - h) >= n && !strncasecmp(h, NAMES[i], n) && (h + n == e || h[n] == ':')) p = h + n;
    }
    if (!p) return false;
    a->rest = e;
    a->port = s ? 443 : 80;
    if (p == e || p + 1 == e) return true;
    long v = 0;
    for (const char *c = p + 1; c < e; c++) { if (*c < '0' || *c > '9' || v > 65535) return false; v = v * 10 + (*c - '0'); }
    a->port = (int)v;
    return v > 0 && v < 65536;
}

static int rule_of(const yr_ports_kept *k, int port) {   /* the one to that port of the machine itself, on before off; -1 */
    int at = -1;
    for (int i = 0; i < k->n; i++)
        if (k->r[i].port == port && (!strcmp(k->r[i].host, "localhost") || !strcmp(k->r[i].host, "127.0.0.1")) && (at < 0 || (k->r[i].on && !k->r[at].on))) at = i;
    return at;
}

static void go_begin(renv *e, uint16_t port, uint16_t local, const char *url) {
    yr_fwd_looks l;
    G.go.step = 1;
    G.go.port = port;
    G.go.local = local;
    G.go.since = yb_now();
    G.go.whys = 0;
    const yr_ports_kept *k = yr_ports_have(e->ports);
    int i = rule_of(k, port);
    if (i >= 0 && yr_tools_fwd_look(yc_rtools_engine(e->t), &l)) G.go.whys = l.r[i].whys;
    yb_snprintf(G.go.env, sizeof G.go.env, "%s", e->env);
    yb_snprintf(G.go.url, sizeof G.go.url, "%s", url);
}

bool ui_rtools_link(const char *url) {
    own_addr a;
    if (!ui_rtools_has() || !own_address(url, &a)) return false;
    renv *e = now();
    const char *no = ui_rtools_no();
    if (!e || !G.live || no[0]) { say_bad(no[0] ? TRS(rtools_link_no, TS("why", no)) : TR(rtools_wait)); return true; }
    if (strlen(url) >= sizeof G.link.url - 16) return false;
    const yr_ports_kept *k = yr_ports_have(e->ports);
    int i = rule_of(k, a.port);
    yr_fwd_looks l;
    if (i >= 0 && k->r[i].on && yr_tools_fwd_look(yc_rtools_engine(e->t), &l) && l.r[i].state == YR_FR_ON) {   /* one already: no question */
        char u[2048];
        yb_snprintf(u, sizeof u, "%s://localhost:%u%s", a.scheme, k->r[i].local, a.rest);
        go_begin(e, (uint16_t)a.port, k->r[i].local, u);
        return true;
    }
    if (i < 0 && k->n >= YR_FWD_RULES) { say_bad(TRS(rtools_link_full, TN("n", YR_FWD_RULES))); return true; }
    G.link.ask = true;
    yb_snprintf(G.link.env, sizeof G.link.env, "%s", M.env);
    yb_snprintf(G.link.scheme, sizeof G.link.scheme, "%s", a.scheme);
    yb_snprintf(G.link.rest, sizeof G.link.rest, "%s", a.rest);
    G.link.port = (uint16_t)a.port;
    /* the same number here when it is free, so that what the page says about itself is true; one below 1024 is the system's */
    G.link.local = yr_ports_free_port(e->ports, (uint16_t)(a.port < 1024 ? a.port + 8000 : a.port));
    return true;
}

static void link_yes(void) {
    renv *e = now();
    G.link.ask = false;
    if (!e || strcmp(e->env, G.link.env)) return;
    const yr_ports_kept *k = yr_ports_have(e->ports);
    int i = rule_of(k, G.link.port);
    yr_port_kept r;
    memset(&r, 0, sizeof r);
    if (i >= 0) r = k->r[i];
    r.on = true;
    r.local = G.link.local;
    r.port = G.link.port;
    if (i < 0) yb_snprintf(r.host, sizeof r.host, "localhost");
    if (!yr_ports_put_one(e->ports, i < 0 ? k->n : i, &r)) { say_bad(TRS(rtools_link_failed, TN("port", r.local))); return; }
    ports_keep(yr_ports_have(e->ports));
    char u[2048];
    yb_snprintf(u, sizeof u, "%s://localhost:%u%s", G.link.scheme, r.local, G.link.rest);
    go_begin(e, r.port, r.local, u);
}

static void link_dialog(cui_ctx *ui) {
    if (G.link.ask && strcmp(G.link.env, M.env)) G.link.ask = false;
    char title[256], desc[400], here[32], line[200];
    yb_snprintf(here, sizeof here, "localhost:%u", G.link.local);
    TRF(title, sizeof title, rtools_link_title, TS("name", env_name()), TN("port", G.link.port));
    TRF(desc, sizeof desc, rtools_link_desc, TS("name", env_name()), TS("here", here));
    kit_dialog(ui, title, &G.link.ask, .description = desc) {
        if (G.link.local != G.link.port) {
            if (G.link.port < 1024) TRF(line, sizeof line, rtools_link_low, TN("port", G.link.port), TN("local", G.link.local));
            else TRF(line, sizeof line, rtools_link_other, TN("port", G.link.port), TN("local", G.link.local));
            kit_text(ui, line, .tone = KIT_TONE_MUTED, .fill = true);
        }
        kit_dialog_footer(ui) {
            if (kit_button(ui, "link-no", TR(common_cancel), KIT_BUTTON_NEUTRAL, true)) G.link.ask = false;
            if (kit_button(ui, "link-yes", TR(rtools_link_go), KIT_BUTTON_PRIMARY, true) || cui_key_pressed(ui, CUI_KEY_ENTER)) link_yes();
        }
    }
}

static void go_frame(cui_ctx *ui) {   /* the port wanted: listened on, the link opened; then whether anything answers there */
    if (!G.go.step) return;
    renv *e = now();
    if (!e || strcmp(e->env, G.go.env)) { G.go.step = 0; return; }
    yr_fwd_looks l;
    int i = rule_of(yr_ports_have(e->ports), G.go.port);
    bool look = i >= 0 && yr_tools_fwd_look(yc_rtools_engine(e->t), &l);
    double past = yb_now() - G.go.since;
    if (G.go.step == 1) {
        if (look && l.r[i].state == YR_FR_ON) {
            yb_snprintf(G.last_url, sizeof G.last_url, "%s", G.go.url);
            if (!ui_kept_back("a page")) cui_app_open_url(G.go.url);
            G.go.step = 2;
            G.go.since = yb_now();
        } else if (i < 0 || (look && (l.r[i].state == YR_FR_TAKEN || l.r[i].state == YR_FR_FAILED)) || past > OPEN_WAIT) {
            say_bad(TRS(rtools_link_failed, TN("port", G.go.local)));
            G.go.step = 0;
        }
        cui_request_wakeup(ui, 0.05f);
        return;
    }
    if (look && l.refused) { say_bad(TRS(rtools_link_no, TS("why", TR(rtools_no_now)))); G.go.step = 0; return; }
    if (look && l.r[i].why && l.r[i].whys != G.go.whys) {
        if (l.r[i].why == YR_FW_OURS) say_bad(TRS(rtools_link_ours, TN("port", G.go.port)));
        else say_bad(TRS(rtools_link_nobody, TS("name", env_name()), TN("port", G.go.port)));
        G.go.step = 0;
        return;
    }
    if (past > ANSWER_WAIT) G.go.step = 0;
    else cui_request_wakeup(ui, 0.5f);
}

/* ---- each frame ---- */

void ui_rtools_frame_begin(void) {
    if (!G.inited) return;
    if (G.page && !ui_rtools_has()) G.page = false;
    for (int i = 0; i < ENVS; i++) {
        renv *e = &G.e[i];
        if (!e->env[0]) continue;
        bool here = !strcmp(e->env, M.env);
        /* the current one's are listened on, also while its connection comes back (a page loading waits); never another's */
        yr_ports_tools(e->ports, yr_tools_of(yc_rtools_engine(e->t)), here && !(G.live && ui_rtools_no()[0]));
    }
}

void ui_rtools_overlays(cui_ctx *ui) {
    if (!G.inited) return;
    renv *e = now();
    if (e) follow_frame(ui, e);
    go_frame(ui);
    link_dialog(ui);
}

/* ---- the row ---- */

void ui_rtools_row(cui_ctx *ui) {
    const char *no = ui_rtools_no();
    char label[160];
    yb_snprintf(label, sizeof label, "%s", TR(rtools_title));
    renv *e = now();
    if (e) {
        static yr_task_info l[YR_TASKS_KEEP];
        int n = yr_tasks_list(yr_tools_tasks(yc_rtools_engine(e->t)), l, YR_TASKS_KEEP), going = 0, asks = 0;
        uint64_t done = 0, all = 0;
        bool counted = true;
        for (int i = 0; i < n; i++) {
            if (l[i].state >= YR_TK_DONE) continue;
            going++;
            asks += l[i].state == YR_TK_ASK;
            done += l[i].bytes;
            all += l[i].bytes_all;
            counted &= l[i].files_all > 0;
        }
        if (asks) TRF(label, sizeof label, rtools_row_asks, TS("title", TR(rtools_title)));
        else if (going && counted && all) TRF(label, sizeof label, rtools_row_going, TS("title", TR(rtools_title)), TN("pct", (int)(done >= all ? 100 : done * 100 / all)));
        else if (going) TRF(label, sizeof label, rtools_row_begun, TS("title", TR(rtools_title)));
    }
    cui_push_id(ui, "rtools-row");
    cui_box(ui, .width = CUI_FILL, .opacity = no[0] ? 0.5f : 1.0f) {
        if (kit_nav_item(ui, "rtools-open", label, CUI_ICON_FOLDER, ui_rtools_shown())) ui_rtools_open(-1);   /* (greyed too: the page says what to do about it) */
    }
    if (no[0] && kit_hovering(ui, "rtools-open")) kit_tooltip(ui, no, 0);
    cui_pop_id(ui);
}

/* ---- the page ---- */

void ui_rtools_page(cui_ctx *ui, float w, float h) {
    renv *e = now();
    const char *no = ui_rtools_no();
    const kit_palette *p = kit_pal();
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_W)) ui_rtools_leave();
    cui_column(ui, .width = CUI_FILL, .height = CUI_PX(h), .bg = kit_c(p->editor_bg)) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TOP_BAR), .align = CUI_ALIGN_CENTER, .pad_right = 8, .gap = 8) {
            ui_frame_page_left(ui);
            const char *names[2] = { TR(rtools_files), TR(rtools_ports) };
            kit_segmented(ui, "rtools-tab", names, 2, &G.tab);
            if (w >= 520) kit_text(ui, env_name(), .tone = KIT_TONE_MUTED, .nowrap = true);
            ui_drag_area(ui, "drag-rtools", CUI_FILL);
            if (kit_icon_button(ui, CUI_ICON_X, TR(rtools_close))) ui_rtools_leave();
        }
        kit_separator(ui);
        float ph = h - KIT_TOP_BAR - 1;
        if (no[0] || !e) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_PX(ph), .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER, .pad = 24)
                kit_empty(ui, no[0] ? no : TR(rtools_wait), G.tab == RTOOLS_PORTS ? CUI_ICON_LINK : CUI_ICON_FOLDER, no[0] ? no_more() : NULL, NULL);
        } else if (G.tab == RTOOLS_PORTS) {
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(ph)) {
                const yr_ports_kept *k = yr_ports_page(ui, e->ports, env_name(), G.live, true, true);
                if (k) ports_keep(k);
            }
        } else yr_files_page(ui, e->files, env_name(), G.live ? YR_VS_LIVE : YR_VS_CONNECTING, true, w, ph);
    }
}

/* ---- the remote desktop's two tabs (rtools_desk.h) ---- */

bool ui_rtools_desk(yr_desk_tools *t) {
    memset(t, 0, sizeof *t);
    if (!ui_rtools_has()) return false;
    renv *e = now();
    const char *no = ui_rtools_no();
    if (no[0]) { t->no = no; t->no_more = no_more(); return true; }
    if (!e) { t->no = TR(rtools_wait); return true; }
    t->files = e->files;
    t->ports = e->ports;
    t->v = yr_tools_of(yc_rtools_engine(e->t));
    t->state = G.live ? YR_VS_LIVE : YR_VS_CONNECTING;
    return true;
}
void ui_rtools_desk_ports(const yr_ports_kept *k) { ports_keep(k); }

/* ---- self tests ---- */

void ui_rtools_test_look(ui_rtools_look *o) {
    memset(o, 0, sizeof *o);
    o->ask_open = G.link.ask;
    yb_snprintf(o->last_url, sizeof o->last_url, "%s", G.last_url);
    yb_snprintf(o->said, sizeof o->said, "%s", G.said);
    renv *e = now();
    if (!e) return;
    static yr_task_info l[YR_TASKS_KEEP];
    o->tasks = yr_tasks_list(yr_tools_tasks(yc_rtools_engine(e->t)), l, YR_TASKS_KEEP);
    for (int i = 0; i < o->tasks; i++) {
        o->going += l[i].state < YR_TK_DONE;
        o->moved += l[i].bytes;
        o->done += l[i].state == YR_TK_DONE;
        o->failed += l[i].state == YR_TK_FAILED;
        o->asks += l[i].state == YR_TK_ASK;
        yr_task_fail f;
        if (l[i].failed && !o->why[0] && yr_tasks_fails(yr_tools_tasks(yc_rtools_engine(e->t)), l[i].id, &f, 1) > 0)
            yb_snprintf(o->why, sizeof o->why, "%s: %s", f.rel, yr_tw_text(f.why));
    }
    o->rules = yr_ports_have(e->ports)->n;
    o->listening = yr_ports_on(e->ports);
    const yr_ports_kept *k = yr_ports_have(e->ports);
    yr_fwd_looks f;
    if (!o->why[0] && yr_tools_fwd_look(yc_rtools_engine(e->t), &f))
        for (int i = 0; i < k->n; i++) if (k->r[i].on && f.r[i].state != YR_FR_ON) { yb_snprintf(o->why, sizeof o->why, "port %d here: state %d", k->r[i].local, f.r[i].state); break; }
}
void ui_rtools_test_answer(bool yes) { if (yes) link_yes(); else G.link.ask = false; }

#else
#include <string.h>
void ui_rtools_init(void) {}
void ui_rtools_quit(void) {}
void ui_rtools_hello(const yc_msg *m) { (void)m; }
void ui_rtools_down(void) {}
void ui_rtools_forget(const char *env) { (void)env; }
void ui_rtools_frame_begin(void) {}
void ui_rtools_overlays(cui_ctx *ui) { (void)ui; }
bool ui_rtools_has(void) { return false; }
const char *ui_rtools_no(void) { return ""; }
bool ui_rtools_shown(void) { return false; }
void ui_rtools_open(int tab) { (void)tab; }
void ui_rtools_leave(void) {}
void ui_rtools_row(cui_ctx *ui) { (void)ui; }
void ui_rtools_page(cui_ctx *ui, float w, float h) { (void)ui; (void)w; (void)h; }
bool ui_rtools_link(const char *url) { (void)url; return false; }
bool ui_rtools_put(const char *const *paths, int n, const char *dir) { (void)paths; (void)n; (void)dir; return false; }
bool ui_rtools_get(const char *const *paths, int n) { (void)paths; (void)n; return false; }
void ui_rtools_test_look(ui_rtools_look *l) { memset(l, 0, sizeof *l); }
void ui_rtools_test_answer(bool yes) { (void)yes; }
#endif
