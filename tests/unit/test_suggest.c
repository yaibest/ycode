/* The completion list's pure part (syntax/suggest.c): what the caret is in, a file's habits, a heading's anchor. */
#include "unit.h"
#include "syntax/suggest.h"
#include "syntax/syntax.h"
#include "syntax/lint.h"
#include <stdlib.h>
#include <string.h>

static yc_suggest_ctx C;
static void links(void);

/* the context with the caret at the line's end (or at "|", taken out) */
static int ctx(const char *line, const char *name) {
    char buf[1024];
    const char *bar = strchr(line, '|');
    size_t n = strlen(line), caret = n;
    if (bar) { caret = (size_t)(bar - line); memcpy(buf, line, caret); strcpy(buf + caret, bar + 1); n--; }
    else strcpy(buf, line);
    yc_suggest_context(buf, n, caret, yc_syn_detect(name), &C);
    return C.kind;
}

void test_suggest(void) {
    /* words */
    CHECK(ctx("    total = siz", "a.py") == YC_SUG_WORD && !strcmp(C.prefix, "siz") && C.start == 12 && !C.in_string);
    CHECK(ctx("x = 12", "a.py") == YC_SUG_NONE);   /* a number */
    CHECK(ctx("int a; // ret", "a.c") == YC_SUG_WORD && C.in_comment && !strcmp(C.prefix, "ret"));
    CHECK(ctx("s = \"hel", "a.py") == YC_SUG_WORD && C.in_string && !strcmp(C.prefix, "hel"));
    CHECK(ctx("foo(", "a.c") == YC_SUG_WORD && !C.prefix[0]);
    CHECK(ctx("plain words he", "a.txt") == YC_SUG_WORD && !strcmp(C.prefix, "he"));
    CHECK(ctx("ab|cd", "a.c") == YC_SUG_WORD && !strcmp(C.prefix, "ab"));
    /* C's includes */
    CHECK(ctx("#include \"./ui/ed", "a.c") == YC_SUG_PATH && C.style == YC_PATH_INCLUDE && !C.bare && !strcmp(C.dir, "./ui/") && !strcmp(C.prefix, "ed") && C.start == 15);
    CHECK(ctx("  #  include \"base/u", "a.cpp") == YC_SUG_PATH && C.bare && !strcmp(C.dir, "base/") && !strcmp(C.prefix, "u"));
    CHECK(ctx("#include \"", "a.h") == YC_SUG_PATH && C.bare && !C.dir[0] && !C.prefix[0]);
    CHECK(ctx("#include <std", "a.c") == YC_SUG_NONE);
    CHECK(ctx("#include \"a.h\" // b", "a.c") == YC_SUG_WORD && C.in_comment);
    /* JavaScript, TypeScript */
    CHECK(ctx("import { a } from './li", "a.ts") == YC_SUG_PATH && C.style == YC_PATH_MODULE && !strcmp(C.dir, "./") && !strcmp(C.prefix, "li"));
    CHECK(ctx("const x = require(\"../x/y", "a.js") == YC_SUG_PATH && C.style == YC_PATH_MODULE && !strcmp(C.dir, "../x/"));
    CHECK(ctx("import './side", "a.js") == YC_SUG_PATH && C.style == YC_PATH_MODULE);
    CHECK(ctx("await import('./lazy", "a.ts") == YC_SUG_PATH);
    CHECK(ctx("import x from 'rea", "a.ts") == YC_SUG_NONE);   /* a package */
    CHECK(ctx("const p = './data/", "a.ts") == YC_SUG_PATH && C.style == YC_PATH_PLAIN && !strcmp(C.dir, "./data/") && !C.prefix[0]);
    /* Python */
    CHECK(ctx("from .pkg.mo", "a.py") == YC_SUG_PATH && C.style == YC_PATH_PYMOD && !strcmp(C.dir, "pkg/") && !strcmp(C.prefix, "mo") && C.start == 10);
    CHECK(ctx("from ..", "a.py") == YC_SUG_PATH && !strcmp(C.dir, "../") && !C.prefix[0]);
    CHECK(ctx("from ...a.b", "a.py") == YC_SUG_PATH && !strcmp(C.dir, "../../a/") && !strcmp(C.prefix, "b"));
    CHECK(ctx("from os import pa", "a.py") == YC_SUG_WORD);
    CHECK(ctx("open('./conf/se", "a.py") == YC_SUG_PATH && C.style == YC_PATH_PLAIN && !strcmp(C.prefix, "se"));
    /* Markdown */
    CHECK(ctx("See [the docs](docs/ed", "a.md") == YC_SUG_PATH && C.style == YC_PATH_LINK && C.bare && !strcmp(C.dir, "docs/") && !strcmp(C.prefix, "ed") && C.start == 20);
    CHECK(ctx("![pic](/img/lo", "a.md") == YC_SUG_PATH && C.rooted && !strcmp(C.dir, "/img/"));
    CHECK(ctx("[x](", "a.md") == YC_SUG_PATH && !C.dir[0] && !C.prefix[0]);
    CHECK(ctx("[x](#ins", "a.md") == YC_SUG_ANCHOR && !C.dir[0] && !strcmp(C.prefix, "ins") && C.start == 5);
    CHECK(ctx("[x](other.md#a", "a.md") == YC_SUG_ANCHOR && !strcmp(C.dir, "other.md") && !strcmp(C.prefix, "a"));
    CHECK(ctx("[x](https://exa", "a.md") == YC_SUG_NONE);
    CHECK(ctx("[id]: ./notes/to", "a.md") == YC_SUG_PATH && !strcmp(C.dir, "./notes/") && !strcmp(C.prefix, "to"));
    CHECK(ctx("[x](a.md) and more wor", "a.md") == YC_SUG_WORD && !strcmp(C.prefix, "wor"));
    CHECK(ctx("code `[x](no", "a.md") == YC_SUG_WORD && C.in_string);
    /* limits: a long path, a bad byte */
    char longp[700] = "#include \"./";
    memset(longp + 12, 'a', 600);
    longp[612] = 0;
    CHECK(ctx(longp, "a.c") == YC_SUG_NONE);
    CHECK(ctx("#include \"./a\\b", "a.c") == YC_SUG_NONE);

    /* habits */
    yc_suggest_habits h;
    const char *ts = "import a from './a.js'\nimport b from \"./b\"\nconst c = require('./c.js')\nimport d from 'pkg'\n";
    yc_suggest_habits_of(ts, strlen(ts), yc_syn_detect("x.ts"), &h);
    CHECK(h.js_ext == 2 && h.js_bare == 1);
    const char *c = "#include \"ui/a.h\"\n#include <stdio.h>\n#include \"./b.h\"\n#include \"base/c.h\"\n";
    yc_suggest_habits_of(c, strlen(c), yc_syn_detect("x.c"), &h);
    CHECK(h.nincludes == 2 && !strcmp(h.includes[0], "ui/a.h") && !strcmp(h.includes[1], "base/c.h"));

    /* anchors */
    char s[64];
    yc_md_slug("Hello, World!", s, sizeof s);
    CHECK(!strcmp(s, "hello-world"));
    yc_md_slug("词补全（lint 第 5 步）", s, sizeof s);
    CHECK(!strcmp(s, "词补全lint-第-5-步"));
    yc_md_slug("A_b-C", s, sizeof s);
    CHECK(!strcmp(s, "a_b-c"));
    CHECK(yc_md_slug("abcdef", s, 4) == 3 && !strcmp(s, "abc"));
    links();
}

static yc_link K;
static int link_at(const char *line, size_t col, const char *name) {   /* the link at col: its kind */
    yc_link_at(line, strlen(line), col, yc_syn_detect(name), &K);
    return K.kind;
}

static void links(void) {
    /* URLs anywhere; the end's punctuation left out, a ( of its own kept */
    CHECK(link_at("see https://example.com/a.", 8, "a.c") == YC_LINK_URL && !strcmp(K.target, "https://example.com/a") && K.start == 4);
    CHECK(link_at("x (https://en.wikipedia.org/wiki/C_(language)) y", 10, "a.txt") == YC_LINK_URL &&
          !strcmp(K.target, "https://en.wikipedia.org/wiki/C_(language)"));
    CHECK(link_at("see https://example.com", 2, "a.c") == YC_LINK_NONE);
    /* Markdown */
    const char *md = "Read [the guide](docs/guide.md#setup \"Guide\") and ![pic](img/a.png).";
    CHECK(link_at(md, 7, "a.md") == YC_LINK_PATH && K.style == YC_PATH_LINK && !strcmp(K.target, "docs/guide.md#setup") && K.start == 5);
    CHECK(link_at(md, 55, "a.md") == YC_LINK_PATH && !strcmp(K.target, "img/a.png"));
    CHECK(link_at(md, 1, "a.md") == YC_LINK_NONE);
    CHECK(link_at("[x](<my file.md>)", 2, "a.md") == YC_LINK_PATH && !strcmp(K.target, "my file.md"));
    CHECK(link_at("[x](https://a.b/c)", 2, "a.md") == YC_LINK_URL && !strcmp(K.target, "https://a.b/c"));
    CHECK(link_at("[x](#top)", 1, "a.md") == YC_LINK_PATH && !strcmp(K.target, "#top"));
    CHECK(link_at("[id]: ./notes/a.md", 10, "a.md") == YC_LINK_PATH && !strcmp(K.target, "./notes/a.md"));
    CHECK(link_at("[[nested] x](a.md)", 3, "a.md") == YC_LINK_PATH && !strcmp(K.target, "a.md"));
    /* code */
    CHECK(link_at("#include \"ui/x.h\"", 12, "a.c") == YC_LINK_PATH && K.style == YC_PATH_INCLUDE && K.bare && !strcmp(K.target, "ui/x.h"));
    CHECK(link_at("#include <stdio.h>", 12, "a.c") == YC_LINK_NONE);
    CHECK(link_at("import { a } from './lib.js'", 22, "a.ts") == YC_LINK_PATH && K.style == YC_PATH_MODULE && !strcmp(K.target, "./lib.js"));
    CHECK(link_at("import a from 'react'", 16, "a.ts") == YC_LINK_NONE);
    CHECK(link_at("from ..pkg.mod import x", 8, "a.py") == YC_LINK_PATH && K.style == YC_PATH_PYMOD && !strcmp(K.target, "..pkg.mod"));
    CHECK(link_at("open('./data/a.csv')", 9, "a.py") == YC_LINK_PATH && K.style == YC_PATH_PLAIN && !strcmp(K.target, "./data/a.csv"));
    CHECK(link_at("x = 'plain' // './no.c'", 7, "a.js") == YC_LINK_NONE);
    CHECK(link_at("y(); // './no.c'", 10, "a.c") == YC_LINK_NONE);
    /* split */
    char path[256], anchor[64];
    yc_link_split("docs/my%20guide.md?raw#Set-up", path, sizeof path, anchor, sizeof anchor);
    CHECK(!strcmp(path, "docs/my guide.md") && !strcmp(anchor, "Set-up"));
    yc_link_split("#top", path, sizeof path, anchor, sizeof anchor);
    CHECK(!path[0] && !strcmp(anchor, "top"));
    /* join */
    char j[256];
    CHECK(yc_path_join(j, sizeof j, "src/ui", "../base/./x.h") && !strcmp(j, "src/base/x.h"));
    CHECK(yc_path_join(j, sizeof j, "", "a/b") && !strcmp(j, "a/b"));
    CHECK(yc_path_join(j, sizeof j, "src", "/docs/a.md") && !strcmp(j, "/docs/a.md"));   /* (a link from the root: its caller drops the /) */
    CHECK(!yc_path_join(j, sizeof j, "src", "../../x"));
    CHECK(yc_path_join(j, sizeof j, "/home/u/p/src", "../x.c") && !strcmp(j, "/home/u/p/x.c"));
    /* candidates */
    char (*c)[YC_SUG_PATH_MAX] = malloc(sizeof *c * YC_REF_CANDIDATES);
    int n = yc_ref_candidates(YC_PATH_MODULE, "web", "./lib.js", c, YC_REF_CANDIDATES);
    bool ts = false;
    for (int i = 0; i < n; i++) ts |= !strcmp(c[i], "web/lib.ts");
    CHECK(n > 10 && !strcmp(c[0], "web/lib.js") && ts);
    n = yc_ref_candidates(YC_PATH_PYMOD, "src/app", "..pkg.mod", c, YC_REF_CANDIDATES);
    CHECK(n == 4 && !strcmp(c[0], "src/pkg/mod.py") && !strcmp(c[2], "src/pkg/mod/__init__.py"));
    n = yc_ref_candidates(YC_PATH_PYMOD, "src", ".util", c, YC_REF_CANDIDATES);
    CHECK(n == 4 && !strcmp(c[0], "src/util.py"));
    n = yc_ref_candidates(YC_PATH_LINK, "docs", "../README.md", c, YC_REF_CANDIDATES);
    CHECK(n == 1 && !strcmp(c[0], "README.md"));
    CHECK(yc_ref_candidates(YC_PATH_LINK, "", "../x", c, YC_REF_CANDIDATES) == 0);
    free(c);
    /* a heading's line, by its anchor */
    const char *doc = "# Title\n\nText\n## Set up\nx\n## Set up\n\nOther\n-----\n";
    CHECK(yc_md_anchor_line(doc, strlen(doc), "set-up") == 3);
    CHECK(yc_md_anchor_line(doc, strlen(doc), "set-up-1") == 5);
    CHECK(yc_md_anchor_line(doc, strlen(doc), "other") == 7);
    CHECK(yc_md_anchor_line(doc, strlen(doc), "none") == -1);
}
