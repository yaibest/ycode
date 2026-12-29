/* A shell command of an agent's kept going by the core, its whole group ended with it (docs/design/agent/tasks.md TK2): a bot's
 * watch (bot/watch.c), a background task (agent/tasks.c). A shell of its own process group with the login environment and no input.
 * What it says goes into an open file, or to the one that started it, a second's worth at a time. It is ended by SIGTERM, then
 * after YC_SHRUN_GRACE_MS SIGKILL; and with the core, even one that crashed: the shell that starts it first leaves a guard in the
 * group that waits on a pipe only the core holds, and ends the group when that closes (Windows: the kill-on-close job). It has no
 * deadline of its own: who starts one says when it is to go. The loop's. */
#ifndef YC_SHRUN_H
#define YC_SHRUN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_SHRUN_MAX 80              /* there at once, those only ending too; past it none is started (yc_shrun_room) */
#define YC_SHRUN_GRACE_MS 2000       /* from SIGTERM to SIGKILL; and how long a pipe is waited for after its command ended */
#define YC_SHRUN_READ (4u << 20)     /* bytes read of one between two yc_shrun_more; then the pipe fills and the command waits */

typedef struct yc_shrun yc_shrun;
typedef struct {
    const char *cmd, *dir;
    char **env;                                          /* NULL: the login environment */
    int fd;                                              /* > 0: an open file it writes both streams to (still the caller's to close); else said */
    void (*said)(void *u, const char *s, size_t n);
    void (*ended)(void *u, int64_t status);              /* over, and all it said was said; a signal: negative. Its yc_shrun is gone then */
    void *u;
} yc_shrun_opts;

bool yc_shrun_room(void);
yc_shrun *yc_shrun_start(const yc_shrun_opts *o, char **err);   /* NULL: *err why (malloc'd); ended is not called */
void yc_shrun_more(yc_shrun *r);                         /* a second passed: read on */
void yc_shrun_end(yc_shrun *r);                          /* told to go; neither said nor ended is called any more, r is gone for the caller */
int yc_shrun_running(void);                              /* processes there now */
void yc_shrun_kill_all(void);                            /* the core goes: every group at once */

#endif
