/* The file checks (syntax/lint.c): each rule on small cases, and the gate: no error on code known to be right (ycode's
 * src/, sqlite3.c, Winc's sources, the lexer's samples). A language that cannot pass it leaves the list of those the
 * bracket rule trusts; the rule is not made laxer. */
#include "unit.h"
#include "syntax/lint.h"
#include "syntax/syntax.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

static int lint_of(const char *text, const char *name, yc_problem *p, int cap) {
    return yc_lint(text, strlen(text), yc_syn_detect(name), name, p, cap);
}

static int has(const yc_problem *p, int n, int rule) { for (int i = 0; i < n; i++) if (p[i].rule == rule) return i; return -1; }

static long files_seen, errors_seen, sources_cap = -1;   /* sources_cap: files of sources/ still to look at (-1 all) */

static void gate_file(const char *path) {
    const yc_language *l = yc_syn_detect(path);
    if (!l || l == yc_syn_plain()) return;
    if (strstr(path, "/sources/") && !strstr(path, "/sources/Winc/")) { if (!sources_cap) return; if (sources_cap > 0) sources_cap--; }
    size_t n = 0;
    char *text = yc_read_file(path, YC_LINT_MAX_BYTES, &n);
    if (!text) return;
    yc_problem p[16];
    int k = yc_lint(text, n, l, path, p, 16);
    files_seen++;
    for (int i = 0; i < k; i++)
        if (p[i].level == YC_PROB_ERROR) {
            if (errors_seen < 40 || getenv("YCODE_LINT_GATE")) fprintf(stderr, "  lint gate: %s:%u:%u rule %d [%s] (%s)\n", path, p[i].line + 1, p[i].col + 1, p[i].rule, p[i].arg, l->id);
            errors_seen++;
        }
    free(text);
}

static void gate_dir(const char *dir, int depth) {
    if (depth > 12) return;
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) < 0) { uv_fs_req_cleanup(&req); return; }
    uv_dirent_t e;
    while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
        if (e.name[0] == '.' || !strcmp(e.name, "target") || !strcmp(e.name, "node_modules") || !strcmp(e.name, "dist") || !strcmp(e.name, "build")) continue;
        char *p = yc_printf("%s/%s", dir, e.name);
        if (e.type == UV_DIRENT_DIR) gate_dir(p, depth + 1);
        else if (e.type == UV_DIRENT_FILE) gate_file(p);
        free(p);
    }
    uv_fs_req_cleanup(&req);
}

void test_lint(void) {
    yc_problem p[16];
    int n;
    n = lint_of("int main(void) {\n  return (1 + 2;\n}\n", "a.c", p, 16);
    CHECK(has(p, n, YC_RULE_BRACKET) >= 0 && p[has(p, n, YC_RULE_BRACKET)].line == 2);   /* the "}" that meets the "(" left open */
    n = lint_of("int f(void) { return \"(\"; /* { */ }\n", "a.c", p, 16);
    CHECK(has(p, n, YC_RULE_BRACKET) < 0);   /* in strings and comments: not code */
    n = lint_of("#if A\nif (x) {\n#else\nif (y) {\n#endif\n}\n", "a.c", p, 16);
    CHECK(has(p, n, YC_RULE_BRACKET) < 0);   /* each branch opens one: fine C */
    n = lint_of("fn f() {\n  let s = \"abc;\n}\n", "a.rs", p, 16);
    CHECK(has(p, n, YC_RULE_UNCLOSED) >= 0 || has(p, n, YC_RULE_BRACKET) >= 0);
    n = lint_of("/* never closed\nint x;\n", "a.c", p, 16);
    CHECK(has(p, n, YC_RULE_UNCLOSED) >= 0 && p[has(p, n, YC_RULE_UNCLOSED)].line == 0);
    n = lint_of("a\n<<<<<<< HEAD\nmine\n=======\ntheirs\n>>>>>>> branch\n", "a.txt", p, 16);
    CHECK(has(p, n, YC_RULE_CONFLICT) >= 0 && p[has(p, n, YC_RULE_CONFLICT)].line == 1);
    n = lint_of("Title\n=======\ntext\n", "a.md", p, 16);
    CHECK(has(p, n, YC_RULE_CONFLICT) < 0);   /* a heading's underline alone: not a conflict */
    n = lint_of("{\"a\": 1 \"b\": 2}\n", "a.json", p, 16);
    CHECK(has(p, n, YC_RULE_JSON) >= 0);   /* a comma missing */
    n = lint_of("{\"a\": 1, // ok here\n}\n", "tsconfig.json", p, 16);
    CHECK(has(p, n, YC_RULE_JSON) < 0);
    n = lint_of("int x; // TODO: remove this\n", "a.c", p, 16);
    CHECK(has(p, n, YC_RULE_TODO) >= 0 && p[has(p, n, YC_RULE_TODO)].level == YC_PROB_INFO && !strncmp(p[has(p, n, YC_RULE_TODO)].arg, "TODO: remove this", 17));
    n = lint_of("int TODOS = 1;\n", "a.c", p, 16);
    CHECK(has(p, n, YC_RULE_TODO) < 0);   /* not in a comment */
    CHECK(lint_of("", "a.c", p, 16) == 0 && yc_lint(NULL, 0, NULL, NULL, p, 16) == 0);

    /* the gate: code known to be right, no error */
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/src", YCODE_SOURCE_DIR); gate_dir(dir, 0);
    snprintf(dir, sizeof dir, "%s/third_party/sqlite/sqlite3.c", YCODE_SOURCE_DIR);
    {   /* (over the size limit: its first 2 MB, cut at a function's end is not known: the whole file is checked in parts below) */
        size_t len = 0;
        char *all = yc_read_file(dir, 64u << 20, &len);
        if (all) {
            size_t at = 0;
            while (at < len) {   /* pieces that end at a line "}" (a function's end at the top level) */
                size_t end = at + (YC_LINT_MAX_BYTES - 4096) < len ? at + (YC_LINT_MAX_BYTES - 4096) : len;
                if (end < len) { while (end > at && !(all[end - 1] == '\n' && all[end - 2] == '}' && (end < 3 || all[end - 3] == '\n'))) end--; }
                if (end <= at) break;
                yc_problem q[16];
                int k = yc_lint(all + at, end - at, yc_syn_detect("sqlite3.c"), "sqlite3.c", q, 16);
                files_seen++;
                for (int i = 0; i < k; i++)
                    if (q[i].level == YC_PROB_ERROR) {
                        if (errors_seen < 12) fprintf(stderr, "  lint gate: sqlite3.c piece at %zu: line %u rule %d [%s]\n", at, q[i].line + 1, q[i].rule, q[i].arg);
                        errors_seen++;
                    }
                at = end;
            }
            free(all);
        }
    }
    snprintf(dir, sizeof dir, "%s/sources/Winc/crates", YCODE_SOURCE_DIR); gate_dir(dir, 0);
    snprintf(dir, sizeof dir, "%s/tests/unit/data/syntax/samples", YCODE_SOURCE_DIR); gate_dir(dir, 0);
    /* the other projects in sources/ (t3code's TypeScript, Swift, ...): a sample of them each run, all with YCODE_LINT_GATE=all */
    sources_cap = getenv("YCODE_LINT_GATE") && !strcmp(getenv("YCODE_LINT_GATE"), "all") ? -1 : 1500;
    const char *others[] = { "t3code", "cindy", "orca", "libnpf" };
    for (int i = 0; i < 4; i++) { snprintf(dir, sizeof dir, "%s/sources/%s", YCODE_SOURCE_DIR, others[i]); gate_dir(dir, 0); }
    fprintf(stderr, "  lint gate: %ld files, %ld errors\n", files_seen, errors_seen);
    CHECK(files_seen > 500 && errors_seen == 0);
}
