/* The person's ssh configuration, as far as YCode reads it itself (docs/design/remote/servers.md SV3): the names its Host
 * lines give, following Include, and what `ssh -G <name>` answers. What the rest of a configuration means (Match, the
 * order of precedence) is ssh's to say. The parsing is pure (tests/fuzz/fuzz_sshconf.c); yc_sshconf_walk reads files: the
 * pool. */
#ifndef YC_SSHCONF_H
#define YC_SSHCONF_H

#include "proto/sshtext.h"
#include <stdbool.h>
#include <stddef.h>

#define YC_SSHCONF_NAMES 2000          /* names kept; more are counted, not kept */
#define YC_SSHCONF_DEPTH 16            /* Include in Include, as ssh's own limit */
#define YC_SSHCONF_FILES 256           /* files read */
#define YC_SSHCONF_BYTES (4u << 20)    /* all of them together; the rest is not read */

typedef struct {
    char **names;          /* in their order, each once */
    int n, more;           /* more: names past YC_SSHCONF_NAMES */
    int files;
    size_t bytes;
    bool match_exec;       /* a "Match ... exec": `ssh -G` runs that command (SV3: asked about first) */
    bool cut;              /* a limit reached: some files not read */
    bool found;            /* the file itself was there */
} yc_sshconf;

/* one file's text: its names into c; each Include's pattern to include(u, pattern) as it comes (its names then belong
 * where it stands). NULL: not followed */
void yc_sshconf_scan(yc_sshconf *c, const char *text, size_t n, void (*include)(void *u, const char *pattern), void *u);
bool yc_sshconf_name_ok(const char *s);   /* a name that may be given to ssh as its destination */
void yc_sshconf_walk(yc_sshconf *c, const char *path);   /* the pool: a file and what it includes */
void yc_sshconf_free(yc_sshconf *c);
char *yc_sshconf_path(void);   /* ~/.ssh/config, or YCODE_SSH_CONFIG (the tests'); malloc'd, NULL no home */

/* what `ssh -G` printed */
typedef struct {
    char user[YC_SSH_USER], host[YC_SSH_HOST], jump[YC_SSH_HOST + YC_SSH_USER + 8];
    int port;
    char key[YC_SSH_PATH];           /* the first identityfile */
    int keys;                        /* how many */
    char known[YC_SSH_PATH];         /* the first userknownhostsfile */
    char proxy[YC_SSH_PATH];         /* proxycommand: a program run on this machine as it connects; "" none */
} yc_ssh_g;
bool yc_ssh_g_read(const char *text, size_t n, yc_ssh_g *g);   /* false: no hostname in it */

#endif
