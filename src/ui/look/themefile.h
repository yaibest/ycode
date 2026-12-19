/* Theme files: a theme's tokens from JSON (themefile.c; the palette's derivation and the registry are cui-kit's). */
#ifndef YC_THEMEFILE_H
#define YC_THEMEFILE_H

#include <cuikit/theme.h>

/* A theme file: {"id", "name", "dark", "base", "frame": "#RRGGBB", ...,
 * "gutter": [2], "git": [4] or {"modified",...}, "syntax": [9] or
 * {"keyword",...}, "tokens": {"variable",...} (one of YC_TOKEN_COLORS' names
 * each, finer than "syntax"), "ansi": [16], "tinted_tab"}. "base" names a theme whose
 * tokens the file starts from (default: the built-in one of the same
 * darkness), so a file can set only what it changes. False with a message in
 * err on a malformed file. */
bool yc_theme_parse(const char *json, size_t len, yc_theme_tokens *out, char *err, size_t errlen);

#endif
