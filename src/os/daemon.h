/* What it takes to run the core as a process of its own (research/ycode-core拆分设计.html 9): this program's path,
 * starting it detached as `ycode --core`, the core's endpoint, and the lock that keeps one core per data folder.
 * daemon_posix.c (macOS, Linux), daemon_win.c. */
#ifndef YB_DAEMON_H
#define YB_DAEMON_H
#include <stdbool.h>
#include <stdint.h>

char *yb_self_exe(void);   /* this executable's path, malloc'd; NULL not known */
/* This build, as loaded: the executable's size and modification time when the process started (the first call), "?"
 * when not known. A window and a core of different builds see different ones (an update replaced the app). */
const char *yb_build_id(void);
/* the executable on disk now, as yb_build_id: differs from it once an update replaced the file (malloc'd) */
char *yb_build_id_now(void);
/* `exe --core` started apart from us: its own session (POSIX setsid; Windows detached, out of our job), its own
 * responsibility for privacy access on macOS (responsibility_spawnattrs_setdisclaim), stdin nothing, stdout and
 * stderr to log (appended). Its environment is ours plus YCODE_DATA_DIR=data_dir. False: not started (*err why). */
bool yb_spawn_core(const char *exe, const char *data_dir, const char *log, char **err);
/* the same for any program of ours: `exe arg` (arg NULL none), e.g. the tray (ycode-tray) or a window from the tray */
bool yb_spawn_detached(const char *exe, const char *arg, const char *data_dir, const char *log, char **err);
/* The data folder's endpoint: a Unix socket's path (<data>/run/core.sock, or under the temporary folder when that is
 * too long for one) or a named pipe's name (\\.\pipe\ycode-<hash>). malloc'd. */
char *yb_core_endpoint(const char *data_dir);
/* An exclusive lock on path held until the process ends (the system lets go of it then): true taken, false another
 * process holds it. Only the core takes it. */
bool yb_lock_take(const char *path);
/* the token a core process wrote for its clients (<data>/run/core.token; core/core.c yc_core_serve), malloc'd, NULL none */
char *yb_core_token(const char *data_dir);
bool yb_pid_alive(int64_t pid);   /* a process with this id runs */
int64_t yb_core_pid(const char *data_dir);   /* the core process's id from <data>/run/core.pid, 0 none */
bool yb_pid_kill(int64_t pid);    /* ended at once (SIGKILL, TerminateProcess): a core that does not answer */
bool yb_pid_runs_self(int64_t pid);   /* that process runs this one's executable (a pid read from a file may be another's since) */
int64_t yb_self_pid(void);
/* this machine's id (os/machine.c): 32 hex digits, random, made once and kept in the data folder (<data>/machine.id).
 * A client tells by it whether a core is on its own machine (EV_HELLO); the SSH bridge names its environment by it */
const char *yb_machine_id(void);

#endif
