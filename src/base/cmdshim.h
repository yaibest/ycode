/* npm's .cmd shims (cmd-shim): what one runs, read without cmd.exe (L4; docs/platform.md, BatBadBut). A shim's last
 * line with %* names its target under its own folder ("%dp0%\node_modules\...\cli.js", or "%~dp0\..\x.js" in older
 * ones): a script for node (.js .cjs .mjs) or a program (.exe). Anything else is not run. */
#ifndef YC_CMDSHIM_H
#define YC_CMDSHIM_H
#include <stdbool.h>
#include <stddef.h>

enum { YC_SHIM_NONE = 0, YC_SHIM_NODE, YC_SHIM_EXE };
#define YC_SHIM_MAX (64u << 10)   /* a shim's bytes read at most (npm's are under 1 KB); past it: not one */

/* text: the shim's bytes (len, not NUL-terminated, any bytes). target: its target relative to the shim's folder, as
 * written (\ or /), NUL-terminated, at most cap - 1 bytes. *own_node: it prefers the node.exe beside it. */
int yc_cmdshim_parse(const char *text, size_t len, char *target, size_t cap, bool *own_node);

#endif
