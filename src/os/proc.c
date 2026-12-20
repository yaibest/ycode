/* What the command runners share (proc.h): cancel flags, the per-thread limits, git's
 * environment. Any thread. */
#include "os/proc.h"
#include "base/app.h"
#include "os/env.h"
#include <stdio.h>
#include <assert.h>
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <uv.h>

struct yc_cancel {
    uv_mutex_t lock;   /* C99: no atomics; the flag is read every 50 ms at most */
    bool set;
};

yc_cancel *yc_cancel_new(void) {
    yc_cancel *c = calloc(1, sizeof *c);
    if (!c) abort();
    uv_mutex_init(&c->lock);
    return c;
}

void yc_cancel_free(yc_cancel *c) {
    if (!c) return;
    uv_mutex_destroy(&c->lock);
    free(c);
}

void yc_cancel_set(yc_cancel *c) {
    if (!c) return;
    uv_mutex_lock(&c->lock);
    c->set = true;
    uv_mutex_unlock(&c->lock);
}

bool yc_cancel_is_set(const yc_cancel *c) {
    if (!c) return false;
    uv_mutex_lock((uv_mutex_t *)&c->lock);
    bool set = c->set;
    uv_mutex_unlock((uv_mutex_t *)&c->lock);
    return set;
}

/* ---- the limits, per thread (uv_key: C99 has no thread_local) ---- */

static uv_once_t key_once = UV_ONCE_INIT;
static uv_key_t key;

#define KEPT_MAX 256   /* threads that ran commands: the pool's and a few of our own */
static uv_mutex_t kept_lock;   /* guards kept, kept_n */
static yc_run_limits *kept[KEPT_MAX];
static int kept_n;

static void key_init(void) {
    if (uv_key_create(&key) != 0 || uv_mutex_init(&kept_lock) != 0) abort();
}

static yc_run_limits *mine(void) {
    uv_once(&key_once, key_init);
    yc_run_limits *l = uv_key_get(&key);
    if (!l) {   /* freed with the process: one per thread that runs commands, a few dozen bytes */
        l = calloc(1, sizeof *l);
        if (!l) abort();
        uv_key_set(&key, l);
        uv_mutex_lock(&kept_lock);   /* kept reachable after its thread ends (a leak checker would count it lost) */
        if (kept_n < KEPT_MAX) kept[kept_n++] = l;   /* past the cap: not kept, still a few dozen bytes */
        uv_mutex_unlock(&kept_lock);
    }
    return l;
}

yc_run_limits yc_run_limit(double seconds, yc_cancel *cancel) {
    yc_run_limits *l = mine(), before = *l;
    l->seconds = seconds;
    l->cancel = cancel;
    return before;
}

void yc_run_limit_restore(yc_run_limits before) { *mine() = before; }

void yc_run_forbid_here(void) { mine()->forbidden = true; }

yc_run_limits yc_run_limits_now(void) {
    yc_run_limits l = *mine();
    if (l.forbidden) {   /* a command on the loop's thread: a bug (it belongs on the pool, core/sched.h) */
        static bool told;
        if (!told) { told = true; fprintf(stderr, "%s: a command was run on the loop thread\n", YC_APP.id); }
        assert(!"yc_run on the loop thread");
    }
    if (l.seconds <= 0) l.seconds = YC_RUN_DEFAULT_SECONDS;
    return l;
}

/* ---- environment ---- */

static bool is_git(const char *exe) {
    const char *base = yc_basename(exe);
    return !strcmp(base, "git") || !strcmp(base, "git.exe");
}

/* git: what a login shell may have set that would point it elsewhere (docs/design/worktree/bring-back-ui.md) */
static const char *const git_drop[] = { "GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_CONFIG_COUNT", "GIT_CONFIG_KEY_*",
                                        "GIT_CONFIG_VALUE_*", "GIT_CONFIG_PARAMETERS", NULL };
const char *const *yc_run_env_drop(char **argv) { return argv && argv[0] && is_git(argv[0]) ? git_drop : NULL; }

/* a git command that talks to a remote: no prompt for a password or a passphrase anywhere (it fails instead) */
static bool talks_to_remote(char **argv) {
    for (int i = 1; argv[i] && i < 6; i++)
        if (!strcmp(argv[i], "fetch") || !strcmp(argv[i], "push") || !strcmp(argv[i], "pull") || !strcmp(argv[i], "ls-remote") || !strcmp(argv[i], "clone"))
            return true;
    return false;
}

char **yc_run_env_extra(char **argv, char **extra_env) {
    int n = 0;
    while (extra_env && extra_env[n]) n++;
    char **env = calloc((size_t)n + 8, sizeof(char *));
    if (!env) abort();
    int k = 0;
    if (argv && argv[0] && is_git(argv[0])) {
        env[k++] = "GIT_TERMINAL_PROMPT=0";
        env[k++] = "GIT_OPTIONAL_LOCKS=0";
        /* paths as UTF-8, not "\344\270\255..." (ls-files, diff headers, status without -z); the login shell's
         * GIT_CONFIG_PARAMETERS is dropped (git_drop), so this is the only one. Old 'key=value' form: any git */
        env[k++] = "GIT_CONFIG_PARAMETERS='core.quotepath=false'";
        if (talks_to_remote(argv)) {
            env[k++] = "GCM_INTERACTIVE=never";
            env[k++] = "SSH_ASKPASS_REQUIRE=never";
            if (!yc_env_get("GIT_SSH_COMMAND") && !yc_env_get("GIT_SSH")) env[k++] = "GIT_SSH_COMMAND=ssh -o BatchMode=yes";
        }
    }
    for (int i = 0; i < n; i++) env[k++] = extra_env[i];
    env[k] = NULL;
    return env;
}

char *yc_run_stop_note(char **argv, int status, double seconds) {
    const char *name = argv && argv[0] ? yc_basename(argv[0]) : "The command";
    if (status == YC_RUN_TIMEOUT) return yc_printf("\n%s did not finish in %.0f s and was stopped.", name, seconds);
    if (status == YC_RUN_CANCELLED) return yc_printf("\n%s was stopped.", name);
    return NULL;
}
