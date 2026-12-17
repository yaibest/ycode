/* A phone's environment catalog (plan 17; docs/design/mobile/mobile.md "手机上的家"): on a desktop the window's own core
 * keeps it (core/remote/envs.c); a phone has no core of its own, so its client keeps it, in its data folder:
 *
 *   <data>/environments.json   {"v": 1, "envs": [{id, name, route, platform, machine, last_at}], "platforms": [{id, name,
 *                               config}], "current": id}; 0600, at most YCC_ENVS environments and YCC_PLATFORMS platforms
 *   <data>/env/<id>/npf/       an environment's libnpf data (its identity, the host's pinned key), gone with it
 *
 * Routes are proto/envroute.h's: "direct:<host>:<port>:<key>" or "npf:<platform>:<number>". A direct key is in the file:
 * the folder is the app's own, kept from backups and readable after the first unlock only (the apps set that).
 * machine is the host core's machine id the first time it greeted (its identity: another one later is refused).
 * The client's thread only. */
#ifndef YC_CLIENT_STORE_H
#define YC_CLIENT_STORE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YCC_ENVS 64                      /* environments kept; adding past them is refused (said so) */
#define YCC_PLATFORMS 16                 /* platforms kept; likewise */
#define YCC_STORE_FILE_MAX (512u << 10)  /* the catalog's most bytes read; a longer one is not ours (read as none) */
#define YCC_ENV_ID 24

typedef struct {
    char id[YCC_ENV_ID];
    char *name, *route, *platform, *machine;   /* owned; platform "" none (a direct one) */
    int64_t last_at;                           /* Unix s it was last reached, 0 never */
    bool named;                                /* the person named it here: the computer's own name (its hello) not taken */
} ycc_env;

typedef struct {
    char id[17];
    char *name, *config;   /* owned: the config as given (JSON or its ycode://platform link) */
} ycc_platform_entry;

/* data: the client's folder. Reads the catalog (none, or one not ours: empty). false: the folder could not be made */
bool ycc_store_open(const char *data);
void ycc_store_close(void);
int ycc_store_count(void);
const ycc_env *ycc_store_at(int i);
const ycc_env *ycc_store_find(const char *id);
int ycc_store_platform_count(void);
const ycc_platform_entry *ycc_store_platform_at(int i);
const ycc_platform_entry *ycc_store_platform(const char *id);
const char *ycc_store_current(void);   /* "" none */
/* where an environment's libnpf data goes (made by the link): <data>/env/<id>/npf */
void ycc_store_npf_dir(const char *id, char *out, size_t cap);

/* The changes; each writes the file (whole, beside and renamed). Errors are message ids ("ycc-...") for the app to
 * translate; NULL when it went. */
/* where the direct keys go (include/ycode_client.h ycc_secret_*_fn), before ycc_store_open; NULL: in the file. A route
 * kept that way is written "direct:<host>:<port>:" YCC_SECRET_MARK; one read with its key still in it is moved when opened */
#define YCC_SECRET_MARK "@secret"
void ycc_store_secrets(bool (*put)(void *, const char *, const char *), bool (*get)(void *, const char *, char *, size_t), void *user);
const char *ycc_store_add(const char *name, const char *route, const char *platform, char id_out[YCC_ENV_ID]);
const char *ycc_store_add_platform(const char *config, char id_out[17]);   /* the same platform again: its config replaced */
/* likewise, only when the config is the platform `want` (a pairing link's id): "ycc-pair-platform-mismatch" not */
const char *ycc_store_add_platform_as(const char *config, const char *want, char id_out[17]);
const char *ycc_store_remove(const char *id);           /* its folder too */
const char *ycc_store_rename(const char *id, const char *name);
const char *ycc_store_forget_platform(const char *id);  /* refused while an environment is on it */
void ycc_store_set_current(const char *id);             /* "" or NULL: none */
/* the host's core greeted with machine id m: true when it is this environment's (the first time it is kept), false
 * when another one (a changed identity: the app says so and the link stops) */
/* its hello came: machine its id (pinned the first time; another: false), name what the computer calls itself (taken
 * unless the person named it here; NULL or "" none) */
bool ycc_store_seen(const char *id, const char *machine, const char *name, int64_t now);

#endif
