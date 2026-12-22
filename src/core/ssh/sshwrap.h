/* A command as it is sent to a server (docs/design/remote/servers.md SV4). Pure (tests/unit/test_ssh.c, and against six
 * login shells: tests/ssh/shells.sh).
 *
 * The server's login shell gets one line that means the same to every one of them, and runs it with /bin/sh:
 *   exec /bin/sh -c 'eval "$(printf %b "...")"'
 * with everything a shell might read (quotes, \, $, `, !, control characters, bytes past ASCII) as \0ooo. The usual
 * '\'' is not enough: fish drops backslashes, tcsh fails on a newline and on "!".
 *
 * What runs is, first, a line on standard error "<mark> <process group>" (it says that the login is done, and what to
 * stop), then the command. */
#ifndef YC_SSHWRAP_H
#define YC_SSHWRAP_H

#include <stddef.h>
#include <stdbool.h>

#define YC_SSH_CMD_MAX (32u << 10)     /* a command's most bytes */
#define YC_SSH_LINE_MAX (100u << 10)   /* what it becomes: Linux gives one argument 128 KB */

/* malloc'd; NULL: it does not fit (*why a message id). mark: letters and digits; cwd NULL: the login's folder */
char *yc_ssh_wrap(const char *cmd, size_t n, const char *mark, const char *cwd, const char **why);
/* any script the same way, with nothing before it */
char *yc_ssh_wrap_raw(const char *script, size_t n);
/* the same as root (SV6): the script to wrap. sudo asks with `ask` on standard error and takes the password from standard
 * input; once root it says `begun` on a line there, and only then is `cmd` run (in cwd: root's right to enter it) */
char *yc_ssh_sudo(const char *cmd, size_t n, const char *ask, const char *begun, const char *cwd);
/* the mark's line in what came to standard error so far: its process group (0: none said) and the bytes to drop from the
 * start of it to its end; false: not there (yet) */
bool yc_ssh_mark_read(const char *err, size_t n, const char *mark, long *pgid, size_t *from, size_t *to);
char *yc_ssh_quote(const char *s);   /* for /bin/sh, in single quotes; malloc'd */

#endif
