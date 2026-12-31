/* A call of ycode's own tools read from its row (client/owntool.h): the core's word, an older row's words, what is not one. */
#include "unit.h"
#include "client/msgcard.h"
#include "client/ownask.h"
#include "client/ownsay.h"
#include "client/owntool.h"
#include "present/toolrow.h"
#include "ui/lang/tr.h"
#include <stdlib.h>
#include <string.h>

/* what a row says: every id one of the texts, the parts by how it stands */
static bool text(const char *id) { return !id || yc_tr_find(id) >= 0; }
static const char *given;   /* its arguments */
static yc_own_say said(const char *own, int status, const char *title, const char *output, const char *now) {
    yc_own o;
    yc_own_say s;
    yc_own_read(title, given, output, own, &o);
    yc_own_say_of(&o, &(yc_own_row){ status, title, output, now != NULL, now, -1 }, &s);
    CHECK(text(s.verb) && text(s.how) && text(s.name_id));
    return s;
}
static void says(void) {
    for (int tool = 1; tool < YC_OWN_COUNT; tool++) {   /* every tool, every way it can stand */
        static const char *const ends[] = { "", "done", "error", "stopped", "waiting", "late" };
        CHECK(yc_own_says(tool));
        for (int st = YA_TASK_PENDING; st <= YA_TASK_SKIPPED; st++) for (int e = 0; e < 6; e++) {
            yc_own o;
            memset(&o, 0, sizeof o);
            o.tool = tool; o.ms = -1; o.count = -1;
            yb_snprintf(o.end, sizeof o.end, "%s", ends[e]);
            yc_own_say s;
            yc_own_say_of(&o, &(yc_own_row){ st, "web-1 $ ls", "no", false, NULL, -1 }, &s);
            CHECK((s.verb || tool == YC_OWN_SSH_EXEC) && text(s.verb) && text(s.how) && text(s.name_id) && s.mark >= 1 && s.mark <= 4 && s.tk < YA_TK_COUNT);
        }
    }
    CHECK(!yc_own_says(0) && !yc_own_says(YC_OWN_COUNT));
    yc_own_say s = said("{\"own\":{\"t\":\"read_thread\",\"thread\":4,\"name\":\"as it was\"}}", YA_TASK_DONE, "x", NULL, "its title\nnow");
    CHECK(!strcmp(s.verb, "chat-own-read-done") && s.arg_name && !strncmp(s.name, "its title", 9) && s.mark == 2 && s.tk == YA_TK_AGENT && s.ms < 0);
    s = said("{\"own\":{\"t\":\"read_thread\",\"thread\":4,\"name\":\"as it was\"}}", YA_TASK_DONE, "x", NULL, NULL);
    CHECK(s.mark == 4 && !strcmp(s.name, "as it was"));   /* gone: the name it had */
    s = said("{\"own\":{\"t\":\"wait_thread\",\"thread\":4,\"end\":\"error\",\"ms\":72000}}", YA_TASK_FAILED, "x", "its turn failed", NULL);
    CHECK(!strcmp(s.verb, "chat-own-wait-done") && s.mark == 3 && !strcmp(s.how, "chat-card-end-error") && s.ms == 72000 && s.took_first && !strcmp(s.name_id, "chat-own-nth") && s.name_n == 4);
    given = "{\"thread_id\":4,\"message\":\"look again\\nand more\"}";
    s = said("{\"own\":{\"t\":\"send_to_thread\",\"thread\":4}}", YA_TASK_RUNNING, "x", NULL, "t");
    given = NULL;
    CHECK(!strcmp(s.verb, "chat-own-send-now") && !strcmp(s.name, "t") && !strcmp(s.arg, "look again") && !s.arg_name);
    s = said("{\"own\":{\"t\":\"create_worktree\",\"end\":\"error\"}}", YA_TASK_FAILED, "x", "The worktree could not be made: it is there\nmore", NULL);
    CHECK(!strcmp(s.verb, "chat-own-worktree-fail") && !strcmp(s.arg, "it is there"));
    s = said("{\"own\":{\"t\":\"ssh_exec\",\"host\":\"web-1\",\"exit\":2,\"ms\":3400}}", YA_TASK_DONE, "web-1 $ make\nand more", NULL, NULL);
    CHECK(!s.verb && !strcmp(s.arg, "web-1 $ make") && s.mark == 3 && !strcmp(s.how, "chat-tool-exit") && s.how_n == 2 && s.ms == 3400 && !s.took_first && s.tk == YA_TK_EXECUTE);
    s = said("{\"own\":{\"t\":\"create_automation\",\"name\":\"Watch it\",\"end\":\"waiting\",\"ask\":3}}", YA_TASK_DONE, "x", "asked", NULL);
    CHECK(!strcmp(s.verb, "chat-own-auto-new-ask") && !strcmp(s.arg, "Watch it"));
    s = said("{\"own\":{\"t\":\"list_threads\",\"threads\":[4,5],\"more\":3}}", YA_TASK_DONE, "x", NULL, NULL);
    CHECK(s.n == 5 && !s.arg[0] && !s.arg_name && s.tk == YA_TK_LIST);
    given = "{\"tasks\":[{\"question\":\"Where is it?\\nAnd who calls it?\"}]}";   /* one sent to find out: its question; several: how many */
    s = said("{\"own\":{\"t\":\"look_into\",\"threads\":[21],\"ms\":4000}}", YA_TASK_FAILED, "x", "not found", NULL);
    CHECK(!strcmp(s.verb, "chat-own-look-done") && s.n == 1 && !strcmp(s.arg, "Where is it?") && s.ms == 4000 && s.mark == 2 && s.tk == YA_TK_AGENT);   /* (it went) */
    s = said("{\"own\":{\"t\":\"look_into\"}}", YA_TASK_FAILED, "x", "Too many are waiting\nnow", NULL);
    CHECK(!strcmp(s.verb, "chat-own-look-fail") && !strcmp(s.arg, "Too many are waiting") && s.mark == 3);
    given = NULL;
    s = said("{\"own\":{\"t\":\"look_into\",\"threads\":[21,22,23]}}", YA_TASK_RUNNING, "x", NULL, NULL);
    CHECK(!strcmp(s.verb, "chat-own-look-now") && s.n == 3 && !s.arg[0] && s.mark == 1);
    /* a background task: as it was when its agent was answered */
#define TASK(more) "{\"own\":{\"t\":\"start_task\",\"name\":\"the tests\"" more "}}"
#define LOOK_AT(more) "{\"own\":{\"t\":\"check_task\"" more "}}"
    s = said(TASK(",\"end\":\"late\",\"ms\":5000"), YA_TASK_DONE, "x", "Task 3 goes on", NULL);
    CHECK(!strcmp(s.verb, "chat-own-task-done") && s.arg_name && !strcmp(s.name, "the tests") && s.mark == 2 && !s.how && s.ms < 0 && s.tk == YA_TK_EXECUTE);
    s = said(TASK(",\"end\":\"waiting\""), YA_TASK_RUNNING, "x", NULL, NULL);
    CHECK(!strcmp(s.verb, "chat-own-task-now") && s.arg_name && s.mark == 1);
    s = said(TASK(",\"end\":\"done\",\"ms\":2100"), YA_TASK_DONE, "x", "ok", NULL);
    CHECK(!strcmp(s.verb, "chat-own-task-ran") && s.ms == 2100 && s.mark == 2);
    s = said(TASK(",\"end\":\"error\",\"ms\":2100"), YA_TASK_FAILED, "x", "Task 3 failed", NULL);
    CHECK(!strcmp(s.verb, "chat-own-task-broke") && s.arg_name && s.ms == 2100 && s.mark == 3);
    s = said(TASK(",\"ms\":900"), YA_TASK_FAILED, "x", "The person refused it.\nmore", NULL);
    CHECK(!strcmp(s.verb, "chat-own-task-fail") && !s.arg_name && !strcmp(s.arg, "The person refused it.") && s.mark == 3);
    s = said(LOOK_AT(",\"name\":\"the tests\",\"end\":\"error\""), YA_TASK_DONE, "x", "Task 3 failed", NULL);
    CHECK(!strcmp(s.verb, "chat-own-tasks-one") && !strcmp(s.how, "chat-card-end-error") && s.mark == 2);   /* (looking did not) */
    s = said(LOOK_AT(",\"name\":\"the tests\",\"end\":\"late\""), YA_TASK_DONE, "x", "it runs", NULL);
    CHECK(!strcmp(s.how, "chat-own-tasks-on"));
    s = said(LOOK_AT(""), YA_TASK_DONE, "x", "none", NULL);
    CHECK(!strcmp(s.verb, "chat-own-tasks-done") && !s.name[0] && !s.arg[0]);
}

/* plan 30: what the main conversation did with its list */
#define OWN_WORK(what) "{\"v\":1,\"tool\":\"mcp__ycode__set_work\",\"own\":{\"t\":\"set_work\"," what "}}"
static void works(void) {
    static const char *const dids[] = { "add", "return", "pass", "again", "start", "change", "drop", "decide", "stop", "go", "hand", "auto" };
    for (size_t i = 0; i < sizeof dids / sizeof dids[0]; i++) {   /* each in words of its own */
        char own[200];
        yb_snprintf(own, sizeof own, OWN_WORK("\"did\":\"%s\",\"item\":7,\"name\":\"The export\",\"n\":1"), dids[i]);
        yc_own_say s = said(own, YA_TASK_DONE, "x", "#7", NULL);
        CHECK(s.verb && !strncmp(s.verb, "chat-own-work-", 14) && !strcmp(s.verb + 14, dids[i]) && s.arg_name && !strcmp(s.name, "The export") && s.n == 1 && !s.how && s.mark == 2 && s.tk == YA_TK_LIST);
    }
    yc_own_say s = said(OWN_WORK("\"did\":\"pass\",\"item\":7,\"more\":2,\"name\":\"The export\",\"n\":3"), YA_TASK_DONE, "x", "#7", NULL);
    CHECK(!strcmp(s.verb, "chat-own-work-pass") && s.n == 3 && !s.arg_name && !strcmp(s.how, "chat-own-work-more") && s.how_n == 2);   /* several: how many, and what else */
    s = said(OWN_WORK("\"did\":\"rm\",\"n\":1"), YA_TASK_DONE, "x", "#7", NULL);
    CHECK(!strcmp(s.verb, "chat-own-work-done"));   /* (one this build does not know) */
    s = said(OWN_WORK("\"end\":\"error\""), YA_TASK_FAILED, "x", "Nothing was changed:\n- start: #9 is not on the list\n- add: no title", NULL);
    CHECK(!strcmp(s.verb, "chat-own-work-fail") && !strcmp(s.arg, "start: #9 is not on the list") && s.mark == 3);
    s = said(OWN_WORK("\"did\":\"add\""), YA_TASK_RUNNING, "x", NULL, NULL);
    CHECK(!strcmp(s.verb, "chat-own-work-now") && s.mark == 1);
    s = said("{\"own\":{\"t\":\"worklist\",\"item\":7,\"name\":\"The export\"}}", YA_TASK_DONE, "x", "#7", NULL);
    CHECK(!strcmp(s.verb, "chat-own-worklist-one") && s.arg_name && !strcmp(s.name, "The export"));
    s = said("{\"own\":{\"t\":\"worklist\"}}", YA_TASK_DONE, "x", "20 items", NULL);
    CHECK(!strcmp(s.verb, "chat-own-worklist-done") && !s.arg_name && !s.how);

    /* how far one that does an item is: the step it is at; none, all are done */
    s = said("{\"own\":{\"t\":\"set_steps\",\"name\":\"Write it\"}}", YA_TASK_DONE, "x", "Step 2 of 3.", NULL);
    CHECK(!strcmp(s.verb, "chat-own-steps-at") && !strcmp(s.arg, "Write it") && !s.arg_name && s.mark == 2);
    s = said("{\"own\":{\"t\":\"set_steps\"}}", YA_TASK_DONE, "x", "All 3 steps done.", NULL);
    CHECK(!strcmp(s.verb, "chat-own-steps-done") && !s.arg[0]);
    s = said("{\"own\":{\"t\":\"set_steps\"}}", YA_TASK_FAILED, "x", "There are no steps yet: give them, with at.", NULL);
    CHECK(!strcmp(s.verb, "chat-own-steps-fail") && !strcmp(s.arg, "There are no steps yet: give them, with at."));

    /* those it added: number and title, no more than a call can add; what is neither is left out */
    yc_own o;
    const char *add = OWN_WORK("\"did\":\"add\",\"item\":7,\"items\":[[7,\"The export\"],[8,3],[0,\"none\"],[\"9\",\"none\"],8,[],[10]],\"name\":\"The export\",\"n\":3");
    CHECK(yc_own_read("mcp__ycode__set_work", NULL, NULL, add, &o) && o.tool == YC_OWN_SET_WORK && yc_own_is_work(o.tool) && !strcmp(o.did, "add") && o.item == 7 && o.count == 3);
    CHECK(o.nworks == 3 && o.works[0].id == 7 && !strcmp(o.works[0].name, "The export") && o.works[1].id == 8 && !o.works[1].name[0] && o.works[2].id == 10);
    CHECK(yc_own_hands_out(NULL, 0, YC_OWN_SET_WORK, add) && !yc_own_hands_out(NULL, 0, YC_OWN_SET_WORK, OWN_WORK("\"did\":\"pass\",\"item\":7")) && !yc_own_hands_out(NULL, 0, YC_OWN_SET_WORK, NULL) &&
          !yc_own_hands_out(NULL, 0, YC_OWN_WORKLIST, NULL));
    yb_buf b = { 0 };
    yb_buf_puts(&b, "{\"own\":{\"t\":\"set_work\",\"did\":\"add\",\"items\":[");
    for (int i = 0; i < 40; i++) yb_buf_puts(&b, i ? ",[5,\"\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\xe4\xb8\xad\"]" : "[4,\"a\"]");
    yb_buf_puts(&b, "]}}");
    CHECK(yc_own_read(NULL, NULL, NULL, b.p, &o) && o.nworks == YC_OWN_WORKS && strlen(o.works[1].name) == YC_OWN_WORK_NAME);   /* (20 of three bytes: not cut inside one) */
    yb_buf_free(&b);

    /* the card of an account says which item it is of */
    static const char cards[] = "[{\"kind\":\"report\",\"thread\":4,\"work\":31,\"title\":\"a\"},{\"kind\":\"report\",\"thread\":5},{\"kind\":\"report\",\"work\":-3},{\"kind\":\"report\",\"work\":\"7\"}]";
    yc_card_view c[YC_CARDS_MAX];
    CHECK(yc_cards_read(cards, sizeof cards - 1, 10, c, YC_CARDS_MAX) == 4 && c[0].work == 31 && c[0].thread == 4 && !c[1].work && !c[2].work && !c[3].work);

    /* what a background task printed, out of its fence; its last lines */
    size_t n;
    const char *out;
    yc_card_line l[3];
#define OUT(s, want) (out = yc_card_output(s, sizeof s - 1, &n), n == sizeof want - 1 && !memcmp(out, want, n))   /* (n read once it is written: which of a call's arguments comes first is the compiler's) */
    CHECK(OUT("```\na\nb\n```", "a\nb"));
    CHECK(OUT("````\n```\nx\n```\n````", "```\nx\n```"));
    CHECK(OUT("```\n\n```", ""));
    CHECK(OUT("plain\n```", "plain\n```"));
    CHECK(OUT("```\n```", "```\n```"));   /* (no line between: not one) */
    CHECK(OUT("", ""));
#undef OUT
#define TAIL(s) yc_card_tail(s, sizeof s - 1, l, 3)
    static const char five[] = "one\ntwo\n\n  \nthree\nfour\r\n\n";
    CHECK(TAIL(five) == 3 && !strncmp(five + l[0].at, "two", l[0].len) && l[0].len == 3 && !strncmp(five + l[1].at, "three", 5) && !strncmp(five + l[2].at, "four", 4));
    CHECK(TAIL("one") == 1 && l[0].at == 0 && l[0].len == 3);
    CHECK(TAIL("\n \n\t\n") == 0 && TAIL("") == 0);
#undef TAIL
}

/* a request to call one: a row for every argument, whatever it is */
static const char *title4(void *u, int64_t id) { (void)u; return id == 4 ? "Fix the parser" : NULL; }
static const char *role_r(void *u, const char *id, const char **agent) { (void)u; if (strcmp(id, "reviewer")) return NULL; *agent = "codex-cli"; return "Reviewer"; }
static const char *agent_c(void *u, const char *id) { (void)u; return !strcmp(id, "codex-cli") ? "Codex" : NULL; }
static const char *project_8(void *u, int64_t id) { (void)u; return id == 8 ? "api" : NULL; }
static const yc_own_ask_row *row_of(const yc_own_ask_rows *b, const char *label) {
    for (int i = 0; i < b->n; i++) if (!strcmp(b->r[i].label ? b->r[i].label : b->r[i].key, label)) return &b->r[i];
    return NULL;
}
static void asks(void) {
    static yc_own_ask_rows b;
    yc_own_ask_know k = { NULL, title4, role_r, agent_c, NULL, "codex-cli", NULL, NULL, NULL, false, project_8 };
    yyjson_doc *d;
#define ASKED(title, json) yc_own_asked a = yc_own_ask_read(title, json, strlen(json), &d); yc_own_ask_rows_of(&a, &k, &b); \
    for (int i = 0; i < b.n; i++) CHECK(text(b.r[i].label) && text(b.r[i].text) && (b.r[i].label || b.r[i].key[0]) && b.r[i].at < b.pool.len)
#define VALUE(label) (row_of(&b, label) ? b.pool.p + row_of(&b, label)->at : "")
    {
        ASKED("mcp__ycode__start_thread", "{\"task\":\"Look at it\\nwell\",\"role\":\"reviewer\",\"model\":\"m1\",\"new_thing\":{\"a\":[1,2]},\"notify\":true}");
        CHECK(a.tool == YC_OWN_START && !strcmp(VALUE("chat-own-ask-who"), "Reviewer \xc2\xb7 Codex \xc2\xb7 m1"));
        CHECK(!strcmp(row_of(&b, "chat-own-ask-where")->text, "chat-own-ask-where-role") && !strcmp(row_of(&b, "chat-own-ask-mode")->text, "chat-own-ask-mode-same"));
        CHECK(!strcmp(VALUE("new_thing"), "{\"a\":[1,2]}") && !strcmp(row_of(&b, "chat-own-ask-notify")->text, "chat-own-ask-yes"));
        CHECK(b.r[b.n - 1].block && !strcmp(b.r[b.n - 1].label, "chat-own-ask-task") && !strcmp(VALUE("chat-own-ask-task"), "Look at it\nwell"));   /* last: it may be long */
        yc_own_ask_short s;
        yc_own_ask_short_of(&a, &s);
        CHECK(!strcmp(s.kind, "chat-own-ask-start") && !strcmp(s.what, "Look at it") && !s.thread);
        yyjson_doc_free(d);
    }
    {   /* one of another kind than the rows read is still said, by its own name; so is a string with a NUL in it */
        ASKED("ycode: start_thread", "Codex says why\n\n{\"task\":\"x\",\"worktree\":7,\"mode\":[\"full\"],\"agent\":\"codex-cli\\u0000; and\"}");
        CHECK(!strcmp(VALUE("worktree"), "7") && !strcmp(VALUE("mode"), "[\"full\"]") && !strcmp(VALUE("agent"), "\"codex-cli\\u0000; and\""));
        yyjson_doc_free(d);
    }
    {
        ASKED("mcp__ycode__send_to_thread", "{\"thread_id\":4,\"message\":\"hi\"}");
        CHECK(row_of(&b, "chat-own-ask-thread")->thread == 4 && !strcmp(VALUE("chat-own-ask-thread"), "Fix the parser") && !yc_own_ask_plain(a.tool));
        yc_own_ask_short s;
        yc_own_ask_short_of(&a, &s);
        CHECK(s.thread == 4 && !s.what[0]);
        yyjson_doc_free(d);
    }
    {
        ASKED("mcp__ycode__read_thread", "{\"thread_id\":9}");
        CHECK(!strcmp(row_of(&b, "chat-own-ask-thread")->text, "chat-own-nth") && !strcmp(VALUE("chat-own-ask-thread"), "9") && yc_own_ask_plain(a.tool));
        yyjson_doc_free(d);
    }
    {   /* the list of work: what is added first is what the row is of */
        ASKED("mcp__ycode__set_work", "{\"add\":[{\"title\":\"The export\",\"said\":\"fix it\"},{\"title\":\"b\"}],\"start\":[3]}");
        yc_own_ask_short s;
        yc_own_ask_short_of(&a, &s);
        CHECK(a.tool == YC_OWN_SET_WORK && !strcmp(s.kind, "chat-own-ask-work") && !strcmp(s.what, "The export") && !yc_own_ask_plain(a.tool) && yc_own_ask_plain(YC_OWN_WORKLIST));
        yyjson_doc_free(d);
    }
    {   /* a background task: its command whole, the numbers in words; one of another kind as it was given */
        ASKED("ycode: start_task", "{\"command\":\"make test\",\"title\":\"the tests\",\"every_seconds\":60,\"minutes\":\"many\"}");
        yc_own_ask_short s;
        yc_own_ask_short_of(&a, &s);
        CHECK(!strcmp(s.kind, "chat-own-ask-run") && !strcmp(s.what, "the tests") && !yc_own_ask_plain(a.tool) && yc_own_ask_plain(YC_OWN_TASK_CHECK));
        CHECK(b.n == 4 && b.r[3].block && b.r[3].code && !strcmp(VALUE("chat-own-ask-command"), "make test") && !strcmp(VALUE("chat-own-ask-what"), "the tests") && !strcmp(VALUE("minutes"), "many"));
        CHECK(!strcmp(VALUE("chat-own-ask-every"), "60") && !strcmp(row_of(&b, "chat-own-ask-every")->text, "chat-own-ask-seconds"));
        yyjson_doc_free(d);
    }
    {   /* a worktree: what is not given and matters is there; the branch when it is known, else the name asked for */
        ASKED("mcp__ycode__create_worktree", "{\"name\":\"fix it\",\"carry\":true}");
        CHECK(!strcmp(VALUE("name"), "fix it") && !strcmp(row_of(&b, "chat-own-ask-base")->text, "chat-own-ask-base-head") && !strcmp(row_of(&b, "chat-own-ask-carry")->text, "chat-own-ask-carry-yes"));
        k.branch = "ycode/fix-it"; k.from = "main"; k.setup = "make";
        yc_own_ask_rows_of(&a, &k, &b);
        CHECK(!row_of(&b, "name") && !strcmp(VALUE("chat-own-ask-branch"), "ycode/fix-it") && !strcmp(VALUE("chat-own-ask-base"), "main") && !strcmp(row_of(&b, "chat-own-ask-setup")->text, "chat-own-ask-setup-not"));
        yyjson_doc_free(d);
    }
    {   /* agents sent to find out: each question whole, with all that was said of it; not as the tool takes them: as written */
        ASKED("mcp__ycode__look_into", "{\"tasks\":[{\"question\":\"Where?\\nAnd who?\",\"project\":8,\"start_at\":\"src/a.c\"},{\"kind\":\"web\",\"question\":\"What is new?\",\"extra\":[1]},\"Why?\",{\"question\":\"q\",\"kind\":\"rm\",\"project\":9}],\"more\":1}");
        CHECK(b.n == 5 && !strcmp(VALUE("more"), "1") && !strcmp(b.r[1].label, "chat-own-ask-look-code") && !strcmp(b.pool.p + b.r[1].at, "Where?\nAnd who?\n\n- project: api\n- start_at: src/a.c"));
        CHECK(!strcmp(b.r[2].label, "chat-own-ask-look-web") && !strcmp(b.pool.p + b.r[2].at, "What is new?\n\n- extra: [1]") && !strcmp(b.pool.p + b.r[3].at, "Why?") && !strcmp(b.pool.p + b.r[4].at, "q\n\n- kind: rm\n- project: 9"));
        yc_own_ask_short s;
        yc_own_ask_short_of(&a, &s);
        CHECK(!strcmp(s.kind, "chat-own-ask-look") && !strcmp(s.what, "Where?") && !yc_own_ask_plain(a.tool));
        yyjson_doc_free(d);
    }
    {
        ASKED("mcp__ycode__look_into", "{\"tasks\":[{\"question\":\"a\\u0000b\"}]}");
        CHECK(b.n == 1 && !strcmp(VALUE("tasks"), "[{\"question\":\"a\\u0000b\"}]"));
        yyjson_doc_free(d);
    }
    {   /* cut short: said to be, no rows made up; not one of them: nothing */
        yc_own_asked a = yc_own_ask_read("mcp__ycode__start_thread", "{\"task\":\"x", 11, &d);
        CHECK(a.tool && a.cut && !a.args && !d);
        a = yc_own_ask_read("Read: x", "{}", 2, &d);
        CHECK(!a.tool && !d);
        char many[1200] = "{\"k0\":0";
        for (int i = 1; i < 60; i++) yb_snprintf(many + strlen(many), sizeof many - strlen(many), ",\"k%d\":%d", i, i);
        strcat(many, "}");
        a = yc_own_ask_read("mcp__ycode__reply", many, strlen(many), &d);
        yc_own_ask_rows_of(&a, &k, &b);
        CHECK(b.n == 1 && b.r[0].block && strstr(b.pool.p, "\"k59\": 59"));   /* more than there are rows: all of it, as given */
        yyjson_doc_free(d);
    }
    {   /* no arguments at all */
        yc_own_asked a = yc_own_ask_read("mcp__ycode__list_threads", NULL, 0, &d);
        yc_own_ask_rows_of(&a, NULL, &b);
        CHECK(a.tool == YC_OWN_THREADS && !a.cut && !b.n && !d);
    }
    yb_buf_free(&b.pool);
#undef ASKED
#undef VALUE
}

void test_owntool(void) {
    says();
    works();
    asks();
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
    CHECK(yc_own_read("mcp__ycode__start_thread", "{}", "8 threads you started are still at work, as many as may be at once.", NULL, &o) && !o.thread);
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

    /* look_into: what each was asked (its first line that says something), which of them look on the web, their conversations */
    CHECK(yc_own_read("mcp__ycode__look_into", "{\"tasks\":[{\"question\":\"\\n  Where is it?\\nAnd who calls it?\"},{\"question\":\"What is new?\",\"kind\":\"web\"},{\"kind\":\"web\"},7]}", NULL,
                      "{\"own\":{\"t\":\"look_into\",\"threads\":[21,22,23],\"ms\":4000}}", &o));
    CHECK(o.tool == YC_OWN_LOOK && o.nasks == 4 && o.web == 6 && !strcmp(o.asks[0], "Where is it?") && !strcmp(o.asks[1], "What is new?") && !o.asks[2][0] && !o.asks[3][0]);
    CHECK(o.nthreads == 3 && o.threads[2] == 23 && !strcmp(o.line, "Where is it?"));
    char many[900] = "{\"tasks\":[";
    for (int i = 0; i < 20; i++) strcat(many, i ? ",{\"question\":\"q\"}" : "{\"question\":\"q\"}");
    strcat(many, "]}");
    CHECK(yc_own_read("mcp__ycode__look_into", many, NULL, NULL, &o) && o.nasks == YC_OWN_ASKS);
    CHECK(yc_own_read("mcp__ycode__look_into", "{\"tasks\":\"where?\"}", NULL, NULL, &o) && !o.nasks && !o.web);
    CHECK(yc_own_hands_out(NULL, 0, YC_OWN_LOOK, NULL));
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
