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

/* the host build put on the host (docs/remote.md "主机的构建"): NEED the host asked for it and this computer has none
 * (the window gets it from its core: CMD_ENV HOSTBUILD), SENDING its bytes going through ssh, STARTING sent, the host
 * checks and runs it. attempt: each ask its own number (a new connection asks again) */
enum { YC_SSH_INSTALL_NONE, YC_SSH_INSTALL_NEED, YC_SSH_INSTALL_SENDING, YC_SSH_INSTALL_STARTING };
typedef struct {
    int phase, attempt;
    char machine[64];          /* "linux-x64" */
    size_t sent, total;        /* SENDING's bytes */
    size_t raw_total;          /* ... unpacked (the same as total when sent raw) */
    char codec[8];             /* ... "xz" (the host unpacks it) or "raw" */
    bool fetched;              /* it was downloaded first (NEED came before SENDING) */
} yc_ssh_install;
void yc_link_ssh_install(yc_ssh_install *out);                    /* UI thread: where it is */
/* the core's file for that ask (its .xz) and its info.json's text (hostbuild.c): sent now, as .xz or unpacked */
void yc_link_ssh_build_ready(int attempt, const char *path, const char *info);
void yc_link_ssh_build_failed(int attempt, const char *why_id);   /* none: the link fails ("hostbuild:<id>") */

#endif
