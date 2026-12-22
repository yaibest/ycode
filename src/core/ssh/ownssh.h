/* The machines a command line reaches with ssh, scp, sftp or rsync by itself (docs/design/remote/servers.md SV11): what an
 * agent runs in its own terminal. A guess from its words, good for a reminder: a script, an alias, a quoted name inside
 * another program's words are not seen. Pure (fuzz_readonly). */
#ifndef YC_OWNSSH_H
#define YC_OWNSSH_H
#include <stdbool.h>
#include <stddef.h>
/* found(host) for each ("deploy@" taken off, "host:path" cut); true from it ends the walk */
bool yc_ownssh_hosts(const char *cmd, size_t n, bool (*found)(void *u, const char *host), void *u);
#endif
