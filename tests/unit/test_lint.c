/* The file checks (syntax/lint.c): each rule on small cases, and the gate: no error on code known to be right (ycode's
 * src/, sqlite3.c, Winc's sources, the lexer's samples). A language that cannot pass it leaves the list of those the
 * bracket rule trusts; the rule is not made laxer. */
#include "unit.h"
#include "syntax/lint.h"
#include "core/fs/checkers.h"
#include <stdio.h>
#include "syntax/syntax.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <uv.h>

static int lint_of(const char *text, const char *name, yc_problem *p, int cap) {
    return yc_lint(text, strlen(text), yc_syn_detect(name), name, p, cap);
}

static int has(const yc_problem *p, int n, int rule) { for (int i = 0; i < n; i++) if (p[i].rule == rule) return i; return -1; }

static int hints_of(const char *text, const char *name, yc_problem *p, int cap) {
    return yc_lint_ex(text, strlen(text), yc_syn_detect(name), name, p, cap, YC_LINT_HINTS);
}

static void put_file(const char *dir, const char *name, const char *text) {
    char *p = yc_printf("%s/%s", dir, name);
    char *slash = strrchr(p, '/');
    *slash = 0;
    yc_fs_mkdirs(p, YC_FS_SHARED, NULL);
    *slash = '/';
    FILE *f = fopen(p, "wb");
    if (f) { fputs(text, f); fclose(f); }
    free(p);
}

static void step5(void) {   /* lint step 5: references by relative paths; anchors */
    yc_problem p[16];
    yc_lint_ref r[16];
    int n;
    n = yc_lint_refs("#include \"./a.h\"\n#include \"b.h\"\n#include <c.h>\n// #include \"./no.h\"\n", 66, yc_syn_detect("x.c"), r, 16);
    CHECK(n == 1 && r[0].kind == YC_REF_FILE && !strcmp(r[0].target, "./a.h") && r[0].col == 10);
    const char *js = "import a from './a'\nimport { b } from \"../b.js\"\nconst c = require('./c')\nconst d = await import('./d')\nimport e from 'e'\nconst s = './not-an-import'\n";
    n = yc_lint_refs(js, strlen(js), yc_syn_detect("x.ts"), r, 16);
    CHECK(n == 4 && r[0].kind == YC_REF_MODULE && !strcmp(r[1].target, "../b.js") && !strcmp(r[3].target, "./d"));
    n = yc_lint_refs("from .mod import x\nfrom ..pkg.sub import y\nfrom . import z\nimport os\n", 64, yc_syn_detect("x.py"), r, 16);
    CHECK(n == 2 && r[0].kind == YC_REF_PYMOD && !strcmp(r[0].target, ".mod") && !strcmp(r[1].target, "..pkg.sub"));
    const char *md = "# Title\nSee [b](docs/b.md#part-two), ![i](img.png \"t\"), [w](https://x.y/z), [h](#title), [g](#gone).\n```\n[c](nope.md)\n```\n[ref]: ./r.md\n";
    n = yc_lint_refs(md, strlen(md), yc_syn_detect("x.md"), r, 16);
    CHECK(n == 5 && !strcmp(r[0].target, "docs/b.md#part-two") && !strcmp(r[1].target, "img.png") && !strcmp(r[4].target, "./r.md"));
    n = lint_of(md, "x.md", p, 16);
    CHECK(n == 1 && p[0].rule == YC_RULE_MISSING_ANCHOR && !strcmp(p[0].arg, "#gone"));
    CHECK(yc_md_has_anchor("## Part Two: the *end*\n## Part Two: the *end*\n", 46, "part-two-the-end-1"));
    CHECK(yc_md_has_anchor("## 第一步：准备\n", strlen("## 第一步：准备\n"), "第一步准备"));
    CHECK(yc_md_has_anchor("Setext\n======\n<a id=\"here\"></a>\n", 32, "here") && yc_md_has_anchor("Setext\n======\n", 14, "setext"));
    CHECK(!yc_md_has_anchor("# One\n", 6, "two"));
    n = lint_of("# A\r\n\r\n## B\r\n[x](#b) [y](#c)\r\n", "w.md", p, 16);   /* CRLF lines */
    CHECK(n == 1 && !strcmp(p[0].arg, "#c") && p[0].line == 3);
    /* the core's look on disk */
    char dir[1024];
    if (!unit_tmpdir(dir, sizeof dir, "ycode-refs")) { CHECK(false); return; }
    put_file(dir, "src/a.h", "");
    put_file(dir, "src/a.ts", "");
    put_file(dir, "src/lib/index.ts", "");
    put_file(dir, "pkg/__init__.py", "");
    put_file(dir, "pkg/mod.py", "");
    put_file(dir, "docs/b.md", "# B\n## Part two\n");
    const char *c_text = "#include \"./a.h\"\n#include \"./missing.h\"\n";
    n = yc_check_refs(dir, "src/x.c", c_text, strlen(c_text), yc_syn_detect("x.c"), p, 16);
    CHECK(n == 1 && p[0].rule == YC_RULE_MISSING_FILE && p[0].line == 1 && !strcmp(p[0].arg, "./missing.h"));
    const char *ts = "import a from './a.js'\nimport l from './lib'\nimport m from './nope'\n";
    n = yc_check_refs(dir, "src/x.ts", ts, strlen(ts), yc_syn_detect("x.ts"), p, 16);
    CHECK(n == 1 && p[0].line == 2);
    const char *py = "from .mod import x\nfrom .gone import y\n";
    n = yc_check_refs(dir, "pkg/x.py", py, strlen(py), yc_syn_detect("x.py"), p, 16);
    CHECK(n == 1 && p[0].line == 1);
    const char *mdd = "[ok](docs/b.md#part-two) [bad](docs/b.md#part-three) [no](docs/c.md) [web](http://x/y.md)\n";
    n = yc_check_refs(dir, "README.md", mdd, strlen(mdd), yc_syn_detect("README.md"), p, 16);
    CHECK(n == 2 && p[0].rule == YC_RULE_MISSING_ANCHOR && !strcmp(p[0].arg, "#part-three") && p[1].rule == YC_RULE_MISSING_FILE);
    unit_rmtree(dir);
}

static long doc_refs_bad;
static void doc_refs_dir(const char *root, const char *rel, int depth) {   /* ycode's docs: no link to nowhere */
    if (depth > 6) return;
    char *dir = yc_printf("%s/%s", root, rel);
    uv_fs_t req;
    if (uv_fs_scandir(NULL, &req, dir, 0, NULL) >= 0) {
        uv_dirent_t e;
        while (uv_fs_scandir_next(&req, &e) != UV_EOF) {
            char *r = yc_printf("%s/%s", rel, e.name);
            size_t nl = strlen(e.name);
            if (e.type == UV_DIRENT_DIR) doc_refs_dir(root, r, depth + 1);
            else if (nl > 3 && !strcmp(e.name + nl - 3, ".md")) {
                char *path = yc_printf("%s/%s", root, r);
                size_t n = 0;
                char *text = yc_fs_read(path, YC_LINT_MAX_BYTES, &n);
                yc_problem p[32];
                int k = text ? yc_lint(text, n, yc_syn_detect(r), r, p, 32) : 0;
                if (text) k += yc_check_refs(root, r, text, n, yc_syn_detect(r), p + k, 32 - k);
                for (int i = 0; i < k; i++)
                    if ((p[i].rule == YC_RULE_MISSING_FILE || p[i].rule == YC_RULE_MISSING_ANCHOR) && !strstr(p[i].arg, "research/")) {   /* research/ is local only, not in git */
                        fprintf(stderr, "  lint docs: %s:%u [%s]\n", r, p[i].line + 1, p[i].arg);
                        doc_refs_bad++;
                    }
                free(text);
                free(path);
            }
            free(r);
        }
    }
    uv_fs_req_cleanup(&req);
    free(dir);
}

static void step4(void) {   /* lint step 4: the configuration files' rules, a name twice, the hints */
    yc_problem p[16];
    int n, i;
    n = lint_of("{\"a\": 1, \"b\": {\"a\": 2}, \"a\": 3}\n", "x.json", p, 16);
    i = has(p, n, YC_RULE_DUP_KEY);
    CHECK(n == 1 && i == 0 && p[0].level == YC_PROB_WARNING && !strcmp(p[0].arg, "a") && p[0].col == 24);
    CHECK(lint_of("[{\"a\": 1}, {\"a\": 2}]\n", "x.json", p, 16) == 0);   /* in two objects: fine */
    n = lint_of("[a]\nx = 1\ny = [\n  \"x = 2\",\n]\n[b]\nx = 2\n[a]\nz = 1\n", "c.toml", p, 16);
    CHECK(n == 1 && p[0].rule == YC_RULE_DUP_TABLE && p[0].line == 7);
    n = lint_of("name = \"a\"\ns = \"\"\"\nname = b\n\"\"\"\n name = \"c\"\n[[bin]]\nk = 1\n[[bin]]\nk = 2\n", "c.toml", p, 16);
    CHECK(n == 1 && p[0].rule == YC_RULE_DUP_KEY && p[0].line == 4);
    n = lint_of("a: 1\nb:\n  c: 1\n  d: |\n    c: 2\n  c: 3\nlist:\n  - k: 1\n    j: 2\n  - k: 2\n", "c.yaml", p, 16);
    CHECK(n == 1 && p[0].rule == YC_RULE_DUP_KEY && p[0].line == 5 && p[0].col == 2);
    CHECK(lint_of("a: 1\n---\na: 2\n", "c.yaml", p, 16) == 0);   /* two documents */
    CHECK(lint_of("{{- if .x }}\na: 1\n{{- else }}\na: 2\n{{- end }}\n", "t.yaml", p, 16) == 0);   /* a template's branches */
    n = lint_of("a:\n\tb: 1\n", "c.yaml", p, 16);
    CHECK(n == 1 && p[0].rule == YC_RULE_YAML_TAB && p[0].level == YC_PROB_ERROR && p[0].line == 1);
    CHECK(lint_of("s: |\n  \tindented text\nt: \"a\n\tb\"\n", "c.yaml", p, 16) == 0);   /* tabs in scalars */
    n = lint_of("package x\n\nfunc a() {}\n\nfunc b() {}\n\nfunc a() {}\n", "x.go", p, 16);
    CHECK(n == 1 && p[0].rule == YC_RULE_DUP_DEF && p[0].line == 6 && !strcmp(p[0].arg, "a"));
    CHECK(lint_of("package x\nfunc init() {}\nfunc init() {}\n", "x.go", p, 16) == 0);
    CHECK(lint_of("int f(void);\nint f(void) { return 1; }\n", "x.c", p, 16) == 0);   /* a prototype */
    CHECK(lint_of("#ifdef A\nint f(void) { return 1; }\n#else\nint f(void) { return 2; }\n#endif\n", "x.c", p, 16) == 0);
    CHECK(lint_of("if x:\n    def f(): pass\nelse:\n    def f(): pass\n", "x.py", p, 16) == 0);
    CHECK(lint_of("class A:\n    @property\n    def x(self): return 1\n    @x.setter\n    def x(self, v): pass\n", "x.py", p, 16) == 0);
    CHECK(lint_of("#[cfg(unix)]\nfn f() {}\n#[cfg(windows)]\nfn f() {}\n", "x.rs", p, 16) == 0);
    /* hints: only asked for */
    const char *c = "int f(int x) {\n    return x;\n    x++;\n}\n";
    CHECK(lint_of(c, "x.c", p, 16) == 0);
    n = hints_of(c, "x.c", p, 16);
    CHECK(n == 1 && p[0].rule == YC_RULE_UNREACHABLE && p[0].level == YC_PROB_HINT && p[0].line == 2);
    CHECK(hints_of("int f(int x) {\n    switch (x) {\n    case 1:\n        return 1;\n    default:\n        return 2;\n    }\n}\n", "x.c", p, 16) == 0);
    CHECK(hints_of("def f(x):\n    if x:\n        return 1\n    return 2\n", "x.py", p, 16) == 0);
    CHECK(hints_of("function f() {\n  return g();\n  function g() { return 1; }\n}\n", "x.js", p, 16) == 0);
    n = hints_of("def f():\n    unused = 1\n    used = 2\n    return used\n", "x.py", p, 16);
    CHECK(n == 1 && p[0].rule == YC_RULE_UNUSED && !strcmp(p[0].arg, "unused") && p[0].line == 1 && p[0].col == 4);
    CHECK(hints_of("def f():\n    name = 1\n    return f\"{name}\"\n", "x.py", p, 16) == 0);   /* in an f-string */
    CHECK(hints_of("def f():\n    _x = 1\n    y = 2\n    return locals()\n", "x.py", p, 16) == 0);
    n = hints_of("fn f() -> i32 {\n    let mut a = 1;\n    let b = 2;\n    b\n}\n", "x.rs", p, 16);
    CHECK(n == 1 && !strcmp(p[0].arg, "a"));
    CHECK(hints_of("x = 1\ny = 2\n", "x.py", p, 16) == 0);   /* module level: not judged */
    CHECK(lint_of("export class S {\n  a = 1\n}\nexport interface S extends D {}\n", "x.ts", p, 16) == 0);   /* merging */
    CHECK(lint_of("function r(c: string): void {\n  h(c)\n}\nexport const t = {\n  r(c: string): void {\n    r(c)\n  },\n}\n", "x.ts", p, 16) == 0);
    CHECK(lint_of("export function r(p: string): B\nexport function r(p: string, e: E): string\nexport function r(\n  p: string,\n): B {\n  return p\n}\n", "x.ts", p, 16) == 0);
    CHECK(hints_of("const n = (p: string): S => ({ k: p })\nconst u = (...a: string[]): (() => P) => {\n  const plan = { a }\n  return () => plan\n}\n", "x.ts", p, 16) == 0);
    CHECK(hints_of("fn t() {\n    let text = \"\\\nstruct A {\n}\n\";\n    g(text);\n}\n", "x.rs", p, 16) == 0);   /* a string in the first column */
    CHECK(lint_of("class A {\n  static m(r: R): M {\n    return r;\n  }\n  m(r: R): M {\n    return A.m(r);\n  }\n}\n", "x.ts", p, 16) == 0);
    CHECK(hints_of("const f = (v: string): string => v;\n\nconst R = S.Struct({\n  m: 1,\n});\n", "x.ts", p, 16) == 0);
    CHECK(lint_of("function r(a: A): Promise<{ b: B }>;\nfunction r(a: A, o: O): { b: B };\nfunction r(a: A, o?: O) {\n  return a;\n}\n", "x.ts", p, 16) == 0);
    CHECK(hints_of("def f():\n    run(a,\n        text=True,\n    )\n", "x.py", p, 16) == 0);   /* an argument, not a local */
    CHECK(hints_of("fn f(p: P) {\n    let P::A {\n        x,\n    } = p;\n    g(x);\n}\n", "x.rs", p, 16) == 0);
    CHECK(lint_of("export function f(\n  a: string,\n): A;\nexport function f(\n  a: number,\n): B;\nexport function f(a: any) {\n  return a;\n}\n", "x.ts", p, 16) == 0);
}

static long files_seen, errors_seen, warnings_seen, hints_seen, sources_cap = -1;   /* sources_cap: files of sources/ still to look at (-1 all) */

static void gate_file(const char *path) {
    const yc_language *l = yc_syn_detect(path);
    if (!l || l == yc_syn_plain()) return;
    if (strstr(path, "/sources/") && !strstr(path, "/sources/Winc/")) { if (!sources_cap) return; if (sources_cap > 0) sources_cap--; }
    size_t n = 0;
    char *text = yc_fs_read(path, YC_LINT_MAX_BYTES, &n);
    if (!text) return;
    yc_problem p[16];
    bool hints = getenv("YCODE_LINT_HINTS") != NULL;   /* (to look at the hints on known code: printed, not judged) */
    int k = yc_lint_ex(text, n, l, path, p, 16, hints ? YC_LINT_HINTS : 0);
    files_seen++;
    for (int i = 0; i < k; i++)
        if ((p[i].level == YC_PROB_WARNING && p[i].rule != YC_RULE_TOOL) || p[i].level == YC_PROB_HINT) {
            bool own = strstr(path, "/src/") && !strstr(path, "/sources/") && !strstr(path, "third_party");
            if (p[i].level == YC_PROB_WARNING && own) warnings_seen++;   /* ycode's own code: no warning either */
            else hints_seen++;
            if (getenv("YCODE_LINT_GATE") || hints || (own && p[i].level == YC_PROB_WARNING))
                fprintf(stderr, "  lint %s: %s:%u:%u rule %d [%s] (%s)\n", p[i].level == YC_PROB_HINT ? "hint" : "warning", path, p[i].line + 1, p[i].col + 1, p[i].rule, p[i].arg, l->id);
        }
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
    step4();
    step5();
    doc_refs_dir(YCODE_SOURCE_DIR, "docs", 0);
    fprintf(stderr, "  lint docs: %ld links to nowhere\n", doc_refs_bad);
    CHECK(doc_refs_bad == 0);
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
        char *all = yc_fs_read(dir, 64u << 20, &len);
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
    fprintf(stderr, "  lint gate: %ld files, %ld errors, %ld warnings in ycode's code, %ld other warnings and hints\n", files_seen, errors_seen, warnings_seen, hints_seen);
    char winc[1024];   /* (without sources/, as on a machine the tree was copied to: ycode's own files only) */
    snprintf(winc, sizeof winc, "%s/sources/Winc", YCODE_SOURCE_DIR);
    CHECK(files_seen > (yc_fs_exists(winc) ? 500 : 250) && errors_seen == 0 && warnings_seen == 0);
}
