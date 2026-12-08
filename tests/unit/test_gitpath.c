/* git's printed paths (text/gitpath.c): quoted ones unquoted (escapes, octal bytes), malformed ones refused; a
 * check-ignore answer read back against the paths asked, in their order, a line cut short not taken. */
#include "unit.h"
#include "text/gitpath.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

void test_gitpath(void) {
    char b[32];
    CHECK(yc_git_unquote("src/a.c", 7, b, sizeof b) == 7 && !strcmp(b, "src/a.c"));
    const char *q = "\"a\\tb\\\\c\\\"\"";
    CHECK(yc_git_unquote(q, strlen(q), b, sizeof b) == 6 && !strcmp(b, "a\tb\\c\""));
    CHECK(yc_git_unquote("\"\\303\\251\"", 10, b, sizeof b) == 2 && !strcmp(b, "\xc3\xa9"));
    CHECK(yc_git_unquote("\"open", 5, b, sizeof b) < 0 && yc_git_unquote("\"a\\\"", 4, b, sizeof b) < 0);
    CHECK(yc_git_unquote("\"\\000\"", 6, b, sizeof b) < 0 && yc_git_unquote("\"\\9\"", 4, b, sizeof b) < 0);
    CHECK(yc_git_unquote("abcdef", 6, b, 4) < 0);   /* does not fit */
    const char *paths[] = { "build", "src", "tmp/x y", "a\tb", ".DS_Store" };
    bool ign[5] = { 0 };
    const char *out = "build\ntmp/x y\n\"a\\tb\"\n.DS_Sto";   /* the last line cut short */
    CHECK(yc_git_ignored_parse(out, strlen(out), paths, 5, ign) == 3);
    CHECK(ign[0] && !ign[1] && ign[2] && ign[3] && !ign[4]);
    bool none[5] = { 0 };
    CHECK(yc_git_ignored_parse("", 0, paths, 5, none) == 0 && yc_git_ignored_parse("zzz\n", 4, paths, 5, none) == 0);

    /* ls-files --ignored --directory's answer for a folder's entries: listed ones (a file, a folder with '/'), not a path deeper
     * in an entry; the folder (or one above it) listed: all of it; a last path without its NUL not read */
    const char *entries[] = { "build", "a.o", "src", "node_modules", NULL, "keep.c" };
    bool ig[6] = { 0 }, whole = true;
    static const char ls[] = "build/\0a.o\0src/x.o\0node_modules/\0other/z\0keep.";   /* (sizeof - 1: ends cut) */
    CHECK(yc_git_ignored_list(ls, sizeof ls - 1, "", entries, 6, ig, &whole) == 3 && !whole);
    CHECK(ig[0] && ig[1] && !ig[2] && ig[3] && !ig[4] && !ig[5]);
    bool ig2[6] = { 0 };
    static const char sub[] = "src/x.o\0src/gen/\0srcx/y\0";
    const char *in_src[] = { "x.o", "gen", "y" };
    CHECK(yc_git_ignored_list(sub, sizeof sub - 1, "src", in_src, 3, ig2, &whole) == 2 && !whole && ig2[0] && ig2[1] && !ig2[2]);
    bool ig3[3] = { 0 };
    static const char up[] = "out/\0";
    CHECK(yc_git_ignored_list(up, sizeof up - 1, "out/deep", in_src, 3, ig3, &whole) == 0 && whole);   /* a folder above it */
    CHECK(yc_git_ignored_list(up, sizeof up - 1, "outer", in_src, 3, ig3, &whole) == 0 && !whole);   /* (only a name's start) */

    /* where worktrees go (base/util.c): <project>/.worktrees by default, <root>/<repo>-<hash> when a root is set */
    char *saved = getenv("YCODE_WORKTREES_DIR") ? yc_strdup(getenv("YCODE_WORKTREES_DIR")) : NULL;
#ifdef _WIN32
    _putenv_s("YCODE_WORKTREES_DIR", "");
#else
    unsetenv("YCODE_WORKTREES_DIR");
#endif
    yc_worktrees_dir_set(NULL);
    char *wd = yc_worktrees_dir(), *par = yc_worktree_parent("/w/proj");
    CHECK(!wd && !strcmp(par, "/w/proj/.worktrees"));
    free(wd); free(par);
    CHECK(yc_worktree_ours("/w/proj/.worktrees/t12") && !yc_worktree_ours("/w/proj/t12") && !yc_worktree_ours("/w/proj/.worktrees"));
    CHECK(!yc_worktree_ours("/w/proj/.worktrees/") && !yc_worktree_ours("/w/.worktrees/../t1") && !yc_worktree_ours("/w/x.worktrees/t1"));
    yc_worktrees_dir_set("/r");
    par = yc_worktree_parent("/w/proj");
    CHECK(!strncmp(par, "/r/proj-", 8) && strlen(par) == 14);
    free(par);
    CHECK(yc_worktree_ours("/r/proj-abcdef/t1") && !yc_worktree_ours("/rr/x"));
    yc_worktrees_dir_set(NULL);
#ifdef _WIN32
    if (saved) { _putenv_s("YCODE_WORKTREES_DIR", saved); free(saved); }
#else
    if (saved) { setenv("YCODE_WORKTREES_DIR", saved, 1); free(saved); }
#endif
}
