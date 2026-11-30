/* Windows helpers shared by proc_win.c and pty_win.c. UTF-8 everywhere in
 * ycode; the wide (UTF-16) Win32 calls are made through these. */
#ifndef YC_WIN32_H
#define YC_WIN32_H
#ifdef _WIN32
#include <windows.h>

wchar_t *yc_wide(const char *utf8);                 /* malloc'd; NULL stays NULL */
char *yc_utf8(const wchar_t *wide);
/* A command line for CreateProcessW from argv, quoted by the MSVCRT rules.
 * argv[0] must be a resolved .exe; .cmd/.bat are refused by the callers
 * because cmd.exe arguments cannot be escaped safely (BatBadBut). */
wchar_t *yc_command_line(char **argv);
/* "NAME=value\0...\0\0" from the captured environment plus extra. */
wchar_t *yc_env_block(char **extra);
wchar_t *yc_env_block_drop(const char *const *drop, char **extra);   /* without the names in drop (yc_env_edit's) */
/* A job that kills every process in it when ycode closes its handle. */
HANDLE yc_kill_job(void);
#endif
#endif
