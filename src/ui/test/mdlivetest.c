/* The self test of the Markdown preview edited as it looks (YCODE_SELFTEST_MDLIVE; editor/mdlive.c): cases, each a text,
 * what is done to it with the pointer and the keys as a person does, and the text and the caret after ("‸" in `want`).
 * A script is lines of: click WORDS (before them), click+ WORDS (after them), dbl WORDS, tri WORDS, drag WORDS > WORDS,
 * type TEXT, ime TEXT (composing), key NAME [times], menu WORDS, wait N, shot NAME, put TEXT (the clipboard), html TEXT.
 * "\n" in TEXT is a line's end. YCODE_MDLIVE_CASE=<names, commas between>: those; "1/3": the first third of them (three runs side by side). */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { const char *name, *text, *script, *want; } live_case;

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
    { "fence-down", "```c\nint x;\n```\n", "click+ int x;\nkey down 3\ntype after", NULL },
    { "tick", "- [ ] one\n", "click+ one\nkey cmd+enter", "- [x] one‸\n" },
    { "bold-key", "Hello big world.\n", "dbl big\nkey cmd+b\nshot live-bold-key", "Hello **big‸** world.\n" },
    { "bold-off", "Hello **big** world.\n", "dbl big\nkey cmd+b", "Hello big‸ world.\n" },
    { "italic-none", "Hello \n", "click+ Hello\nkey end\nkey cmd+i\ntype big\nkey cmd+i\ntype !", NULL },
    { "code-key", "Hello big world.\n", "dbl big\nkey cmd+shift+e", "Hello `big‸` world.\n" },
    { "link-key", "Hello big world.\n", "dbl big\nkey cmd+k\ntype https://a.b", "Hello [big](https://a.b‸) world.\n" },
    { "undo-enter", "- one\n- two\n", "click+ one\nkey enter\nkey cmd+z", "- one‸\n- two\n" },
    { "cmd-heading", "one\n", "click+ one\ncmd 8", "## one‸\n" },
    { "cmd-table", "one\n", "click+ one\ncmd 18\ntype a\nkey tab\ntype b\nshot live-table-new", "one\n\n| a | b‸ |  |\n| --- | --- | --- |\n|  |  |  |\n|  |  |  |\n" },
    { "cmd-code", "one\ntwo\n\nthree\n", "drag one > three\ncmd 17\ntype c", "```c‸\none\ntwo\n\n```\nthree\n" },
    /* step 3: tables */
    { "cell", "| name | n |\n| --- | --: |\n| ab   | 12 |\n| c | 3 |\n", "click+ ab\ntype X\nshot live-table\nkey tab\ntype 7", "| name | n |\n| --- | --: |\n| abX   | 7‸ |\n| c | 3 |\n" },
    { "cell-bar", "| a | b |\n| --- | --- |\n| c | d |\n", "click+ c\ntype |x", "| a | b |\n| --- | --- |\n| c\\|x‸ | d |\n" },
    { "cell-ends", "| a | b |\n| --- | --- |\n| c | d |\n", "click d\nkey backspace\nkey right\nkey delete 2\ntype X", "| a | b |\n| --- | --- |\n| c | dX‸ |\n" },
    { "cell-enter", "| a | b |\n| --- | --- |\n| c | d |\n", "click+ d\nkey enter\ntype X", "| a | b |\n| --- | --- |\n| c | d |\n|  | X‸ |\n" },
    { "cell-row", "| a | b |\n| --- | --- |\n| c | d |\n| e | f |\n", "click+ d\nkey cmd+shift+backspace", "| a | b |\n| --- | --- |\n| e | ‸f |\n" },
    { "cell-paste", "| a | b |\n| --- | --- |\n| c | d |\n", "click+ c\nput x\\ny|z\nkey cmd+v", "| a | b |\n| --- | --- |\n| cx y\\|z‸ | d |\n" },
    { "ends", "one\n\ntwo\n", "click one\nkey cmd+down\ntype A\nkey cmd+up\ntype B", "B‸one\n\ntwo\nA" },
    { "wrap", "one two three four five six seven eight nine ten one two three four five six seven eight nine ten one two three four five six seven eight nine ten one two three four five six seven eight nine ten\n",
      "click one\nkey end\ntype X\nkey home\ntype Y", NULL },
};
#define NCASES ((int)(sizeof CASES / sizeof CASES[0]))

static struct { int i, phase, wait, done, bad; const char *at; double since, step; int times; } T;

static bool find_words(const char *s, size_t n, const char *line, size_t len, bool after, size_t *at) {
    for (size_t i = 0; i + len <= n; i++) if (!memcmp(s + i, line, len)) { *at = after ? i + len : i; return true; }
    return false;
}

static void unescape(char *out, size_t cap, const char *s, size_t n) {
    size_t k = 0;
    for (size_t i = 0; i < n && k + 1 < cap; i++) {
        if (s[i] == '\\' && i + 1 < n && s[i + 1] == 'n') { out[k++] = '\n'; i++; }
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

/* 1 done, 0 going */
int ui_mdlive_selftest(cui_ctx *ui) {
    if (selftest_shooting()) return 0;
    send_keys(ui);
    if (T.wait > 0) { T.wait--; cui_request_redraw(ui); return 0; }
    cui_request_redraw(ui);
    ui_tab *tab = ui_tab_active();
    if (!tab || tab->kind != TAB_FILE) return 0;
    const char *only = getenv("YCODE_MDLIVE_CASE");
    if (T.since == 0) { T.since = yb_now(); tab->mode = FILE_MODE_PREVIEW; }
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
        { kit_editor_doc_info d; kit_editor_doc(&d); kit_editor_doc_replace(0, d.len, c->text, strlen(c->text), 0, 0, false); }
        cui_input_mouse_move(ui, 2, 2);
        T.at = c->script;
        T.phase = 1; T.wait = 30; T.step = 0; T.times = 0;   /* (30 frames: the next press is no double click) */
        return 0;
    case 1: {
        if (!*T.at) { T.phase = 2; T.wait = 3; return 0; }
        const char *e = strchr(T.at, '\n');
        size_t n = e ? (size_t)(e - T.at) : strlen(T.at);
        if (step(ui, T.at, n)) {
            if (T.phase == 9) return 0;
            T.at += n + (e ? 1 : 0);
            if (n > 3 && (!memcmp(T.at - n - (e ? 1 : 0), "cli", 3) || !memcmp(T.at - n - (e ? 1 : 0), "dra", 3))) T.wait = 30;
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
        if (!ok || getenv("YCODE_MDLIVE_CASE") || !c->want) fprintf(stderr, "selftest: mdlive %s %s: \"%s\"%s%s%s\n", ok ? "ok" : "FAIL", c->name, got, ok ? "" : " want \"", ok ? "" : c->want, ok ? "" : "\"");
        free(t);
        T.bad += !ok;
    }
    /* fall through */
    default: T.phase = 0; T.i++; T.step = 0; T.done = 0; return 0;
    }
}
