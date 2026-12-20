/* The person's language files (syntax/langfile.c, docs/design/editor/custom-syntax.md Y2, Y3): a set
 * built from them names files, lexes, and says what is wrong with a bad file. */
#include "syntax/syntax.h"
#include "base/util.h"
#include "unit.h"
#include <string.h>

/* the first token's kind over [start, end) of one line, -1 none */
static int kind_at(const yb_language *l, const char *line, size_t start, size_t end, yb_line_state *st) {
    uint32_t chars[256];
    size_t n = yb_syn_decode(line, strlen(line), chars, NULL, 256);
    yb_token toks[64];
    size_t nt = 0;
    yb_line_state in = st ? *st : (yb_line_state){ 0, 0, 0 };
    yb_line_state next = yb_syn_line(l, chars, n, in, toks, 64, &nt);
    if (st) *st = next;
    for (size_t i = 0; i < nt; i++) if (toks[i].start == start && toks[i].end == end) return toks[i].kind;
    return -1;
}

static yb_syn_set *build(const char *const *texts, int n, yb_syn_report *rep) {
    const char *names[8] = { "a.json", "b.json", "c.json", "d.json", "e.json", "f.json", "g.json", "h.json" };
    return yb_syn_set_build(names, texts, NULL, n, 7, rep);
}

static bool in_list(const char *const *l, const char *w) {
    for (; l && *l; l++) if (!strcmp(*l, w)) return true;
    return false;
}

static void files_make_a_set(void) {
    const char *files[] = {
        ("{ // a new language\n \"id\": \"mydsl\", \"name\": \"My DSL\", \"base\": \"lua\", \"extensions\": [\".MDSL\"],\n"
         "  \"keywords\": [\"rule\", \"when\"], \"line_comments\": [\"#\"], }"),
        "{ \"id\": \"python\", \"merge\": true, \"keywords\": [\"+\", \"struct\"], \"builtins\": [\"-\", \"print\"] }",
        "{ \"id\": \"html\", \"merge\": true, \"extensions\": [\"+\", \"tpl\"] }",
        "{ \"id\": \"loud\", \"ignore_case\": true, \"keywords\": [\"SELECT\"], \"file_names\": [\"Loudfile\"], \"indent_unit\": \"  \" }",
    };
    yb_syn_report rep;
    yb_syn_set *s = build(files, 4, &rep);
    CHECK(rep.n == 4);
    for (int i = 0; i < 4; i++) CHECK(rep.files[i].code == YB_SYNF_OK);
    CHECK(!rep.files[0].changed_builtin && rep.files[1].changed_builtin);
    CHECK(yb_syn_set_version(s) == 7 && yb_syn_set_count(s) == yb_syn_language_count() + 2);

    const yb_language *d = yb_syn_set_detect(s, "x.mdsl", NULL);
    CHECK(d && !strcmp(d->id, "mydsl") && !strcmp(d->name, "My DSL") && d->set == s && yb_syn_set_is_user(s, d));
    CHECK(kind_at(d, "rule x # note", 0, 4, NULL) == YB_TOK_KEYWORD);
    CHECK(kind_at(d, "rule x # note", 7, 13, NULL) == YB_TOK_COMMENT);
    CHECK(kind_at(d, "local y", 0, 5, NULL) != YB_TOK_KEYWORD);   /* its keywords replace Lua's */
    CHECK(yb_syn_set_detect(s, "x.lua", NULL) == yb_syn_set_find(s, "lua"));   /* the base keeps its own files */

    const yb_language *py = yb_syn_set_detect(s, "a.py", NULL);
    CHECK(py && !strcmp(py->id, "python") && yb_syn_set_is_user(s, py));
    CHECK(in_list(py->keywords, "struct") && in_list(py->keywords, "def"));
    CHECK(!in_list(py->builtins, "print") && in_list(py->builtins, "len"));
    CHECK(kind_at(py, "struct x", 0, 6, NULL) == YB_TOK_KEYWORD);
    CHECK(yb_syn_set_detect(s, "page.tpl", NULL) == yb_syn_set_find(s, "html"));
    CHECK(yb_syn_set_detect(s, "page.html", NULL) == yb_syn_set_find(s, "html"));

    const yb_language *loud = yb_syn_set_detect(s, "Loudfile", NULL);
    CHECK(loud && in_list(loud->keywords, "select") && kind_at(loud, "SeLeCt 1", 0, 6, NULL) == YB_TOK_KEYWORD);
    CHECK(loud && !strcmp(loud->indent_unit, "  "));   /* white space: not refused as a delimiter would be */

    /* fences find the set's languages: a Markdown block of the new one is colored */
    const yb_language *md = yb_syn_set_find(s, "markdown");
    yb_line_state st = { 0, 0, 0 };
    kind_at(md, "```mydsl", 0, 8, &st);
    CHECK(kind_at(md, "rule z", 0, 4, &st) == YB_TOK_KEYWORD);
    CHECK(md->set == s && !yb_syn_set_is_user(s, md));

    /* the built-in set is untouched */
    CHECK(yb_syn_detect("page.tpl") == yb_syn_plain() && yb_syn_set_detect(NULL, "x.mdsl", NULL) == yb_syn_plain());
    CHECK(!in_list(yb_syn_find("python")->keywords, "struct"));
    CHECK(yb_syn_is_plain(yb_syn_set_detect(s, "nothing.zzz", NULL)) && yb_syn_is_plain(NULL));
    CHECK(yb_syn_set_count(yb_syn_builtin()) == yb_syn_language_count() && yb_syn_set_find(yb_syn_builtin(), "go"));
    yb_syn_set_free(s);
}

static void bad_files_say_why(void) {
    struct { const char *text; int code; const char *field; } bad[] = {
        { "{ \"id\": \"a\",\n \"keywords\": [1,] ", YB_SYNF_JSON, "" },
        { "[]", YB_SYNF_JSON, "" },
        { "{ \"id\": \"Bad Id\" }", YB_SYNF_ID, "id" },
        { "{ \"name\": \"no id\" }", YB_SYNF_ID, "id" },
        { "{ \"id\": \"python\" }", YB_SYNF_CLASH, "id" },
        { "{ \"id\": \"nope\", \"merge\": true }", YB_SYNF_MERGE, "id" },
        { "{ \"id\": \"a\", \"base\": \"nope\" }", YB_SYNF_BASE, "base" },
        { "{ \"id\": \"a\", \"keyword\": [] }", YB_SYNF_UNKNOWN_KEY, "" },
        { "{ \"id\": \"a\", \"markdown\": true }", YB_SYNF_LOCKED, "markdown" },
        { "{ \"id\": \"a\", \"keywords\": \"if\" }", YB_SYNF_TYPE, "keywords" },
        { "{ \"id\": \"a\", \"keywords\": [\"two words\"] }", YB_SYNF_WORD, "keywords" },
        { "{ \"id\": \"a\", \"keywords\": [\"abcdefghijklmnopqrstuvwxyz\"] }", YB_SYNF_WORD, "keywords" },
        { "{ \"id\": \"a\", \"line_comments\": [\"\"] }", YB_SYNF_EMPTY, "line_comments" },
        { "{ \"id\": \"a\", \"block_comments\": [[\"/*\"]] }", YB_SYNF_TYPE, "block_comments" },
        { "{ \"id\": \"a\", \"escape_char\": \"e\" }", YB_SYNF_VALUE, "escape_char" },
        { "{ \"id\": \"a\", \"heredocs\": \"perl\" }", YB_SYNF_VALUE, "heredocs" },
        { "{ \"id\": \"a\", \"interpolation\": { \"open\": \"${\" } }", YB_SYNF_EMPTY, "interpolation.close" },
        { "{ \"id\": \"a\", \"indent_unit\": \"xx\" }", YB_SYNF_VALUE, "indent_unit" },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        yb_syn_report rep;
        yb_syn_set *s = build(&bad[i].text, 1, &rep);
        if (rep.files[0].code != bad[i].code) printf("  synlang case %d: code %d\n", (int)i, rep.files[0].code);
        CHECK(rep.files[0].code == bad[i].code);
        CHECK(!strcmp(rep.files[0].field, bad[i].field));
        CHECK(yb_syn_set_count(s) == yb_syn_language_count());   /* nothing taken */
        yb_syn_set_free(s);
    }
    yb_syn_report rep;
    yb_syn_set *s = build((const char *[]){ "{\n\n \"id\": }" }, 1, &rep);
    CHECK(rep.files[0].line == 3);
    yb_syn_set_free(s);

    /* the same id twice: the first file wins; a text too large is named */
    const char *two[] = { "{ \"id\": \"x\" }", "{ \"id\": \"x\" }", NULL };
    s = build(two, 3, &rep);
    CHECK(rep.files[0].code == YB_SYNF_OK && rep.files[1].code == YB_SYNF_DUP && rep.files[2].code == YB_SYNF_TOO_LARGE);
    CHECK(!strcmp(rep.files[1].file, "b.json"));
    yb_syn_set_free(s);

    /* a list over its limit */
    static char big[16384];
    size_t at = (size_t)yb_snprintf(big, sizeof big, "{ \"id\": \"a\", \"keywords\": [");
    for (int i = 0; i <= YB_SYN_LIST_MAX; i++) at += (size_t)yb_snprintf(big + at, sizeof big - at, "%s\"k%d\"", i ? "," : "", i);
    yb_snprintf(big + at, sizeof big - at, "] }");
    s = build((const char *[]){ big }, 1, &rep);
    CHECK(rep.files[0].code == YB_SYNF_TOO_MANY);
    yb_syn_set_free(s);
}

void test_synlang(void) {
    printf("synlang: language files\n");
    files_make_a_set();
    bad_files_say_why();
}
