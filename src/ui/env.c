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
#ifdef YCODE_NPF
#include "ui/link_npf.h"
#endif
#include "ui/model.h"
#include "ui/res.h"
#include "ui/settings.h"
#include "ui/ui_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static struct {
    bool direct;               /* the current remote one is a direct environment (libnpf), not SSH */
    bool on_platform;          /* ... one by number on a platform (libnpf too) */
    char secret[128];          /* the next platform connection's first pairing (a share code or a password), "" none */
    double switched_at;        /* when the current remote one was switched to (yc_now) */
    bool fallback;             /* the current platform one runs on its offline direct key now */
    bool identity_changed;     /* the current remote one said another machine id than the one kept */
    char pending_route[512];   /* "connect to" asked: the environment with this route switched to once it is listed */
    unsigned long switches;    /* (self tests) */
} E;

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
    m->s2 = yc_strdup(name);
    send(m);
}

/* the route's target: "ssh:<target>" */
static const char *ssh_target(const char *route) { return route && !strncmp(route, "ssh:", 4) ? route + 4 : NULL; }

/* "direct:<host>:<port>:<key, 64 hex>" (the offline direct route, plan 09 step 2): the host may be IPv6 (colons), so read
 * from the right. False: not one */
static bool direct_route(const char *route, char *host, size_t cap, int *port, uint8_t psk[32]) {
    if (!route || strncmp(route, "direct:", 7)) return false;
    const char *s = route + 7, *k = strrchr(s, ':');
    if (!k || strlen(k + 1) != 64) return false;
    const char *p = k - 1;
    while (p > s && *p != ':') p--;
    if (p <= s || *p != ':') return false;
    *port = atoi(p + 1);
    if (*port <= 0 || *port > 65535 || (size_t)(p - s) >= cap) return false;
    yc_snprintf(host, cap, "%.*s", (int)(p - s), s);
    for (int i = 0; i < 32; i++) {
        unsigned v = 0;
        for (int j = 0; j < 2; j++) {
            char c = k[1 + i * 2 + j];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return false;
            v = v * 16 + (unsigned)d;
        }
        psk[i] = (uint8_t)v;
    }
    return true;
}

bool ui_env_switch(const char *id) {
    const struct ui_env *to = id && *id ? ui_env_find(id) : NULL;
    if (id && *id && !to) return false;   /* (not one this computer knows) */
    if (!strcmp(M.env, to ? to->id : "")) return true;
    char dhost[256];
    int dport = 0;
    uint8_t dpsk[32];
    bool direct = to && direct_route(to->route, dhost, sizeof dhost, &dport, dpsk);
    /* "npf:<platform id>:<number>": on a platform this computer keeps (EV_ENVS' platforms) */
    char pid[17] = "";
    unsigned long long number = 0;
    const struct ui_platform *plat = NULL;
    if (to && !strncmp(to->route, "npf:", 4) && sscanf(to->route + 4, "%16[0-9a-f]:%llu", pid, &number) == 2)
        for (int i = 0; i < M.nplatforms; i++) if (!strcmp(M.platforms[i].id, pid)) plat = &M.platforms[i];
#ifndef YCODE_NPF
    direct = false;
    plat = NULL;
#endif
    if (to && !ssh_target(to->route) && !direct && !plat) return false;   /* SSH's routes, and (libnpf builds) the direct ones */
    ui_session_flush();                   /* where the old one keeps it (session.c's send) */
    ui_editor_forget_all();               /* its documents closed, unsaved edits to its backups (on its link, still current) */
    ui_res_switch();                      /* (on the old link, still current) */
    model_forget_all();
    ui_session_reset();
    ui_term_reclaim();
    yc_link_remote_stop();                /* the old remote one's ssh ends (its agents go on there) */
    yc_snprintf(M.env, sizeof M.env, "%s", to ? to->id : "");
    ui_settings_env_switched();
    E.identity_changed = false;
    E.switches++;
    M.core.remote = false;
    E.direct = direct || plat;
    E.on_platform = plat != NULL;
    E.switched_at = yc_now();
    E.fallback = false;
    if (to) {
        const yc_link_impl *link = &YC_LINK_SSH;
#ifdef YCODE_NPF
        if (direct || plat) {
            char *data = yc_data_dir(), *dir = yc_printf("%s/remote/%s/npf", data, to->id);
            if (plat) yc_link_npf_platform(plat->config, number, E.secret[0] ? E.secret : NULL, dir);
            else yc_link_npf_target(dhost, dport, dpsk, dir);
            memset(E.secret, 0, sizeof E.secret);   /* (the first pairing's: libnpf has it now) */
            free(dir); free(data);
            link = &YC_LINK_NPF;
        } else
#endif
        yc_link_ssh_target(ssh_target(to->route), NULL);
        memset(dpsk, 0, sizeof dpsk);
        if (!yc_link_remote_start(link)) { M.env[0] = 0; hello_to(yc_home_send, "local"); return false; }
        char name[64];
        yc_snprintf(name, sizeof name, "device-%.32s", M.home_machine[0] ? M.home_machine : "unknown");
        hello_to(yc_core_send, name);    /* the remote core greets it: settings, projects, threads, then EV_HELLO */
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
    if (e->machine[0] && M.core.machine[0] && strcmp(e->machine, M.core.machine)) {   /* another machine than the one paired */
        E.identity_changed = true;
        fprintf(stderr, "ycode: environment %s said another identity: refused\n", e->name);
        if (!E.direct) yc_link_ssh_fail("identity");   /* (the link stays the current one, down: nothing goes to this computer's core instead) */
        ui_res_switch();
        model_forget_all();
        return;
    }
    yc_msg *s = yc_msg_new(CMD_ENV);
    s->i1 = YC_ENV_SEEN;
    s->s1 = yc_strdup(e->id);
    s->s2 = yc_strdup(M.core.machine);
    s->s3 = yc_strdup(E.on_platform ? "npf" : E.direct ? "direct" : "ssh");
    yc_home_send(s);
    yc_msg *g = yc_msg_new(CMD_UI_STATE_GET);
    g->s2 = yc_strdup(e->id);
    yc_home_send(g);
}

/* a platform's config kept by this computer's core (CMD_ENV PLATFORM): before an environment on it is added */
void ui_env_add_platform(const char *config) {
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_PLATFORM;
    m->s1 = yc_strdup(config);
    yc_home_send(m);
}

/* an environment by number on a platform: its route, and the secret its first connection pairs with (not kept) */
void ui_env_add_npf(const char *name, const char *platform_id, unsigned long long number, const char *secret) {
    char route[96];
    yc_snprintf(route, sizeof route, "npf:%s:%llu", platform_id, number);
    yc_snprintf(E.secret, sizeof E.secret, "%s", secret ? secret : "");
    ui_env_add(name, route, true);
}

/* "ycode://pair/<platform>/<number>/<code>" (a host's `ycode remote pair`): 1 the environment added (and switched to),
 * 0 its platform is not one this computer keeps (its link needed first), -1 not a pairing link */
int ui_env_pair_link(const char *link, const char *name) {
    char pid[17], code[32];
    unsigned long long number = 0;
    if (!link || sscanf(link, "ycode://pair/%16[0-9a-f]/%llu/%31[A-Za-z0-9-]", pid, &number, code) != 3 || !number) return -1;
    for (int i = 0; i < M.nplatforms; i++)
        if (!strcmp(M.platforms[i].id, pid)) {
            char nm[64];
            yc_snprintf(nm, sizeof nm, "%llu", number);
            ui_env_add_npf(name && *name ? name : nm, pid, number, code);
            return 1;
        }
    return 0;
}

void ui_env_add(const char *name, const char *ssh, bool then_switch) {
    char route[512];
    if (!strncmp(ssh, "direct:", 7) || !strncmp(ssh, "npf:", 4)) yc_snprintf(route, sizeof route, "%s", ssh);   /* libnpf's routes as they are */
    else yc_snprintf(route, sizeof route, "ssh:%s", ssh);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "name", name && *name ? name : ssh);
    yyjson_mut_obj_add_str(d, o, "route", route);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_SET;
    m->s1 = json ? yc_strdup(json) : NULL;
    free(json);
    yc_home_send(m);
    if (then_switch) yc_snprintf(E.pending_route, sizeof E.pending_route, "%s", route);
}

void ui_env_remove(const char *id) {
    if (!strcmp(M.env, id)) ui_env_switch(NULL);
    yc_msg *m = yc_msg_new(CMD_ENV);
    m->i1 = YC_ENV_DELETE;
    m->s1 = yc_strdup(id);
    yc_home_send(m);
}

static char wanted[24];   /* `--env=<id>`: switched to once it is listed */

void ui_env_want(const char *id) {
    yc_snprintf(wanted, sizeof wanted, "%s", id ? id : "");
    if (wanted[0] && ui_env_find(wanted)) { ui_env_switch(wanted); wanted[0] = 0; }
}

/* EV_ENVS came (model.c): a "connect" waiting for its environment to be listed goes now */
void ui_env_listed(void) {
    if (wanted[0] && ui_env_find(wanted)) { char id[24]; yc_snprintf(id, sizeof id, "%s", wanted); wanted[0] = 0; ui_env_switch(id); }
    if (!E.pending_route[0]) return;
    for (int i = M.nenvs - 1; i >= 0; i--)
        if (!strcmp(M.envs[i].route, E.pending_route)) { E.pending_route[0] = 0; ui_env_switch(M.envs[i].id); return; }
}

/* where the current remote environment's link is: for the banner and the failure dialog */
void ui_env_status(char *out, size_t cap, bool *failed) {
    if (E.identity_changed) { yc_snprintf(out, cap, "identity"); if (failed) *failed = true; return; }
    if (!yc_link_remote_on()) { yc_snprintf(out, cap, "%s", ""); if (failed) *failed = false; return; }
#ifdef YCODE_NPF
    if (E.direct) { yc_link_npf_status(out, cap, failed); return; }
#endif
    yc_link_ssh_status(out, cap, failed);
}

/* "Try again": the remote link started anew (a refused login fixed meanwhile, the machine back) */
void ui_env_retry(void) {
    const struct ui_env *e = ui_env_now();
    if (!e) return;
    char id[24];
    yc_snprintf(id, sizeof id, "%s", e->id);
    ui_env_switch(NULL);
    ui_env_switch(id);
}

/* EV_DIRECT_KEY: the host's offline direct key, kept with this environment by this computer's core (remote.md "离线直连") */
void ui_env_direct_key(const char *addrs, int port, const char *key) {
    const struct ui_env *e = ui_env_now();
    if (!e || !E.on_platform || !addrs || !*addrs || !key || strlen(key) != 64 || port <= 0) return;
    char direct[512];
    yc_snprintf(direct, sizeof direct, "%s|%d|%s", addrs, port, key);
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
    m->s1 = json ? yc_strdup(json) : NULL;
    free(json);
    yc_home_send(m);
}

#define FALLBACK_AFTER 15.0   /* seconds a platform environment may take before its offline direct key is tried */

void ui_env_frame(void) {
#ifdef YCODE_NPF
    const struct ui_env *e = ui_env_now();
    static double told;
    if (getenv("YCODE_TRACE_ENV") && e && yc_now() - told > 3) { told = yc_now(); fprintf(stderr, "trace: env frame on_platform=%d fallback=%d direct=%d link=%d since=%.1f\n", E.on_platform, E.fallback, e->direct[0] != 0, yc_link_state(), yc_now() - E.switched_at); }
    if (!e || !E.on_platform || E.fallback || !e->direct[0] || yc_link_state() == YC_LINK_UP || yc_now() - E.switched_at < FALLBACK_AFTER) return;
    char addrs[400], key[80];
    int port = 0;
    if (sscanf(e->direct, "%399[^|]|%d|%79s", addrs, &port, key) != 3 || strlen(key) != 64) return;
    char *comma = strchr(addrs, ',');
    if (comma) *comma = 0;   /* (the first address: the host's own list, its LAN one first) */
    uint8_t psk[32];
    for (int i = 0; i < 32; i++) { unsigned v = 0; sscanf(key + i * 2, "%2x", &v); psk[i] = (uint8_t)v; }
    E.fallback = true;
    fprintf(stderr, "ycode: environment %s: the platform not reached, its offline direct key tried (%s:%d)\n", e->name, addrs, port);
    char *data = yc_data_dir(), *dir = yc_printf("%s/remote/%s/npf-direct", data, e->id);
    yc_link_remote_stop();
    yc_link_npf_target(addrs, port, psk, dir);
    memset(psk, 0, sizeof psk);
    free(dir); free(data);
    if (yc_link_remote_start(&YC_LINK_NPF)) {
        char name[64];
        yc_snprintf(name, sizeof name, "device-%.32s", M.home_machine[0] ? M.home_machine : "unknown");
        hello_to(yc_core_send, name);
    }
#endif
}
