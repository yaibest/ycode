/* The window's current environment (env.c; docs/design/remote/remote.md "客户端"). */
#ifndef YC_UI_ENV_H
#define YC_UI_ENV_H
#include <stdbool.h>
#include <stddef.h>
#include "proto/msg.h"

struct ui_env;
const struct ui_env *ui_env_find(const char *id);   /* one this computer knows (M.envs), NULL none */
const struct ui_env *ui_env_now(void);              /* the current remote one, NULL: this computer */
/* this computer (NULL, "") or a known one current; false: not one known, or its route not one this build reaches */
bool ui_env_switch(const char *id);
void ui_env_add(const char *name, const char *ssh_target, bool then_switch);   /* CMD_ENV SET; then_switch: current once listed */
void ui_env_add_platform(const char *config);
int ui_env_pair_link(const char *link, const char *name);   /* 1 added, 0 its platform unknown here, -1 not a pairing link */   /* a platform's config (JSON or ycode://platform link) kept by this computer */
/* an environment on a platform by the host's number; secret: the share code or pairing password of its first connection */
void ui_env_add_npf(const char *name, const char *platform_id, unsigned long long number, const char *secret);
void ui_env_remove(const char *id);
void ui_env_hello(void);       /* model.c: the remote core's EV_HELLO */
void ui_env_listed(void);      /* model.c: EV_ENVS */
/* the remote link's step ("starting", "waiting", "connected", ssh's words, "identity", "incompatible", "no bridge"), *failed
 * it is not tried again */
void ui_env_status(char *out, size_t cap, bool *failed);
bool ui_env_identity_changed(void);
void ui_env_want(const char *id);   /* `--env=<id>`: that one current once this computer's core lists it */
void ui_env_direct_key(const char *addrs, int port, const char *key);   /* EV_DIRECT_KEY (model.c) */
void ui_env_note(const yc_msg *m);     /* model.c: an event of the remote core (the display cache) */
void ui_env_cache_arrived(const char *id, const char *blob, size_t n);   /* EV_ENV_CACHE */
void ui_env_backup_copy(int64_t root, const char *path, const char *text, int hash);   /* park.c: a backup's copy here */
void ui_env_backup_arrived(const yc_msg *m);   /* EV_ENV_BACKUP: sent back to the environment */
int ui_env_backups_resent(void);               /* self test */
void ui_env_frame(void);       /* each frame: a platform environment not reached falls back to its offline direct key */
void ui_env_retry(void);       /* the remote link started anew */
unsigned long ui_env_switches(void);   /* (self tests) */

#endif
