/* The completion list's pure part (syntax/suggest.c): what the caret is in, a file's habits, a heading's anchor. */
#include "unit.h"
#include "syntax/suggest.h"
#include "syntax/syntax.h"
#include "syntax/lint.h"
#include <stdlib.h>
#include <string.h>

static yb_suggest_ctx C;
static void links(void);

/* the context with the caret at the line's end (or at "|", taken out) */
static int ctx(const char *line, const char *name) {
    char buf[1024];
    const char *bar = strchr(line, '|');
    size_t n = strlen(line), caret = n;
    if (bar) { caret = (size_t)(bar - line); memcpy(buf, line, caret); strcpy(buf + caret, bar + 1); n--; }
    else strcpy(buf, line);
    yb_suggest_context(buf, n, caret, yb_syn_detect(name), &C);
    return C.kind;
}

void test_suggest(void) {
    /* words */
    CHECK(ctx("    total = siz", "a.py") == YB_SUG_WORD && !strcmp(C.prefix, "siz") && C.start == 12 && !C.in_string);
    CHECK(ctx("x = 12", "a.py") == YB_SUG_NONE);   /* a number */
    CHECK(ctx("int a; // ret", "a.c") == YB_SUG_WORD && C.in_comment && !strcmp(C.prefix, "ret"));
    CHECK(ctx("s = \"hel", "a.py") == YB_SUG_WORD && C.in_string && !strcmp(C.prefix, "hel"));
    CHECK(ctx("foo(", "a.c") == YB_SUG_WORD && !C.prefix[0]);
    CHECK(ctx("plain words he", "a.txt") == YB_SUG_WORD && !strcmp(C.prefix, "he"));
    CHECK(ctx("ab|cd", "a.c") == YB_SUG_WORD && !strcmp(C.prefix, "ab"));
    /* C's includes */
    CHECK(ctx("#include \"./ui/ed", "a.c") == YB_SUG_PATH && C.style == YB_PATH_INCLUDE && !C.bare && !strcmp(C.dir, "./ui/") && !strcmp(C.prefix, "ed") && C.start == 15);
    CHECK(ctx("  #  include \"base/u", "a.cpp") == YB_SUG_PATH && C.bare && !strcmp(C.dir, "base/") && !strcmp(C.prefix, "u"));
    CHECK(ctx("#include \"", "a.h") == YB_SUG_PATH && C.bare && !C.dir[0] && !C.prefix[0]);
    CHECK(ctx("#include <std", "a.c") == YB_SUG_NONE);
    CHECK(ctx("#include \"a.h\" // b", "a.c") == YB_SUG_WORD && C.in_comment);
    /* JavaScript, TypeScript */
    CHECK(ctx("import { a } from './li", "a.ts") == YB_SUG_PATH && C.style == YB_PATH_MODULE && !strcmp(C.dir, "./") && !strcmp(C.prefix, "li"));
    CHECK(ctx("const x = require(\"../x/y", "a.js") == YB_SUG_PATH && C.style == YB_PATH_MODULE && !strcmp(C.dir, "../x/"));
    CHECK(ctx("import './side", "a.js") == YB_SUG_PATH && C.style == YB_PATH_MODULE);
    CHECK(ctx("await import('./lazy", "a.ts") == YB_SUG_PATH);
    CHECK(ctx("import x from 'rea", "a.ts") == YB_SUG_NONE);   /* a package */
    CHECK(ctx("const p = './data/", "a.ts") == YB_SUG_PATH && C.style == YB_PATH_PLAIN && !strcmp(C.dir, "./data/") && !C.prefix[0]);
    /* Python */
    CHECK(ctx("from .pkg.mo", "a.py") == YB_SUG_PATH && C.style == YB_PATH_PYMOD && !strcmp(C.dir, "pkg/") && !strcmp(C.prefix, "mo") && C.start == 10);
    CHECK(ctx("from ..", "a.py") == YB_SUG_PATH && !strcmp(C.dir, "../") && !C.prefix[0]);
    CHECK(ctx("from ...a.b", "a.py") == YB_SUG_PATH && !strcmp(C.dir, "../../a/") && !strcmp(C.prefix, "b"));
    CHECK(ctx("from os import pa", "a.py") == YB_SUG_WORD);
    CHECK(ctx("open('./conf/se", "a.py") == YB_SUG_PATH && C.style == YB_PATH_PLAIN && !strcmp(C.prefix, "se"));
    /* Markdown */
    CHECK(ctx("See [the docs](docs/ed", "a.md") == YB_SUG_PATH && C.style == YB_PATH_LINK && C.bare && !strcmp(C.dir, "docs/") && !strcmp(C.prefix, "ed") && C.start == 20);
    CHECK(ctx("![pic](/img/lo", "a.md") == YB_SUG_PATH && C.rooted && !strcmp(C.dir, "/img/"));
    CHECK(ctx("[x](", "a.md") == YB_SUG_PATH && !C.dir[0] && !C.prefix[0]);
    CHECK(ctx("[x](#ins", "a.md") == YB_SUG_ANCHOR && !C.dir[0] && !strcmp(C.prefix, "ins") && C.start == 5);
    CHECK(ctx("[x](other.md#a", "a.md") == YB_SUG_ANCHOR && !strcmp(C.dir, "other.md") && !strcmp(C.prefix, "a"));
    CHECK(ctx("[x](https://exa", "a.md") == YB_SUG_NONE);
    CHECK(ctx("[id]: ./notes/to", "a.md") == YB_SUG_PATH && !strcmp(C.dir, "./notes/") && !strcmp(C.prefix, "to"));
    CHECK(ctx("[x](a.md) and more wor", "a.md") == YB_SUG_WORD && !strcmp(C.prefix, "wor"));
    CHECK(ctx("code `[x](no", "a.md") == YB_SUG_WORD && C.in_string);
    /* limits: a long path, a bad byte */
    char longp[700] = "#include \"./";
    memset(longp + 12, 'a', 600);
    longp[612] = 0;
    CHECK(ctx(longp, "a.c") == YB_SUG_NONE);
    CHECK(ctx("#include \"./a\\b", "a.c") == YB_SUG_NONE);

    /* habits */
    yb_suggest_habits h;
    const char *ts = "import a from './a.js'\nimport b from \"./b\"\nconst c = require('./c.js')\nimport d from 'pkg'\n";
    yb_suggest_habits_of(ts, strlen(ts), yb_syn_detect("x.ts"), &h);
    CHECK(h.js_ext == 2 && h.js_bare == 1);
    const char *c = "#include \"ui/a.h\"\n#include <stdio.h>\n#include \"./b.h\"\n#include \"base/c.h\"\n";
    yb_suggest_habits_of(c, strlen(c), yb_syn_detect("x.c"), &h);
    CHECK(h.nincludes == 2 && !strcmp(h.includes[0], "ui/a.h") && !strcmp(h.includes[1], "base/c.h"));

    /* anchors */
    char s[64];
    yb_md_slug("Hello, World!", s, sizeof s);
    CHECK(!strcmp(s, "hello-world"));
    yb_md_slug("词补全（lint 第 5 步）", s, sizeof s);
    CHECK(!strcmp(s, "词补全lint-第-5-步"));
    yb_md_slug("A_b-C", s, sizeof s);
    CHECK(!strcmp(s, "a_b-c"));
    CHECK(yb_md_slug("abcdef", s, 4) == 3 && !strcmp(s, "abc"));
    links();
}

static yb_link K;
static int link_at(const char *line, size_t col, const char *name) {   /* the link at col: its kind */
    yb_link_at(line, strlen(line), col, yb_syn_detect(name), &K);
    return K.kind;
}

static void links(void) {
    /* URLs anywhere; the end's punctuation left out, a ( of its own kept */
    CHECK(link_at("see https://example.com/a.", 8, "a.c") == YB_LINK_URL && !strcmp(K.target, "https://example.com/a") && K.start == 4);
    CHECK(link_at("x (https://en.wikipedia.org/wiki/C_(language)) y", 10, "a.txt") == YB_LINK_URL &&
          !strcmp(K.target, "https://en.wikipedia.org/wiki/C_(language)"));
    CHECK(link_at("see https://example.com", 2, "a.c") == YB_LINK_NONE);
    /* Markdown */
    const char *md = "Read [the guide](docs/guide.md#setup \"Guide\") and ![pic](img/a.png).";
    CHECK(link_at(md, 7, "a.md") == YB_LINK_PATH && K.style == YB_PATH_LINK && !strcmp(K.target, "docs/guide.md#setup") && K.start == 5);
    CHECK(link_at(md, 55, "a.md") == YB_LINK_PATH && !strcmp(K.target, "img/a.png"));
    CHECK(link_at(md, 1, "a.md") == YB_LINK_NONE);
    CHECK(link_at("[x](<my file.md>)", 2, "a.md") == YB_LINK_PATH && !strcmp(K.target, "my file.md"));
    CHECK(link_at("[x](https://a.b/c)", 2, "a.md") == YB_LINK_URL && !strcmp(K.target, "https://a.b/c"));
    CHECK(link_at("[x](#top)", 1, "a.md") == YB_LINK_PATH && !strcmp(K.target, "#top"));
    CHECK(link_at("[id]: ./notes/a.md", 10, "a.md") == YB_LINK_PATH && !strcmp(K.target, "./notes/a.md"));
    CHECK(link_at("[[nested] x](a.md)", 3, "a.md") == YB_LINK_PATH && !strcmp(K.target, "a.md"));
    /* code */
    CHECK(link_at("#include \"ui/x.h\"", 12, "a.c") == YB_LINK_PATH && K.style == YB_PATH_INCLUDE && K.bare && !strcmp(K.target, "ui/x.h"));
    CHECK(link_at("#include <stdio.h>", 12, "a.c") == YB_LINK_NONE);
    CHECK(link_at("import { a } from './lib.js'", 22, "a.ts") == YB_LINK_PATH && K.style == YB_PATH_MODULE && !strcmp(K.target, "./lib.js"));
    CHECK(link_at("import a from 'react'", 16, "a.ts") == YB_LINK_NONE);
    CHECK(link_at("from ..pkg.mod import x", 8, "a.py") == YB_LINK_PATH && K.style == YB_PATH_PYMOD && !strcmp(K.target, "..pkg.mod"));
    CHECK(link_at("open('./data/a.csv')", 9, "a.py") == YB_LINK_PATH && K.style == YB_PATH_PLAIN && !strcmp(K.target, "./data/a.csv"));
    CHECK(link_at("x = 'plain' // './no.c'", 7, "a.js") == YB_LINK_NONE);
    CHECK(link_at("y(); // './no.c'", 10, "a.c") == YB_LINK_NONE);
    /* split */
    char path[256], anchor[64];
    yb_link_split("docs/my%20guide.md?raw#Set-up", path, sizeof path, anchor, sizeof anchor);
    CHECK(!strcmp(path, "docs/my guide.md") && !strcmp(anchor, "Set-up"));
    yb_link_split("#top", path, sizeof path, anchor, sizeof anchor);
    CHECK(!path[0] && !strcmp(anchor, "top"));
    /* join */
    char j[256];
    CHECK(yb_path_join(j, sizeof j, "src/ui", "../base/./x.h") && !strcmp(j, "src/base/x.h"));
    CHECK(yb_path_join(j, sizeof j, "", "a/b") && !strcmp(j, "a/b"));
    CHECK(yb_path_join(j, sizeof j, "src", "/docs/a.md") && !strcmp(j, "/docs/a.md"));   /* (a link from the root: its caller drops the /) */
    CHECK(!yb_path_join(j, sizeof j, "src", "../../x"));
    CHECK(yb_path_join(j, sizeof j, "/home/u/p/src", "../x.c") && !strcmp(j, "/home/u/p/x.c"));
    /* candidates */
    char (*c)[YB_SUG_PATH_MAX] = malloc(sizeof *c * YB_REF_CANDIDATES);
    int n = yb_ref_candidates(YB_PATH_MODULE, "web", "./lib.js", c, YB_REF_CANDIDATES);
    bool ts = false;
    for (int i = 0; i < n; i++) ts |= !strcmp(c[i], "web/lib.ts");
    CHECK(n > 10 && !strcmp(c[0], "web/lib.js") && ts);
    n = yb_ref_candidates(YB_PATH_PYMOD, "src/app", "..pkg.mod", c, YB_REF_CANDIDATES);
    CHECK(n == 4 && !strcmp(c[0], "src/pkg/mod.py") && !strcmp(c[2], "src/pkg/mod/__init__.py"));
    n = yb_ref_candidates(YB_PATH_PYMOD, "src", ".util", c, YB_REF_CANDIDATES);
    CHECK(n == 4 && !strcmp(c[0], "src/util.py"));
    n = yb_ref_candidates(YB_PATH_LINK, "docs", "../README.md", c, YB_REF_CANDIDATES);
    CHECK(n == 1 && !strcmp(c[0], "README.md"));
    CHECK(yb_ref_candidates(YB_PATH_LINK, "", "../x", c, YB_REF_CANDIDATES) == 0);
    free(c);
    /* a heading's line, by its anchor */
    const char *doc = "# Title\n\nText\n## Set up\nx\n## Set up\n\nOther\n-----\n";
    CHECK(yb_md_anchor_line(doc, strlen(doc), "set-up") == 3);
    CHECK(yb_md_anchor_line(doc, strlen(doc), "set-up-1") == 5);
    CHECK(yb_md_anchor_line(doc, strlen(doc), "other") == 7);
    CHECK(yb_md_anchor_line(doc, strlen(doc), "none") == -1);
}
