/* This machine as a remote host (docs/design/remote/remote.md "主机"): <data>/remote/host.json (0600), what the core and
 * its helper (core/remote/host.c) read -- remote on or off, the offline direct listener's port and address, its
 * pre-shared key. Written by `ycode remote enable` (and later the settings page); the key made once, at random. */
#ifndef YC_HOSTCFG_H
#define YC_HOSTCFG_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define YC_HOST_PORT 47391   /* the direct listener's port when none is set */

typedef struct {
    bool enabled;
    int direct_port;
    char direct_host[64];    /* "" every address */
    uint8_t psk[32];
} yc_host_cfg;

/* read (YCODE_NPF_PORT / YCODE_NPF_PSK over it in tests); false and *why when there is none or it is not usable */
bool yc_host_cfg_load(const char *data_dir, yc_host_cfg *out, char *why, size_t cap);
/* written whole (beside and renamed, 0600); a new key when it has none */
bool yc_host_cfg_save(const char *data_dir, const yc_host_cfg *c);
void yc_host_cfg_new_key(yc_host_cfg *c);
void yc_psk_hex(const uint8_t psk[32], char out[65]);
bool yc_psk_parse(const char *hex, uint8_t psk[32]);

/* A claim code from the platform's "add a computer" page (12 of 23456789ABCDEFGHJKMNPQRSTUVWXYZ, shown XXXX-XXXX-XXXX):
 * typed loosely (lower case, spaces, dashes), out as XXXX-XXXX-XXXX; false when it is not one. */
bool yc_claim_code(const char *in, char out[15]);
/* remote/host-account.json for the helper to log in with (core/remote/host.c): login "#claim", the code its password;
 * the platform makes this host its account's. False when the code is not one or the file was not written. */
bool yc_host_claim_write(const char *data_dir, const char *code);
/* the platform's web address from its server URL (wss://host:port/... -> https://host:port; ws -> http): its pages are
 * served by the same listener; a default port dropped (:443, :80). "" when the URL is not one (user info, no host, quotes or spaces). */
void yc_link_web_base(const char *server_url, char *out, size_t cap);
/* how many seconds until the desk node's platform config is asked for again (desk.c), after `tries` that came to nothing
 * before this one: a minute, doubled each time, an hour at most. answered: the platform itself said it has none (too old
 * for the "yremote" model): an hour at once, it is not asked over and over until somebody upgrades it */
double yc_desk_platform_wait(int tries, bool answered);

#endif
