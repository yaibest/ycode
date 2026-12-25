/* link.h: the calls go to the link picked. Batch 9 (docs/design/remote/remote.md "单窗口，窗口内切换环境"): the link
 * picked is the window's home, this computer's core, always there; while the current environment is a remote one a
 * second link reaches its core, and the window's commands and events are that one's. What the home still says then is
 * only what is this computer's (its settings, a remote environment's window state, the environments, a raise or a
 * complete quit): those events come along, marked from = YC_FROM_HOME; the rest of it is dropped. */
#include "proto/link.h"
#include "proto/route.h"
#include <stddef.h>

static const yc_link_impl *impl;
static const yc_link_impl *remote;   /* the current environment's, NULL: the home is it */
static yc_wake_fn woken;

void yc_link_use(const yc_link_impl *i) { impl = i; }
const yc_link_impl *yc_link_current(void) { return impl ? impl : &YC_LINK_INPROC; }

void yc_core_start(yc_wake_fn wake) {
    woken = wake;
    if (!yc_link_current()->start(wake)) {   /* the socket's core not reached: in process, as before (research 9.4) */
        impl = &YC_LINK_INPROC;
        impl->start(wake);
    }
}
void yc_core_settle(void) {
    yc_msg *held = NULL;
    if (!yc_link_current()->settle || yc_link_current()->settle(&held)) return;
    impl = &YC_LINK_INPROC;   /* the core started never answered: in process, the commands so far passed on */
    impl->start(woken);
    for (yc_msg *m = held, *n; m; m = n) { n = m->next; m->next = NULL; impl->send(m); }
}

void yc_core_stop(void) { yc_link_remote_stop(); yc_link_current()->stop(); }
void yc_core_send(yc_msg *cmd) { if (remote) remote->send(cmd); else yc_link_current()->send(cmd); }
void yc_home_send(yc_msg *cmd) { yc_link_current()->send(cmd); }

/* what the home says that is this computer's, whichever environment is current */
static bool home_kind(int kind) {
    switch (kind) {
    case EV_SETTINGS: case EV_UI_STATE: case EV_ENVS: case EV_RAISE: case EV_BYE: case EV_TOAST: case EV_CLIENTS: case EV_ASKPASS: case EV_REMOTE_KEY: case EV_ENV_CACHE: case EV_ENV_BACKUP: case EV_HOSTBUILD: case EV_SRV_ASK: case EV_SRV_LINK: case EV_BOT_PACK:
        return true;
    default:
        return false;
    }
}

yc_msg *yc_core_take_events(void) {
    yc_msg *home = yc_link_current()->take_events();
    if (!remote) return home;
    yc_msg *list = remote->take_events(), **tail = &list;
    while (*tail) tail = &(*tail)->next;
    for (yc_msg *m = home, *n; m; m = n) {
        n = m->next;
        m->next = NULL;
        if (!home_kind(m->kind) && !(m->kind == EV_RES && yc_res_home_kind(yc_msg_key(m).kind))) { yc_msg_free(m); continue; }
        m->from = YC_FROM_HOME;
        *tail = m;
        tail = &m->next;
    }
    return list;
}

void yc_core_queue_stats(yc_queue_stats *events, yc_queue_stats *commands) { (remote ? remote : yc_link_current())->queue_stats(events, commands); }
void yc_link_end_core(void) { if (!remote && yc_link_current()->end_core) yc_link_current()->end_core(); }
int yc_link_state(void) {
    const yc_link_impl *l = remote ? remote : yc_link_current();
    return l->state ? l->state() : YC_LINK_LOCAL;
}

bool yc_link_remote_start(const yc_link_impl *r) {
    yc_link_remote_stop();
    if (!r->start(woken)) return false;
    remote = r;
    return true;
}

void yc_link_remote_stop(void) {
    if (!remote) return;
    const yc_link_impl *r = remote;
    remote = NULL;
    r->stop();
}

bool yc_link_remote_on(void) { return remote != NULL; }
