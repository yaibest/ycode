/* A call of ycode's own tools read from its row (client/owntool.h): the core's word, an older row's words, what is not one. */
#include "unit.h"
#include "client/owntool.h"
#include <stdlib.h>
#include <string.h>

void test_owntool(void) {
    /* names in titles, as each agent writes them */
    CHECK(yc_own_titled("mcp__ycode__read_thread") == YC_OWN_READ);
    CHECK(yc_own_titled("ycode: start_thread") == YC_OWN_START);
    CHECK(yc_own_titled("$ mcp__ycode_read_thread -j '{\"thread_id\":7}'") == YC_OWN_READ);
    CHECK(yc_own_titled("mcp__ycode__ssh_exec: df -h") == YC_OWN_SSH_EXEC);
    const char *none[] = { NULL, "", "mcp__other__read_thread", "read_thread", "ycode: ", "ycode: read_threads", "mcp__ycode__", "$ ls", "Read: read_thread", "mcp__ycode__read_thread2" };
    for (size_t i = 0; i < sizeof none / sizeof none[0]; i++) CHECK(!yc_own_titled(none[i]));
    for (int i = 1; i < YC_OWN_COUNT; i++) CHECK(yc_own_named(yc_own_name(i), strlen(yc_own_name(i))) == i);

    yc_own o;
    /* an older row: its arguments and its answer */
    CHECK(yc_own_read("mcp__ycode__read_thread", "{\"thread_id\":41}", "Thread 41 ...\nStarted thread 9", NULL, &o) && !o.told && o.thread == 41);
    CHECK(yc_own_read("mcp__ycode__start_thread", "{\"task\":\"\\n fix it\\nthen more\"}", "Started thread 12 (codex-cli). Its report", NULL, &o) &&
          o.thread == 12 && !strcmp(o.line, "fix it"));
    CHECK(yc_own_read("ycode: start_thread", "{\"task\":\"x\"}", "{\"content\":[{\"type\":\"text\",\"text\":\"Started thread 13 (mock).\"}]}", NULL, &o) && o.thread == 13);
    CHECK(yc_own_read("mcp__ycode__start_thread", "{}", "This thread has started as many threads as it may.", NULL, &o) && !o.thread);
    CHECK(yc_own_read("mcp__ycode__list_threads", "{}", "id\ttitle\tagent\tstatus\n3\ta\tmock\tidle\n5\tb\tmock\tidle\nx\n", NULL, &o) && o.nthreads == 2 && o.threads[1] == 5 && !o.more);
    CHECK(!yc_own_read("Bash: echo", "{\"command\":\"echo\"}", "Started thread 1", NULL, &o) && !o.tool);
    CHECK(!yc_own_read(NULL, NULL, NULL, NULL, &o));

    /* the core's word goes before the row's; what was said is still the row's */
    CHECK(yc_own_read("$ mcp__ycode_send_to_thread -j x", "{\"message\":\"go on\",\"thread_id\":5}", NULL,
                      "{\"v\":1,\"own\":{\"t\":\"send_to_thread\",\"thread\":42,\"name\":\"Fix the parser\",\"end\":\"done\",\"ms\":72000}}", &o));
    CHECK(o.told && o.tool == YC_OWN_SEND && o.thread == 42 && !strcmp(o.name, "Fix the parser") && !strcmp(o.end, "done") && o.ms == 72000 && !strcmp(o.line, "go on"));
    CHECK(yc_own_read("web-1 $ make", NULL, NULL, "{\"own\":{\"t\":\"ssh_exec\",\"host\":\"web-1\",\"job\":3,\"log\":8,\"exit\":2}}", &o) &&
          o.tool == YC_OWN_SSH_EXEC && o.job == 3 && o.log == 8 && o.exit_known && o.exit == 2 && !strcmp(o.host, "web-1") && o.count == -1);
    CHECK(yc_own_read("web-1 ls /var/log", NULL, NULL, "{\"own\":{\"t\":\"ssh_list\",\"srv\":\"webone01\",\"path\":\"/var/log\",\"n\":40}}", &o) &&
          !strcmp(o.srv, "webone01") && o.count == 40 && !strcmp(o.path, "/var/log"));
    CHECK(yc_own_read("mcp__ycode__ssh_hosts", NULL, NULL, "{\"own\":{\"t\":\"ssh_hosts\",\"srvs\":[\"a1\",7,\"\",\"an id that is far too long for one\",\"b2\"],\"more\":3,\"n\":-4}}", &o) &&
          o.nsrvs == 2 && !strcmp(o.srvs[0], "a1") && !strcmp(o.srvs[1], "b2") && o.more == 3 && o.count == -1);
    CHECK(yc_own_tool_of("any words", "{\"v\":1,\"own\":{\"t\":\"start_thread\",\"thread\":2}}") == YC_OWN_START);
    CHECK(yc_own_tool_of("any words", "{\"own\":{\"t\":\"rm\"}}") == 0 && yc_own_tool_of("Read: a", "{\"read\":{}}") == 0);

    /* nonsense: numbers that are not ids, JSON cut short, a tool that is none, a long name cut on a character */
    CHECK(yc_own_read("mcp__ycode__read_thread", "{\"thread_id\":-4}", NULL, NULL, &o) && !o.thread);
    CHECK(yc_own_read("mcp__ycode__read_thread", "{\"thread_id\":\"41\"}", NULL, NULL, &o) && !o.thread);
    CHECK(yc_own_read("mcp__ycode__read_thread", "{\"thread_id\":18446744073709551615}", NULL, NULL, &o) && !o.thread);
    CHECK(yc_own_read("mcp__ycode__read_thread", "{\"thread_id\":4", NULL, "{\"own\":{\"t\":", &o) && !o.thread);
    CHECK(!yc_own_read("Read: a", NULL, NULL, "{\"own\":{\"t\":\"nothing\",\"thread\":4}}", &o));
    char big[600] = "{\"own\":{\"t\":\"read_thread\",\"name\":\"";
    for (int i = 0; i < 100; i++) strcat(big, "\xe4\xb8\xad");
    strcat(big, "\"}}");
    CHECK(yc_own_read(NULL, NULL, NULL, big, &o) && strlen(o.name) == 120);

    /* the lists' answers: a line for each, not what is said under one */
    const char *roles = "Who work may be handed to:\nReviewer (role reviewer) - codex-cli, gpt - reads code - mode at most ask\n"
                        "Mock (agent mock) - mock acp - (no description)\n    models: a (A), b (B)\n    efforts: low\n\n(3 more)\nodd";
    size_t n = 0;
    yc_own_who w;
    CHECK(yc_own_lines(roles) == 3 && !yc_own_lines(NULL) && !yc_own_lines("a head") && !yc_own_line(roles, 3, &n) && !n);
    const char *l = yc_own_line(roles, 0, &n);
    yc_own_who_read(l, n, &w);
    CHECK(w.role && !strcmp(w.name, "Reviewer") && !strcmp(w.id, "reviewer") && !strcmp(w.what, "codex-cli, gpt"));
    l = yc_own_line(roles, 1, &n);
    yc_own_who_read(l, n, &w);
    CHECK(!w.role && !strcmp(w.name, "Mock") && !strcmp(w.id, "mock") && !strcmp(w.what, "mock acp"));
    l = yc_own_line(roles, 2, &n);
    yc_own_who_read(l, n, &w);
    CHECK(!w.role && !strcmp(w.name, "odd") && !w.id[0] && !w.what[0]);
    yc_own_project p;
    const char *projects = "id\tname\tfolder\tthreads working\n7\tycode\t/a/very/long/path/that/goes/on/and/on/\xe4\xb8\xad\xe6\x96\x87/and/on/to/its/end/ycode\t2\n9\tb";
    l = yc_own_line(projects, 0, &n);
    yc_own_project_read(l, n, &p);
    CHECK(p.id == 7 && !strcmp(p.name, "ycode") && strlen(p.folder) < sizeof p.folder && !strcmp(p.folder + strlen(p.folder) - 10, "/end/ycode"));
    l = yc_own_line(projects, 1, &n);
    yc_own_project_read(l, n, &p);
    CHECK(p.id == 9 && !strcmp(p.name, "b") && !p.folder[0]);

    CHECK(yc_own_hands_out("agent\t12\t300", 12, 0, NULL) && yc_own_hands_out("agent", 5, 0, NULL) && yc_own_hands_out("other", 5, YC_OWN_START, NULL) && yc_own_hands_out(NULL, 0, YC_OWN_WORKTREE, NULL));
    CHECK(!yc_own_hands_out("agents", 6, 0, NULL) && !yc_own_hands_out(NULL, 0, 0, NULL) && !yc_own_hands_out("other", 5, YC_OWN_READ, NULL));
    CHECK(yc_own_hands_out("other", 5, YC_OWN_AUTO_NEW, "{\"v\":1,\"own\":{\"t\":\"create_automation\",\"auto\":12}}"));   /* a bot's: only with its card on it */
    CHECK(yc_own_hands_out("other", 5, YC_OWN_ASK, "{\"own\":{\"t\":\"ask_owner\",\"ask\":3}}"));
    CHECK(!yc_own_hands_out("other", 5, YC_OWN_AUTO_NEW, "{\"own\":{\"t\":\"create_automation\",\"end\":\"error\"}}") && !yc_own_hands_out("other", 5, YC_OWN_ASK, NULL));
    CHECK(!yc_own_hands_out("other", 5, YC_OWN_REMEMBER, "{\"own\":{\"t\":\"remember\",\"ask\":3}}"));
}
