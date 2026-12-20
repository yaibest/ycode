/* Running a short command and collecting its output (git, gh, formatters). Blocking:
 * call it from the thread pool. proc_posix.c and proc_win.c implement it; proc.c holds what
 * they share (the limits, cancel flags).
 *
 * Every command has a deadline and can be cancelled (CLAUDE.md: 不阻塞、能取消、有截止时间):
 * the limits are set per thread with yb_run_limit, so the code that runs commands (gitops.c,
 * files.c ...) does not pass them along; a thread that sets none gets YB_RUN_DEFAULT_SECONDS.
 * A command past its deadline or cancelled is stopped with everything it started (POSIX: its
 * process group, SIGTERM then SIGKILL; Windows: its job object). */
#ifndef YB_PROC_H
#define YB_PROC_H

#include <stdbool.h>
#include <stddef.h>

/* exit statuses below 0 */
enum {
    YB_RUN_FAILED = -1,      /* could not start, or ended by a signal */
    YB_RUN_TIMEOUT = -2,     /* stopped at its deadline */
    YB_RUN_CANCELLED = -3,   /* stopped because its cancel flag was set */
};

#define YB_RUN_DEFAULT_SECONDS 30.0

/* A flag one thread sets and another checks (a job's "stop"). */
typedef struct yb_cancel yb_cancel;
yb_cancel *yb_cancel_new(void);
void yb_cancel_free(yb_cancel *c);
void yb_cancel_set(yb_cancel *c);            /* any thread */
bool yb_cancel_is_set(const yb_cancel *c);   /* any thread; false for NULL */

/* The limits of the commands this thread runs from now on: seconds (each command's, from its
 * start; 0: YB_RUN_DEFAULT_SECONDS) and a cancel flag (NULL: none; not owned). Returns the ones
 * before, for yb_run_limit_restore. */
typedef struct { double seconds; yb_cancel *cancel; bool forbidden; } yb_run_limits;
yb_run_limits yb_run_limit(double seconds, yb_cancel *cancel);
/* This thread never waits on a command (the core's loop: CLAUDE.md, the loop never waits on a child): a command run
 * here anyway asserts in a debug build, in a release one it says so once and runs */
void yb_run_forbid_here(void);
void yb_run_limit_restore(yb_run_limits before);
yb_run_limits yb_run_limits_now(void);       /* this thread's, with the default filled in */

/* Runs argv (argv[0] resolved through the captured PATH) in cwd. extra_env is
 * NULL or a NULL terminated list of NAME=value added to the environment; git gets
 * GIT_TERMINAL_PROMPT=0 and GIT_OPTIONAL_LOCKS=0 as well (no prompt nobody can answer,
 * no index.lock taken in the background while an agent runs git).
 * Returns the exit status, or YC_RUN_*; *out gets stdout (NULL when out is NULL, or when
 * the output exceeded max_out). */
int yb_run(const char *cwd, char **argv, char **extra_env, char **out, size_t max_out);
/* The same with stderr folded into *out, so a failure can be shown to the user; a command
 * stopped at its deadline or cancelled has a line saying so at the end. */
int yb_run_merged(const char *cwd, char **argv, char **out, size_t max_out);
/* yb_run for output with NUL bytes in it (git -z): *out_len gets its length. */
int yb_run_bytes(const char *cwd, char **argv, char **out, size_t *out_len, size_t max_out);
/* yb_run_bytes keeping the first max_out bytes when there is more (*cut true) instead of no output (A4: a list cut, said so) */
int yb_run_bytes_head(const char *cwd, char **argv, char **out, size_t *out_len, size_t max_out, bool *cut);
/* yb_run with the file at in_path as stdin (a formatter reading the text to format). */
int yb_run_stdin(const char *cwd, char **argv, const char *in_path, char **out, size_t max_out);
/* yb_run_stdin for output with NUL bytes in it (git cat-file --batch): *out_len gets its length. */
int yb_run_stdin_bytes(const char *cwd, char **argv, const char *in_path, char **out, size_t *out_len, size_t max_out);

/* ---- for proc_posix.c and proc_win.c ---- */

/* the extra environment for argv: extra_env plus git's two, NULL terminated; free with free()
 * (the strings are not copied) */
const char *const *yb_run_env_drop(char **argv);   /* the names a command's environment goes without (git's GIT_DIR...); NULL none */
char **yb_run_env_extra(char **argv, char **extra_env);
/* why a command was stopped, for the end of merged output: "\n<git> did not finish in 30 s ..." */
char *yb_run_stop_note(char **argv, int status, double seconds);

#endif
