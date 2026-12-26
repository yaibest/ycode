/* A project's intro as text (core/agent/introtext.c): the answer read, a README's first sentence, what is picked of a
 * repository's list, the paths looked for in it, how it is kept. */
#include "unit.h"
#include "core/agent/introtext.h"
#include "core/group/group.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

static bool first(const char *md, const char *want) {
    char *s = yc_intro_first_sentence(md, strlen(md));
    bool ok = want ? s && !strcmp(s, want) : !s;
    if (!ok) printf("  first sentence: %s\n", s ? s : "(none)");
    free(s);
    return ok;
}

static void readmes(void) {
    CHECK(first("# x\n\nA small web server for files. It is fast.\n", "A small web server for files."));
    CHECK(first("Title of it\n===========\n\nWhat it does is this\nand that.\n\nMore.\n", "What it does is this and that."));
    CHECK(first("---\ntitle: x\n---\n<p align=\"center\"><img src=\"a.png\"></p>\n\n[![build](a.svg)](b) [![v](c.svg)](d)\n\n[English](a.md) | [\xe4\xb8\xad\xe6\x96\x87](b.md)\n\n> **Bold** `code` and [a link](http://x) in it.\n",
                "Bold code and a link in it."));
    CHECK(first("# \xe9\xa1\xb9\xe7\x9b\xae\n\n\xe8\xbf\x99\xe6\x98\xaf\xe4\xb8\x80\xe4\xb8\xaa\xe5\x90\x8e\xe7\xab\xaf\xe6\x9c\x8d\xe5\x8a\xa1\xe3\x80\x82\xe5\xae\x83\xe5\xbe\x88\xe5\xbf\xab\xe3\x80\x82\n",
                "\xe8\xbf\x99\xe6\x98\xaf\xe4\xb8\x80\xe4\xb8\xaa\xe5\x90\x8e\xe7\xab\xaf\xe6\x9c\x8d\xe5\x8a\xa1\xe3\x80\x82"));   /* 这是一个后端服务。它很快。 */
    CHECK(first("# x\n\n```sh\nmake all of it now\n```\n\n- a list of things\n\n<!-- a comment\nover lines -->\nWords after all.\n", "Words after all."));
    CHECK(first("# only a title\n", NULL));
    CHECK(first("", NULL));
}

static void answers(void) {
    char *l[YC_INTRO_LINES];
    const char *a = "Here it is:\n\n**WHAT:** A server.\n- PARTS\xef\xbc\x9a" "api/ the routes\n  db/ the tables\nOFFERS: none\nNEEDS: Postgres\nRUN: `make`\n3. not: a key? no\nWHAT: again\n";
    int n = yc_intro_answer(a, strlen(a), l);
    CHECK(n == 5 && l[YC_INTRO_WHAT] && !strcmp(l[YC_INTRO_WHAT], "A server."));
    CHECK(l[YC_INTRO_PARTS] && !strcmp(l[YC_INTRO_PARTS], "api/ the routes db/ the tables") && !l[YC_INTRO_OFFERS]);
    CHECK(l[YC_INTRO_RUN] && !strcmp(l[YC_INTRO_RUN], "`make`") && l[YC_INTRO_NOT] && !strcmp(l[YC_INTRO_NOT], "a key? no"));
    for (int i = 0; i < YC_INTRO_LINES; i++) free(l[i]);
    CHECK(yc_intro_answer("I cannot do that.", 17, l) == 0);
    char big[4000];
    memset(big, 'a', sizeof big);
    memcpy(big, "\x01\xff x\ty", 6);
    char *c = yc_intro_line_clean(big, sizeof big, YC_INTRO_WHAT);
    CHECK(c && strlen(c) <= YC_INTRO_WHAT_MAX && !strncmp(c, "x yaaa", 6));
    free(c);
    CHECK(!yc_intro_line_clean(" \n\t ", 4, YC_INTRO_WHAT));
}

static const char FILES[] = "AGENTS.md\nREADME.md\ncmd/api/main.go\ngo.mod\ninternal/auth/token.go\ninternal/auth/user.go\nmigrations/001.sql\nweb/package.json\nweb/src/index.ts\n";

static void lists(void) {
    int missing;
    CHECK(yc_intro_paths("internal/auth for sign-in, web/src/index.ts, auth/ and https://x.y/z, ~/.x/y, /v1/users", FILES, sizeof FILES - 1, &missing) == 3 && missing == 0);
    CHECK(yc_intro_paths("internal/pay handles money; internal/auth.", FILES, sizeof FILES - 1, &missing) == 2 && missing == 1);
    CHECK(yc_intro_paths("the Go package github.com/x/api, made in cmd/api", FILES, sizeof FILES - 1, &missing) == 1 && missing == 0);
    CHECK(yc_intro_paths("ternal/auth", FILES, sizeof FILES - 1, &missing) == 1 && missing == 1);   /* (whole parts only) */
    yc_intro_src s[YC_INTRO_SOURCES];
    int n = yc_intro_pick(FILES, sizeof FILES - 1, s);
    CHECK(n >= 5 && s[0].doc && !strncmp(s[0].path, "README.md", s[0].n) && s[1].doc && !strncmp(s[1].path, "AGENTS.md", s[1].n) && !s[2].doc && !s[2].more && !strncmp(s[2].path, "go.mod", s[2].n));
    CHECK(s[n - 1].more && yc_intro_pick("", 0, s) == 0);
    char *f = yc_intro_folders(FILES, sizeof FILES - 1);
    CHECK(strstr(f, "9 files. At the top: AGENTS.md README.md go.mod\n") && strstr(f, "\ninternal/auth/ 2\n") && strstr(f, "\ninternal/ 2\n") && strstr(f, "\nweb/ 2\n"));
    free(f);
}

static void kept(void) {
    yc_intro_card c = { 0 }, d;
    CHECK(!yc_intro_card_any(&c) && !yc_intro_card_text(&c, "x"));
    c.text[YC_INTRO_WHAT] = yb_strdup("The \"server\"."); c.text[YC_INTRO_NOT] = yb_strdup("");
    c.mine[YC_INTRO_WHAT] = c.mine[YC_INTRO_NOT] = true;
    c.fresh[YC_INTRO_WHAT] = yb_strdup("A server.");
    c.sources = yb_strdup("README.md\ngo.mod"); c.hash = 0xfedcba9876543210ull; c.written = 1766000000; c.model = yb_strdup("haiku");
    yb_snprintf(c.lang, sizeof c.lang, "zh-CN");
    char *j = yc_intro_card_json(&c);
    CHECK(j && yc_intro_card_read(j, strlen(j), &d));
    CHECK(d.mine[YC_INTRO_WHAT] && d.mine[YC_INTRO_NOT] && !d.mine[YC_INTRO_RUN] && !strcmp(d.text[YC_INTRO_WHAT], "The \"server\".") && !strcmp(d.fresh[YC_INTRO_WHAT], "A server."));
    CHECK(d.hash == c.hash && d.written == c.written && !strcmp(d.sources, c.sources) && !d.agent && !strcmp(d.model, "haiku") && !strcmp(d.lang, "zh-CN"));
    char *t = yc_intro_card_text(&d, "api");
    CHECK(t && strstr(t, "project api") && strstr(t, "- What it is: The \"server\".\n") && !strstr(t, "Not here"));
    free(t); free(j);
    yc_intro_card_free(&c); yc_intro_card_free(&d);
    CHECK(!yc_intro_card_read("[1]", 3, &d) && !yc_intro_card_read("{", 1, &d) && !yc_intro_card_any(&d));
    char *p = yc_intro_prompt("zh-CN", "== files ==");
    CHECK(strstr(p, "Simplified Chinese") && strstr(p, "WHAT:") && strstr(p, "== files =="));
    free(p);
}

/* what a project group's conversation is told (plan 26 step 3, core/group/grouptext.c) */
static void group_text(void) {
    yc_group_member m[3] = { { 7, "api\nserver", "/w/api", "Answers every page.\nIn Go." }, { 9, "web", NULL, "gone" }, { 12, "\xe5\x89\x8d\xe7\xab\xaf", "/w/web", NULL } };
    char *s = yc_group_list_text(m, 3, true);
    CHECK(s && !strcmp(s, "- [7] api server  /w/api\n  Answers every page. In Go.\n- [9] web (taken off the project list: not to be worked in)\n- [12] \xe5\x89\x8d\xe7\xab\xaf  /w/web\n"));
    free(s);
    s = yc_group_list_text(m, 3, false);
    CHECK(s && !strstr(s, "Answers"));
    free(s);
    s = yc_group_list_text(NULL, 0, true);
    CHECK(s && !strcmp(s, "(none yet)\n"));
    free(s);
    char lng[YC_GROUP_WHAT * 3 + 1];   /* a line cut at a character */
    for (int i = 0; i < YC_GROUP_WHAT; i++) memcpy(lng + i * 3, "\xe5\x89\x8d", 3);
    lng[sizeof lng - 1] = 0;
    m[0].what = lng;
    s = yc_group_list_text(m, 1, true);
    CHECK(s && strlen(s) < YC_GROUP_WHAT + 40 && yb_utf8_trim(s, strlen(s)) == strlen(s));
    free(s);
    m[0].what = NULL;
    {   /* a member's file named in a message: by its folder for the agent */
        const yc_group_member g[] = { { 1, "api", "/x/api", NULL }, { 2, "api docs", "/x/docs", NULL }, { 3, "gone", NULL, NULL }, { 4, "api", "/y/api", NULL } };
        char *f = yc_group_mentions_text("see @api/src/a.c and @api docs/b.md, not me@api/x, @gone/z or @apis/q", g, 4);
        CHECK(f && !strcmp(f, "see @/x/api/src/a.c and @/x/docs/b.md, not me@api/x, @gone/z or @apis/q"));
        free(f);
        CHECK(!yc_group_mentions_text("@api alone, @src/main.c", g, 4) && !yc_group_mentions_text("", g, 4) && !yc_group_mentions_text("@api/a", g, 0));
    }
    char *with = yc_group_brief_text("Shop", "/d/groups/group-1", m, 3, true, false), *without = yc_group_brief_text("Shop", "/d/groups/group-1", m, 3, false, false);
    CHECK(with && strstr(with, "\"Shop\"") && strstr(with, "- [7] api server") && strstr(with, "look_into") && strlen(with) < 4096);
    CHECK(without && !strstr(without, "look_into"));
    free(with); free(without);
    char *keeps = yc_group_brief_text("Shop", "/d/groups/group-1", m, 3, true, true);   /* plan 30: it keeps the group's list of work: others change the code */
    CHECK(keeps && strstr(keeps, "- [7] api server") && strstr(keeps, "## Across members") && strstr(keeps, "## Ask the person first") && !strstr(keeps, "## Working") && !strstr(keeps, "Make the changes yourself"));
    free(keeps);
}

void test_intro(void) { readmes(); answers(); lists(); kept(); group_text(); }
