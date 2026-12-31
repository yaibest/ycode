/* Going back in a folder others work in too (core/git/turnback.h, docs/design/group/turn-folders.md TF5), with a real git: only
 * what the turns changed is put back, and only when nobody changed it since; made files go, with the folders they were alone
 * in; odd names; after a commit; taken back again (the same with one pair). And git's raw list folded (pure). */
#include "unit.h"
#include "base/util.h"
#include "core/git/gitops.h"
#include "core/git/turnback.h"
#include "core/parts.h"
#include "os/env.h"
#include "os/fs.h"
#include "os/proc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>

#define PREFIX "refs/ycode-test/turns/7"
static char *repo, *idx, *tmp;

static bool sh(const char *cmd) {
    char *argv[] = { "/bin/sh", "-c", (char *)cmd, NULL };
    return yb_run(repo, argv, NULL, NULL, 0) == 0;
}

static bool shot(int turn, int64_t id, const char *side) {
    char *ref = yc_turn_ref(PREFIX, turn, id, side), *err = yc_git_checkpoint(repo, ref, idx, true);
    if (err) fprintf(stderr, "  shot: %s\n", err);
    bool ok = !err;
    free(err); free(ref);
    return ok;
}

static bool turn(int n, const char *cmd) { return shot(n, n, "a") && sh(cmd) && shot(n, n, "b"); }

static bool is(const char *path, const char *want) {   /* want NULL: not there */
    char *full = yb_printf("%s/%s", repo, path), *s = yb_fs_read(full, 1 << 20, NULL);
    bool ok = want ? s && !strcmp(s, want) : !yb_fs_exists(full);
    if (!ok) fprintf(stderr, "  %s is [%s], wanted [%s]\n", path, s ? s : "(none)", want ? want : "(none)");
    free(s); free(full);
    return ok;
}

static char *make(const yc_turn_pair *p, int n, yc_back_plan *plan) {
    memset(plan, 0, sizeof *plan);
    char now[YC_GIT_OID] = "";
    char *err = yc_git_tree_now(repo, idx, true, now, sizeof now);
    if (!err) err = yc_back_plan_make(repo, PREFIX, p, n, now, tmp, plan);
    if (err) fprintf(stderr, "  plan: %s\n", err);
    return err;
}

static bool left(const yc_back_plan *p, const char *path) {
    for (int i = 0; i < p->nleft; i++) if (!strcmp(p->left[i].path, path)) return true;
    return false;
}

static bool mine_is(const yc_turn_pair *p, int n, const char *want) {   /* the lines, in the paths' order */
    char now[YC_GIT_OID] = "";
    yb_buf b = { 0 };
    char *err = yc_git_tree_now(repo, idx, true, now, sizeof now);
    if (!err) err = yc_turns_mine(repo, PREFIX, p, n, now, tmp, &b);
    bool ok = !err && !strcmp(b.p ? b.p : "", want);
    if (!ok) fprintf(stderr, "  mine: %s [%s], wanted [%s]\n", err ? err : "", b.p ? b.p : "", want);
    free(err);
    yb_buf_free(&b);
    return ok;
}

/* step 3d: whose the uncommitted changes are */
static void mine(void) {
    const yc_turn_pair p[] = { { 1, 1 }, { 2, 2 }, { 3, 3 } };
    CHECK(sh("git init -q && git config user.email t@t && git config user.name t && for f in own before between after two gone done same; do printf 0 > $f; done && printf 0 > '[id].ts' && git add -A && git commit -qm c0"));
    CHECK(sh("printf p > before && printf p > person"));                                        /* the person's, before any turn */
    CHECK(turn(1, "printf 1 > own; printf 1 > before; printf 1 > between; printf 1 > after; printf 1 > two; rm gone; printf 1 > new; printf 1 > done; printf 1 > same; printf 1 > '[id].ts'"));
    CHECK(sh("printf p > between && printf p > person2"));
    CHECK(turn(2, "printf 2 > between; printf 2 > two; printf 0 > same"));
    CHECK(sh("printf p > after"));
    CHECK(mine_is(p, 2, "o\t[id].ts\nm\tafter\nm\tbefore\nm\tbetween\no\tdone\no\tgone\no\tnew\no\town\no\ttwo\n"));
    CHECK(mine_is(p + 1, 1, "m\tbetween\nm\ttwo\n"));                                          /* the first turn not looked at: what it left is not known to be its */
    char *sum = NULL, *err = yc_git_commit(repo, "theirs", "own\ndone\ngone\nnew\n[id].ts\n", false, &sum);
    CHECK(!err && sum && strstr(sum, "theirs"));                                               /* those alone, the rest stays */
    free(err); free(sum);
    char *out = NULL, *st[] = { "git", "status", "--porcelain", NULL };
    CHECK(yb_run(repo, st, NULL, &out, 4096) == 0 && out && !strcmp(out, " M after\n M before\n M between\n M two\n?? person\n?? person2\n"));
    free(out);
    CHECK(mine_is(p, 2, "m\tafter\nm\tbefore\nm\tbetween\no\ttwo\n"));
    CHECK(sh("git commit -qam rest && printf p > own"));                                       /* committed: a change after it is the person's */
    CHECK(mine_is(p, 2, ""));
    CHECK(turn(3, "printf 3 > two; printf 3 > own"));
    CHECK(mine_is(p, 3, "m\town\no\ttwo\n"));                                                 /* (own: the person's change first) */
}

static void mine_unborn(void) {   /* no commit yet */
    const yc_turn_pair p[] = { { 1, 1 } };
    CHECK(sh("git init -q && git config user.email t@t && git config user.name t && printf p > person"));
    CHECK(turn(1, "printf 1 > made; printf 1 >> person"));
    CHECK(mine_is(p, 1, "o\tmade\nm\tperson\n"));
}

static void back(void) {
    CHECK(sh("git init -q && git config user.email t@t && git config user.name t && printf 1 > one && printf 1 > two && printf 1 > mine && printf 1 > again &&"
             " printf 1 > gone && printf 1 > undone && printf 1 > swap && printf '#!/bin/sh\\n' > run && printf x > .gitignore && git add -A && git commit -qm c0"));
    CHECK(sh("printf 'mine too' > mine && printf new > untracked"));   /* the person's own, before any of it */
    CHECK(turn(1, "printf 2 > one && printf 2 > two && printf 2 > again && printf 2 > undone && mkdir -p new/deep && printf n > new/deep/file && rm gone && chmod +x run"));
    CHECK(sh("printf 1 > undone && printf 'the person' > two"));          /* the person puts one back as it was, changes another */
    CHECK(turn(2, "printf 3 > one && printf 3 > two && rm swap && mkdir swap && printf in > swap/in && printf s > 'a b' && printf q > \"$(printf 'new\\nline')\" && printf 8 > \"$(printf 'l\\303\\274')\""));
    CHECK(turn(4, "printf 4 > one && git add -A && git commit -qm agent"));   /* (turn 3 changed nothing here: no pair) */
    CHECK(sh("printf 'the person again' > again && printf later > later"));
    const yc_turn_pair p[] = { { 1, 1 }, { 2, 2 }, { 3, 3 }, { 4, 4 } };
    yc_back_plan plan;
    char *err = make(p, 4, &plan);
    CHECK(!err);
    free(err);
    CHECK(plan.pairs == 3);
    CHECK(plan.commits == 1);
    CHECK(plan.nleft == 2 && left(&plan, "two") && left(&plan, "again"));
    CHECK(plan.nback == 9);   /* one, new/deep/file, gone, run, swap, swap/in, "a b", "new\nline", "l\xc3\xbc" */
    CHECK(shot(0, 9, "a"));
    int done = 0;
    err = yc_back_apply(repo, PREFIX, p, &plan, &done);
    CHECK(!err);
    if (err) fprintf(stderr, "  %s\n", err);
    free(err);
    CHECK(done == 9);
    yc_back_plan_free(&plan);
    CHECK(shot(0, 9, "b"));
    CHECK(is("one", "1") && is("gone", "1") && is("swap", "1"));
    CHECK(is("two", "3") && is("again", "the person again") && is("undone", "1"));   /* left as they are */
    CHECK(is("mine", "mine too") && is("untracked", "new") && is("later", "later"));
    CHECK(is("new", NULL) && is("a b", NULL) && is("new\nline", NULL) && is("l\xc3\xbc", NULL));
    CHECK(sh("test ! -x run && test \"$(git log --format=%s -1)\" = agent"));   /* the commit stays */
    /* the same again: nothing to do */
    err = make(p, 4, &plan);
    CHECK(!err && plan.nback == 0);
    free(err);
    yc_back_plan_free(&plan);
    /* and undone: one file changed since the going back stays as it is */
    CHECK(sh("printf 'after' > gone"));
    const yc_turn_pair undo = { 0, 9 };
    err = make(&undo, 1, &plan);
    CHECK(!err && plan.nback == 8 && plan.nleft == 1 && left(&plan, "gone"));
    free(err);
    err = yc_back_apply(repo, PREFIX, &undo, &plan, &done);
    CHECK(!err && done == 8);
    free(err);
    yc_back_plan_free(&plan);
    CHECK(is("one", "4") && is("swap/in", "in") && is("new/deep/file", "n") && is("new\nline", "q") && is("gone", "after") && sh("test -x run"));
    /* a folder of the person's where a file was: it is not taken away for it */
    CHECK(turn(5, "rm mine"));
    CHECK(sh("mkdir mine"));   /* (empty: git does not see it) */
    const yc_turn_pair five = { 5, 5 };
    err = make(&five, 1, &plan);
    CHECK(!err && plan.nback == 1);
    free(err);
    err = yc_back_apply(repo, PREFIX, &five, &plan, &done);
    CHECK(!err && done == 0 && plan.nleft == 1 && sh("test -d mine"));
    free(err);
    yc_back_plan_free(&plan);
    /* the refs go by folder */
    char *two = yc_turn_ref(PREFIX, 2, 2, NULL);
    CHECK(yc_refs_drop(repo, two, tmp) && sh("test \"$(git for-each-ref " PREFIX "/2/ | wc -l)\" -eq 0 && test \"$(git for-each-ref " PREFIX "/4/ | wc -l)\" -eq 2"));
    CHECK(yc_refs_drop(repo, PREFIX, tmp) && sh("test -z \"$(git for-each-ref " PREFIX "/)\""));
    free(two);
}

static void many(void) {   /* past YC_BACK_FILES: none */
    CHECK(turn(6, "i=0; while [ $i -le 2000 ]; do : > many-$i; i=$((i+1)); done"));
    const yc_turn_pair p = { 6, 6 };
    yc_back_plan plan;
    char *err = make(&p, 1, &plan);
    CHECK(!err && plan.many && !plan.nback);
    free(err);
    yc_back_plan_free(&plan);
    CHECK(sh("rm -f many-*"));
}

static void submodule(void) {   /* a repository inside: what is in it is its own, never touched from here */
    CHECK(sh("git init -q sub && cd sub && git config user.email t@t && git config user.name t && : > f && git add f && git commit -qm s0"));
    CHECK(turn(7, "cd sub && printf x > f && git commit -qam s1"));
    const yc_turn_pair p = { 7, 7 };
    yc_back_plan plan;
    char *err = make(&p, 1, &plan);
    CHECK(!err && plan.nback == 0 && plan.nleft == 1 && left(&plan, "sub"));
    free(err);
    yc_back_plan_free(&plan);
}
#endif

#define Z "0000000000000000000000000000000000000000"
#define A "1111111111111111111111111111111111111111"
#define B "2222222222222222222222222222222222222222"
static void parse(void) {
    static const char raw[] = A " " B "\n:100644 100644 " A " " B " M\0f\0:000000 100644 " Z " " A " A\0new\0" B " " A "\n:100644 100644 " B " " A " M\0f\0";
    yc_raw_change c[8];
    yc_back_file b[8], l[8];
    int steps = 0, nb, nl, n = yc_git_parse_raw(raw, sizeof raw - 1, c, 8, &steps);
    CHECK(n == 3 && steps == 2 && c[0].was && c[0].is && !c[1].was && c[1].is && c[2].step == 1);
    yc_back_fold(c, n, b, &nb, l, &nl);
    CHECK(nb == 1 && nl == 0 && !strcmp(b[0].path, "new") && b[0].made);   /* f is as it was again */
    for (size_t cut = 0; cut < sizeof raw - 1; cut++) CHECK(yc_git_parse_raw(raw, cut, c, 8, &steps) <= 3);
    CHECK(yc_git_parse_raw(raw, sizeof raw - 1, c, 1, &steps) == 1);
    static const char bad[] = ":100644\0x\0" A "\n:zz\0y\0:100644 100644 " A " " A " M\0\0";
    CHECK(yc_git_parse_raw(bad, sizeof bad - 1, c, 8, &steps) == 0);
}

/* a list gone through while another one is: each keeps its own place (strtok's is one for all: two commits at once) */
static void parts(void) {
    char a[] = "\none\n\ntwo\nthree\n", b[] = "x,y", *ra = a, *rb = b, *none = NULL, empty[] = "\n\n", *re = empty, *p;
    CHECK((p = yc_next_part(&ra, '\n')) && !strcmp(p, "one"));
    CHECK((p = yc_next_part(&rb, ',')) && !strcmp(p, "x"));
    CHECK((p = yc_next_part(&ra, '\n')) && !strcmp(p, "two"));
    CHECK((p = yc_next_part(&rb, ',')) && !strcmp(p, "y"));
    CHECK(!yc_next_part(&rb, ',') && !yc_next_part(&rb, ','));
    CHECK((p = yc_next_part(&ra, '\n')) && !strcmp(p, "three"));
    CHECK(!yc_next_part(&ra, '\n') && !yc_next_part(&none, ',') && !yc_next_part(&re, '\n'));
}

void test_turnback(void) {
    parse();
    parts();
#ifndef _WIN32
    if (!yb_env_ready()) { yb_env_prepare(); yb_env_init(); }   /* git found through PATH, as the core's */
    char dir[] = "/tmp/ycode-turnback-XXXXXX";
    if (!mkdtemp(dir)) { CHECK(!"mkdtemp"); return; }
    repo = yb_printf("%s/repo", dir);
    idx = yb_printf("%s/idx", dir);
    tmp = yb_printf("%s/tmp", dir);
    yb_fs_mkdirs(repo, YB_FS_PRIVATE, NULL);
    back();
    many();
    submodule();
    void (*const own[])(void) = { mine, mine_unborn };   /* each in a repository of its own */
    for (int i = 0; i < 2; i++) {
        free(repo); free(idx);
        repo = yb_printf("%s/mine%d", dir, i);
        idx = yb_printf("%s/idx%d", dir, i);
        yb_fs_mkdirs(repo, YB_FS_PRIVATE, NULL);
        own[i]();
    }
    yb_fs_rmtree(dir, 40, NULL);
    free(repo); free(idx); free(tmp);
#endif
}
