/* A thread's conversation for the agent it is switched to (core/agent/handoff.c): messages and replies in
 * order, tools a line each with their output's first line, the new message last; past the limit the
 * newest part kept. */
#include "unit.h"
#include "core/core_internal.h"
#include <stdlib.h>
#include <string.h>

static yc_item item(int kind, const char *text, const char *title, const char *output, int status) {
    yc_item it;
    memset(&it, 0, sizeof it);
    it.kind = kind;
    it.status = status;
    if (text) yc_buf_puts(&it.text, text);
    it.title = (char *)title;
    it.output = (char *)output;
    return it;
}

void test_handoff(void) {
    yc_item items[4] = { item(IT_USER, "make it build", NULL, NULL, 0), item(IT_THOUGHT, "secret thinking", NULL, NULL, 0),
                         item(IT_TOOL, "execute", "Bash: make", "error: x\nmore", TS_FAILED), item(IT_TEXT, "It fails on x.", NULL, NULL, 0) };
    char *s = yc_handoff_text(items, 4, 0, "Claude Code", "fix x");
    CHECK(strstr(s, "(Claude Code)") != NULL);
    const char *u = strstr(s, "[user]\nmake it build"), *tool = strstr(s, "- tool: Bash: make (failed) -> error: x\n"), *a = strstr(s, "[assistant]\nIt fails on x.");
    CHECK(u && tool && a && u < tool && tool < a);
    CHECK(!strstr(s, "secret thinking") && !strstr(s, "more"));   /* no thoughts, the output's first line only */
    CHECK(!strcmp(s + strlen(s) - 5, "fix x"));
    free(s);
    for (int i = 0; i < 4; i++) yc_buf_free(&items[i].text);

    enum { N = 200 };   /* long: 200 replies of 1 KB, the newest kept */
    yc_item many[N];
    static char text[1024];
    for (int i = 0; i < N; i++) {
        snprintf(text, sizeof text, "reply %d %0*d", i, 1000, 0);
        many[i] = item(IT_TEXT, text, NULL, NULL, 0);
    }
    s = yc_handoff_text(many, N, 0, NULL, "go on");
    CHECK(strstr(s, "reply 199 ") && !strstr(s, "reply 0 ") && strstr(s, "oldest part left out"));
    CHECK(strlen(s) < (60u << 10));
    free(s);
    for (int i = 0; i < N; i++) yc_buf_free(&many[i].text);

    /* back to an agent that left after item 2: only what came after it, said so */
    yc_item back[4] = { item(IT_USER, "first ask", NULL, NULL, 0), item(IT_TEXT, "first answer", NULL, NULL, 0),
                        item(IT_USER, "asked the other", NULL, NULL, 0), item(IT_TEXT, "the other answered", NULL, NULL, 0) };
    for (int i = 0; i < 4; i++) back[i].seq = i + 1;
    s = yc_handoff_text(back, 4, 2, "Codex", "and now");
    CHECK(strstr(s, "You are back") && strstr(s, "(Codex)"));
    CHECK(!strstr(s, "first ask") && !strstr(s, "first answer") && strstr(s, "asked the other") && strstr(s, "the other answered"));
    free(s);
    for (int i = 0; i < 4; i++) yc_buf_free(&back[i].text);
}
