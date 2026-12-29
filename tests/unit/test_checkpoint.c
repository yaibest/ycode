/* The working tree's changes and a turn's (gitops.c yc_git_changes, yc_git_changes_between): each file's texts, read in
 * two gits for all of them (show_many), as one git a file gave them: unstaged, staged, both, untracked, deleted, binary.
 * A checkpoint's long-lived index (gitops.c yc_git_checkpoint, K2): one file changed again turn after turn, while it
 * differs from HEAD, keeps the index (no rebuild, which hashes every file again), and the tree is the one a fresh
 * index makes. The user's own index is not touched. The first one sees what git itself sees (same_second). */
#include "unit.h"
#include "base/util.h"
#include "os/fs.h"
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
    return yb_run(dir, argv, NULL, NULL, 0) == 0;
}

static char *line(const char *dir, const char *cmd) {
    char *argv[] = { "/bin/sh", "-c", (char *)cmd, NULL };
    char *out = NULL;
    if (yb_run(dir, argv, NULL, &out, 4096) != 0) { free(out); return NULL; }
    if (out) out[strcspn(out, "\n")] = 0;
    return out;
}

typedef struct { char line[64][512]; int n; } seen_files;

static void seen(void *u, const char *path, char status, const char *old_text, const char *new_text, const char *index_text) {
    seen_files *s = u;
    if (s->n < 64) snprintf(s->line[s->n++], sizeof s->line[0], "%s %c [%s] [%s] [%s]", path, status, old_text, new_text, index_text ? index_text : "-");
}

static bool has(const seen_files *s, const char *want) {
    for (int i = 0; i < s->n; i++) if (!strcmp(s->line[i], want)) return true;
    fprintf(stderr, "  wanted: %s\n", want);
    for (int i = 0; i < s->n; i++) fprintf(stderr, "  seen:   %s\n", s->line[i]);
    return false;
}

/* yc_git_bytes (RK_DIFFIMAGE's): a picture with NULs in it whole, at a commit and in the working tree; too large; not there */
static void pictures(const char *dir) {
    char *repo = yb_printf("%s/pic", dir), *cmd = yb_printf("mkdir pic && cd pic && git init -q && cp '%s/tests/unit/data/images/t.png' a.png && cp a.png gone.png && git add . && "
                                                             "git -c user.email=t@t -c user.name=t commit -qm init && printf 'no picture' > a.png && rm gone.png", YCODE_SOURCE_DIR);
    CHECK(sh(dir, cmd));
    free(cmd);
    size_t n = 0, m = 0;
    int why = -1;
    uint8_t *b = yc_git_bytes(repo, "HEAD", "a.png", 1u << 20, &n, &why);
    CHECK(b && why == YC_BYTES_OK && n > 8 && !memcmp(b, "\x89PNG", 4));
    free(b);
    b = yc_git_bytes(repo, NULL, "a.png", 1u << 20, &m, &why);
    CHECK(b && why == YC_BYTES_OK && m == 10);
    free(b);
    CHECK(!yc_git_bytes(repo, "HEAD", "a.png", 16, &n, &why) && why == YC_BYTES_LARGE && !n);
    CHECK(!yc_git_bytes(repo, NULL, "a.png", 4, &n, &why) && why == YC_BYTES_LARGE);
    CHECK(!yc_git_bytes(repo, "HEAD", "none.png", 16, &n, &why) && why == YC_BYTES_NONE);
    CHECK(!yc_git_bytes(repo, NULL, "gone.png", 16, &n, &why) && why == YC_BYTES_NONE);
    char *was, *now, *index;   /* one file's texts: a NUL at its ninth byte is seen in the commit's too */
    yc_git_file(repo, NULL, NULL, "gone.png", &was, &now, &index);
    CHECK(was && !strcmp(was, "(binary file)") && !now && !index);
    free(was); free(now); free(index);
    free(repo);
}

static void changes(const char *dir) {
    char *repo = yb_printf("%s/ch", dir);
    CHECK(sh(dir, "mkdir ch && cd ch && git init -q && printf 'a1\\n' > mod.txt && printf 's1\\n' > staged.txt && printf 'b1\\n' > both.txt && "
                  "printf 'd1\\n' > gone.txt && printf 'x\\000y' > bin.dat && git add . && git -c user.email=t@t -c user.name=t commit -qm init && "
                  "printf 'a2\\n' > mod.txt && printf 's2\\n' > staged.txt && git add staged.txt && printf 'b2\\n' > both.txt && git add both.txt && "
                  "printf 'b3\\n' > both.txt && rm gone.txt && printf 'n1\\n' > new.txt && printf 'x\\000z' > bin.dat"));
    seen_files s = { .n = 0 };
    char *e = yc_git_changes(repo, seen, &s);
    CHECK(e == NULL);
    free(e);
    CHECK(s.n == 6);
    CHECK(has(&s, "mod.txt M [a1\n] [a2\n] [-]"));          /* unstaged: the staging area is HEAD's */
    CHECK(has(&s, "staged.txt M [s1\n] [s2\n] [s2\n]"));   /* staged */
    CHECK(has(&s, "both.txt M [b1\n] [b3\n] [b2\n]"));     /* staged, then changed again */
    CHECK(has(&s, "gone.txt D [d1\n] [] [-]"));
    CHECK(has(&s, "new.txt ? [] [n1\n] [-]"));              /* untracked: nothing in HEAD or staged */
    CHECK(has(&s, "bin.dat M [(binary file)] [(binary file)] [-]"));
    /* a turn's, between two commits */
    CHECK(sh(repo, "git add -A && git -c user.email=t@t -c user.name=t commit -qm two"));
    seen_files t = { .n = 0 };
    e = yc_git_changes_between(repo, "HEAD~1", "HEAD", seen, &t);
    CHECK(e == NULL);
    free(e);
    CHECK(t.n == 6 && has(&t, "both.txt M [b1\n] [b3\n] [-]") && has(&t, "new.txt A [] [n1\n] [-]") && has(&t, "gone.txt D [d1\n] [] [-]"));
    free(repo);
}

/* a file changed in the second it was committed in, its size the same. git reads it again because it is as new as the index;
 * the first checkpoint's index is a copy of that one, and as new as it. (The times set by hand: in the past, so that no
 * second has to be met) */
static void same_second(const char *dir) {
    char *repo = yb_printf("%s/sec", dir), *idx = yb_printf("%s/sec.index", dir);
    CHECK(sh(dir, "mkdir sec && cd sec && git init -q && git config core.trustctime false && echo one > a.txt && echo b > b.txt && touch -t 202001010000 a.txt && git add . && "
                  "git -c user.email=t@t -c user.name=t commit -qm init && echo two > a.txt && touch -t 202001010000 a.txt .git/index"));
    char *git_sees = line(repo, "git diff --name-only");
    CHECK(git_sees && !strcmp(git_sees, "a.txt"));
    CHECK(sh(repo, "touch -t 202001010000 .git/index"));   /* (git may have written it) */
    unsigned long before = yc_git_checkpoint_rebuilds();
    char *err = yc_git_checkpoint(repo, "refs/ycode-test/sec/1", idx, true);
    CHECK(err == NULL && yc_git_checkpoint_rebuilds() == before);
    char *text = line(repo, "git show refs/ycode-test/sec/1:a.txt");
    CHECK(text && !strcmp(text, "two"));
    if (text && strcmp(text, "two")) fprintf(stderr, "  the first checkpoint has a.txt as [%s]\n", text);
    free(err); free(text); free(git_sees); free(repo); free(idx);
}

void test_checkpoint(void) {
#ifndef _WIN32
    if (!yb_env_ready()) { yb_env_prepare(); yb_env_init(); }   /* git found through PATH, as the core's (the process' own from a terminal) */
    char tmpl[] = "/tmp/ycode-unit-cp.XXXXXX";
    char *dir = mkdtemp(tmpl);
    CHECK(dir != NULL);
    if (!dir) return;
    char *idx = yb_printf("%s/cp.index", dir), *repo = yb_printf("%s/repo", dir);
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
    CHECK(yb_fs_exists(idx));
    /* the last checkpoint's tree: what a fresh index of the working tree makes */
    char *tree = line(repo, "git rev-parse 'refs/ycode-test/cp/3^{tree}'");
    char *fresh = line(repo, "cp .git/index ../fresh.index && GIT_INDEX_FILE=../fresh.index git add -A -- . && GIT_INDEX_FILE=../fresh.index git write-tree");
    CHECK(tree && fresh && !strcmp(tree, fresh));
    char *after_index = line(repo, "git ls-files -s | git hash-object --stdin");
    CHECK(head_index && after_index && !strcmp(head_index, after_index));   /* the user's staging untouched */
    free(tree); free(fresh); free(head_index); free(after_index);
    /* plan 25: a worktree made inside the folder is not one of its changes (a repository that is no worktree is, as git has it) */
    CHECK(sh(repo, "git worktree add -q .worktrees/in -b in && git worktree add -q -f '.claude/w [1]' -b in2 && git init -q other && "
                   "git -C other -c user.email=t@t -c user.name=t commit -q --allow-empty -m x"));
    char *err = yc_git_checkpoint(repo, "refs/ycode-test/cp/4", idx, true);
    CHECK(err == NULL);
    free(err);
    char *names = line(repo, "git diff --name-only refs/ycode-test/cp/3 refs/ycode-test/cp/4 | tr '\\n' ' '");
    CHECK(names && !strcmp(names, "other "));
    if (names && strcmp(names, "other ")) fprintf(stderr, "  nested: [%s]\n", names);
    free(names);
    same_second(dir);
    changes(dir);
    pictures(dir);
    char *rm = yb_printf("rm -rf '%s'", dir);
    sh("/", rm);
    free(rm);
    free(idx);
    free(repo);
#endif
}
