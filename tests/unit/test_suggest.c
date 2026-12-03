/* The completion list's pure part (syntax/suggest.c): what the caret is in, a file's habits, a heading's anchor. */
#include "unit.h"
#include "syntax/suggest.h"
#include "syntax/syntax.h"
#include <string.h>

static yc_suggest_ctx C;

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
}
