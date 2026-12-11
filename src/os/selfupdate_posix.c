/* Putting a downloaded update in place, macOS (selfupdate.h); Linux has nothing to do here (its packages are the system's). */
#include "os/selfupdate.h"
#include "os/daemon.h"
#include "os/proc.h"
#include "base/util.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PLAN_MAX 8192             /* bytes of apply.plan */
#define WAIT_CORE_SECONDS 20.0    /* the core's own end (its 2 s of quitting, agents stopping) before the swap goes on anyway */
#define RMTREE_DEPTH 64

void yc_selfupdate_rmtree(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) { remove(path); return; }
    /* depth first, without recursion's depth growing with the tree: a stack of open folders */
    char *stack[RMTREE_DEPTH];
    int n = 0;
    stack[n++] = yc_strdup(path);
    while (n > 0) {
        char *dir = stack[n - 1];
        DIR *d = opendir(dir);
        bool pushed = false;
        if (d) {
            struct dirent *e;
            while ((e = readdir(d))) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                char *p = yc_printf("%s/%s", dir, e->d_name);
                if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode) && n < RMTREE_DEPTH) { stack[n++] = p; pushed = true; break; }
                remove(p);
                free(p);
            }
            closedir(d);
        }
        if (!pushed) { rmdir(dir); free(dir); n--; }
    }
}

#ifdef __APPLE__

#include <copyfile.h>

/* before 0.4.0 the helper was the executable alone, <data>/update/ycode-apply: removed when met */
static void remove_old_helper(const char *dir) {
    char *p = yc_printf("%s/ycode-apply", dir);
    remove(p);
    free(p);
}

static char *app_of_exe(const char *exe) {   /* ".../YCode.app/Contents/MacOS/ycode" -> ".../YCode.app" */
    const char *m = exe ? strstr(exe, ".app/Contents/MacOS/") : NULL;
    return m ? yc_strndup(exe, (size_t)(m - exe) + 4) : NULL;
}

/* the signing team of an app ("" none: ad hoc or not signed), malloc'd */
static char *team_of(const char *app) {
    char *argv[] = { "/usr/bin/codesign", "-dv", "--verbose=2", (char *)app, NULL }, *out = NULL;
    yc_run_merged(NULL, argv, &out, 64 * 1024);   /* (codesign -d writes to stderr) */
    const char *t = out ? strstr(out, "TeamIdentifier=") : NULL;
    char *team = yc_strdup("");
    if (t) {
        t += 15;
        size_t l = strcspn(t, "\r\n");
        if (l && strncmp(t, "not set", 7)) { free(team); team = yc_strndup(t, l); }
    }
    free(out);
    return team;
}

char *yc_selfupdate_unpack(const char *zip, const char *dir, char **why) {
    char *app = yc_printf("%s/YCode.app", dir);
    yc_selfupdate_rmtree(app);
    char *unzip[] = { "/usr/bin/ditto", "-x", "-k", (char *)zip, (char *)dir, NULL };
    if (yc_run(NULL, unzip, NULL, NULL, 0) != 0) { *why = yc_strdup("the zip could not be unpacked"); goto fail; }
    char *exe = yc_printf("%s/Contents/MacOS/ycode", app);
    bool has = access(exe, X_OK) == 0;
    free(exe);
    if (!has) { *why = yc_strdup("the zip has no YCode.app in it"); goto fail; }
    char *verify[] = { "/usr/bin/codesign", "--verify", "--deep", "--strict", app, NULL };
    if (yc_run(NULL, verify, NULL, NULL, 0) != 0) { *why = yc_strdup("the new app's signature does not hold"); goto fail; }
    char *self = yc_self_exe(), *cur = app_of_exe(self);
    free(self);
    if (cur) {
        char *a = team_of(cur), *b = team_of(app);
        bool same = !*a || !strcmp(a, b);   /* a signed app is replaced only by one of its own team */
        if (!same) *why = yc_printf("the new app is signed by %s, not %s", *b ? b : "nobody", a);
        free(a); free(b); free(cur);
        if (!same) goto fail;
    }
    return app;
fail:
    yc_selfupdate_rmtree(app);
    free(app);
    return NULL;
}

bool yc_selfupdate_launch(const char *data_dir, const char *package, bool relaunch, char **why) {
    char *self = yc_self_exe(), *app = app_of_exe(self);
    if (!app) { free(self); *why = yc_strdup("not a packaged app"); return false; }
    char *dir = yc_printf("%s/update", data_dir), *plan = yc_printf("%s/apply.plan", dir), *tmp = yc_printf("%s.tmp", plan);
    char *helper_app = yc_printf("%s/ycode-apply.app", dir), *helper = yc_printf("%s/Contents/MacOS/ycode", helper_app);
    char *log = yc_printf("%s/apply.log", dir);
    bool ok = false;
    FILE *f = fopen(tmp, "w");
    if (f) {
        fprintf(f, "new=%s\napp=%s\npid=%lld\nrelaunch=%d\n", package, app, (long long)yc_self_pid(), relaunch ? 1 : 0);
        ok = fclose(f) == 0 && yc_rename(tmp, plan);
    }
    if (!ok) { *why = yc_printf("%s: cannot be written", plan); goto out; }
    /* the helper: a copy of this whole app outside the one it replaces. Not the executable alone: signed with a Developer
     * ID under the hardened runtime, its signature seals the bundle's Info.plist and resources, and the system kills
     * it at exec outside them (SIGKILL, "invalid Info.plist"). Cloned on APFS (instant, no space), else copied
     * (8-9 MB); in this process, no command (this runs on the core's loop thread, as it ends). */
    remove_old_helper(dir);
    yc_selfupdate_rmtree(helper_app);
    if (copyfile(app, helper_app, NULL, COPYFILE_ALL | COPYFILE_RECURSIVE | COPYFILE_CLONE) != 0 || access(helper, X_OK) != 0) {
        *why = yc_printf("the helper could not be copied: %s", strerror(errno));
        yc_selfupdate_rmtree(helper_app);
        ok = false;
        goto out;
    }
    ok = yc_spawn_detached(helper, "--apply-update", data_dir, log, why);
out:
    free(self); free(app); free(dir); free(plan); free(tmp); free(helper_app); free(helper); free(log);
    return ok;
}

static char *plan_value(const char *plan, const char *key) {
    size_t kl = strlen(key);
    for (const char *p = plan; p && *p; ) {
        const char *nl = strchr(p, '\n');
        size_t l = nl ? (size_t)(nl - p) : strlen(p);
        if (l > kl && !strncmp(p, key, kl) && p[kl] == '=') return yc_strndup(p + kl + 1, l - kl - 1);
        p = nl ? nl + 1 : NULL;
    }
    return NULL;
}

int yc_selfupdate_apply(void) {
    char *dir = yc_data_dir(), *path = yc_printf("%s/update/apply.plan", dir);
    size_t n = 0;
    char *plan = yc_read_file(path, PLAN_MAX, &n);
    remove(path);   /* once: a swap that fails is not tried again at every start */
    char *nw = plan ? plan_value(plan, "new") : NULL, *app = plan ? plan_value(plan, "app") : NULL;
    char *pid_s = plan ? plan_value(plan, "pid") : NULL, *rl = plan ? plan_value(plan, "relaunch") : NULL;
    int rc = 1;
    fprintf(stderr, "ycode apply-update: %s -> %s\n", nw ? nw : "?", app ? app : "?");
    if (!nw || !app || !strstr(app, ".app") || access(nw, F_OK) != 0) { fprintf(stderr, "ycode apply-update: no plan\n"); goto out; }
    int64_t pid = pid_s ? atoll(pid_s) : 0;
    double until = yc_now() + WAIT_CORE_SECONDS;
    while (pid > 0 && yc_pid_alive(pid) && yc_now() < until) usleep(100 * 1000);
    usleep(500 * 1000);   /* the windows go with the core (EV_BYE): a moment for them */
    char *old = yc_printf("%s.ycode-old", app);
    yc_selfupdate_rmtree(old);
    if (rename(app, old) != 0) { fprintf(stderr, "ycode apply-update: %s: %s\n", app, strerror(errno)); free(old); goto out; }
    bool in = rename(nw, app) == 0;
    if (!in && errno == EXDEV) {   /* another volume: copied (ditto keeps the signature), then the download goes */
        char *cp[] = { "/usr/bin/ditto", nw, app, NULL };
        in = yc_run(NULL, cp, NULL, NULL, 0) == 0;
        if (!in) yc_selfupdate_rmtree(app);
    }
    if (!in) {
        fprintf(stderr, "ycode apply-update: the new app could not be put in place: %s\n", strerror(errno));
        rename(old, app);   /* the old one back */
        free(old);
        goto out;
    }
    yc_selfupdate_rmtree(old);
    free(old);
    rc = 0;
    fprintf(stderr, "ycode apply-update: done\n");
out:
    if (app && rl && !strcmp(rl, "1")) {   /* started again, the new one or (it failed) the old */
        char *open[] = { "/usr/bin/open", app, NULL };
        yc_run(NULL, open, NULL, NULL, 0);
    }
    char *upd = yc_printf("%s/update", dir);
    if (rc == 0) {   /* the download's folder goes; the helper (the app this runs from) can go while it runs */
        char *v = nw ? strrchr(nw, '/') : NULL;
        if (v) { char *vd = yc_strndup(nw, (size_t)(v - nw)); yc_selfupdate_rmtree(vd); free(vd); }
        char *helper = yc_printf("%s/ycode-apply.app", upd);   /* (the app this runs from: it can go while it runs) */
        yc_selfupdate_rmtree(helper);
        free(helper);
        remove_old_helper(upd);
    }
    free(upd); free(nw); free(app); free(pid_s); free(rl); free(plan); free(path); free(dir);
    return rc;
}

#else   /* Linux: nothing to put in place (packages are the system's) */

char *yc_selfupdate_unpack(const char *zip, const char *dir, char **why) { (void)zip; (void)dir; *why = yc_strdup("not on this system"); return NULL; }
bool yc_selfupdate_launch(const char *data_dir, const char *package, bool relaunch, char **why) {
    (void)data_dir; (void)package; (void)relaunch;
    *why = yc_strdup("not on this system");
    return false;
}
int yc_selfupdate_apply(void) { return 1; }

#endif
