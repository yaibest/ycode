/* The link to a remote environment by SSH (link_ssh.c; docs/design/remote/remote.md "SSH"). */
#ifndef YC_UI_LINK_SSH_H
#define YC_UI_LINK_SSH_H
#include "proto/link.h"
#include <stdbool.h>
#include <stddef.h>

extern const yc_link_impl YC_LINK_SSH;
/* before its start: ssh's target ("user@host", a Host of ~/.ssh/config) and the bridge's command on the host (NULL or
 * "": this build's under ~/.ycode/bin, else one on the host's PATH) */
void yc_link_ssh_target(const char *target, const char *command);
/* where it is (UI thread): "starting", "waiting" (ssh runs, no bridge line yet), "connected", or ssh's own last words;
 * *failed: it is not tried again (a refused login, an unknown host, no bridge, protocols that do not meet) */
void yc_link_ssh_status(char *out, size_t cap, bool *failed);
int yc_link_ssh_quality(void);   /* the status bar's: the remote core's answer to a ping (ms), -1 not known */
/* the window refused what the core said (another identity): ssh ended, not tried again, status `why` (UI thread) */
void yc_link_ssh_fail(const char *why);
/* ssh's question (EV_ASKPASS seq) answered: the text, or NULL cancelled (UI thread; the text is not kept) */
void yc_link_ssh_answer(int seq, const char *answer);

#endif
