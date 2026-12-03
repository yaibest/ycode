/* Typing helpers (syntax/editing.c): auto-closing pairs and what Return continues. */
#include "unit.h"
#include "syntax/editing.h"
#include "syntax/syntax.h"
#include <string.h>

/* the caret at "|" (taken out) */
static int pair(char c, const char *line, const char *name, char *close) {
    char buf[256];
    const char *bar = strchr(line, '|');
    size_t col = (size_t)(bar - line);
    memcpy(buf, line, col);
    strcpy(buf + col, bar + 1);
    return yc_pair_typed(c, buf, strlen(buf), col, yc_syn_detect(name), close);
}

static yc_enter E;
static void enter(const char *line, const char *name) {
    char buf[256];
    const char *bar = strchr(line, '|');
    size_t col = bar ? (size_t)(bar - line) : strlen(line);
    memcpy(buf, line, col);
    strcpy(buf + col, bar ? bar + 1 : "");
    yc_enter_plan(buf, strlen(buf), col, yc_syn_detect(name), true, &E);
}

void test_editing(void) {
    char c;
    /* brackets: opened before nothing, a space, a closer; not before a word; a closer typed over */
    CHECK(pair('(', "foo|", "a.c", &c) == YC_PAIR_OPEN && c == ')');
    CHECK(pair('{', "if (x) |", "a.c", &c) == YC_PAIR_OPEN && c == '}');
    CHECK(pair('[', "a(|)", "a.js", &c) == YC_PAIR_OPEN && c == ']');
    CHECK(pair('(', "|foo", "a.c", &c) == YC_PAIR_PLAIN);
    CHECK(pair(')', "f(|)", "a.c", &c) == YC_PAIR_OVER);
    CHECK(pair(')', "f(|", "a.c", &c) == YC_PAIR_PLAIN);
    CHECK(pair('(', "x = \"a|\"", "a.c", &c) == YC_PAIR_PLAIN);   /* in a string */
    CHECK(pair('(', "// see |", "a.c", &c) == YC_PAIR_PLAIN);     /* in a comment */
    /* quotes: the language's own; not after a letter; over its own closer */
    CHECK(pair('"', "x = |", "a.c", &c) == YC_PAIR_OPEN && c == '"');
    CHECK(pair('"', "x = \"abc|\"", "a.c", &c) == YC_PAIR_OVER);
    CHECK(pair('"', "x = \"abc|", "a.c", &c) == YC_PAIR_PLAIN);   /* closing one typed */
    CHECK(pair('\'', "x = |", "a.py", &c) == YC_PAIR_OPEN && c == '\'');
    CHECK(pair('\'', "don|", "a.py", &c) == YC_PAIR_PLAIN);
    CHECK(pair('\'', "It is |", "a.md", &c) == YC_PAIR_PLAIN);   /* Markdown: apostrophes */
    CHECK(pair('`', "use |", "a.md", &c) == YC_PAIR_OPEN && c == '`');
    CHECK(pair('`', "x = |", "a.ts", &c) == YC_PAIR_OPEN);
    CHECK(pair('"', "x = |", "a.txt", &c) == YC_PAIR_PLAIN);   /* plain text: no quotes */
    CHECK(yc_pair_closer('(', yc_syn_detect("a.c")) == ')' && yc_pair_closer('\'', yc_syn_detect("a.md")) == 0);
    CHECK(yc_pair_empty("f()", 3, 2, yc_syn_detect("a.c")) && yc_pair_empty("\"\"", 2, 1, yc_syn_detect("a.c")));
    CHECK(!yc_pair_empty("f(x)", 4, 2, yc_syn_detect("a.c")) && !yc_pair_empty("()", 2, 0, yc_syn_detect("a.c")));

    /* Return: indent after an opener; a pair split */
    enter("int f() {", "a.c");
    CHECK(E.indent && !E.split && !E.prefix[0]);
    enter("int f() {|}", "a.c");
    CHECK(E.indent && E.split);
    enter("call(|)", "a.js");
    CHECK(E.indent && E.split);
    enter("def f():", "a.py");
    CHECK(E.indent);
    enter("x = 1", "a.py");
    CHECK(!E.indent && !E.prefix[0] && !E.end);
    enter("s = \"a {|\"", "a.c");
    CHECK(!E.indent);
    /* comments */
    enter("    // a note", "a.c");
    CHECK(!strcmp(E.prefix, "// "));
    enter("/// doc", "a.rs");
    CHECK(!strcmp(E.prefix, "/// "));
    enter("# note", "a.py");
    CHECK(!strcmp(E.prefix, "# "));
    enter("    //   ", "a.c");
    CHECK(E.end && E.end_from == 4 && E.end_len == 5);
    enter("#!/bin/sh", "a.sh");
    CHECK(!E.prefix[0]);
    enter("/**", "a.c");
    CHECK(!strcmp(E.prefix, " * ") && !strcmp(E.close, " */"));
    enter("/* a long", "a.c");
    CHECK(!strcmp(E.prefix, " * ") && !E.close[0]);
    enter(" * more", "a.c");
    CHECK(!strcmp(E.prefix, "* "));
    enter(" */", "a.c");
    CHECK(!E.prefix[0]);
    enter("x(); /* done */", "a.c");
    CHECK(!E.prefix[0]);
    /* Markdown */
    enter("- item", "a.md");
    CHECK(!strcmp(E.prefix, "- "));
    enter("  2. second", "a.md");
    CHECK(!strcmp(E.prefix, "3. "));
    enter("- [x] done", "a.md");
    CHECK(!strcmp(E.prefix, "- [ ] "));
    enter("> quoted", "a.md");
    CHECK(!strcmp(E.prefix, "> "));
    enter("- ", "a.md");
    CHECK(E.end && E.end_from == 0 && E.end_len == 2);
    enter("plain text", "a.md");
    CHECK(!E.prefix[0] && !E.end);
    enter("|- item", "a.md");
    CHECK(!E.prefix[0]);
}
