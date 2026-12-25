/* Addresses of this computer a bot is woken by (docs/design/bot/reach.md BR3): a POST to one, from a git hook, a script, a
 * build. auto.c says each second which are on and takes what came; gathered as a watched command's lines are (wakebuf.h).
 * The loop's. */
#ifndef YC_HOOK_H
#define YC_HOOK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_HOOK_BODY_MAX (64u << 10)   /* a request's body; longer: 413 */
#define YC_HOOK_MINUTE 20              /* requests a minute of one; more: 429 */

/* each second: begin, a want for each that is on, end. None on: nothing listens */
void yc_hook_begin(void);
void yc_hook_want(int64_t id);
void yc_hook_end(void);
char *yc_hook_take(int64_t id, bool now_);   /* as yc_watch_take */
void yc_hook_forget(int64_t id);             /* its automation went, or is no hook any more: its address with it */
void yc_hook_renew(int64_t id);              /* another address; the old one is nobody's */
/* the command that wakes it, malloc'd. Its address stays in a file of its own (0600), read by the command: in no answer to a bot,
 * no conversation, no database, no message to a window */
char *yc_hook_command(int64_t id);
int yc_hook_port(void);                      /* 0 not listening */
void yc_hooks_stop(void);

#endif
