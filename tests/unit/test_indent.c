/* Indent detection (text/indent.c): Winc's cases (https://github.com/DEEIX-AI/Winc,
 * crates/winc-core/src/text/indent/tests.rs, Apache-2.0). */
#include "unit.h"
#include "text/text.h"
#include <string.h>

static int guess(const char *s) {
    yc_text *t = yc_text_new(s, strlen(s), false);
    int r = yc_indent_detect(t);
    yc_text_free(t);
    return r;
}

void test_indent(void) {
    CHECK(guess("fn main() {\n    if x {\n        y();\n    }\n}\n") == 4);
    CHECK(guess("a:\n  b:\n    c: 1\n  d: 2\n") == 2);
    CHECK(guess("func main() {\n\tif x {\n\t\ty()\n\t}\n}\n") == -1);
    CHECK(guess("a\nb\n\nc\n") == 0 && guess("") == 0);
    CHECK(guess("class A:\n    def f(self):\n        if x:\n            pass\nprint()\n") == 4);   /* back two levels at once */
    CHECK(guess("/**\n * doc\n * more\n */\nfn a() {\n\n  b();\n  if c {\n    d();\n  }\n}\n") == 2);
    CHECK(guess("items:\n   - a\n   - b\n") == 3);   /* one level only: its width */
}
