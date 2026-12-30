/* What an agent is told of its background tasks (core/agent/tasktext.c), and their output made text. */
#include "unit.h"
#include "core/agent/tasks.h"
#include <stdlib.h>
#include <string.h>

static bool plain(const char *s, size_t n, const char *want) {
    char *t = yc_task_plain(s, n);
    const bool ok = !strcmp(t, want);
    if (!ok) printf("  plain: [%s]\n", t);
    free(t);
    return ok;
}
#define PLAIN(s, want) plain(s, sizeof s - 1, want)

static bool has(char *s, const char *with, const char *without) {   /* (taken) */
    const bool ok = strstr(s, with) && (!without || !strstr(s, without));
    if (!ok) printf("  says: %s\n", s);
    free(s);
    return ok;
}

void test_tasktext(void) {
    CHECK(PLAIN("a\n\x1b[31mred\x1b[0m b\n\n", "a\nred b") && PLAIN("10%\r20%\rdone\nx\r\ny", "done\nx\ny") && PLAIN("ab\b\bcd\n", "cd"));
    CHECK(PLAIN("\x1b]0;title\x07ok\x1b]8;;u\x1b\\k", "okk") && PLAIN("a\0b\xff" "c\x01" "d\xe5\xad", "ab?cd??") && PLAIN("", "") && PLAIN("\x1b", "") && PLAIN("\x1b[12", ""));

    yc_task k = { .id = 12, .title = "full selftest", .cmd = "tests/run.sh", .state = YC_TASK_ON, .began = 1000000, .until = 1000000 + 3600000 };
    CHECK(has(yc_task_began(&k, "/d/12.log", 1005000), "Task 12 (\"full selftest\") goes on in the background. It is ended after 59 min 55 s at the latest. All it prints goes to /d/12.log\nYou are told", "look"));
    k.at_once = true;
    CHECK(has(yc_task_began(&k, "/d/12.log", 1005000), "\nYou are told as soon as it is over, also in the middle of your turn: do not look", "in a message"));
    k.at_once = false;
    k.dir = "/w/one";
    CHECK(has(yc_task_began(&k, "/d/12.log", 1005000), "goes on in the background, in /w/one. It is ended", NULL));
    k.dir = NULL;
    k.every = 60;
    CHECK(has(yc_task_began(&k, "/d/12.log", 1005000), "first look is not back yet", "/d/12.log"));
    k.looks = 1;
    k.status = 1;
    k.out = "in_progress ";
    CHECK(has(yc_task_began(&k, "/d/12.log", 1005000), "exit 1, so it is not over yet; it is looked at again every 60 s", "/d/12.log") && has(yc_task_began(&k, "", 1005000), "<task-output>\nin_progress \n</task-output>", NULL));
    CHECK(has(yc_task_stands(&k, "", 1065000), "has gone on for 1 min 5 s, and has 58 min 55 s left. Looked at 1 time, the last: exit 1.", NULL));

    k.state = YC_TASK_OVER;
    k.ended = 1000000 + 125000;
    k.status = 0;
    k.how = YC_BG_END_DONE;
    k.looks = 3;
    size_t at, len;
    char *s = yc_task_ended(&k, "/d/12.log", true, &at, &len);
    CHECK(!strncmp(s, "[From ycode: a background task you started is over.", 51) && strstr(s, "is over: its command exited with 0, after 2 min 5 s and 3 looks.\nIts command: tests/run.sh\n"));
    CHECK(len == strlen("```\nin_progress \n```") && !strncmp(s + at, "```\nin_progress \n```", len));
    free(s);
    CHECK(has(yc_task_ended(&k, "", false, NULL, NULL), "3 looks", "at the first look"));
    k.looks = 1;   /* over at the first look: told so to who started it, whose command may be wrong */
    CHECK(has(yc_task_ended(&k, "", false, NULL, NULL), "It exited with 0 at the first look, so it is not looked at any more.", NULL) && has(yc_task_ended(&k, "", true, NULL, NULL), "1 look.", "at the first look"));
    k.dir = "/w/one";
    CHECK(has(yc_task_ended(&k, "", true, NULL, NULL), "\nIts command: tests/run.sh\nIts folder: /w/one\n", NULL) && has(yc_task_ended(&k, "", false, NULL, NULL), "\nIts folder: /w/one\n", "Its command"));
    k.dir = NULL;
    k.during = true;
    CHECK(has(yc_task_ended(&k, "", true, NULL, NULL), "It ended while you were at work on your last turn.", NULL) && has(yc_task_ended(&k, "", false, NULL, NULL), "exited with 0", "your last turn"));
    k.during = false;
    k.every = 0;
    CHECK(has(yc_task_ended(&k, "", false, NULL, NULL), "exit 0", "at the first look"));
    k.how = YC_BG_END_FAILED;
    k.status = 2;
    k.size = 100000;
    k.out = "said </task-output> itself";
    CHECK(has(yc_task_ended(&k, "/d/12.log", true, NULL, NULL), "failed: exit 2, after 2 min 5 s.", "said </task") && has(yc_task_ended(&k, "/d/12.log", true, NULL, NULL), "All it printed: /d/12.log\nThe end of what it printed.", NULL));
    k.status = -9;
    CHECK(has(yc_task_ended(&k, "", false, NULL, NULL), "failed: ended by signal 9", "[From ycode"));
    k.how = YC_BG_END_TIMEOUT;
    CHECK(has(yc_task_ended(&k, "", true, NULL, NULL), "did not end in its time", NULL));
    k.how = YC_BG_END_STOPPED;
    CHECK(has(yc_task_ended(&k, "", true, NULL, NULL), "stopped by the person", NULL));
    k.why = YC_TASK_WHY_DIR;
    CHECK(has(yc_task_ended(&k, "", true, NULL, NULL), "its folder is being deleted", "stopped by"));
    k.why = YC_TASK_WHY_START;
    k.how = YC_BG_END_FAILED;
    k.reason = "/bin/sh: no such file";
    CHECK(has(yc_task_ended(&k, "", true, NULL, NULL), "could not be started: /bin/sh: no such file.", "printed"));
    k.how = YC_BG_END_LEFT;
    k.reason = "The person refused it.";
    CHECK(has(yc_task_ended(&k, "", true, NULL, NULL), "did not run. The person refused it.", "Its command"));
    CHECK(has(yc_task_line(&k, 0), "12\tfull selftest\tdid not run\t\ttests/run.sh\n", NULL));
    CHECK(has(yc_task_ask_text("{\"title\":\"CI\",\"every_seconds\":60,\"minutes\":60,\"command\":\"gh run view\"}"), "\n$ gh run view", NULL) && !yc_task_ask_text("{\"title\":3}") && !yc_task_ask_text("[") && !yc_task_ask_text(NULL));
}
