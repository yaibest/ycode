/* The environment that agent processes get.
 *
 * An app started from the Dock or a desktop launcher does not inherit the
 * user's shell PATH, so the login shell's environment is captured once at
 * startup ($SHELL -i -l -c, between markers), the way VS Code and Zed do. */
#ifndef YB_ENV_H
#define YB_ENV_H

#include <stdbool.h>

void yb_env_prepare(void);                   /* before yb_env_init runs on a thread of its own */
void yb_env_init(void);                      /* blocking (the login shell): on a thread of its own, once */
/* The environment is there: nothing may read it before (it is being written). Any thread. */
bool yb_env_ready(void);
/* V11: the environment kept on disk (base/envfile.h): loaded before yb_env_init, so commands need not wait for the
 * shell (true: it stands and is the environment now, ready); yb_env_init's then replaces it, and yb_env_changed says
 * whether it differed. Saved after yb_env_init (on its thread), when it is the shell's own (0600: it holds tokens).
 * Not on Windows (its environment is inherited at once). */
bool yb_env_load_cache(const char *path);
bool yb_env_save_cache(const char *path);
bool yb_env_changed(void);
char **yb_env_list(void);                    /* NAME=value, NULL terminated, owned by env.c */
const char *yb_env_get(const char *name);
/* Resolves a bare command name against the captured PATH; NULL when not found.
 * A path with a separator is returned as is when it exists. Caller frees. */
char *yb_env_which(const char *cmd);
/* L4: what runs a command, the first words of its argv (NULL terminated; yb_env_free_list), NULL when not found: the
 * program yb_env_which finds; on Windows, when there is none, an npm .cmd shim on the PATH read (base/cmdshim.h) and
 * its target run without cmd.exe: node (the shim's own node.exe, else the PATH's) and the script, or the .exe it names */
char **yb_env_command(const char *cmd);
/* The captured environment with `extra` (NAME=value, NULL terminated) added or
 * replacing; free with yb_env_free_list. */
char **yb_env_with(char **extra);
bool yb_env_dropped(const char *kv, const char *const *drop);   /* NAME=value named by drop (as yb_env_edit's) */
/* The captured environment without the names in `drop` (exact, or a prefix ending in '*'; NULL terminated)
 * and with `set` (NAME=value) added or replacing; free with yb_env_free_list. */
char **yb_env_edit(const char *const *drop, char **set);
void yb_env_free_list(char **env);

#endif
