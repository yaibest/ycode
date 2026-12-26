/* Plan 25: the worktrees attached to a conversation: EV_TREES' lines (proto/trees.h), git's list of worktrees and what a
 * command says about them (core/git/wtparse.h), and their part of the database (schema 40, core/storewt.c). */
#include "unit.h"
#include "core/git/wtparse.h"
#include "core/store.h"
#include "proto/trees.h"
#include "proto/msg.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static yc_tree_text tx(const char *s) { return (yc_tree_text){ s, strlen(s) }; }
static bool is(yc_tree_text t, const char *s) { return t.n == strlen(s) && !memcmp(t.s, s, t.n); }

static void lines(void) {
    yb_buf b = { 0 };
    yc_trees_put(&b, &(yc_tree_info){ .id = 7, .root = 3, .state = YC_WT_READY, .how = YC_TREE_FOUND, .at = true, .branch = tx("ycode/a"), .base = tx("master"), .path = tx("/p/.worktrees/a") });
    yc_trees_put(&b, &(yc_tree_info){ .id = 8, .root = 4, .state = YC_WT_DELETED, .how = YC_TREE_TOOL, .managed = true, .merging = true, .branch = tx(""), .base = tx(""), .path = tx("/p/b\tc\nd") });
    yc_tree_info t[4];
    CHECK(yc_trees_read(b.p, b.len, t, 4) == 2);
    CHECK(t[0].id == 7 && t[0].root == 3 && t[0].state == YC_WT_READY && t[0].how == YC_TREE_FOUND && t[0].at && !t[0].managed && !t[0].merging);
    CHECK(is(t[0].branch, "ycode/a") && is(t[0].base, "master") && is(t[0].path, "/p/.worktrees/a"));
    CHECK(t[1].managed && t[1].merging && !t[1].at && is(t[1].branch, "") && is(t[1].path, "/p/b c d"));
    CHECK(yc_trees_read(b.p, b.len, t, 1) == 1);
    CHECK(yc_trees_read(NULL, 0, t, 4) == 0);
    static const char bad[] = "x\n1\t2\n9\t1\t2\t0\t2\t0\t0\tb\t\t/q\n0\t1\t2\t0\t2\t0\t0\tb\t\t/q\n5\t1\t2\t0\t2\t0\t0\tb\tm\t";
    CHECK(yc_trees_read(bad, sizeof bad - 1, t, 4) == 1 && t[0].id == 9);   /* the others: not whole, no id, no path */
    yb_buf_free(&b);
}

static void list(void) {
    char out[] = "worktree /p\nHEAD 1111\nbranch refs/heads/main\n\nworktree /p/.worktrees/a b\nHEAD 2222\nbranch refs/heads/x/y\nlocked why\n\n"
                 "worktree /tmp/d\nHEAD 3333\ndetached\n\nworktree /gone\nHEAD 4444\nbranch refs/heads/g\nprunable gitdir file points to non-existent location\n";
    yc_wt_listed e[8];
    CHECK(yc_wt_parse_list(out, sizeof out - 1, e, 8) == 4);
    CHECK(!strcmp(e[0].path, "/p") && !strcmp(e[0].branch, "main") && !strcmp(e[0].head, "1111") && !e[0].locked);
    CHECK(!strcmp(e[1].path, "/p/.worktrees/a b") && !strcmp(e[1].branch, "x/y") && e[1].locked);
    CHECK(!e[2].branch && !e[2].bare && !e[2].prunable);
    CHECK(e[3].prunable && !strcmp(e[3].branch, "g"));
    char one[] = "worktree /bare\nbare";
    CHECK(yc_wt_parse_list(one, sizeof one - 1, e, 8) == 1 && e[0].bare && !e[0].branch);
    char none[] = "";
    CHECK(yc_wt_parse_list(none, 0, e, 8) == 0);
}

static bool adds(const char *cmd, const char *name) { return yc_wt_cmd_adds(cmd, strlen(cmd), name); }

static void commands(void) {
    CHECK(adds("git worktree add ../markdown -b md", "markdown"));
    CHECK(adds("cd /p && git  worktree   add -b ycode/x .worktrees/x master", "x"));
    CHECK(adds("{\"command\":[\"git\",\"worktree\",\"add\",\".worktrees/x\"]}", "x"));
    CHECK(!adds("git worktree add ../markdown", "mark"));       /* a part of a name is not it */
    CHECK(!adds("git worktree list | grep markdown", "markdown"));
    CHECK(!adds("git worktree address markdown", "markdown"));
    CHECK(!adds("ls markdown", "markdown"));
    CHECK(!adds("", "x"));
    CHECK(yc_wt_cmd_about("git worktree prune", 18) && !yc_wt_cmd_about("git work", 8));
    CHECK(yc_wt_within("/tmp/a", "/tmp") && yc_wt_within("/tmp", "/tmp") && !yc_wt_within("/tmpx", "/tmp") && yc_wt_within("/a/b", "/a/") && !yc_wt_within(NULL, "/a"));
}

/* the files somebody is to begin with, as they are seen from the worktree they are in */
static bool from_there(const char *text, const char *want) {
    char *s = yc_wt_seen_from(text, "/p/.worktrees/t1", ".worktrees/t1");
    const bool ok = want ? s && !strcmp(s, want) : !s;
    if (!ok) fprintf(stderr, "seen from there: %s: %s\n", text, s ? s : "(none)");
    free(s);
    return ok;
}
static void seen_from(void) {
    CHECK(from_there("/p/.worktrees/t1/src/a.c", "src/a.c") && from_there(".worktrees/t1/src/a.c:12", "src/a.c:12"));
    CHECK(from_there("/p/.worktrees/t1", "./") && from_there("/p/.worktrees/t1/", "./") && from_there("in /p/.worktrees/t1.", "in ./."));
    CHECK(from_there("src/a.c, .worktrees/t1/b.c and `/p/.worktrees/t1/c d`", "src/a.c, b.c and `c d`"));
    CHECK(from_there("\xe7\x9c\x8b/p/.worktrees/t1/a.c\xe9\x87\x8c", "\xe7\x9c\x8b" "a.c\xe9\x87\x8c"));
    CHECK(from_there("/p/.worktrees/t12/a.c", NULL) && from_there("/q/p/.worktrees/t1/a.c", NULL) && from_there("/p/.worktrees/t1x", NULL) && from_there("src/a.c", NULL) && from_there("", NULL));
    char *s = yc_wt_seen_from(".worktrees/t1/a.c", "/w/t1", NULL);   /* (one that is not in the project's folder is only named whole) */
    CHECK(!s && !yc_wt_seen_from(NULL, "/w/t1", NULL) && !yc_wt_seen_from("a", "", ""));
}

static int seen, how_seen;
static int64_t last_thread;
static void on_tree(void *u, int64_t thread, int how, const yc_wt_row *w) { (void)u; seen++; last_thread = thread; how_seen = how; CHECK(w->path && w->project == 1); }

static void rows(void) {
    char dir[1024], path[1100];
    if (!unit_tmpdir(dir, sizeof dir, "ycode-unit-trees")) { CHECK(false); return; }
    snprintf(path, sizeof path, "%s/state.db", dir);
    remove(path);
    CHECK(yc_store_open(path));
    int64_t p = yc_store_add_project("p", "/p"), t = yc_store_add_thread(p, "a", "mock"), t2 = yc_store_add_thread(p, "b", "mock");
    CHECK(p == 1);
    int64_t w = yc_store_wt_add_found(p, "/p/x", "x", "main", "abc");
    yc_wt_row r;
    CHECK(w && yc_store_wt_get(w, &r) && !r.managed && r.state == YC_WT_READY && !strcmp(r.base_oid, "abc"));
    yc_wt_row_free(&r);
    yc_store_tree_link(t, w, YC_TREE_FOUND);
    yc_store_tree_link(t, w, YC_TREE_TOOL);   /* there already: as it was */
    yc_store_load_trees(0, on_tree, NULL);
    CHECK(seen == 1 && last_thread == t && how_seen == YC_TREE_FOUND);
    char *k = yc_store_wt_known();
    char want[64];
    snprintf(want, sizeof want, "%lld\t0\t%lld\t%d\t/p/x\n", (long long)w, (long long)t, YC_WT_READY);
    CHECK(k && !strcmp(k, want));
    free(k);
    yc_store_wt_set_managed(w, true);
    CHECK(yc_store_wt_get(w, &r) && r.managed);
    yc_wt_row_free(&r);
    yc_store_wt_set(w, YC_WT_DELETED, 0, NULL, NULL);
    k = yc_store_wt_known();
    CHECK(k && !*k);
    free(k);
    CHECK(yc_store_wt_add_found(p, "/p/x", "y", NULL, NULL) == w);   /* made again by hand: the same row, not ycode's */
    CHECK(yc_store_wt_get(w, &r) && !r.managed && r.state == YC_WT_READY && !strcmp(r.branch, "y") && !r.base_oid);
    yc_wt_row_free(&r);
    yc_store_tree_link(t2, w, YC_TREE_ENTERED);
    yc_store_tree_unlink(t, w);
    seen = 0;
    yc_store_load_trees(p, on_tree, NULL);
    CHECK(seen == 1 && last_thread == t2);
    yc_store_delete_thread(t2);
    while (yc_store_purge_step()) {}
    seen = 0;
    yc_store_load_trees(0, on_tree, NULL);
    CHECK(seen == 0);
    yc_store_close();
}

void test_trees(void) {
    lines();
    list();
    commands();
    seen_from();
    rows();
}
