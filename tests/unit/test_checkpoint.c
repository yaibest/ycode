/* A checkpoint's long-lived index (gitops.c yc_git_checkpoint, K2): one file changed again turn after turn, while it
 * differs from HEAD, keeps the index (no rebuild, which hashes every file again), and the tree is the one a fresh
 * index makes. The user's own index is not touched. */
#include "unit.h"
#include "base/util.h"
#include "core/git/gitops.h"
#include "os/proc.h"
#include "os/env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

static bool sh(const char *dir, const char *cmd) {
    char *argv[] = { "/bin/sh", "-c", (char *)cmd, NULL };
    return yc_run(dir, argv, NULL, NULL, 0) == 0;
}

static char *line(const char *dir, const char *cmd) {
    char *argv[] = { "/bin/sh", "-c", (char *)cmd, NULL };
    char *out = NULL;
    if (yc_run(dir, argv, NULL, &out, 4096) != 0) { free(out); return NULL; }
    if (out) out[strcspn(out, "\n")] = 0;
    return out;
}

void test_checkpoint(void) {
#ifndef _WIN32
    if (!yc_env_ready()) { yc_env_prepare(); yc_env_init(); }   /* git found through PATH, as the core's (the process' own from a terminal) */
    char tmpl[] = "/tmp/ycode-unit-cp.XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir) return;
    char *idx = yc_printf("%s/cp.index", dir), *repo = yc_printf("%s/repo", dir);
    CHECK(sh(dir, "mkdir repo && cd repo && git init -q && mkdir src && echo one > a.txt && echo two > src/b.txt && git add . && "
                  "git -c user.email=t@t -c user.name=t commit -qm init"));
    char *head_index = line(repo, "git ls-files -s | git hash-object --stdin");   /* the user's index, as it is */
    unsigned long before = yc_git_checkpoint_rebuilds();
    /* three turns, each changing a.txt again (it differs from HEAD from the first on): -m refused from the second */
    for (int turn = 1; turn <= 3; turn++) {
        char cmd[64];
        snprintf(cmd, sizeof cmd, "echo turn %d > a.txt && echo new%d > src/n%d.txt", turn, turn, turn);
        CHECK(sh(repo, cmd));
        char ref[64];
        snprintf(ref, sizeof ref, "refs/ycode-test/cp/%d", turn);
        char *err = yc_git_checkpoint(repo, ref, idx, true);
        CHECK(err == NULL);
        if (err) fprintf(stderr, "  checkpoint: %s\n", err);
        free(err);
    }
    CHECK(yc_git_checkpoint_rebuilds() == before);   /* the kept index went on: none made again */
    CHECK(yc_file_exists(idx));
    /* the last checkpoint's tree: what a fresh index of the working tree makes */
    char *tree = line(repo, "git rev-parse 'refs/ycode-test/cp/3^{tree}'");
    char *fresh = line(repo, "cp .git/index ../fresh.index && GIT_INDEX_FILE=../fresh.index git add -A -- . && GIT_INDEX_FILE=../fresh.index git write-tree");
    CHECK(tree && fresh && !strcmp(tree, fresh));
    char *after_index = line(repo, "git ls-files -s | git hash-object --stdin");
    CHECK(head_index && after_index && !strcmp(head_index, after_index));   /* the user's staging untouched */
    free(tree); free(fresh); free(head_index); free(after_index);
    char *rm = yc_printf("rm -rf '%s'", dir);
    sh("/", rm);
    free(rm);
    free(idx);
    free(repo);
#endif
}
