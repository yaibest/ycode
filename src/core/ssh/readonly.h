/* Is a command one that only reads (docs/design/remote/servers.md SV8)? Pure (tests/unit/test_ssh.c, fuzz_readonly).
 * "yes" lets it run on a server without asking, so it errs to "no": one simple command, its first word in a table, every
 * option of it known there; nothing a shell would expand, join or redirect. "Only reads" says nothing of how secret
 * what it reads is. */
#ifndef YC_READONLY_H
#define YC_READONLY_H

#include <stdbool.h>
#include <stddef.h>

#define YC_READONLY_MAX 4096     /* longer: "no" */
#define YC_READONLY_WORDS 64     /* more words: "no" */

/* cwd: the folder it runs in, NULL the login's */
bool yc_ssh_readonly(const char *cmd, size_t n, const char *cwd);

#endif
