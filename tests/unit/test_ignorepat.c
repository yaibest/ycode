/* gitignore's patterns (text/ignorepat.c), as a worktree's .worktreeinclude has them: names at any depth, patterns
 * tied to the root, folders only, '!' taking back, '*' within a name, '**' across folders, classes, comments, the
 * limits on untrusted text; and a pattern of many stars on a long path stays fast. */
#include "unit.h"
#include "text/ignorepat.h"
#include "proto/wtname.h"
#include "base/util.h"
#include "core/core_internal.h"
#include <stdlib.h>
#include <string.h>

static bool m(const char *text, const char *path, bool dir) {
    yb_ignore ig;
    yb_ignore_parse(&ig, text, strlen(text));
    bool r = yb_ignore_match(&ig, path, dir);
    yb_ignore_free(&ig);
    return r;
}

void test_ignorepat(void) {
    CHECK(yb_ignore_glob("*.env", "a.env") && !yb_ignore_glob("*.env", "x/a.env"));
    CHECK(yb_ignore_glob("**/a", "a") && yb_ignore_glob("**/a", "x/y/a") && yb_ignore_glob("a/**", "a/b/c") && !yb_ignore_glob("a/**", "a"));
    CHECK(yb_ignore_glob("a/**/b", "a/b") && yb_ignore_glob("a/**/b", "a/x/y/b") && !yb_ignore_glob("a/*/b", "a/x/y/b"));
    CHECK(yb_ignore_glob("f?o", "foo") && !yb_ignore_glob("f?o", "f/o") && yb_ignore_glob("[a-c]x", "bx") && !yb_ignore_glob("[!a-c]x", "bx"));
    CHECK(!yb_ignore_glob("[abc", "a") && yb_ignore_glob("\\*", "*") && !yb_ignore_glob("\\*", "a"));

    CHECK(m(".env\n", ".env", false) && m(".env\n", "app/.env", false));          /* a name: any depth */
    CHECK(m("/.env\n", ".env", false) && !m("/.env\n", "app/.env", false));       /* tied to the root */
    CHECK(m("config/local.json\n", "config/local.json", false) && !m("config/local.json\n", "x/config/local.json", false));
    CHECK(m("build/\n", "build/out.o", false) && !m("build/\n", "build", false));  /* a folder: what is in it */
    CHECK(m(".env*\n!.env.example\n", ".env.local", false) && !m(".env*\n!.env.example\n", ".env.example", false));
    CHECK(!m("# .env\n\n", ".env", false) && m("\\#x\n", "#x", false));
    CHECK(m("node_modules\n", "node_modules/a/b.js", false));
    CHECK(!m("", "a", false) && !m("a\n", "", false));

    /* the repository's text: lines past the limits left out, said */
    yb_ignore ig;
    char *big = malloc(YB_IGNORE_LINE_MAX + 10);
    memset(big, 'a', YB_IGNORE_LINE_MAX + 5);
    big[YB_IGNORE_LINE_MAX + 5] = '\n';
    memcpy(big + YB_IGNORE_LINE_MAX + 6, "b\n", 2);
    yb_ignore_parse(&ig, big, YB_IGNORE_LINE_MAX + 8);
    CHECK(ig.n == 1 && ig.dropped == 1 && yb_ignore_match(&ig, "b", false));
    yb_ignore_free(&ig);
    free(big);
    yb_buf many = { 0 };
    for (int i = 0; i < YB_IGNORE_PATTERNS + 10; i++) yb_buf_puts(&many, "x\n");
    yb_ignore_parse(&ig, many.p, many.len);
    CHECK(ig.n == YB_IGNORE_PATTERNS && ig.dropped == 10);
    yb_ignore_free(&ig);
    yb_buf_free(&many);

    /* many stars on a long path that does not match: pruned, not tried n to the k */
    char path[2001], pat[64];
    memset(path, 'a', 2000);
    path[2000] = 0;
    strcpy(pat, "*a*a*a*a*a*a*a*a*a*a*a*a*b");
    double t0 = yb_now();
    CHECK(!yb_ignore_glob(pat, path));
    CHECK(yb_now() - t0 < 0.5);
}

/* a worktree's branch from the first message (core/git/worktree.c): its first English words, whole, at most 24
 * characters of them, lower case, then the thread; other scripts and punctuation left out; none: t<thread> */
void test_wtname(void) {
    char b[96];
    yc_wt_branch_name(NULL, "Fix the login page's redirect loop", 12, b, sizeof b);
    CHECK(!strcmp(b, "ycode/fix-the-login-page-s-12"));
    yc_wt_branch_name(NULL, "修复登录 bug 和 UI", 7, b, sizeof b);
    CHECK(!strcmp(b, "ycode/bug-ui-7"));
    yc_wt_branch_name(NULL, "只有中文", 3, b, sizeof b);
    CHECK(!strcmp(b, "ycode/t3"));
    yc_wt_branch_name(NULL, NULL, 4, b, sizeof b);
    CHECK(!strcmp(b, "ycode/t4"));
    yc_wt_branch_name(NULL, "Supercalifragilisticexpialidocious word", 5, b, sizeof b);   /* a first word past 24: none */
    CHECK(!strcmp(b, "ycode/t5"));
    yc_wt_branch_name("me/", "fix it", 9, b, sizeof b);   /* worktree step 3: a prefix of one's own */
    CHECK(!strcmp(b, "me/fix-it-9"));
    yc_wt_branch_name("../x", "fix it", 9, b, sizeof b);   /* one git refuses: the default */
    CHECK(!strcmp(b, "ycode/fix-it-9"));
    CHECK(yc_wt_prefix_ok("") && yc_wt_prefix_ok("ycode/") && yc_wt_prefix_ok("feat/agent-") && yc_wt_prefix_ok("a.b_c/"));
    CHECK(!yc_wt_prefix_ok("-x") && !yc_wt_prefix_ok("/x") && !yc_wt_prefix_ok(".x") && !yc_wt_prefix_ok("a..b") && !yc_wt_prefix_ok("a//b")
          && !yc_wt_prefix_ok("a b") && !yc_wt_prefix_ok("a@{") && !yc_wt_prefix_ok("x.lock") && !yc_wt_prefix_ok("0123456789012345678901234567890123456789x"));
}

/* base/util.c: yb_path_absolute, as the drivers take a path an agent names (Claude's background output file on Windows) */
void test_path_absolute(void) {
    CHECK(yb_path_absolute("/tmp/x") && yb_path_absolute("C:/Users/x") && yb_path_absolute("c:\\Users\\x") && yb_path_absolute("\\\\srv\\share"));
    CHECK(!yb_path_absolute("") && !yb_path_absolute(NULL) && !yb_path_absolute("rel/x") && !yb_path_absolute("C:") && !yb_path_absolute("C:x")
          && !yb_path_absolute("1:/x"));
}

/* base/util.c: yb_path_expand, "~" from the home folder (an account's folder typed in the settings) */
void test_path_expand(void) {
    const char *h = yb_home_dir();
    if (!h) return;
    char *a = yb_path_expand("~"), *b = yb_path_expand("~/.codex-2"), *c = yb_path_expand("~\\.codex-2"), *d = yb_path_expand("~bob/x"),
         *e = yb_path_expand("C:/x"), *f = yb_path_expand("rel");
    char *wb = yb_printf("%s/.codex-2", h), *wc = yb_printf("%s\\.codex-2", h);
    CHECK(a && !strcmp(a, h) && b && !strcmp(b, wb) && c && !strcmp(c, wc));
    CHECK(d && !strcmp(d, "~bob/x") && !yb_path_absolute(d) && e && !strcmp(e, "C:/x") && f && !strcmp(f, "rel") && !yb_path_expand(NULL));
    free(a); free(b); free(c); free(d); free(e); free(f); free(wb); free(wc);
}

/* base/util.c: one form for paths ("/"), a path inside a folder (an agent's "C:\\proj\\src\\a.c" on Windows), file URLs */
void test_path_under(void) {
    char b[64];
    CHECK(yb_path_under("/w/proj", "/w/proj/src/a.c", b, sizeof b) && !strcmp(b, "src/a.c"));
    CHECK(yb_path_under("/w/proj/", "/w/proj/src/a.c", b, sizeof b) && !strcmp(b, "src/a.c"));
    CHECK(!yb_path_under("/w/proj", "/w/project/a.c", b, sizeof b) && !yb_path_under("/w/proj", "/w/proj", b, sizeof b)
          && !yb_path_under("/w/proj", "/w/proj/", b, sizeof b) && !yb_path_under("/w/proj", "src/a.c", b, sizeof b));
    CHECK(!yb_path_under("/w/proj", "/w/proj/a.c", b, 3) && yb_path_under("/w/proj", "/w/proj/a.c", b, 4));   /* (longer than the buffer) */
    CHECK(yb_path_under("/", "/etc/x", b, sizeof b) && !strcmp(b, "etc/x"));
    CHECK(yb_path_same("/w/proj", "/w/proj/") && !yb_path_same("/w/proj", "/w/pro") && !yb_path_same(NULL, "/"));
    char *u = yb_file_url("/w/a b.png");
    CHECK(!strcmp(u, "file:///w/a b.png"));
    free(u);
#ifdef _WIN32
    CHECK(yb_path_under("C:/w/proj", "C:\\w\\proj\\src\\a.c", b, sizeof b) && !strcmp(b, "src/a.c"));
    CHECK(yb_path_under("C:\\w\\Proj", "c:/w/proj/a.c", b, sizeof b) && !strcmp(b, "a.c"));   /* (case: as NTFS) */
    CHECK(yb_path_same("C:/w/proj", "c:\\W\\proj\\"));
    char *f = yb_path_fwd_dup("C:\\a\\b");
    CHECK(!strcmp(f, "C:/a/b"));
    free(f);
    u = yb_file_url("C:\\a\\b.png");
    CHECK(!strcmp(u, "file:///C:/a/b.png"));
    free(u);
    char *d = yb_data_dir();
    CHECK(d && !strchr(d, '\\'));
    free(d);
#else
    CHECK(!yb_path_under("/w/proj", "/w/proj\\a.c", b, sizeof b));   /* ("\\" a character of a name here) */
    CHECK(!yb_path_under("/w/Proj", "/w/proj/a.c", b, sizeof b));
    char *f = yb_path_fwd_dup("a\\b");
    CHECK(!strcmp(f, "a\\b"));
    free(f);
#endif
}
