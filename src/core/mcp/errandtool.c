/* errandtool.h */
#include "core/mcp/errandtool.h"
#include "core/agent/errand.h"
#include <stdlib.h>
#include <string.h>

#define WAIT_LONG 3500.0       /* Claude Code and Codex are told to wait an hour for a tool of ycode's (a batch ends long before) */
#define WAIT_SHORT 45.0        /* others often give a tool a minute, and cannot be told */

static const char TOOL[] =
    ",{\"name\":\"look_into\",\"description\":\"Send agents to find things out for you, so that what they read does not fill your context. Each looks in "
    "the code, or on the web, on its own; it changes nothing; you get back only what it found, with files and lines or links. Questions that do not "
    "depend on each other go in one call: they are looked into side by side, and this returns when all are back, in a minute or a few (waiting costs you "
    "nothing). Use it when an answer takes reading more than about three files, and for looking things up on the web. Not for what one or two files you "
    "know answer, nor for a file you are about to change (read that yourself), nor where each answer decides the next question. They know nothing of "
    "this conversation and cannot be asked again: put into each question what it takes to understand it.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"tasks\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":8,\"items\":{\"type\":\"object\",\"properties\":{"
    "\"question\":{\"type\":\"string\",\"description\":\"What to find out, complete on its own, and what the answer must have in it (field names, the exact error, a version).\"},"
    "\"kind\":{\"type\":\"string\",\"enum\":[\"code\",\"web\"],\"description\":\"code (default): in a project's files. web: on the web.\"},"
    "\"project\":{\"type\":[\"integer\",\"string\"],\"description\":\"Whose code: a project's id or name (a bot's home only: one list_projects names); default: this thread's.\"},"
    "\"start_at\":{\"type\":\"string\",\"description\":\"Files or folders to begin with, where you know some. For code that is in a worktree its whole path: that worktree is looked in then.\"}},\"required\":[\"question\"]}}},\"required\":[\"tasks\"]}}";

const char *yc_errandtool_list(void) { return TOOL; }

#define WHEN "\nReading much to learn little fills your context. When an answer takes reading more than about three files, or looking on the web, send it out with look_into " \
             "(several questions in one call) and keep only what comes back."
const char *yc_errandtool_when(bool changes) { return changes ? WHEN " Read for yourself what you are about to change.\n" : WHEN "\n"; }

bool yc_errandtool_offered(const yc_thread *t) { return t && !t->bot_low && yc_errand_can(); }

static char *start_at(yyjson_val *v) {   /* a string, or (said so by some) a list of them */
    if (yyjson_is_str(v)) return yb_strdup(yyjson_get_str(v));
    yb_buf b = { 0 };
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(v, i, n, x) {
        if (!yyjson_is_str(x) || b.len > 4096) continue;
        if (b.len) yb_buf_puts(&b, ", ");
        yb_buf_puts(&b, yyjson_get_str(x));
    }
    if (!b.len) return NULL;
    yb_buf_append(&b, "", 1);
    return yb_buf_take(&b);
}

int64_t yc_errandtool_start(yc_thread *t, yyjson_val *args, unsigned own, int64_t (*project_of)(const yc_thread *t, yyjson_val *args, char **err), char **no) {
    *no = NULL;
    if (t->bot_low) { *no = yb_strdup("Others speak in this conversation, so it may not send agents out."); return 0; }
    yyjson_val *tasks = yyjson_obj_get(args, "tasks"), *v;
    size_t i, count, n = yyjson_arr_size(tasks);
    if (!n) { *no = yb_strdup("tasks is a list of questions: [{\"question\": \"...\"}]."); return 0; }
    if (n > YC_ERRANDS_CALL) { *no = yb_printf("At most %d questions in one call: send the most useful ones first, the rest in the next.", YC_ERRANDS_CALL); return 0; }
    yc_errand_ask ask[YC_ERRANDS_CALL];
    char *starts[YC_ERRANDS_CALL];
    memset(ask, 0, sizeof ask);
    memset(starts, 0, sizeof starts);
    int k = 0;
    yyjson_arr_foreach(tasks, i, count, v) {
        const char *q = yyjson_is_str(v) ? yyjson_get_str(v) : yyjson_get_str(yyjson_obj_get(v, "question"));
        const char *kind = yyjson_get_str(yyjson_obj_get(v, "kind"));
        if (q) q += strspn(q, " \t\r\n");
        if (!q || !*q) *no = yb_printf("Task %d has no question.", (int)i + 1);
        else if (strlen(q) > YC_ERRAND_QUESTION) *no = yb_printf("Task %d is longer than %d KB: ask what is to be found out, not what you know already.", (int)i + 1, (int)(YC_ERRAND_QUESTION >> 10));
        else if (kind && strcmp(kind, "code") && strcmp(kind, "web")) *no = yb_printf("Task %d: kind is code or web.", (int)i + 1);
        if (*no) break;
        ask[k].question = q;
        ask[k].kind = kind && !strcmp(kind, "web") ? YC_ERRAND_WEB : YC_ERRAND_CODE;
        if (ask[k].kind == YC_ERRAND_CODE) {
            ask[k].project = project_of(t, v, no);
            if (!ask[k].project) break;
            ask[k].start_at = starts[k] = start_at(yyjson_obj_get(v, "start_at"));
        }
        k++;
    }
    int64_t batch = *no ? 0 : yc_errands_send(t, ask, k, own, no);
    for (int j = 0; j < YC_ERRANDS_CALL; j++) free(starts[j]);
    return batch;
}

double yc_errandtool_wait(const yc_thread *t) {
    const char *e = getenv("YCODE_ERRANDS_WAIT_SECS");   /* tests: sooner */
    if (e && atof(e) > 0) return atof(e);
    return t->driver == &YA_DRIVER_CLAUDE || t->driver == &YA_DRIVER_CODEX ? WAIT_LONG : WAIT_SHORT;
}

char *yc_errandtool_later(void) {
    return yb_strdup("They are still looking. What they find comes to you as a message when all are back: go on with what does not depend on it, or end your turn. Do not ask the same again.");
}
