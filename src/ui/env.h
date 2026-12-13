/* The window's current environment (env.c; docs/design/remote/remote.md "客户端"). */
#ifndef YC_UI_ENV_H
#define YC_UI_ENV_H
#include <stdbool.h>
#include <stddef.h>

struct ui_env;
const struct ui_env *ui_env_find(const char *id);   /* one this computer knows (M.envs), NULL none */
const struct ui_env *ui_env_now(void);              /* the current remote one, NULL: this computer */
/* this computer (NULL, "") or a known one current; false: not one known, or its route not one this build reaches */
bool ui_env_switch(const char *id);
void ui_env_add(const char *name, const char *ssh_target, bool then_switch);   /* CMD_ENV SET; then_switch: current once listed */
void ui_env_remove(const char *id);
void ui_env_hello(void);       /* model.c: the remote core's EV_HELLO */
void ui_env_listed(void);      /* model.c: EV_ENVS */
/* the remote link's step ("starting", "waiting", "connected", ssh's words, "identity", "incompatible", "no bridge"), *failed
 * it is not tried again */
void ui_env_status(char *out, size_t cap, bool *failed);
bool ui_env_identity_changed(void);
void ui_env_want(const char *id);   /* `--env=<id>`: that one current once this computer's core lists it */
void ui_env_retry(void);       /* the remote link started anew */
unsigned long ui_env_switches(void);   /* (self tests) */

#endif
