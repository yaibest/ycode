/* A shell on a pseudo terminal, read on the core thread's libuv loop.
 * pty_posix.c: forkpty. pty_win.c: ConPTY. */
#ifndef YC_PTY_H
#define YC_PTY_H

#include <stdbool.h>
#include <stddef.h>
#include <uv.h>

typedef struct yc_pty yc_pty;
typedef struct {
    void (*on_data)(yc_pty *p, const char *data, size_t len, void *u);
    void (*on_exit)(yc_pty *p, int status, void *u);   /* p is freed after this returns */
} yc_pty_handlers;

/* command NULL: a shell, interactive (a login shell where it takes -l); else that command line run by the shell (a run
 * configuration), which ends when it does. shell: the program to run (a full path: the setting terminal.shell, the
 * core resolves it), NULL the system's default (yc_pty_default_shell). extra_env: NULL or NAME=value entries
 * (NULL-terminated) over the environment. */
yc_pty *yc_pty_open(uv_loop_t *loop, const char *cwd, char **env, char **extra_env, const char *shell, const char *command, int cols, int rows,
                    const yc_pty_handlers *h, void *u, char **err);
/* The shell a terminal runs when none is chosen: $SHELL (else the first of zsh, bash that is there, else /bin/sh); on Windows pwsh, else powershell, else
 * COMSPEC. Caller frees. */
char *yc_pty_default_shell(void);
/* The shells installed (RK_SHELLS; on the pool: it reads /etc/shells and looks through the PATH), a full path a line,
 * the default first, each once, at most YC_PTY_SHELLS. Caller frees. */
#define YC_PTY_SHELLS 24
char *yc_pty_shells(void);
/* Input for the program: queued, written as the terminal takes it (never waited for on the loop, C2). At most
 * YC_PTY_INPUT_MAX bytes wait; a write that does not fit is dropped whole (a paste), false */
#define YC_PTY_INPUT_MAX ((size_t)1 << 20)
bool yc_pty_write(yc_pty *p, const char *data, size_t len);
void yc_pty_resize(yc_pty *p, int cols, int rows);
void yc_pty_close(yc_pty *p);   /* hangs up the shell; no callback runs after this */
/* Stops reading its output (the program blocks once the kernel's buffer is full) or goes on: the
 * UI is behind (termhost.c's credit). Ending, it is read to the end again whatever was asked. */
void yc_pty_pause(yc_pty *p, bool paused);
/* a program runs in it in front of the shell (a build, a dev server), or it runs a command line: the core stays for it
 * when the windows go (research/ycode-core拆分设计.html 8.2) */
bool yc_pty_foreground_busy(yc_pty *p);

#endif
