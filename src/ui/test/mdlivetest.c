/* The self test of the Markdown preview edited as it looks (YCODE_SELFTEST_MDLIVE; editor/mdlive.c): cases, each a text,
 * what is done to it with the pointer and the keys as a person does, and the text and the caret after ("‸" in `want`).
 * A script is lines of: click WORDS (before them), click+ WORDS (after them), dbl WORDS, tri WORDS, drag WORDS > WORDS,
 * type TEXT, ime TEXT (composing), key NAME [times], cmd N (UI_MD_*), wait N, shot NAME, put TEXT (the
 * clipboard, one of the test's own), html TEXT (its HTML), png (a picture on it), list N (rows of the "/" list), bar 0|1 (the
 * toolbar shows), mark N (its button clicked), wrote (the core has written the picture).
 * "\n" in TEXT is a line's end. YCODE_MDLIVE_CASE=<names, commas between>: those; "1/3": the first third of them (three runs side by side). */
#include "ui/ui_internal.h"
#include "ui/editor/mdview.h"
#include "ui/test/selftest.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *name, *text, *script, *want; } live_case;

#define LONG "@"   /* eighty sections (made at the start) */
static const live_case CASES[] = {
    { "type", "# Title\n\nHello world.\n", "click world\ntype big ", "# Title\n\nHello big ‸world.\n" },
    { "cjk", "你好，世界。\n", "click 世界\ntype 新", "你好，新‸世界。\n" },
    { "bold", "a **bold** word\n", "click old\nshot live-bold\ntype x", "a **bx‸old** word\n" },
    { "marks", "a **bold** word\n", "click+ a\nkey right 2\nkey right\ntype x", "a **x‸bold** word\n" },
    { "arrows", "one\n\ntwo\n\n- three\n- four\n", "click+ one\nkey right\ntype A\nkey down\ntype B\nkey down\nkey end\ntype C", "one\n\nAtwo\n\n- Bthree\n- fourC‸\n" },
    { "up", "one\n\ntwo\n\n> three\n", "click+ three\nkey up\nkey home\ntype A\nkey up\nkey end\ntype B", "oneB‸\n\nAtwo\n\n> three\n" },
    { "select", "Hello world.\n\nNext one.\n", "drag world > one\nshot live-select\ntype X", "Hello X‸one.\n" },
    { "word", "Hello **big** world.\n", "dbl big\ntype small", "Hello **small‸** world.\n" },
    { "para", "- first item\n- second item\n", "tri second\ntype new", "- first item\n- new‸\n" },
    { "shift", "abcdef\n", "click+ ab\nkey shift+right 2\ntype X", "abX‸ef\n" },
    { "undo", "abc\n", "click+ abc\ntype d\nkey cmd+z", "abc‸\n" },
    { "copy", "a **b** c\n\nd\n", "drag a > c\nkey cmd+c\nclick+ d\nkey cmd+v", "a **b** c\n\nda **b** ‸\n" },
    { "backspace", "abc def\n", "click+ abc\nkey backspace\nkey delete", "ab‸def\n" },
    { "ime", "中文\n", "click+ 中\nime ni hao\nshot live-ime\nime \ntype 你好", "中你好‸文\n" },
    { "heading", "# Title\n\ntext\n", "click+ Title\nshot live-heading\ntype !", "# Title!‸\n\ntext\n" },
    { "code", "text\n\n```c\nint x;\nint y;\n```\n\nend\n", "click+ int x\ntype 1\nshot live-code\nkey down\ntype 2", "text\n\n```c\nint x1;\nint y;2‸\n```\n\nend\n" },
    { "task", "- [ ] one\n- [x] two\n", "box 0\nbox 1", "- [x] one\n- [ ] two\n" },
    /* step 2: writing */
    { "enter", "Hello world.\n\nNext.\n", "click world\nkey enter\ntype A", "Hello \n\nA‸world.\n\nNext.\n" },
    { "enter-end", "One.\n", "click+ One.\nkey enter\ntype Two.\nkey enter\ntype 三。", "One.\n\nTwo.\n\n三。‸\n" },
    { "enter-list", "- one\n- two\n", "click+ one\nkey enter\ntype new\nshot live-list", "- one\n- new‸\n- two\n" },
    { "enter-ordered", "1. one\n2. two\n", "click+ one\nkey enter\ntype new", "1. one\n2. new‸\n3. two\n" },
    { "enter-task", "- [x] one\n", "click+ one\nkey enter\ntype new", "- [x] one\n- [ ] new‸\n" },
    { "enter-out", "- one\n", "click+ one\nkey enter\nkey enter\ntype text", "- one\n\ntext‸\n" },
    { "enter-quote", "> one\n", "click+ one\nkey enter\ntype two", "> one\n>\n> two‸\n" },
    { "enter-heading", "# One\n", "click+ One\nkey enter\ntype text", "# One\n\ntext‸\n" },
    { "break", "one\n", "click+ one\nkey shift+enter\ntype two", "one  \ntwo‸\n" },
    { "back-list", "text\n\n- one\n", "click one\nkey backspace\ntype X", "text\n\nX‸one\n" },
    { "back-heading", "# One\n", "click One\nkey backspace 2\ntype X", NULL },
    { "back-join", "one\n\ntwo\n", "click two\nkey backspace\ntype X", "oneX‸two\n" },
    { "delete-join", "one\n\ntwo\n", "click+ one\nkey delete\ntype X", "oneX‸two\n" },
    { "tab", "- one\n- two\n", "click+ two\nkey tab\ntype X\nkey enter\ntype three\nkey shift+tab", "- one\n  - twoX\n- three‸\n" },
    { "tab-text", "one\n", "click one\nkey tab\ntype X", "X‸one\n" },
    { "task-typed", "one\n", "click+ one\nkey enter\ntype [] do it", "one\n\n- [ ] do it‸\n" },
    { "fence", "one\n", "click+ one\nkey enter\ntype ```c\nkey enter\ntype int x;\nkey cmd+enter\ntype after", "one\n\n```c\nint x;\n```\n\nafter‸\n" },
    { "fence-down", "```c\nint x;\n```\n", "click+ int x;\nkey down 3\ntype after", "```c\nint x;\n```\n\nafter‸\n" },
    { "tick", "- [ ] one\n", "click+ one\nkey cmd+enter", "- [x] one‸\n" },
    { "bold-key", "Hello big world.\n", "dbl big\nkey cmd+b\nshot live-bold-key", "Hello **big‸** world.\n" },
    { "bold-off", "Hello **big** world.\n", "dbl big\nkey cmd+b", "Hello big‸ world.\n" },
    { "italic-none", "Hello \n", "click+ Hello\nkey end\nkey cmd+i\ntype big\nkey cmd+i\ntype !", NULL },
    { "code-key", "Hello big world.\n", "dbl big\nkey cmd+shift+e", "Hello `big‸` world.\n" },
    { "link-key", "Hello big world.\n", "dbl big\nkey cmd+k\ntype https://a.b", "Hello [big](https://a.b‸) world.\n" },
    { "lang-new", "one\n\n", "click+ one\nkey enter\ntype /code\nkey enter\nlangs 1\nshot live-lang\ntype pyth\nkey enter\nlangs 0\ntype x = 1", "one\n\n```python\nx = 1‸\n```\n" },
    { "lang-esc", "one\n\n", "click+ one\nkey enter\ntype /code\nkey enter\nlangs 1\nkey esc\nlangs 0\nwait 3\ntype x", "one\n\n```\nx‸\n```\n" },
    { "lang-other", "```js\nab\n```\n", "click+ a\nwait 25\ntool 4\nlangs 1\ntype foolang\nkey enter\nlangs 0\nwait 3\ntype X", "```foolang\naX‸b\n```\n" },
    { "lang-hover", "one\n\n```js\nab\n```\n", "hover ab\nshot live-lang-hover\ntool 4\nlangs 1\nkey down 2\nkey up\ntype rs\nkey enter\nlangs 0\nwait 3\ntype X", "one\n\n```rust\nX‸ab\n```\n" },
    { "table-row", "| a | b |\n| --- | --- |\n| c | d |\n", "hover c\nwait 10\nshot live-table-tools\ntool 0\nwait 5\ntype x", "| a | b |\n| --- | --- |\n| c | d |\n| x‸ |  |\n" },
    { "table-row-head", "# T\n\n| a | b |\n| --- | --- |\n| c | d |\n\n## Next\n\nwords\n", "hover c\nwait 10\ntool 0\nwait 5\nshot live-table-head\ntype x", "# T\n\n| a | b |\n| --- | --- |\n| c | d |\n| x‸ |  |\n\n## Next\n\nwords\n" },
    { "table-row-twice", "# T\n\n| a | b |\n| --- | --- |\n| c | d |\n\n## Next\n\nwords\n", "click+ d\nwait 10\ntool 0\nwait 40\ntool 0\nwait 40\ntool 0\nwait 5\ntype x", "# T\n\n| a | b |\n| --- | --- |\n| c | d |\n|  |  |\n|  |  |\n| x‸ |  |\n\n## Next\n\nwords\n" },
    { "table-row-deep", "# T\n\nA line **bold** and `code`.\n\n## One\n\n- x\n- y\n- [ ] z\n- [x] w\n\n## Two\n\n| what | how |\n| --- | --- |\n| next | qqq |\n| new | last |\n\n## Next\n\nIn the line below.\n\n> [!NOTE]\n> Paste here.\n\n```c\nint main(void) { return 0; }\n```\n", "click+ qqq\nwait 10\ntool 0\nwait 40\ntool 0\nwait 5\nshot live-table-deep\ntype x", "# T\n\nA line **bold** and `code`.\n\n## One\n\n- x\n- y\n- [ ] z\n- [x] w\n\n## Two\n\n| what | how |\n| --- | --- |\n| next | qqq |\n| new | last |\n|  |  |\n| x‸ |  |\n\n## Next\n\nIn the line below.\n\n> [!NOTE]\n> Paste here.\n\n```c\nint main(void) { return 0; }\n```\n" },
    { "table-row-cjk", "# T\n\n点这一行 **bold** and `code`.\n\n## One\n\n- x\n- y\n- [ ] z\n- [x] w\n\n## Two\n\n| 功能 | how |\n| --- | --- |\n| next | 按 qqq |\n| new | 在最后一格按 Tab |\n\n## Next\n\nIn the line below.\n\n> [!NOTE]\n> Paste here.\n\n```c\nint main(void) { return 0; }\n```\n", "click+ qqq\nwait 10\ntool 0\nwait 40\ntool 0\nwait 5\nshot live-table-cjk\ntype x", "# T\n\n点这一行 **bold** and `code`.\n\n## One\n\n- x\n- y\n- [ ] z\n- [x] w\n\n## Two\n\n| 功能 | how |\n| --- | --- |\n| next | 按 qqq |\n| new | 在最后一格按 Tab |\n|  |  |\n| x‸ |  |\n\n## Next\n\nIn the line below.\n\n> [!NOTE]\n> Paste here.\n\n```c\nint main(void) { return 0; }\n```\n" },
    { "table-row-far", "para 0.\n\n## H0\n\npara 1.\n\n## H1\n\npara 2.\n\n## H2\n\npara 3.\n\n## H3\n\npara 4.\n\n## H4\n\npara 5.\n\n## H5\n\npara 6.\n\n## H6\n\npara 7.\n\n## H7\n\npara 8.\n\n## H8\n\npara 9.\n\n## H9\n\npara 10.\n\n## H10\n\npara 11.\n\n## H11\n\npara 12.\n\n## H12\n\npara 13.\n\n## H13\n\n| what | how |\n| --- | --- |\n| next | qqq |\n| new | last |\n\n## Next\n\nIn the line below.\n\n> [!NOTE]\n> Paste here.\n\n```c\nint main(void) { return 0; }\n```\n", "press 60 50\nkey cmd+down\nwait 60\nclick+ qqq\nwait 10\ntool 0\nwait 40\ntool 0\nwait 5\nshot live-table-far\ntype x", "para 0.\n\n## H0\n\npara 1.\n\n## H1\n\npara 2.\n\n## H2\n\npara 3.\n\n## H3\n\npara 4.\n\n## H4\n\npara 5.\n\n## H5\n\npara 6.\n\n## H6\n\npara 7.\n\n## H7\n\npara 8.\n\n## H8\n\npara 9.\n\n## H9\n\npara 10.\n\n## H10\n\npara 11.\n\n## H11\n\npara 12.\n\n## H12\n\npara 13.\n\n## H13\n\n| what | how |\n| --- | --- |\n| next | qqq |\n| new | last |\n|  |  |\n| x‸ |  |\n\n## Next\n\nIn the line below.\n\n> [!NOTE]\n> Paste here.\n\n```c\nint main(void) { return 0; }\n```\n" },
    { "table-col", "| a | b |\n| --- | --- |\n| c | d |\n", "click+ c\ntool 1\nwait 5\ntype x", "| a | b | x‸ |\n| --- | --- |---|\n| c | d |  |\n" },
    { "table-row-menu", "| a | b |\n| --- | --- |\n| c | d |\n| e | f |\n", "hover e\ntool 2\nwait 5\nshot live-table-menu\nkey down\nkey enter\nwait 5\ntype x", "| a | b |\n| --- | --- |\n| c | d |\n| x‸ |  |\n| e | f |\n" },
    { "table-col-menu", "| a | b |\n| --- | --- |\n| c | d |\n", "hover d\ntool 3\nwait 5\nkey down\nkey enter\nwait 5\ntype x", "| a | x‸ | b |\n| --- |---| --- |\n| c |  | d |\n" },
    { "undo-enter", "- one\n- two\n", "click+ one\nkey enter\nkey cmd+z", "- one‸\n- two\n" },
    { "cmd-heading", "one\n", "click+ one\ncmd 8", "## one‸\n" },
    { "cmd-table", "one\n", "click+ one\ncmd 18\ntype a\nkey tab\ntype b\nshot live-table-new", "one\n\n| a | b‸ |  |\n| --- | --- | --- |\n|  |  |  |\n|  |  |  |\n" },
    { "cmd-code", "one\ntwo\n\nthree\n", "drag one > three\ncmd 17\nlangs 1\ntype c\nkey enter", "```c\n‸one\ntwo\n\n```\nthree\n" },
    /* step 3: tables */
    { "cell", "| name | n |\n| --- | --: |\n| ab   | 12 |\n| c | 3 |\n", "click+ ab\ntype X\nshot live-table\nkey tab\ntype 7", "| name | n |\n| --- | --: |\n| abX   | 7‸ |\n| c | 3 |\n" },
    { "cell-bar", "| a | b |\n| --- | --- |\n| c | d |\n", "click+ c\ntype |x", "| a | b |\n| --- | --- |\n| c\\|x‸ | d |\n" },
    { "cell-ends", "| a | b |\n| --- | --- |\n| c | d |\n", "click d\nkey backspace\nkey right\nkey delete 2\ntype X", "| a | b |\n| --- | --- |\n| c | dX‸ |\n" },
    { "cell-enter", "| a | b |\n| --- | --- |\n| c | d |\n", "click+ d\nkey enter\ntype X", "| a | b |\n| --- | --- |\n| c | d |\n|  | X‸ |\n" },
    { "cell-row", "| a | b |\n| --- | --- |\n| c | d |\n| e | f |\n", "click+ d\nkey cmd+shift+backspace", "| a | b |\n| --- | --- |\n| e | ‸f |\n" },
    { "cell-paste", "| a | b |\n| --- | --- |\n| c | d |\n", "click+ c\nput x\\ny|z\nkey cmd+v", "| a | b |\n| --- | --- |\n| cx y\\|z‸ | d |\n" },
    /* step 4: "/", the toolbar, pasting */
    { "slash", "one\n", "click+ one\nkey enter\ntype /\nlist 22\nshot live-slash\ntype bt\nlist 3\nkey down\nkey enter\ntype X", "one\n\n## X‸\n" },
    { "slash-undo", "one\n", "click+ one\ntype  /table\nlist 1\nkey enter\nkey cmd+z", "one /table‸\n" },
    { "slash-block", "one\n", "click+ one\ntype  /table\nkey enter\ntype a", "one \n\n| a‸ |  |  |\n| --- | --- | --- |\n|  |  |  |\n|  |  |  |\n" },
    { "slash-esc", "one\n", "click+ one\ntype  /h1\nlist 1\nkey esc\nlist 0\ntype 2", "one /h12‸\n" },
    { "slash-none", "one\n", "click+ one\ntype  /usr\nlist 0\nkey enter\ntype a/b\nlist 0", "one /usr\n\na/b‸\n" },
    { "slash-cjk", "one\n", "click+ one\nkey enter\ntype 、biaoge\nlist 1\nkey tab\ntype a", "one\n\n| a‸ |  |  |\n| --- | --- | --- |\n|  |  |  |\n|  |  |  |\n" },
    { "slash-note", "one\n", "click+ one\nkey enter\ntype /warning\nkey enter\ntype hot\nshot live-note", "one\n\n> [!WARNING]\n> hot‸\n" },
    { "bar", "Hello big world.\n", "dbl big\nbar 1\nshot live-bar\nmark 0\nbar 1\nshot live-bar-on\nmark 1\ntype X\nbar 0", "Hello ***X‸*** world.\n" },
    { "bar-keys", "Hello big world.\n", "click big\nkey shift+right 3\nwait 20\nbar 0", "Hello big‸ world.\n" },
    { "paste-url", "see the docs now\n", "put https://a.b/c\ndbl docs\nkey cmd+v", "see the [docs](https://a.b/c)‸ now\n" },
    { "paste-pic-url", "one\n", "put https://a.b/c.png?x=1\nclick+ one\nkey enter\nkey cmd+v\ntype X", NULL },
    { "paste-tsv", "one two\n", "put a\\tb\\n1\\t2\nclick+ one\nkey cmd+v", "one\n\n| a | b |\n| --- | --- |\n| 1 | 2 |‸\n\ntwo\n" },
    { "paste-html", "one two\n", "put big link\nhtml <p><b>big</b> <a href='https://a.b'>link</a></p>\nclick two\nkey cmd+v", "one **big** [link](https://a.b)‸two\n" },
    { "paste-html-block", "one two\n", "put T a b\nhtml <h2>T</h2><ul><li>a</li><li>b</li></ul>\nclick two\nkey cmd+v\nkey cmd+z\nkey cmd+v", "one\n\n## T\n\n- a\n- b‸\n\ntwo\n" },
    { "paste-plain", "one two\n", "put x y\nhtml <span>x y</span>\nclick two\nkey cmd+v", "one x y‸two\n" },
    { "paste-code", "```\nab\n```\n", "put https://a.b\nhtml <b>x</b>\nclick+ a\nkey cmd+v", "```\nahttps://a.b‸b\n```\n" },
    { "paste-picture", "one\n", "png\nclick+ one\nkey enter\nkey cmd+v\nwrote\nshot live-picture", NULL },
    /* the view: links, a long text, what is no text */
    { "link-open", "see [docs](https://a.b/c) now\n", "click ocs\nlinks 1", NULL },
    { "link-caret", "see [docs](https://a.b/c) now\n", "click+ see\nkey right 4\nwait 20\nclick cs\nlinks 0\ntype X", "see [doX‸cs](https://a.b/c) now\n" },
    { "off", "# Title\n\nSome **bold** and `code`, a [link](https://a.b).\n\n- [ ] a task\n- one\n\n> [!NOTE]\n> a note\n\n| a | b |\n| --- | --- |\n| c | d |\n\n```c\nint x;\n```\n",
      "key esc\nwait 20\nshot live-shown-on\nlive 0\nwait 20\nshot live-shown-off\npress 60 20\ntype X\nlive 1", "# Title\n\nSome **bold** and `code`, a [link](https://a.b).\n\n- [ ] a task\n- one\n\n> [!NOTE]\n> a note\n\n| a | b |\n| --- | --- |\n| c | d |\n\n```c\nint x;\n```\n" },
    { "esc", "one\n", "click+ one\nkey esc\ntype X", "one\n" },
    { "below", "one\n\ntwo\n", "press 50 90\ntype X", "one\n\ntwoX‸\n" },
    { "margin", "one\n\ntwo\n", "click two\nkey up\nkey home\ntype X", "X‸one\n\ntwo\n" },
    { "disk", "one\n\ntwo\n", "click+ one\ntype X\nkey cmd+s\nwait 60\ndisk oneX\\n\\ntwo\\n\\nthree\\n\nwait 60\ntype Y", "oneXY‸\n\ntwo\n\nthree\n" },
    { "long-page", LONG, "click words 1.\nkey pagedown 3\nwait 5\nseen\nkey pageup 3\nwait 5\nseen\ntype X", NULL },
    { "long-ends", LONG, "click words 1.\nkey cmd+down\nwait 5\nseen\ntype X\nwait 5\nseen\nkey cmd+up\nwait 5\nseen\nkey cmd+z\nwait 5\nseen", NULL },
    { "long-down", LONG, "click words 1.\nkey down 40\nwait 20\nseen\nkey up 10\nwait 5\nseen\nkey enter\nseen", NULL },
    { "long-above", LONG, "click words 3.\nwait 40\nabove\nwait 5\nsteady", NULL },
    { "long-pull", LONG, "pull words 1.\nsel 600", NULL },
    { "ends", "one\n\ntwo\n", "click one\nkey cmd+down\ntype A\nkey cmd+up\ntype B", "B‸one\n\ntwoA\n" },
    { "wrap", "one two three four five six seven eight nine ten one two three four five six seven eight nine ten one two three four five six seven eight nine ten one two three four five six seven eight nine ten\n",
      "click one\nkey end\ntype X\nkey home\ntype Y", NULL },
};
#define NCASES ((int)(sizeof CASES / sizeof CASES[0]))

/* a clipboard of the test's own: the system's is the person's */
static char *clip;
static void clip_set(void *u, const char *s) { (void)u; free(clip); clip = yb_strdup(s); }
static const char *clip_get(void *u) { (void)u; return clip ? clip : ""; }

static struct { int i, phase, wait, done, bad; const char *at; double since, step; int times, links; float y; } T;

static bool find_words(const char *s, size_t n, const char *line, size_t len, bool after, size_t *at) {
    for (size_t i = 0; i + len <= n; i++) if (!memcmp(s + i, line, len)) { *at = after ? i + len : i; return true; }
    return false;
}

static void unescape(char *out, size_t cap, const char *s, size_t n) {
    size_t k = 0;
    for (size_t i = 0; i < n && k + 1 < cap; i++) {
        if (s[i] == '\\' && i + 1 < n && s[i + 1] == 'n') { out[k++] = '\n'; i++; }
        else if (s[i] == '\\' && i + 1 < n && s[i + 1] == 't') { out[k++] = '\t'; i++; }
        else out[k++] = s[i];
    }
    out[k] = 0;
}

static struct { int key, mods; char text[8]; } keys[256];
static int nkeys;
static void push_key(int key, int mods, const char *text) {
    if (nkeys == 256) return;
    keys[nkeys].key = key; keys[nkeys].mods = mods;
    yb_snprintf(keys[nkeys++].text, sizeof keys[0].text, "%s", text ? text : "");
}
static void send_keys(cui_ctx *ui) {   /* before the frame is built: the keyboard as after the last one, when a person's keys come */
    ui_mdlive_test_keyboard();
    for (int i = 0; i < nkeys; i++) {
        if (!keys[i].key) { cui_input_text(ui, keys[i].text); continue; }
        cui_input_key(ui, (cui_key)keys[i].key, true, keys[i].mods);
        cui_input_key(ui, (cui_key)keys[i].key, false, keys[i].mods);
    }
    nkeys = 0;
}

static bool press_key(cui_ctx *ui, const char *name, size_t n) {
    static const struct { const char *name; int key; } KEYS[] = {
        { "left", CUI_KEY_LEFT }, { "right", CUI_KEY_RIGHT }, { "up", CUI_KEY_UP }, { "down", CUI_KEY_DOWN }, { "home", CUI_KEY_HOME }, { "end", CUI_KEY_END },
        { "enter", CUI_KEY_ENTER }, { "tab", CUI_KEY_TAB }, { "backspace", CUI_KEY_BACKSPACE }, { "delete", CUI_KEY_DELETE }, { "esc", CUI_KEY_ESCAPE },
        { "pagedown", CUI_KEY_PAGE_DOWN }, { "pageup", CUI_KEY_PAGE_UP },
    };
    int mods = 0;
    for (;;) {
        if (n > 4 && !memcmp(name, "cmd+", 4)) { mods |= CUI_MOD_PRIMARY; name += 4; n -= 4; }
        else if (n > 6 && !memcmp(name, "shift+", 6)) { mods |= CUI_MOD_SHIFT; name += 6; n -= 6; }
        else if (n > 4 && !memcmp(name, "alt+", 4)) { mods |= CUI_MOD_ALT; name += 4; n -= 4; }
        else break;
    }
    int key = CUI_KEY_NONE;
    for (size_t i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++) if (strlen(KEYS[i].name) == n && !memcmp(KEYS[i].name, name, n)) key = KEYS[i].key;
    if (n == 1 && name[0] >= 'a' && name[0] <= 'z') key = CUI_KEY_A + (name[0] - 'a');
    if (key == CUI_KEY_NONE) return false;
    (void)ui;
    push_key(key, mods, NULL);
    return true;
}

static void point(cui_ctx *ui, cui_rect r) { cui_input_mouse_move(ui, r.x + 0.3f, r.y + r.h / 2); }

static int fail(const char *why, const char *line, size_t n) {
    ui_mdlive_state s;
    ui_mdlive_test(&s);
    size_t tn;
    char *t = kit_editor_text(&tn);
    fprintf(stderr, "selftest: mdlive FAIL %s: %s at \"%.*s\" (on=%d focused=%d caret=%zu): %s\n", CASES[T.i].name, why, (int)n, line, s.on, s.focused, s.caret, t ? t : "");
    free(t);
    T.bad++;
    T.phase = 9;
    return 0;
}

/* one line of the script; false: not finished (another frame) */
static bool step(cui_ctx *ui, const char *line, size_t n) {
    ui_mdlive_state s;
    bool open = ui_mdlive_test(&s);
    const char *sp = memchr(line, ' ', n), *arg = sp ? sp + 1 : line + n;
    size_t vn = sp ? (size_t)(sp - line) : n, an = (size_t)(line + n - arg);
    #define VERB(w) (vn == sizeof(w) - 1 && !memcmp(line, w, vn))
    size_t len = 0;
    char *text = NULL;
    if (VERB("click") || VERB("click+") || VERB("dbl") || VERB("tri") || VERB("drag")) {
        /* T.step: 0 the pointer goes there, 1 down, 2 up (again for 2 and 3 clicks) */
        const char *gt = VERB("drag") ? strstr(arg, " > ") : NULL;
        size_t wn = gt ? (size_t)(gt - arg) : an, at;
        text = kit_editor_text(&len);
        cui_rect r;
        int k = (int)T.step, clicks = VERB("dbl") ? 2 : VERB("tri") ? 3 : 1;
        if (k == 0 || (gt && k == 2)) {
            const char *w = k ? gt + 3 : arg;
            size_t wl = k ? (size_t)(line + n - w) : wn;
            if (!text || !find_words(text, len, w, wl, VERB("click+"), &at)) { free(text); fail("no such words", line, n); return true; }
            free(text);
            if (!ui_mdlive_test_where(ui, at, &r)) { if (++T.times > 60) { fail("not in view", line, n); return true; } return false; }
            if (VERB("dbl") || VERB("tri")) r.x += 3;
            point(ui, r);
            T.step++;
            return false;
        }
        free(text);
        if (k == 1) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); T.step++; if (!gt) T.step = 3; return false; }
        if (k == 3) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); T.step++; T.times = 0; T.step = 4; T.wait = 1; T.done++; if (T.done < clicks) { T.step = 1; return false; } T.done = 0; return false; }
        return true;
    }
    (void)open;
    if (VERB("type")) { char buf[256]; unescape(buf, sizeof buf, arg, an);
        for (size_t i = 0; buf[i];) {   /* a character at a time */
            size_t e = i + 1;
            while (((unsigned char)buf[e] & 0xC0) == 0x80) e++;
            char one[8];
            yb_snprintf(one, sizeof one, "%.*s", (int)(e - i), buf + i);
            if (one[0] == '\n') press_key(ui, "enter", 5); else push_key(0, 0, one);
            i = e;
        }
        return true; }
    if (VERB("ime")) { char buf[64]; yb_snprintf(buf, sizeof buf, "%.*s", (int)an, arg); cui_input_preedit(ui, buf, (int)an); T.wait = 2; return true; }
    if (VERB("key")) {
        const char *q = memchr(arg, ' ', an);
        int times = q ? atoi(q + 1) : 1;
        if (!press_key(ui, arg, q ? (size_t)(q - arg) : an)) { fail("no such key", line, n); return true; }
        return ++T.times >= times;
    }
    if (VERB("cmd")) { if (!ui_md_run(atoi(arg))) fail("nothing done", line, n); return true; }
    if (VERB("put")) { char buf[1024]; unescape(buf, sizeof buf, arg, an); cui_set_clipboard_text(ui, buf); return true; }
    if (VERB("html")) { char buf[2048]; unescape(buf, sizeof buf, arg, an); ui_mdpaste_test_clip(buf, NULL, 0); return true; }
    if (VERB("png")) {
        static const unsigned char P[] = { 0x89,'P','N','G','\r','\n',0x1a,'\n',0,0,0,13,'I','H','D','R',0,0,0,1,0,0,0,1,8,6,0,0,0,0x1f,0x15,0xc4,0x89,0,0,0,13,'I','D','A','T',
            0x78,0x9c,0x63,0xf8,0xcf,0xc0,0xf0,0x1f,0,5,0,1,0xff,0x89,0x99,0x3d,0x1d,0,0,0,0,'I','E','N','D',0xae,0x42,0x60,0x82 };
        clip_set(NULL, "");
        ui_mdpaste_test_clip(NULL, P, sizeof P);
        return true;
    }
    if (VERB("list") || VERB("bar")) {
        bool bar;
        cui_rect r;
        int rows = ui_mdinsert_test(&bar, -1, &r), want = atoi(arg);
        if (VERB("list") ? rows == want : bar == (want != 0)) return true;
        if (++T.times > 60) { fail(VERB("list") ? "another list" : bar ? "a toolbar" : "no toolbar", line, n); return true; }
        return false;
    }
    if (VERB("wrote")) {   /* (its link is in the text) */
        text = kit_editor_text(&len);
        bool in = text && strstr(text, ".png)");
        free(text);
        if (!in && ++T.times > 300) { fail("no picture", line, n); return true; }
        return in;
    }
    if (VERB("mark")) {
        bool bar;
        cui_rect r;
        if (T.step == 0) { ui_mdinsert_test(&bar, atoi(arg), &r); if (!bar || r.w <= 0) { if (++T.times > 60) { fail("no toolbar", line, n); return true; } return false; } cui_input_mouse_move(ui, r.x + r.w / 2, r.y + r.h / 2); T.step = 1; return false; }
        if (T.step == 1) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); T.step = 2; return false; }
        if (T.step == 2) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); T.step = 3; T.wait = 2; return false; }
        return true;
    }
    if (VERB("hover")) {   /* the pointer over words, the button up */
        size_t at;
        cui_rect r;
        text = kit_editor_text(&len);
        bool there = text && find_words(text, len, arg, an, false, &at);
        free(text);
        if (!there) { fail("no such words", line, n); return true; }
        if (!ui_mdlive_test_where(ui, at, &r)) { if (++T.times > 60) { fail("not in view", line, n); return true; } return false; }
        point(ui, r);
        T.wait = 3;
        return true;
    }
    if (VERB("tool")) {   /* a click on a button around the table or the code */
        cui_rect r;
        if (T.step == 0) {
            ui_mdtools_test(atoi(arg), &r);
            if (r.w <= 0) { if (++T.times > 60) { fail("no such button", line, n); return true; } return false; }
            cui_input_mouse_move(ui, r.x + r.w / 2, r.y + r.h / 2);
            T.step = 1; T.wait = 45;   /* (its tip is up by then) */
            return false;
        }
        if (T.step == 1) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); /* held as long as a hand does */ T.step = 2; T.wait = 8; return false; }
        if (T.step == 2) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); T.step = 3; T.wait = 2; return false; }
        return true;
    }
    if (VERB("langs")) {   /* the list of languages: open, or shut */
        cui_rect r;
        if ((ui_mdtools_test(-1, &r) > 0) == (atoi(arg) > 0)) { T.wait = 3; return true; }
        if (++T.times > 60) { fail("the list of languages", line, n); return true; }
        return false;
    }
    if (VERB("live")) { ui_pref_set(PREF_MD_LIVE, atoi(arg)); return true; }
    if (VERB("links")) { int f, miss; ui_links_test_counts(&f, &miss); if (f - T.links != atoi(arg)) { if (++T.times < 30) return false; fail("links opened", line, n); } return true; }
    if (VERB("seen")) { if (!s.seen) { if (++T.times < 30) return false; fail("the caret is out of view", line, n); } return true; }
    if (VERB("above")) {   /* three paragraphs put in at the text's start, as another program's change merged in */
        const char *more = "One more.\n\nAnother.\n\nA third one.\n\n";
        size_t k = strlen(more);
        T.y = s.y;
        kit_editor_doc_replace(14, 0, more, k, s.anchor + k, s.caret + k, false);
        return true;
    }
    if (VERB("steady")) { if (!s.seen || s.y < T.y - 2 || s.y > T.y + 2) { fprintf(stderr, "selftest: mdlive caret y %.1f was %.1f\n", s.y, T.y); fail("the caret's row moved", line, n); } return true; }
    if (VERB("sel")) { size_t d = s.caret > s.anchor ? s.caret - s.anchor : s.anchor - s.caret; if (d < (size_t)atoi(arg)) fail("a smaller selection", line, n); return true; }
    if (VERB("disk")) {   /* another program writes the file */
        char buf[1024], *p = yb_printf("%s/live.md", getenv("YCODE_SELFTEST"));
        unescape(buf, sizeof buf, arg, an);
        FILE *f = fopen(p, "wb");
        if (f) { fputs(buf, f); fclose(f); } else fail("no file", line, n);
        free(p);
        return true;
    }
    if (VERB("press")) {   /* at a part of the window, in hundredths */
        cui_vec2 w = cui_viewport_size(ui);
        if (T.step == 0) { const char *y = memchr(arg, ' ', an); cui_input_mouse_move(ui, w.x * (float)atoi(arg) / 100, w.y * (float)(y ? atoi(y) : 50) / 100); T.step = 1; return false; }
        if (T.step == 1) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); T.step = 2; return false; }
        if (T.step == 2) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); T.step = 3; T.wait = 2; return false; }
        return true;
    }
    if (VERB("pull")) {   /* pressed on the words, held under the window's end: the text comes along */
        cui_rect r;
        size_t at = 0;
        text = kit_editor_text(&len);
        bool in = text && find_words(text, len, arg, an, false, &at);
        free(text);
        if (T.step == 0) { if (!in || !ui_mdlive_test_where(ui, at, &r)) { if (++T.times > 60) { fail("not in view", line, n); return true; } return false; } point(ui, r); T.step = 1; return false; }
        if (T.step == 1) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); T.step = 2; T.times = 0; return false; }
        if (T.step == 2) { cui_vec2 w = cui_viewport_size(ui); cui_input_mouse_move(ui, w.x / 2, w.y - 2); if (++T.times < 90) return false; T.step = 3; }
        if (T.step == 3) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); T.step = 4; T.wait = 2; return false; }
        return true;
    }
    if (VERB("wait")) { T.wait = atoi(arg); return true; }
    if (VERB("shot")) {
        char name[64];
        if (T.times == 0) { yb_snprintf(name, sizeof name, "%.*s", (int)an, arg); selftest_shot(name); T.times = 1; return false; }
        return true;
    }
    if (VERB("box")) {
        cui_rect r;
        text = kit_editor_text(&len);
        size_t at = 0;
        int k = atoi(arg);
        for (size_t i = 0; i + 2 < len; i++) if (text[i] == '[' && text[i + 2] == ']' && k-- == 0) { at = i + 4; break; }
        free(text);
        if (T.step == 0) { if (!ui_mdlive_test_where(ui, at, &r)) return ++T.times > 60; cui_input_mouse_move(ui, r.x - 14, r.y + r.h / 2); T.step = 1; return false; }
        if (T.step == 1) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, true); T.step = 2; return false; }
        if (T.step == 2) { cui_input_mouse_button(ui, CUI_MOUSE_LEFT, false); T.step = 3; T.wait = 1; return false; }
        return true;
    }
    fail("no such line", line, n);
    return true;
}

static bool chosen(const char *only, int i) {
    if (!only) return true;
    if (only[0] >= '1' && only[0] <= '9' && only[1] == '/') return i % atoi(only + 2) == only[0] - '1';
    size_t n = strlen(CASES[i].name);
    for (const char *p = only; (p = strstr(p, CASES[i].name)); p += n) if ((p == only || p[-1] == ',') && (!p[n] || p[n] == ',')) return true;
    return false;
}

/* YCODE_MDLIVE_TOUR=<a file of paths, one a line>: each file's text shown, the caret put in its middle, some keys that only
 * move, a letter and its undo: every byte but the letter is as it was */
static int tour(cui_ctx *ui, const char *list) {
    static char *paths, *next, *was;
    static size_t n;
    static int phase, files, bad, warm, waited;
    if (warm++ < 20) return 0;   /* the preview shown first */
    ui_tab *tab = ui_tab_active();
    if (!paths) { size_t k; next = paths = yb_fs_read(list, 1 << 20, &k); if (!paths) return 1; }
    kit_editor_doc_info d;
    char *t;
    size_t tn;
    switch (phase) {
    case 0: {
        char *e = next ? strchr(next, '\n') : NULL;
        if (!e) { fprintf(stderr, "selftest: mdlive tour files=%d bad=%d\n", files, bad); fprintf(stderr, "selftest: mdlive cases=0 bad=%d\n", bad); return 1; }
        *e = 0;
        free(was);
        was = yb_fs_read(next, 1 << 20, &n);
        if (!was) { fprintf(stderr, "selftest: mdlive tour cannot read %s\n", next); bad++; next = e + 1; return 0; }
        if (kit_editor_doc_open(ui, tab->root, tab->path) <= 0) { *e = '\n'; return 0; }
        kit_editor_doc(&d);
        kit_editor_doc_replace(0, d.len, was, n, 0, 0, false);
        files++;
        ui_mdlive_test_reset();
        ui_mdlive_test_start(n / 2);
        md_live_refocus();
        fprintf(stderr, "selftest: mdlive tour %s\n", next);
        next = e + 1;
        break;
    }
    case 4: {   /* (the first file: the keyboard is still on its way) */
        ui_mdlive_state s;
        if ((!ui_mdlive_test(&s) || !s.focused) && waited++ < 100) { md_live_refocus(); return 0; }
        waited = 0;
        press_key(ui, "down", 4); press_key(ui, "right", 5); break; }
    case 7: press_key(ui, "end", 3); press_key(ui, "up", 2); break;
    case 10: push_key(0, 0, "x"); break;
    case 13:
        t = kit_editor_text(&tn);
        kit_editor_doc(&d);
        if (!t || tn != n + 1 || !d.caret || t[d.caret - 1] != 'x' || memcmp(t, was, d.caret - 1) || memcmp(t + d.caret, was + d.caret - 1, n - d.caret + 1)) { fprintf(stderr, "selftest: mdlive tour FAIL typed: %zu, %zu before\n", tn, n); bad++; }
        free(t);
        press_key(ui, "cmd+z", 5);
        break;
    case 15:
        t = kit_editor_text(&tn);
        if (!t || tn != n || memcmp(t, was, n)) { fprintf(stderr, "selftest: mdlive tour FAIL undone\n"); bad++; }
        free(t);
        phase = -1;
        break;
    }
    phase++;
    return 0;
}

/* 1 done, 0 going */
int ui_mdlive_selftest(cui_ctx *ui) {
    if (selftest_shooting()) return 0;
    send_keys(ui);
    if (T.wait > 0) { T.wait--; cui_request_redraw(ui); return 0; }
    cui_request_redraw(ui);
    ui_tab *tab = ui_tab_active();
    if (!tab || tab->kind != TAB_FILE) return 0;
    const char *only = getenv("YCODE_MDLIVE_CASE");
    const char *files = getenv("YCODE_MDLIVE_TOUR");
    if (files) { tab->mode = FILE_MODE_PREVIEW; return tour(ui, files); }
    if (T.since == 0) { T.since = yb_now(); tab->mode = FILE_MODE_PREVIEW;
        cui_set_platform(ui, &(cui_platform_iface){ .set_clipboard = clip_set, .get_clipboard = clip_get }); }
    while (T.i < NCASES && !chosen(only, T.i)) T.i++;
    if (T.i == NCASES) {
        fprintf(stderr, "selftest: mdlive cases=%d bad=%d\n", NCASES, T.bad);
        return 1;
    }
    const live_case *c = &CASES[T.i];
    switch (T.phase) {
    case 0:   /* the text put in the document (opened by the preview's own way: a click does it; here at once) */
        if (kit_editor_doc_open(ui, tab->root, tab->path) <= 0) return 0;
        ui_mdlive_test_reset();
        { kit_editor_doc_info d; kit_editor_doc(&d); 
          static char all[80 * 160];
          const char *text = c->text;
          if (text[0] == '@') {
              if (!all[0]) for (int i = 0, k = 0; i < 80; i++) k += yb_snprintf(all + k, sizeof all - (size_t)k, "## Section %d\n\nA paragraph of words %d. It goes on for a while, so that it takes more than one row in a narrow window.\n\n", i + 1, i + 1);
              text = all;
          }
          kit_editor_doc_replace(0, d.len, text, strlen(text), 0, 0, false); }
        { int miss; ui_links_test_counts(&T.links, &miss); }
        cui_input_mouse_move(ui, 2, 2);
        clip_set(NULL, "");
        ui_mdpaste_test_clip(NULL, NULL, 0);
        ui_markdown_test_jump(0);
        T.at = c->script;
        T.phase = 1; T.wait = 8; T.step = 0; T.times = 0;   /* (a click waits 30 frames after itself: the next is no double click) */
        return 0;
    case 1: {
        if (!*T.at) { T.phase = 2; T.wait = 3; return 0; }
        const char *e = strchr(T.at, '\n');
        size_t n = e ? (size_t)(e - T.at) : strlen(T.at);
        if (step(ui, T.at, n)) {
            if (T.phase == 9) return 0;
            T.at += n + (e ? 1 : 0);
            const char *did = T.at - n - (e ? 1 : 0);
            char verb[4] = { 0 };   /* (not a literal inside strstr: a macro in some libcs, and the commas would split it) */
            if (n > 3) memcpy(verb, did, 3);
            if (n > 3 && strstr("cli dbl tri dra pre pul mar", verb)) T.wait = 30;   /* the next press is no double click */
            if (T.wait < 1) T.wait = 1;
            T.step = 0; T.times = 0;
        }
        return 0;
    }
    case 2: {
        ui_mdlive_state s;
        ui_mdlive_test(&s);
        size_t n = 0;
        char *t = kit_editor_text(&n), got[2048];
        yb_snprintf(got, sizeof got, "%.*s‸%s", (int)s.caret, t ? t : "", t ? t + s.caret : "");
        bool ok = !c->want || !strcmp(got, c->want) || (!strstr(c->want, "‸") && t && !strcmp(t, c->want));
        if (!ok || getenv("YCODE_MDLIVE_CASE") || !c->want) fprintf(stderr, "selftest: mdlive %s %s: \"%.*s\"%s%s%s\n", ok ? "ok" : "FAIL", c->name, 300, got, ok ? "" : " want \"", ok ? "" : c->want, ok ? "" : "\"");
        free(t);
        T.bad += !ok;
    }
    /* fall through */
    default: T.phase = 0; T.i++; T.step = 0; T.done = 0; return 0;
    }
}
