/* The window's current environment (env.c; docs/design/remote/remote.md "客户端"). */
#ifndef YC_UI_ENV_H
#define YC_UI_ENV_H
#include <stdbool.h>
#include <stddef.h>
#include "proto/msg.h"

struct ui_env;
const struct ui_env *ui_env_find(const char *id);   /* one this computer knows (M.envs), NULL none */
const char *ui_env_name(const char *id);              /* views/botmove.c: its name, "This computer" for "" */
bool ui_env_ready(void);                            /* ... the current one has greeted the window: what is asked goes to its core */
const struct ui_env *ui_env_now(void);              /* the current remote one, NULL: this computer */
/* this computer (NULL, "") or a known one current; false: not one known, or its route not one this build reaches */
bool ui_env_switch(const char *id);
void ui_env_add(const char *name, const char *ssh_target, bool then_switch);   /* CMD_ENV SET; then_switch: current once listed */
void ui_env_add_platform(const char *config);
int ui_env_pair_link(const char *link, const char *name);   /* 1 added, 0 its platform unknown here, -1 not a pairing link */   /* a platform's config (JSON or ycode://platform link) kept by this computer */
/* an environment on a platform by the host's number; secret: the share code or pairing password of its first connection */
void ui_env_add_npf(const char *name, const char *platform_id, unsigned long long number, const char *secret);
void ui_env_remove(const char *id);
void ui_env_set_server(const char *id, const char *server);   /* ... only its route: another server of this computer's list (plan 22 SV15) */
void ui_env_srv_link(const yc_msg *m);          /* model.c: EV_SRV_LINK */
void ui_env_rename(const char *id, const char *name);   /* CMD_ENV SET with its id: only its name */
void ui_env_platform_forget(const char *platform_id);    /* CMD_ENV PLATFORM_DELETE (the core refuses one in use) */
int ui_env_platform_users(const char *platform_id);      /* the environments on that platform */
/* how it is reached, for a person: "SSH", "Direct" or the platform's name in *kind, the address (never the direct key:
 * "host:port"; a platform's host number) in addr */
void ui_env_route_text(const struct ui_env *e, char *kind, size_t kcap, char *addr, size_t acap);
void ui_env_hello(void);       /* model.c: the remote core's EV_HELLO */
void ui_env_listed(void);      /* model.c: EV_ENVS */
/* the remote link's step ("starting", "waiting", "connected", ssh's words, "identity", "incompatible", "no bridge"), *failed
 * it is not tried again */
void ui_env_status(char *out, size_t cap, bool *failed);
bool ui_env_identity_changed(void);
/* the status bar's (views/chrome.c): how the current remote environment is reached and its round trips */
enum { UI_PATH_NONE = 0, UI_PATH_SSH, UI_PATH_DIRECT, UI_PATH_P2P, UI_PATH_UDP, UI_PATH_WS };
typedef struct ui_env_q {
    int path;          /* UI_PATH_*: NONE while not up (or this computer) */
    int net_ms;        /* the transport's round trip (libnpf's), -1 not known (SSH: none) */
    int app_ms;        /* the remote core's answer to the window's ping, -1 not known */
    int shown_ms;      /* the one the status bar shows: net_ms, else app_ms; -1 none */
    int prev_path;     /* the path before the last change this run, NONE none */
    double changed_at; /* yb_now() of that change, 0 none */
    bool stuck;        /* the link up but not answering */
    int udp_bad;       /* the UDP relay found unreliable: its signs (UI_UDPBAD_*), 0 none */
    int64_t udp_bad_at;   /* ... when (Unix s) */
    int udp_again_s;   /* ... UDP tried again in this many seconds */
} ui_env_q;
/* the signs that made libnpf give up the UDP relay (its NPF_UDPBAD_* bits, the same values: env.c checks) */
enum { UI_UDPBAD_SILENT = 1, UI_UDPBAD_PEER = 2, UI_UDPBAD_PEER_LONG = 4, UI_UDPBAD_LOSS = 8, UI_UDPBAD_NO_RTT = 16 };
bool ui_env_quality(ui_env_q *q);   /* false: this computer (nothing to show) */
void ui_env_want(const char *id);   /* `--env=<id>`: that one current once this computer's core lists it */
void ui_env_direct_key(const char *addrs, int port, const char *key);   /* EV_DIRECT_KEY (model.c) */
void ui_env_note(const yc_msg *m);     /* model.c: an event of the remote core (the display cache) */
void ui_env_cache_arrived(const char *id, const char *blob, size_t n);   /* EV_ENV_CACHE */
void ui_env_backup_copy(int64_t root, const char *path, const char *text, int hash);   /* park.c: a backup's copy here */
void ui_env_backup_arrived(const yc_msg *m);   /* EV_ENV_BACKUP: sent back to the environment */
int ui_env_backups_resent(void);               /* self test */
void ui_env_frame(void);       /* each frame: the host's build, a server's login, a revoked environment, the backups asked for */
/* the SSH host's build on its way (docs/remote.md "主机的构建"), for the connecting card (views/envview.c): step 0 getting it
 * here (checking: the release's list, before any byte), 1 sending it to the host, 2 the host starting it; done of total
 * bytes in that step (total 0: not known yet); fetched: downloaded (step 0 shown), else this computer had it */
typedef struct { int step; bool fetched, checking; size_t done, total, raw_total; char machine[64], codec[8]; } ui_env_install_view;   /* codec, raw_total: step 1's ("xz": sent packed) */
bool ui_env_install(ui_env_install_view *out);   /* false: no build being put on a host */
void ui_env_hostbuild(const yc_msg *m);          /* model.c: EV_HOSTBUILD */
void ui_env_hostbuild_seen(unsigned long seen[5]);   /* self test: EV_HOSTBUILD seen by YC_HOSTBUILD_* */
void ui_env_retry(void);       /* the remote link started anew */
/* From a view (a menu, a dialog): the switch (or the retry) at the next frame's start, never while a frame is being
 * built: the frame so far holds text of the environment it leaves (the conversation's selectable text, painted at
 * the frame's end), which the switch frees (2026-12-15: a use after free switching to this computer) */
void ui_env_switch_soon(const char *id);   /* NULL / "": this computer */
void ui_env_retry_soon(void);
void ui_env_focus(bool focused);   /* each frame: the window focused (the libnpf link tries now, and while down) */
void ui_env_frame_begin(void);      /* main.c, each frame before the view is built: what was asked goes, ui_env_frame */
bool ui_env_switch_due(void);       /* one waits: the next frame asked for */
unsigned long ui_env_switches(void);   /* (self tests) */

#endif
