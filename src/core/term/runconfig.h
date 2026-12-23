/* A project's run configurations: .ycode/run.json, else commands recognized from its files (runconfig.c). */
#ifndef YC_RUNCONFIG_H
#define YC_RUNCONFIG_H

#include <stdbool.h>

/* One configuration a line: name \t command line (its args quoted for the shell) \t cwd (relative,
 * "." the folder) \t env (NAME=value, separated by \x1f). *detected: recognized, there is no file.
 * *problems: what was wrong in the file, one a line, or NULL. Reads files only. */
char *yc_run_configs(const char *root, bool *detected, char **problems);
/* its "worktree": {"setup": ...} (malloc'd), NULL none or not one that can be run */
char *yc_run_setup(const char *root);
/* the text a new .ycode/run.json starts with */
char *yc_run_template(const char *root);

#endif
