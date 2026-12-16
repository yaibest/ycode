/* Running commands (os/proc.h): output, deadlines, cancelling, what a stopped command started,
 * git's environment. POSIX only (the commands are /bin/sh and /bin/sleep). */
#include "unit.h"
#include "base/util.h"
#include "os/fs.h"
#include "os/proc.h"
#include "os/env.h"
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>
#ifndef _WIN32
#include <signal.h>
#include <sys/stat.h>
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

static const char *test_var(const char *name, void *u) {
    (void)u;
    if (!strcmp(name, "KEY")) return "sk-123";
    if (!strcmp(name, "HOME")) return "/home/me";
    return NULL;
}

void test_proc(void) {
    /* T8: a profile's ${NAME}s from the login shell's environment */
    char *miss = NULL, *x;
    CHECK((x = yc_expand_vars("Bearer ${KEY}", test_var, NULL, &miss)) && !strcmp(x, "Bearer sk-123") && !miss); free(x);
    CHECK((x = yc_expand_vars("${HOME}/.claude-${KEY}", test_var, NULL, &miss)) && !strcmp(x, "/home/me/.claude-sk-123")); free(x);
    CHECK((x = yc_expand_vars("plain", test_var, NULL, &miss)) && !strcmp(x, "plain")); free(x);
    CHECK((x = yc_expand_vars("", test_var, NULL, &miss)) && !strcmp(x, "")); free(x);
    CHECK((x = yc_expand_vars("half ${KEY", test_var, NULL, &miss)) && !strcmp(x, "half ${KEY")); free(x);   /* no "}": as it is */
    CHECK(!yc_expand_vars("${NOPE} and ${KEY}", test_var, NULL, &miss) && miss && !strcmp(miss, "NOPE")); free(miss); miss = NULL;
    CHECK(!yc_expand_vars("${}", test_var, NULL, &miss) && miss && !*miss); free(miss); miss = NULL;

    /* limits: the default, set and put back */
    CHECK(yc_run_limits_now().seconds == YC_RUN_DEFAULT_SECONDS && yc_run_limits_now().cancel == NULL);
    yc_run_limits before = yc_run_limit(5, NULL);
    CHECK(yc_run_limits_now().seconds == 5);
    yc_run_limit_restore(before);
    CHECK(yc_run_limits_now().seconds == YC_RUN_DEFAULT_SECONDS);

    /* git gets its three variables (paths as UTF-8, not quoted), other commands nothing */
    char *git[] = { "git", "status", NULL }, *ls[] = { "/bin/ls", NULL }, *mine[] = { "A=1", NULL };
    char **e = yc_run_env_extra(git, mine);
    CHECK(e[0] && !strcmp(e[0], "GIT_TERMINAL_PROMPT=0") && e[1] && !strcmp(e[1], "GIT_OPTIONAL_LOCKS=0") &&
          e[2] && !strcmp(e[2], "GIT_CONFIG_PARAMETERS='core.quotepath=false'") && e[3] && !strcmp(e[3], "A=1") && !e[4]);
    free(e);
    e = yc_run_env_extra(ls, NULL);
    CHECK(e[0] == NULL);
    free(e);
    /* worktree step 4: a git that talks to a remote never prompts; the variables that would point git elsewhere go */
    char *fetch[] = { "git", "fetch", "origin", NULL };
    e = yc_run_env_extra(fetch, NULL);
    bool gcm = false, ssh = false;
    for (int i = 0; e[i]; i++) { gcm |= !strcmp(e[i], "GCM_INTERACTIVE=never"); ssh |= !strncmp(e[i], "SSH_ASKPASS_REQUIRE=", 20); }
    CHECK(gcm && ssh);
    free(e);
    const char *const *drop = yc_run_env_drop(git);
    CHECK(drop && yc_env_dropped("GIT_DIR=/x", drop) && yc_env_dropped("GIT_CONFIG_KEY_0=a", drop) && !yc_env_dropped("GIT_AUTHOR_NAME=a", drop));
    CHECK(!yc_run_env_drop(ls));

#ifndef _WIN32
    /* output, exit status */
    char *out = NULL;
    char *echo[] = { "/bin/sh", "-c", "echo hi; exit 3", NULL };
    CHECK(yc_run(NULL, echo, NULL, &out, 1024) == 3 && out && !strcmp(out, "hi\n"));
    free(out);
    out = NULL;
    /* a file with a Chinese name: git lists it as it is, not as "\344\270\255..." (the @ list, the files panel) */
    {
        char tmpl[] = "/tmp/ycode-unit-gitutf8.XXXXXX";
        char *dir = mkdtemp(tmpl);
        if (!yc_env_ready()) { yc_env_prepare(); yc_env_init(); }   /* git found through PATH */
        char *init[] = { "git", "init", "-q", NULL };
        char *file = yc_printf("%s/\xe4\xb8\xad\xe6\x96\x87.txt", dir);
        FILE *f = fopen(file, "w");
        if (f) { fputs("a\n", f); fclose(f); }
        char *lsf[] = { "git", "ls-files", "--others", NULL };
        CHECK(yc_run(dir, init, NULL, NULL, 0) == 0);
        CHECK(yc_run(dir, lsf, NULL, &out, 4096) == 0 && out && !strcmp(out, "\xe4\xb8\xad\xe6\x96\x87.txt\n"));
        free(out);
        out = NULL;
        remove(file);
        char *rm[] = { "/bin/rm", "-rf", dir, NULL };
        yc_run(NULL, rm, NULL, NULL, 0);
        free(file);
    }
    /* A6: a file written whole: through a link (the link stays, the file it names changes), its mode kept */
    {
        char tmpl[] = "/tmp/ycode-unit-atomic.XXXXXX";
        char *dir = mkdtemp(tmpl);
        char *file = yc_printf("%s/real.txt", dir), *link = yc_printf("%s/link.txt", dir);
        FILE *f = fopen(file, "w");
        if (f) { fputs("old\n", f); fclose(f); }
        chmod(file, 0640);
        CHECK(symlink("real.txt", link) == 0);
        CHECK(yc_fs_write_atomic(link, "new text\n", 9, YC_FS_FILE_SHARED, NULL));
        struct stat ls, fs;
        CHECK(lstat(link, &ls) == 0 && S_ISLNK(ls.st_mode));
        CHECK(stat(file, &fs) == 0 && (fs.st_mode & 0777) == 0640 && fs.st_size == 9);
        size_t n = 0;
        char *back = yc_fs_read(file, 64, &n);
        CHECK(back && n == 9 && !memcmp(back, "new text\n", 9));
        free(back);
        char *fresh = yc_printf("%s/new.txt", dir);
        CHECK(yc_fs_write_atomic(fresh, "x", 1, YC_FS_FILE_SHARED, NULL) && stat(fresh, &fs) == 0 && fs.st_size == 1);
        remove(fresh); remove(link); remove(file);
        free(fresh); free(file); free(link);
        rmdir(dir);
    }
    /* A2: in the folder asked for (pwd -P: the real path, /tmp is a link on macOS); one that is not there fails */
    {
        char tmpl[] = "/tmp/ycode-unit-cwd.XXXXXX";
        char *dir = mkdtemp(tmpl);
        char real[1024] = "";
        CHECK(dir && realpath(dir, real));
        char *pwd[] = { "/bin/sh", "-c", "pwd -P", NULL };
        CHECK(yc_run(dir, pwd, NULL, &out, 4096) == 0 && out && !strncmp(out, real, strlen(real)) && out[strlen(real)] == '\n');
        free(out);
        out = NULL;
        CHECK(yc_run("/nonexistent/ycode-unit", pwd, NULL, &out, 4096) != 0);
        free(out);
        out = NULL;
        if (dir) rmdir(dir);
    }
    char *big[] = { "/bin/sh", "-c", "i=0; while [ $i -lt 2000 ]; do echo 0123456789; i=$((i+1)); done", NULL };
    CHECK(yc_run(NULL, big, NULL, &out, 100) == 0 && out == NULL);   /* over max_out: drained, no output */
    {   /* A4: the head kept, said cut; one that fits, not cut */
        char *head = NULL;
        size_t hn = 0;
        bool cut = false;
        CHECK(yc_run_bytes_head(NULL, big, &head, &hn, 100, &cut) == 0 && head && hn == 100 && cut && !memcmp(head, "0123456789\n", 11));
        free(head);
        head = NULL;
        CHECK(yc_run_bytes_head(NULL, echo, &head, &hn, 100, &cut) == 3 && head && hn == 3 && !cut);
        free(head);
    }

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
