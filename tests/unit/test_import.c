/* Agent CLIs' own session files (core/agent/import.c): the person's words without the CLI's wrappers,
 * replies, thoughts, tool calls with their results put on them, the session, folder and title; a quick
 * look stops once those are known; a long session keeps its end. */
#include "unit.h"
#include "core/agent/import.h"
#include "proto/msg.h"
#include <stdlib.h>
#include <string.h>

static const char CLAUDE[] =
    "{\"type\":\"permission-mode\",\"permissionMode\":\"default\",\"sessionId\":\"s-1\"}\n"
    "{\"type\":\"user\",\"cwd\":\"/w/proj\",\"sessionId\":\"s-1\",\"message\":{\"role\":\"user\",\"content\":\"<local-command-caveat>x</local-command-caveat>\"}}\n"
    "{\"type\":\"user\",\"cwd\":\"/w/proj\",\"sessionId\":\"s-1\",\"message\":{\"role\":\"user\",\"content\":\"fix the build\\nplease\"}}\n"
    "{\"type\":\"assistant\",\"cwd\":\"/w/proj\",\"sessionId\":\"s-1\",\"message\":{\"content\":[{\"type\":\"thinking\",\"thinking\":\"look first\"},"
        "{\"type\":\"text\",\"text\":\"Looking.\"},{\"type\":\"tool_use\",\"id\":\"t1\",\"name\":\"Read\",\"input\":{\"file_path\":\"/w/proj/src/a.c\"}}]}}\n"
    "{\"type\":\"user\",\"sessionId\":\"s-1\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"tool_use_id\":\"t1\",\"content\":\"int a;\"}]}}\n"
    "{\"type\":\"assistant\",\"sessionId\":\"s-1\",\"isSidechain\":true,\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"sub agent\"}]}}\n"
    "{\"type\":\"assistant\",\"sessionId\":\"s-1\",\"message\":{\"content\":[{\"type\":\"tool_use\",\"id\":\"t2\",\"name\":\"Bash\",\"input\":{\"command\":\"make\"}}]}}\n"
    "{\"type\":\"user\",\"sessionId\":\"s-1\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"tool_use_id\":\"t2\",\"is_error\":true,\"content\":[{\"type\":\"text\",\"text\":\"error 1\"}]}]}}\n"
    "not json at all\n"
    "{\"type\":\"ai-title\",\"aiTitle\":\"Fix the build\",\"sessionId\":\"s-1\"}\n"
    "{\"type\":\"assistant\",\"sessionId\":\"s-1\",\"message\":{\"content\":[{\"type\":\"text\",\"text\":\"Done.\"}]}}\n";

static const char CODEX[] =
    "{\"type\":\"session_meta\",\"payload\":{\"id\":\"c-9\",\"cwd\":\"/w/other\"}}\n"
    "{\"type\":\"response_item\",\"payload\":{\"type\":\"message\",\"role\":\"developer\",\"content\":[{\"type\":\"input_text\",\"text\":\"You are Codex\"}]}}\n"
    "{\"type\":\"response_item\",\"payload\":{\"type\":\"message\",\"role\":\"user\",\"content\":[{\"type\":\"input_text\",\"text\":\"# AGENTS.md instructions for /w\"},"
        "{\"type\":\"input_text\",\"text\":\"<environment_context></environment_context>\"}]}}\n"
    "{\"type\":\"response_item\",\"payload\":{\"type\":\"message\",\"role\":\"user\",\"content\":[{\"type\":\"input_text\",\"text\":\"list the files\"}]}}\n"
    "{\"type\":\"response_item\",\"payload\":{\"type\":\"function_call\",\"name\":\"exec_command\",\"arguments\":\"{\\\"cmd\\\":\\\"ls\\\"}\",\"call_id\":\"k1\"}}\n"
    "{\"type\":\"response_item\",\"payload\":{\"type\":\"function_call_output\",\"call_id\":\"k1\",\"output\":\"a.c\\nb.c\"}}\n"
    "{\"type\":\"response_item\",\"payload\":{\"type\":\"custom_tool_call\",\"name\":\"apply_patch\",\"input\":\"*** Begin Patch\",\"call_id\":\"k2\"}}\n"
    "{\"type\":\"response_item\",\"payload\":{\"type\":\"message\",\"role\":\"assistant\",\"content\":[{\"type\":\"output_text\",\"text\":\"Two files.\"}]}}\n";

void test_import(void) {
    yc_import im = { 0 };
    CHECK(yc_import_parse(&im, YC_IMPORT_CLAUDE, CLAUDE, sizeof CLAUDE - 1, false));
    CHECK(!strcmp(im.session, "s-1") && !strcmp(im.cwd, "/w/proj"));
    CHECK(im.title && !strcmp(im.title, "Fix the build"));   /* the agent's own title over the first message */
    CHECK(im.turns == 1);
    /* user, thought, text, Read, Bash, text */
    CHECK(im.n == 6);
    if (im.n == 6) {
        CHECK(im.items[0].kind == IT_USER && !strcmp(im.items[0].text, "fix the build\nplease"));
        CHECK(im.items[1].kind == IT_THOUGHT && !strcmp(im.items[1].text, "look first"));
        CHECK(im.items[2].kind == IT_TEXT && !strcmp(im.items[2].text, "Looking."));
        CHECK(im.items[3].kind == IT_TOOL && !strcmp(im.items[3].text, "read") && !strcmp(im.items[3].title, "Read: src/a.c"));
        CHECK(im.items[3].output && !strcmp(im.items[3].output, "int a;") && im.items[3].status == TS_DONE);
        CHECK(!strcmp(im.items[4].title, "Bash: make") && im.items[4].status == TS_FAILED && !strcmp(im.items[4].output, "error 1"));
        CHECK(im.items[5].kind == IT_TEXT && !strcmp(im.items[5].text, "Done."));
    }
    yc_import_free(&im);

    memset(&im, 0, sizeof im);   /* the quick look: no items */
    CHECK(yc_import_parse(&im, YC_IMPORT_CLAUDE, CLAUDE, sizeof CLAUDE - 1, true));
    CHECK(im.n == 0 && im.title && !strcmp(im.title, "Fix the build"));   /* its own title, from further in */
    yc_import_free(&im);

    memset(&im, 0, sizeof im);
    CHECK(yc_import_parse(&im, YC_IMPORT_CODEX, CODEX, sizeof CODEX - 1, false));
    CHECK(!strcmp(im.session, "c-9") && !strcmp(im.cwd, "/w/other") && !strcmp(im.title, "list the files"));
    CHECK(im.n == 4);
    if (im.n == 4) {
        CHECK(im.items[0].kind == IT_USER && !strcmp(im.items[0].text, "list the files"));
        CHECK(!strcmp(im.items[1].title, "$ ls") && !strcmp(im.items[1].text, "execute") && !strcmp(im.items[1].output, "a.c\nb.c"));
        CHECK(!strcmp(im.items[2].text, "edit"));
        CHECK(im.items[3].kind == IT_TEXT && !strcmp(im.items[3].text, "Two files."));
    }
    yc_import_free(&im);

    /* long: the newest YC_IMPORT_ITEMS kept, the rest counted */
    yc_buf b = { 0 };
    yc_buf_puts(&b, "{\"type\":\"session_meta\",\"payload\":{\"id\":\"c-2\",\"cwd\":\"/w\"}}\n");
    for (int i = 0; i < YC_IMPORT_ITEMS + 500; i++) {
        char line[200];
        snprintf(line, sizeof line, "{\"type\":\"response_item\",\"payload\":{\"type\":\"message\",\"role\":\"user\",\"content\":[{\"type\":\"input_text\",\"text\":\"m%d\"}]}}\n", i);
        yc_buf_puts(&b, line);
    }
    memset(&im, 0, sizeof im);
    CHECK(yc_import_parse(&im, YC_IMPORT_CODEX, b.p, b.len, false));
    CHECK(im.n == YC_IMPORT_ITEMS && im.dropped == 500 && im.turns == YC_IMPORT_ITEMS);
    char last[16];
    snprintf(last, sizeof last, "m%d", YC_IMPORT_ITEMS + 499);
    CHECK(im.n && !strcmp(im.items[im.n - 1].text, last) && !strcmp(im.items[0].text, "m500"));
    yc_import_free(&im);
    yc_buf_free(&b);

    memset(&im, 0, sizeof im);   /* not a session */
    CHECK(!yc_import_parse(&im, YC_IMPORT_CLAUDE, "\x01\x02{{{", 6, false));
    yc_import_free(&im);
}
