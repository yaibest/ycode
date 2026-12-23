/* The window's current environment (docs/design/remote/remote.md "单窗口，窗口内切换环境"): this computer, or one of
 * the environments its core knows (EV_ENVS). One window; switching keeps the home link (this computer's core) and
 * replaces the remote one (at most one, proto/link.c):
 *
 *   the old environment's window state saved where it is kept (its own core for this computer's, this computer's core
 *   for a remote one's), its resources let go of on its link and every copy dropped (ui_res_switch), its read model gone
 *   (model_forget_all), its tabs closed (ui_session_reset); then the new one's link started and greeted (a remote one:
 *   ssh and its bridge, ui/link_ssh.c; this computer: its core greets the window again, no new connection), its window
 *   state restored when its projects are there (asked of this computer's core at the remote core's hello).
 *
 * A remote core's identity is its machine id: the first one seen is kept (CMD_ENV SEEN); another one later is refused
 * as a changed identity, and the link stopped. Agents in the environment left go on; coming back subscribes again
 * with versions as a reconnect does. UI thread. */
#include "base/util.h"
#include "proto/link.h"
#include "ui/env.h"
#include "ui/link_ssh.h"
#include "proto/envroute.h"
#include "proto/hold.h"
#include "proto/wire.h"
#ifdef YCODE_NPF
#include "client/link_npf.h"
#include <npf.h>   /* (NPF_PATH_*, NPF_UDPBAD_*: the status bar's) */
typedef char ui_udpbad_same[(NPF_UDPBAD_SILENT == UI_UDPBAD_SILENT && NPF_UDPBAD_PEER == UI_UDPBAD_PEER && NPF_UDPBAD_PEER_LONG == UI_UDPBAD_PEER_LONG
                             && NPF_UDPBAD_LOSS == UI_UDPBAD_LOSS && NPF_UDPBAD_NO_RTT == UI_UDPBAD_NO_RTT) ? 1 : -1];   /* (env.h's copy) */
#endif
#include "ui/lang/tr.h"
#include "ui/model.h"
#include "client/res.h"
#include "ui/settings.h"
#include "ui/ui_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

/* the display cache (remote.md "客户端": 显示缓存): what the current remote environment's list shows -- its projects,
 * threads, their summaries and marks -- merged to the latest of each (proto/hold.h), saved by this computer's core when
 * the window leaves it (remote/<id>/cache.bin), drawn the next time it is switched to until its core greets the window
 * (marked unconfirmed), then whatever its core no longer has goes. Cleared when the environment is removed (its folder) or
 * says another identity. Conversations are not in it: they come from the core as before */
static yc_hold cache;
static char revoked_env[24];   /* an environment that revoked this device: its cache neither drawn nor kept, until it lets it in again */
static bool cache_kind(int kind) {
    switch (kind) {
    case EV_PROJECT: case EV_PROJECT_GONE: case EV_THREAD: case EV_THREAD_GONE: case EV_SUMMARY: case EV_MARKS:
    case EV_SPACES: case EV_PROJECT_SUMMARY: case EV_STATUS: case EV_USAGE: case EV_BOT: case EV_BOT_GONE: case EV_GROUP:
        return true;
    default:
        return false;
    }
}

void ui_env_note(const yc_msg *m) {
    if (!M.env[0] || !cache_kind(m->kind)) return;
    if (!yc_hold_push(&cache, yc_msg_clone(m))) yc_hold_free(&cache);   /* (past its bound: started again) */
}

static void cache_save(const char *id) {
    if (!strcmp(revoked_env, id)) { yc_hold_free(&cache); return; }
    yb_buf b = { 0 };
    for (yc_msg *m = cache.head; m && b.len < YC_ENV_CACHE_MAX; m = m->next) {
        size_t n = 0;
        char *f = yc_wire_encode(m, &n);
        if (f) yb_buf_append(&b, f, n);
        free(f);
    }
    yc_hold_free(&cache);
    if (!b.len || b.len > YC_ENV_CACHE_MAX) { yb_buf_free(&b); return; }
    yc_msg *c = yc_msg_new(CMD_ENV);
    c->i1 = YC_ENV_CACHE;
    c->s1 = yb_strdup(id);
    c->blob = b.p;
    c->nblob = b.len;
    yc_home_send(c);
}

static void cache_clear(const char *id) {
    yc_hold_free(&cache);
    yc_msg *c = yc_msg_new(CMD_ENV);
    c->i1 = YC_ENV_CACHE;
    c->s1 = yb_strdup(id);
    yc_home_send(c);
}

/* EV_ENV_CACHE: drawn while its core has not greeted the window yet */
void ui_env_cache_arrived(const char *id, const char *blob, size_t n) {
    if (!id || strcmp(id, M.env) || M.core.remote || !blob || !n || !strcmp(revoked_env, id)) return;
    M.applying_cache = true;
    size_t at = 0;
    while (at < n) {
        yc_msg *m = NULL;
        size_t used = 0;
        if (yc_wire_decode(blob + at, n - at, &m, &used) != 1) break;
        model_apply(m);
        yc_hold_push(&cache, m);   /* (kept: the next save starts from it) */
        at += used;
    }
    M.applying_cache = false;
    M.env_cached = true;
}

/* its core greeted the window: what the cache showed that it did not send again is gone */
static void cache_prune(void) {
    if (!M.env_cached) return;
    M.env_cached = false;
    for (int i = M.nthreads - 1; i >= 0; i--) if (M.threads[i]->cached) { yc_msg g = { .kind = EV_THREAD_GONE, .thread = M.threads[i]->id }; model_apply(&g); }
    for (int i = M.nprojects - 1; i >= 0; i--) if (M.projects[i].cached) { yc_msg g = { .kind = EV_PROJECT_GONE, .project = M.projects[i].id }; model_apply(&g); }
}

static struct {
    bool direct;               /* the current remote one is a direct environment (libnpf), not SSH */
    bool on_platform;          /* ... one by number on a platform (libnpf too) */
    char secret[128];          /* the next platform connection's first pairing (a share code or a password), "" none */
    double switched_at;        /* when the current remote one was switched to (yb_now) */
    double up_at;              /* when its link was last seen up or slow (STUCK: connected, answering late), 0 never */
    bool fallback;             /* the current platform one runs on its offline direct key now */
    bool identity_changed;     /* the current remote one said another machine id than the one kept */
    char pending_route[512];   /* "connect to" asked: the environment with this route switched to once it is listed */
    unsigned long switches;    /* (self tests) */
    bool backups_asked;        /* this computer's copies of the current one's backups asked for since it was switched to */
    int backups_resent;        /* (self tests) copies sent back to it */
} E;

/* the host build this computer's core is getting for the SSH link (docs/remote.md "主机的构建"): the link's ask it was
 * asked for, and the core's last word on it (EV_HOSTBUILD) */
static struct {
    int asked;                 /* the link's attempt asked for (yc_ssh_install.attempt), 0 none */
    bool open;                 /* asked and not answered: given up when the link goes */
    char machine[64];
    int state;                 /* YC_HOSTBUILD_* */
    size_t bytes, total;
    unsigned long seen[5];     /* (self tests) EV_HOSTBUILD seen, by YC_HOSTBUILD_* */
} HB;

static void hostbuild_give_up(void) {
    if (!HB.open) return;
    HB.open = false;
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_HOSTBUILD;
    m->i2 = 1;
    m->s1 = yb_strdup(HB.machine);
    yc_home_send(m);
}

/* each frame: the SSH link's host asked for a build this computer has none of: its core asked for it, once an ask */
static void hostbuild_frame(void) {
    if (!yc_link_remote_on() || E.direct) return;
    yc_ssh_install in;
    yc_link_ssh_install(&in);
    if (in.phase != YC_SSH_INSTALL_NEED || in.attempt == HB.asked) return;
    HB.asked = in.attempt;
    HB.open = true;
    yb_snprintf(HB.machine, sizeof HB.machine, "%s", in.machine);
    HB.state = YC_HOSTBUILD_CHECKING;
    HB.bytes = HB.total = 0;
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_HOSTBUILD;
    m->s1 = yb_strdup(in.machine);
    yc_home_send(m);
}

/* a server of the list (route "srv:<id>", plan 22 SV15): each connection of the SSH link asked of this computer's core,
 * which runs its questions; told when it is in and how it ended. asked: the attempt last asked for, open while the core
 * holds it */
#define LOGIN_ASK_AGAIN 30.0   /* s without an answer (the core started again meanwhile): asked once more */
static struct { int asked; bool open, in; double at; } LG;

static void login_send(int op, int seq, const char *s, int status) {
    yc_msg *m = yc_msg_new(CMD_SRV_LINK);
    m->i1 = op;
    m->seq = seq;
    m->s1 = s ? yb_strdup(s) : NULL;
    m->i2 = status;
    yc_home_send(m);
}

static void login_give_up(void) {   /* (the link goes: the person's doing) */
    if (LG.open) login_send(YC_SRV_LINK_END, LG.asked, NULL, 0);
    memset(&LG, 0, sizeof LG);
}

static const char *server_of(const char *route) { return route && !strncmp(route, "srv:", 4) ? route + 4 : NULL; }

static void login_frame(void) {
    const struct ui_env *e = M.env[0] ? ui_env_now() : NULL;
    const char *srv = e ? server_of(e->route) : NULL;
    if (!srv || !yc_link_remote_on() || E.direct) return;
    yc_ssh_login l;
    yc_link_ssh_login_now(&l);
    if (LG.open && !LG.in && l.in == LG.asked) { LG.in = true; login_send(YC_SRV_LINK_IN, LG.asked, NULL, 0); }
    if (LG.open && l.ended == LG.asked) { LG.open = false; login_send(YC_SRV_LINK_END, LG.asked, l.words, l.status); }
    if (!l.want || (l.want == LG.asked && yb_now() - LG.at < LOGIN_ASK_AGAIN)) return;
    LG.asked = l.want;
    LG.open = true;
    LG.in = false;
    LG.at = yb_now();
    login_send(YC_SRV_LINK_BEGIN, l.want, srv, 0);
}

void ui_env_srv_link(const yc_msg *m) {
    if (!LG.open || m->seq != LG.asked) return;
    if (m->i1) { yc_link_ssh_login_ready(m->seq, m->s1, m->s2); return; }
    LG.open = false;
    char st[320];
    yb_snprintf(st, sizeof st, "srv:%d:%s", (int)m->i2, m->s1 ? m->s1 : "");   /* (envview.c step_text) */
    yc_link_ssh_login_failed(m->seq, st);
}

/* EV_HOSTBUILD (model.c): where the download is; its file (or why none) to the link while it still waits for it */
void ui_env_hostbuild(const yc_msg *m) {
    if (!m->s1 || strcmp(m->s1, HB.machine)) return;
    if (m->i1 >= 1 && m->i1 <= 4) HB.seen[m->i1]++;
    HB.state = (int)m->i1;
    HB.bytes = m->i2 > 0 ? (size_t)m->i2 : 0;
    HB.total = m->i3 > 0 ? (size_t)m->i3 : 0;
    if (m->i1 != YC_HOSTBUILD_READY && m->i1 != YC_HOSTBUILD_FAILED) return;
    HB.open = false;
    yc_ssh_install in;
    yc_link_ssh_install(&in);
    if (in.phase != YC_SSH_INSTALL_NEED || strcmp(in.machine, m->s1)) return;
    if (m->i1 == YC_HOSTBUILD_READY) yc_link_ssh_build_ready(in.attempt, m->s2, m->s3);
    else {
        if (m->s3) fprintf(stderr, "ycode: the host build for %s: %s\n", m->s1, m->s3);
        yc_link_ssh_build_failed(in.attempt, m->s2);
    }
}

bool ui_env_install(ui_env_install_view *out) {
    memset(out, 0, sizeof *out);
    if (!yc_link_remote_on() || E.direct || E.identity_changed) return false;
    yc_ssh_install in;
    yc_link_ssh_install(&in);
    if (in.phase == YC_SSH_INSTALL_NONE) return false;
    out->step = in.phase == YC_SSH_INSTALL_NEED ? 0 : in.phase == YC_SSH_INSTALL_SENDING ? 1 : 2;
    out->fetched = in.fetched;
    yb_snprintf(out->machine, sizeof out->machine, "%s", in.machine);
    out->raw_total = in.raw_total;   /* (step 1's, kept through step 2) */
    yb_snprintf(out->codec, sizeof out->codec, "%s", in.codec);
    if (in.phase == YC_SSH_INSTALL_NEED) {
        out->checking = HB.state != YC_HOSTBUILD_DOWNLOADING;
        out->done = HB.bytes;
        out->total = HB.total;
    } else if (in.phase == YC_SSH_INSTALL_SENDING) {
        out->done = in.sent;
        out->total = in.total;
    }
    return true;
}

void ui_env_hostbuild_seen(unsigned long seen[5]) { memcpy(seen, HB.seen, sizeof HB.seen); }

const struct ui_env *ui_env_find(const char *id) {
    for (int i = 0; id && *id && i < M.nenvs; i++) if (!strcmp(M.envs[i].id, id)) return &M.envs[i];
    return NULL;
}

const struct ui_env *ui_env_now(void) { return ui_env_find(M.env); }

bool ui_env_identity_changed(void) { return E.identity_changed; }
unsigned long ui_env_switches(void) { return E.switches; }

static void hello_to(void (*send)(yc_msg *), const char *name) {
    extern int ui_res_hello_pid;
    yc_msg *m = yc_msg_new(CMD_HELLO);
    m->i1 = YC_PROTO_VERSION;
    m->i3 = YC_PROTO_MIN;
    m->ver = YC_CAPS;
    m->i2 = ui_res_hello_pid;
    m->s2 = yb_strdup(name);
    send(m);
}

/* the route's target: "ssh:<target>" */
static const char *ssh_target(const char *route) { return route && !strncmp(route, "ssh:", 4) ? route + 4 : NULL; }

bool ui_env_switch(const char *id) {
    const struct ui_env *to = id && *id ? ui_env_find(id) : NULL;
    if (id && *id && !to) return false;   /* (not one this computer knows) */
    if (!strcmp(M.env, to ? to->id : "")) return true;
    hostbuild_give_up();   /* (the link that wanted it goes) */
    login_give_up();
    char dhost[256];
    int dport = 0;
    uint8_t dpsk[32];
    bool direct = to && yc_route_direct(to->route, dhost, sizeof dhost, &dport, dpsk);
    /* "npf:<platform id>:<number>": on a platform this computer keeps (EV_ENVS' platforms) */
    char pid[17] = "";
    unsigned long long number = 0;
    const struct ui_platform *plat = NULL;
    if (to && yc_route_npf(to->route, pid, &number))
        for (int i = 0; i < M.nplatforms; i++) if (!strcmp(M.platforms[i].id, pid)) plat = &M.platforms[i];
#ifndef YCODE_NPF
    direct = false;
    plat = NULL;
#endif
    if (to && !ssh_target(to->route) && !server_of(to->route) && !direct && !plat) return false;   /* SSH's routes, and (libnpf builds) the direct ones */
    ui_session_flush();                   /* where the old one keeps it (session.c's send) */
    if (M.env[0] && !E.identity_changed) cache_save(M.env);   /* the old remote one's list, for the next time */
    else yc_hold_free(&cache);
    M.env_cached = false;
    kit_editor_forget_all();               /* its documents closed, unsaved edits to its backups (on its link, still current) */
    ui_res_switch();                      /* (on the old link, still current) */
    model_forget_all();
    ui_session_reset();
    ui_term_reclaim();
    yc_link_remote_stop();                /* the old remote one's ssh ends (its agents go on there) */
    yb_snprintf(M.env, sizeof M.env, "%s", to ? to->id : "");
    ui_settings_env_switched();
    E.identity_changed = false;
    E.switches++;
    M.core.remote = false;
    E.direct = direct || plat;
    E.on_platform = plat != NULL;
    E.switched_at = yb_now();
    E.up_at = 0;
    E.backups_asked = false;
    E.fallback = false;
    if (to) {
        const yc_link_impl *link = &YC_LINK_SSH;
#ifdef YCODE_NPF
        if (direct || plat) {
            char *data = yb_data_dir(), *dir = yb_printf("%s/remote/%s/npf", data, to->id);
            if (plat) yc_link_npf_platform(plat->config, number, E.secret[0] ? E.secret : NULL, dir);
            else yc_link_npf_target(dhost, dport, dpsk, dir);
            memset(E.secret, 0, sizeof E.secret);   /* (the first pairing's: libnpf has it now) */
            free(dir); free(data);
            link = &YC_LINK_NPF;
        } else
#endif
        if (server_of(to->route)) yc_link_ssh_server(server_of(to->route), NULL);
        else yc_link_ssh_target(ssh_target(to->route), NULL);
        memset(dpsk, 0, sizeof dpsk);
        if (!yc_link_remote_start(link)) { M.env[0] = 0; hello_to(yc_home_send, "local"); return false; }
        char name[64];
        yb_snprintf(name, sizeof name, "device-%.32s", M.home_machine[0] ? M.home_machine : "unknown");
        hello_to(yc_core_send, name);    /* the remote core greets it: settings, projects, threads, then EV_HELLO */
        yc_msg *g = yc_msg_new(CMD_ENV);   /* its display cache, drawn until then */
        g->i1 = YC_ENV_CACHE_GET;
        g->s1 = yb_strdup(to->id);
        yc_home_send(g);
    } else {
        hello_to(yc_home_send, "local");   /* this computer's core greets the window again: no new connection */
    }
    fprintf(stderr, "ycode: environment %s\n", to ? to->name : "this computer");
    return true;
}

/* the remote core's EV_HELLO (model.c): its identity checked, kept the first time; the window's state asked for */
void ui_env_hello(void) {
    const struct ui_env *e = ui_env_now();
    if (!e) return;
    if (!strcmp(revoked_env, e->id)) revoked_env[0] = 0;   /* let in again (forgotten there) */
    cache_prune();
    if (e->machine[0] && M.core.machine[0] && strcmp(e->machine, M.core.machine)) {   /* another machine than the one paired */
        E.identity_changed = true;
        fprintf(stderr, "ycode: environment %s said another identity: refused\n", e->name);
        cache_clear(e->id);   /* (what it showed was another machine's, or this one's before: not shown again) */
        if (!E.direct) yc_link_ssh_fail("identity");   /* (the link stays the current one, down: nothing goes to this computer's core instead) */
        ui_res_switch();
        model_forget_all();
        return;
    }
    yc_msg *s = yc_msg_new(CMD_ENV);
    s->i1 = YC_ENV_SEEN;
    s->s1 = yb_strdup(e->id);
    s->s2 = yb_strdup(M.core.machine);
    s->s3 = yb_strdup(E.on_platform ? "npf" : E.direct ? "direct" : "ssh");
    yc_home_send(s);
    yc_msg *g = yc_msg_new(CMD_UI_STATE_GET);
    g->s2 = yb_strdup(e->id);
    yc_home_send(g);
}

/* a platform's config kept by this computer's core (CMD_ENV PLATFORM): before an environment on it is added */
void ui_env_add_platform(const char *config) {
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_PLATFORM;
    m->s1 = yb_strdup(config);
    yc_home_send(m);
}

/* an environment by number on a platform: its route, and the secret its first connection pairs with (not kept) */
void ui_env_add_npf(const char *name, const char *platform_id, unsigned long long number, const char *secret) {
    char route[96];
    yb_snprintf(route, sizeof route, "npf:%s:%llu", platform_id, number);
    yb_snprintf(E.secret, sizeof E.secret, "%s", secret ? secret : "");
    ui_env_add(name, route, true);
}

/* "ycode://pair/<platform>/<number>/<code>" (a host's `ycode remote pair`): 1 the environment added (and switched to),
 * 0 its platform is not one this computer keeps (its link needed first), -1 not a pairing link */
int ui_env_pair_link(const char *link, const char *name) {
    char pid[17], code[32];
    unsigned long long number = 0;
    if (!yc_pair_link(link, pid, &number, code)) return -1;
    for (int i = 0; i < M.nplatforms; i++)
        if (!strcmp(M.platforms[i].id, pid)) {
            char nm[64];
            yb_snprintf(nm, sizeof nm, "%llu", number);
            ui_env_add_npf(name && *name ? name : nm, pid, number, code);
            return 1;
        }
    return 0;
}

void ui_env_add(const char *name, const char *ssh, bool then_switch) {
    char route[512];
    if (!strncmp(ssh, "direct:", 7) || !strncmp(ssh, "npf:", 4) || !strncmp(ssh, "srv:", 4)) yb_snprintf(route, sizeof route, "%s", ssh);   /* libnpf's routes and a server's as they are */
    else yb_snprintf(route, sizeof route, "ssh:%s", ssh);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "name", name && *name ? name : ssh);
    yyjson_mut_obj_add_str(d, o, "route", route);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_SET;
    m->s1 = json ? yb_strdup(json) : NULL;
    free(json);
    yc_home_send(m);
    if (then_switch) yb_snprintf(E.pending_route, sizeof E.pending_route, "%s", route);
}

void ui_env_remove(const char *id) {
    if (!strcmp(M.env, id)) ui_env_switch_soon(NULL);   /* (from the list's dialog: at the next frame's start) */
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_DELETE;
    m->s1 = yb_strdup(id);
    yc_home_send(m);
}

static void env_set(const char *id, const char *key, const char *value) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "id", id);
    yyjson_mut_obj_add_str(d, o, key, value);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_SET;
    m->s1 = json ? yb_strdup(json) : NULL;
    free(json);
    yc_home_send(m);
}

void ui_env_rename(const char *id, const char *name) { if (id && name && *name) env_set(id, "name", name); }

void ui_env_set_server(const char *id, const char *server) {
    char route[40];
    yb_snprintf(route, sizeof route, "srv:%s", server);
    if (!strcmp(M.env, id)) ui_env_switch_soon(NULL);   /* (it is on what it was: gone to again by the person) */
    env_set(id, "route", route);
}

void ui_env_platform_forget(const char *platform_id) {
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_PLATFORM_DELETE;
    m->s1 = yb_strdup(platform_id);
    yc_home_send(m);
}

int ui_env_platform_users(const char *platform_id) {
    char pre[24];
    yb_snprintf(pre, sizeof pre, "npf:%s:", platform_id);
    int n = 0;
    for (int i = 0; i < M.nenvs; i++) if (!strncmp(M.envs[i].route, pre, strlen(pre))) n++;
    return n;
}

void ui_env_route_text(const struct ui_env *e, char *kind, size_t kcap, char *addr, size_t acap) {
    const char *r = e->route;
    char pid[17];
    unsigned long long number = 0;
    int port = 0;
    char host[256];
    if (!strncmp(r, "ssh:", 4)) { yb_snprintf(kind, kcap, "%s", TR(env_kind_ssh)); yb_snprintf(addr, acap, "%s", r + 4); }
    else if (server_of(r)) { yb_snprintf(kind, kcap, "%s", TR(env_kind_ssh)); yb_snprintf(addr, acap, "%s", e->server[0] ? e->server : TR(env_server_gone)); }
    else if (!strncmp(r, "direct:", 7)) {   /* direct:<host>:<port>:<key>: the key is a secret, never shown */
        yb_snprintf(kind, kcap, "%s", TR(env_kind_direct));
        const char *last = strrchr(r, ':');
        const char *mid = last ? last - 1 : NULL;
        while (mid && mid > r + 7 && *mid != ':') mid--;
        if (last && mid && mid > r + 7 && (port = atoi(mid + 1)) > 0) {
            yb_snprintf(host, sizeof host, "%.*s", (int)(mid - (r + 7)), r + 7);
            yb_snprintf(addr, acap, "%s:%d", host, port);
        } else yb_snprintf(addr, acap, "%s", "?");
    } else if (!strncmp(r, "npf:", 4) && sscanf(r + 4, "%16[0-9a-f]:%llu", pid, &number) == 2) {
        const char *pname = NULL;
        for (int i = 0; i < M.nplatforms; i++) if (!strcmp(M.platforms[i].id, pid)) pname = M.platforms[i].name;
        yb_snprintf(kind, kcap, "%s", pname && *pname ? pname : TR(env_kind_platform));
        char num[24];
        yb_snprintf(num, sizeof num, "%llu", number);
        TRF(addr, acap, env_host_number, TS("number", num));
    } else { yb_snprintf(kind, kcap, "%s", "?"); addr[0] = 0; }
}

static char wanted[24];   /* `--env=<id>`: switched to once it is listed */

void ui_env_want(const char *id) {
    yb_snprintf(wanted, sizeof wanted, "%s", id ? id : "");
    if (wanted[0] && ui_env_find(wanted)) { ui_env_switch(wanted); wanted[0] = 0; }
}

/* EV_ENVS came (model.c): a "connect" waiting for its environment to be listed goes now */
void ui_env_listed(void) {
    if (wanted[0] && ui_env_find(wanted)) { char id[24]; yb_snprintf(id, sizeof id, "%s", wanted); wanted[0] = 0; ui_env_switch(id); }
    if (!E.pending_route[0]) return;
    for (int i = M.nenvs - 1; i >= 0; i--)
        if (!strcmp(M.envs[i].route, E.pending_route)) { E.pending_route[0] = 0; ui_env_switch(M.envs[i].id); return; }
}

/* where the current remote environment's link is: for the banner and the failure dialog */
/* the status bar's: read each frame from the current link (a lock and a copy), the last change of path kept */
bool ui_env_quality(ui_env_q *q) {
    static int last_path;
    static double last_change;
    static int prev_path;
    memset(q, 0, sizeof *q);
    q->net_ms = q->app_ms = q->shown_ms = -1;
    if (!yc_link_remote_on() || E.identity_changed) { last_path = prev_path = 0; last_change = 0; return false; }
    int st = yc_link_state();
    q->stuck = st == YC_LINK_STUCK;
    if (st == YC_LINK_UP || st == YC_LINK_STUCK) {
#ifdef YCODE_NPF
        if (E.direct) {
            int path = 0;
            bool platform = false;
            yc_link_npf_quality(&path, &platform, &q->net_ms, &q->app_ms);
            yc_link_npf_udp_bad(&q->udp_bad, &q->udp_bad_at, &q->udp_again_s);
            q->path = !path ? UI_PATH_NONE : !platform ? UI_PATH_DIRECT : path == NPF_PATH_DIRECT ? UI_PATH_P2P
                    : path == NPF_PATH_WS_RELAY ? UI_PATH_WS : UI_PATH_UDP;
        } else
#endif
        {
            q->app_ms = yc_link_ssh_quality();
            q->path = UI_PATH_SSH;
        }
    }
    if (q->path && q->path != last_path) {
        if (last_path) { prev_path = last_path; last_change = yb_now(); }
        last_path = q->path;
    }
    q->prev_path = prev_path;
    q->changed_at = last_change;
    q->shown_ms = q->net_ms >= 0 ? q->net_ms : q->app_ms;
    return true;
}

void ui_env_status(char *out, size_t cap, bool *failed) {
    if (E.identity_changed) { yb_snprintf(out, cap, "identity"); if (failed) *failed = true; return; }
    if (!yc_link_remote_on()) { yb_snprintf(out, cap, "%s", ""); if (failed) *failed = false; return; }
#ifdef YCODE_NPF
    if (E.direct) { yc_link_npf_status(out, cap, failed); return; }
#endif
    yc_link_ssh_status(out, cap, failed);
}

static struct { int what; char id[24]; } SOON;   /* 1 a switch, 2 a retry; 0 none (ui_env_switch_soon) */

void ui_env_switch_soon(const char *id) { SOON.what = 1; yb_snprintf(SOON.id, sizeof SOON.id, "%s", id ? id : ""); }
void ui_env_retry_soon(void) { SOON.what = 2; SOON.id[0] = 0; }
bool ui_env_switch_due(void) { return SOON.what != 0; }

void ui_env_frame_begin(void) {
    int what = SOON.what;
    SOON.what = 0;
    if (what == 1) ui_env_switch(SOON.id[0] ? SOON.id : NULL);
    else if (what == 2) ui_env_retry();
    ui_env_frame();
}

/* "Try again": a libnpf link that has not failed tries now on the instance it has (its login to the platform, its
 * pinned keys kept: docs/remote.md "重连"); one that failed (a refused login fixed meanwhile, the machine back), and
 * SSH, started anew */
void ui_env_retry(void) {
    const struct ui_env *e = ui_env_now();
    if (!e) return;
#ifdef YCODE_NPF
    if (E.direct && yc_link_remote_on() && !E.identity_changed) {
        char st[64];
        bool failed = false;
        yc_link_npf_status(st, sizeof st, &failed);
        if (!failed) { yc_link_npf_kick(); return; }
    }
#endif
    char id[24];
    yb_snprintf(id, sizeof id, "%s", e->id);
    ui_env_switch(NULL);
    ui_env_switch(id);
}

/* each frame (main.c): the window focused or not, for the libnpf link (tried now when focused, and while down) */
void ui_env_focus(bool focused) {
#ifdef YCODE_NPF
    if (E.direct && yc_link_remote_on()) yc_link_npf_foreground(focused);
#else
    (void)focused;
#endif
}

/* EV_DIRECT_KEY: the host's offline direct key, kept with this environment by this computer's core (remote.md "离线直连") */
void ui_env_direct_key(const char *addrs, int port, const char *key) {
    const struct ui_env *e = ui_env_now();
    if (!e || !E.on_platform || !addrs || !*addrs || !key || strlen(key) != 64 || port <= 0) return;
    char direct[512];
    yb_snprintf(direct, sizeof direct, "%s|%d|%s", addrs, port, key);
    if (!strcmp(e->direct, direct)) return;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "id", e->id);
    yyjson_mut_obj_add_str(d, o, "direct", direct);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_SET;
    m->s1 = json ? yb_strdup(json) : NULL;
    free(json);
    yc_home_send(m);
}

#define FALLBACK_AFTER 15.0   /* seconds a platform environment may take before its offline direct key is tried */

void ui_env_frame(void) {
    hostbuild_frame();
    login_frame();
    if (M.env[0] && strcmp(revoked_env, M.env)) {
        char st[64];
        bool failed = false;
        ui_env_status(st, sizeof st, &failed);
        if (failed && !strcmp(st, "revoked")) {   /* this device let in no more: what it showed of that machine goes (plan 09 "安全底线") */
            yb_snprintf(revoked_env, sizeof revoked_env, "%s", M.env);
            fprintf(stderr, "ycode: environment %s revoked this device: its display cache cleared\n", M.env);
            cache_clear(M.env);
            ui_res_switch();
            model_forget_all();
        }
    }
    if (M.env[0] && !E.backups_asked && M.core.remote && yc_link_state() == YC_LINK_UP && M.nprojects) {   /* up, its folders known */
        E.backups_asked = true;
        yc_msg *g = yc_msg_new(CMD_ENV);
        g->i1 = YC_ENV_BACKUPS_GET;
        g->s1 = yb_strdup(M.env);
        yc_home_send(g);
    }
#ifdef YCODE_NPF
    const struct ui_env *e = ui_env_now();
    static double told;
    if (getenv("YCODE_TRACE_ENV") && e && yb_now() - told > 3) { told = yb_now(); fprintf(stderr, "trace: env frame on_platform=%d fallback=%d direct=%d link=%d since=%.1f\n", E.on_platform, E.fallback, e->direct[0] != 0, yc_link_state(), yb_now() - E.switched_at); }
    /* (not reached: down or connecting for FALLBACK_AFTER since the switch or since it was last up. A slow link, STUCK
     * behind a throttled relay that is still delivering, is reached: the direct key is no cure for it) */
    int ls = yc_link_state();
    if (ls == YC_LINK_UP || ls == YC_LINK_STUCK) E.up_at = yb_now();
    double since = E.up_at > E.switched_at ? E.up_at : E.switched_at;
    if (!e || !E.on_platform || E.fallback || !e->direct[0] || ls == YC_LINK_UP || ls == YC_LINK_STUCK || yb_now() - since < FALLBACK_AFTER) return;
    char addrs[400], key[80];
    int port = 0;
    if (sscanf(e->direct, "%399[^|]|%d|%79s", addrs, &port, key) != 3 || strlen(key) != 64) return;
    char *comma = strchr(addrs, ',');
    if (comma) *comma = 0;   /* (the first address: the host's own list, its LAN one first) */
    uint8_t psk[32];
    for (int i = 0; i < 32; i++) { unsigned v = 0; sscanf(key + i * 2, "%2x", &v); psk[i] = (uint8_t)v; }
    E.fallback = true;
    fprintf(stderr, "ycode: environment %s: the platform not reached, its offline direct key tried (%s:%d)\n", e->name, addrs, port);
    char *data = yb_data_dir(), *dir = yb_printf("%s/remote/%s/npf-direct", data, e->id);
    yc_link_remote_stop();
    yc_link_npf_target(addrs, port, psk, dir);
    memset(psk, 0, sizeof psk);
    free(dir); free(data);
    if (yc_link_remote_start(&YC_LINK_NPF)) {
        char name[64];
        yb_snprintf(name, sizeof name, "device-%.32s", M.home_machine[0] ? M.home_machine : "unknown");
        hello_to(yc_core_send, name);
    }
#endif
}

/* remote.md "未保存的备份": a backup the editor sends a remote environment (text NULL: removed) is kept by this computer's
 * core too, by that machine's folder and the file in it, so a link that dropped before it got there loses nothing */
void ui_env_backup_copy(int64_t root, const char *path, const char *text, int hash) {
    const char *folder = M.env[0] ? model_root_path(root) : NULL;
    if (!folder || !path) return;
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_BACKUP;
    m->s1 = yb_strdup(M.env);
    m->s2 = yb_strdup(folder);
    m->s3 = yb_strdup(path);
    m->i2 = (uint32_t)hash;
    m->i3 = text ? 0 : 1;
    if (text) { m->nblob = strlen(text); m->blob = yb_strndup(text, m->nblob); }
    yc_home_send(m);
}

/* after it is reached again: each copy sent back to it (the remote core's backup the same, or this window's newer one) */
void ui_env_backup_arrived(const yc_msg *m) {
    if (!m->s1 || strcmp(m->s1, M.env) || !m->s3) return;
    int64_t root = model_root_by_path(m->s2);
    if (!root) return;
    yc_msg *c = yc_msg_new(CMD_BACKUP_SAVE);
    c->thread = root;
    c->s1 = yb_strdup(m->s3);
    c->s2 = yb_strndup(m->blob ? m->blob : "", m->nblob);
    c->i1 = (int)(uint32_t)m->i1;
    yc_core_send(c);
    E.backups_resent++;
}
int ui_env_backups_resent(void) { return E.backups_resent; }
