/* Running commands (os/proc.h): output, deadlines, cancelling, what a stopped command started,
 * git's environment. POSIX only (the commands are /bin/sh and /bin/sleep). */
#include "unit.h"
#include "base/util.h"
#include "os/proc.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#ifndef _WIN32
#include <signal.h>
#include <unistd.h>
#endif

#ifndef _WIN32
static void cancel_later(void *arg) {
    uv_sleep(200);
    yc_cancel_set(arg);
}

/* the process is gone (or a zombie no one can run), within a second */
static bool gone(long pid) {
    for (int i = 0; i < 100; i++) {
        if (kill((pid_t)pid, 0) != 0 && errno == ESRCH) return true;
        uv_sleep(10);
    }
    return false;
}
#endif

void test_proc(void) {
    /* limits: the default, set and put back */
    CHECK(yc_run_limits_now().seconds == YC_RUN_DEFAULT_SECONDS && yc_run_limits_now().cancel == NULL);
    yc_run_limits before = yc_run_limit(5, NULL);
    CHECK(yc_run_limits_now().seconds == 5);
    yc_run_limit_restore(before);
    CHECK(yc_run_limits_now().seconds == YC_RUN_DEFAULT_SECONDS);

    /* git gets its two variables, other commands nothing */
    char *git[] = { "git", "status", NULL }, *ls[] = { "/bin/ls", NULL }, *mine[] = { "A=1", NULL };
    char **e = yc_run_env_extra(git, mine);
    CHECK(e[0] && !strcmp(e[0], "GIT_TERMINAL_PROMPT=0") && e[1] && !strcmp(e[1], "GIT_OPTIONAL_LOCKS=0") && e[2] && !strcmp(e[2], "A=1") && !e[3]);
    free(e);
    e = yc_run_env_extra(ls, NULL);
    CHECK(e[0] == NULL);
    free(e);

#ifndef _WIN32
    /* output, exit status */
    char *out = NULL;
    char *echo[] = { "/bin/sh", "-c", "echo hi; exit 3", NULL };
    CHECK(yc_run(NULL, echo, NULL, &out, 1024) == 3 && out && !strcmp(out, "hi\n"));
    free(out);
    out = NULL;
    char *big[] = { "/bin/sh", "-c", "i=0; while [ $i -lt 2000 ]; do echo 0123456789; i=$((i+1)); done", NULL };
    CHECK(yc_run(NULL, big, NULL, &out, 100) == 0 && out == NULL);   /* over max_out: drained, no output */

    /* a deadline stops it in time, and says so in merged output */
    before = yc_run_limit(0.3, NULL);
    char *sleep30[] = { "/bin/sleep", "30", NULL };
    double t0 = yc_now();
    CHECK(yc_run(NULL, sleep30, NULL, NULL, 0) == YC_RUN_TIMEOUT);
    CHECK(yc_now() - t0 < 1.5);
    /* what it started goes too: a background sleep that keeps the output open */
    char *bg[] = { "/bin/sh", "-c", "sleep 30 & echo $!; wait", NULL };
    t0 = yc_now();
    out = NULL;
    CHECK(yc_run_merged(NULL, bg, &out, 1024) == YC_RUN_TIMEOUT);
    CHECK(yc_now() - t0 < 1.5);
    CHECK(out && strstr(out, "did not finish in 0 s and was stopped"));
    long child = out ? strtol(out, NULL, 10) : 0;
    CHECK(child > 0 && gone(child));
    free(out);
    yc_run_limit_restore(before);

    /* cancelled from another thread */
    yc_cancel *c = yc_cancel_new();
    before = yc_run_limit(10, c);
    uv_thread_t th;
    uv_thread_create(&th, cancel_later, c);
    t0 = yc_now();
    CHECK(yc_run(NULL, sleep30, NULL, NULL, 0) == YC_RUN_CANCELLED);
    CHECK(yc_now() - t0 < 1.5);
    uv_thread_join(&th);
    CHECK(yc_run(NULL, echo, NULL, NULL, 0) == YC_RUN_CANCELLED);   /* set already: not started */
    yc_run_limit_restore(before);
    yc_cancel_free(c);

    char *missing[] = { "/no/such/command", NULL };
    CHECK(yc_run(NULL, missing, NULL, NULL, 0) == YC_RUN_FAILED);
#endif
}

/* many short commands, as a diff of many files runs: none may wait long for its exit */
void test_proc_speed(void) {
#ifndef _WIN32
    char *t[] = { "/usr/bin/true", NULL };
    double t0 = yc_now();
    for (int i = 0; i < 50; i++) CHECK(yc_run(NULL, t, NULL, NULL, 0) == 0);
    double each = (yc_now() - t0) / 50 * 1000;
    printf("  proc: %.1f ms a command\n", each);
    CHECK(each < 25);
#endif
}
