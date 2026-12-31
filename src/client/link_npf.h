/* The link to a remote environment through libnpf (link_npf.c; docs/design/remote/transport.md). YCODE_NPF builds. */
#ifndef YC_UI_LINK_NPF_H
#define YC_UI_LINK_NPF_H
#include "proto/link.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

extern const yc_link_impl YC_LINK_NPF;
/* before its start: a direct environment's host, port and pre-shared key; dir its libnpf data folder */
void yc_link_npf_target(const char *host, int port, const uint8_t psk[32], const char *dir);
/* or: an environment on a platform (plan 09 step 3): its config (JSON or link), the host's number, the secret to pair
 * with the first time (a share code "XXXX-XXXX-XXXX" or the pairing password; NULL after: its key is pinned in dir) */
void yc_link_npf_platform(const char *config, uint64_t number, const char *secret, const char *dir);
/* ... after yc_link_npf_platform, before the start or while it runs (a new key): the host's offline direct key (proto/envroute.h
 * yc_route_offline: its addresses, port and key), dir a data folder of its own. Called beside the platform once it is down
 * for 15 s; the platform goes on being tried, and used again once reached (docs/remote.md "离线直连"). NULL: none */
void yc_link_npf_backup(const char *direct, const char *dir);
/* where it is: "starting", "waiting" (no session yet), "asking", "connected", "incompatible", "no service", libnpf's words */
void yc_link_npf_status(char *out, size_t cap, bool *failed);
/* the status bar's (ui/env.c ui_env_quality): the session's path (NPF_PATH_*, 0 none), on a platform or direct, the
 * transport's round trip and the remote core's answer to a ping (ms, -1 not known yet) */
void yc_link_npf_network_changed(void);   /* the device's network changed: libnpf's sockets and signaling anew */
void yc_link_npf_quality(int *path, bool *platform, int *net_ms, int *app_ms);
/* ... the UDP relay found unreliable: the signs (NPF_UDPBAD_* bits; 0 not found), when (Unix s), seconds before UDP again */
void yc_link_npf_udp_bad(int *why, int64_t *at, int *left_s);
/* EV_TOOLS (docs/remote.md "文件和端口") handed to on, on the link's thread, instead of to the window. Set before the first start */
void yc_link_npf_tools(void (*on)(const yc_msg *m));
unsigned long yc_link_npf_uploads(void);   /* commands sent as uploads on the bulk channel (self tests) */

/* how this link came back (docs/remote.md "重连"; self tests and the logs): since its start */
typedef struct {
    unsigned sessions;     /* sessions that came up */
    unsigned channels;     /* the service's channel taken (each time up) */
    unsigned reasked;      /* the service asked again on a session still up (its channel ended, a transient refusal) */
    unsigned dead;         /* channels given up on: nothing came for NPF_DEAD although pinged */
    unsigned kicks;        /* tried now while down (yc_link_npf_kick, the foreground's, its timer's) */
    int last_up_ms;        /* the last time it came up: from down (or the start) to the core's hello, -1 not yet */
} yc_link_npf_counts;
void yc_link_npf_counts_get(yc_link_npf_counts *out);
/* while it is down: tried now, not after libnpf's delay (a "try again"; the thread that starts and stops it) */
void yc_link_npf_kick(void);
/* someone looks (the window focused, the app active): tried now when it comes, and while down each 15 s */
void yc_link_npf_foreground(bool on);

#endif
