/* What the command runners share (proc.h): cancel flags, the per-thread limits, git's
 * environment. Any thread. */
#include "os/proc.h"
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

static void key_init(void) {
    if (uv_key_create(&key) != 0) abort();
}

static yc_run_limits *mine(void) {
    uv_once(&key_once, key_init);
    yc_run_limits *l = uv_key_get(&key);
    if (!l) {   /* freed with the process: one per thread that runs commands, a few dozen bytes */
        l = calloc(1, sizeof *l);
        if (!l) abort();
        uv_key_set(&key, l);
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
        if (!told) { told = true; fprintf(stderr, "ycode: a command was run on the core's loop thread\n"); }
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

char **yc_run_env_extra(char **argv, char **extra_env) {
    int n = 0;
    while (extra_env && extra_env[n]) n++;
    char **env = calloc((size_t)n + 3, sizeof(char *));
    if (!env) abort();
    int k = 0;
    if (argv && argv[0] && is_git(argv[0])) {
        env[k++] = "GIT_TERMINAL_PROMPT=0";
        env[k++] = "GIT_OPTIONAL_LOCKS=0";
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
