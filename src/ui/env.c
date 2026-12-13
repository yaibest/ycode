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
#include "ui/model.h"
#include "ui/res.h"
#include "ui/settings.h"
#include "ui/ui_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static struct {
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

bool ui_env_switch(const char *id) {
    const struct ui_env *to = id && *id ? ui_env_find(id) : NULL;
    if (id && *id && !to) return false;   /* (not one this computer knows) */
    if (!strcmp(M.env, to ? to->id : "")) return true;
    if (to && !ssh_target(to->route)) return false;   /* only SSH's routes for now (plan 09 step 1) */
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
    if (to) {
        yc_link_ssh_target(ssh_target(to->route), NULL);
        if (!yc_link_remote_start(&YC_LINK_SSH)) { M.env[0] = 0; hello_to(yc_home_send, "local"); return false; }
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
        yc_link_ssh_fail("identity");   /* (the link stays the current one, down: nothing goes to this computer's core instead) */
        ui_res_switch();
        model_forget_all();
        return;
    }
    yc_msg *s = yc_msg_new(CMD_ENV);
    s->i1 = YC_ENV_SEEN;
    s->s1 = yc_strdup(e->id);
    s->s2 = yc_strdup(M.core.machine);
    s->s3 = yc_strdup("ssh");
    yc_home_send(s);
    yc_msg *g = yc_msg_new(CMD_UI_STATE_GET);
    g->s2 = yc_strdup(e->id);
    yc_home_send(g);
}

void ui_env_add(const char *name, const char *ssh, bool then_switch) {
    char route[512];
    yc_snprintf(route, sizeof route, "ssh:%s", ssh);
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
