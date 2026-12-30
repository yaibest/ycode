/* start_task, check_task (tasktool.h). */
#include "core/mcp/tasktool.h"
#include "core/agent/tasks.h"
#include "core/mcp/owncall.h"
#include <stdlib.h>
#include <string.h>

#define ALWAYS ",\"_meta\":{\"anthropic/alwaysLoad\":true}"   /* (Claude Code lists a server's tools without what they take, unless told so) */
#define ANSWER_LONG 3500.0     /* Claude Code and Codex wait an hour for a tool of ycode's (errandtool.c) */
#define ANSWER_SHORT 45.0      /* others often a minute, and cannot be told */

static const char TOOLS[] =
    ",{\"name\":\"start_task\",\"description\":\"Run a command in the background, kept by ycode: a test suite, a build, a wait for CI or a deploy. It goes on when your turn ends, and when it is over you are "
    "told, by a message that wakes you if you are not at work, with how it ended and the end of its output: so end your turn, and never sleep, poll or keep a turn open for it. Use it in place of your own background shell, which "
    "ends with your process and cannot wake you later. With every_seconds it is a look that is taken again and again until the command exits with 0. The answer comes after a few seconds: with the "
    "result if there is one already, else with what a first look said. For what takes under a minute or so, and for a server that is to stay up, use your own shell.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{"
    "\"command\":{\"type\":\"string\",\"description\":\"A shell command, run in the worktree you went into, else in this conversation's folder (the answer says which; cd first for another one). No input is there for it. You are told its exit status, and how it went is judged by it: do not print it yourself, nor end with an echo or a pipe that hides it. With every_seconds: it exits with 0 once what "
    "is waited for is over, whichever way it went, and prints how; with anything else while it is not. For GitHub: s=$(gh run view RUN --json status,conclusion -q '.status+\\\" \\\"+.conclusion'); echo "
    "\\\"$s\\\"; case \\\"$s\\\" in completed*) ;; *) exit 1;; esac\"},"
    "\"title\":{\"type\":\"string\",\"description\":\"What it is, in a few words of the person's language: they see it.\"},"
    "\"every_seconds\":{\"type\":\"integer\",\"description\":\"Only for something to wait for: how long between two looks, 15 to 3600. A look may take a minute.\"},"
    "\"minutes\":{\"type\":\"integer\",\"description\":\"Its deadline: ended then, and you are told so. Default 60, at most 1440.\"}},"
    "\"required\":[\"command\",\"title\"]}" ALWAYS "},"
    "{\"name\":\"check_task\",\"description\":\"Your background tasks (start_task): with none named a list, with one how it is and the end of its output, or stop it. Not for waiting: you are told when one is "
    "over.\",\"inputSchema\":{\"type\":\"object\",\"properties\":{\"task\":{\"type\":\"integer\",\"description\":\"Its number.\"},"
    "\"stop\":{\"type\":\"boolean\",\"description\":\"End it: it is not needed any more.\"}}}}";

bool yc_tasktool_is(const char *name) { return !strcmp(name, "start_task") || !strcmp(name, "check_task"); }
const char *yc_tasktool_list(void) { return TOOLS; }
const char *yc_tasktool_when(void) {
    return "\nWhat takes longer than a minute or so (a whole test suite, a build), and waiting for something outside (CI, a deploy), goes to start_task: you are woken when it is over. Do not use your own "
           "background shell for that, nor sleep.\n";
}

bool yc_tasktool_offered(const yc_thread *t) { return t && t->id > 0 && !t->errand && !t->parent && !t->bot_low; }

bool yc_tasktool_unasked(const yc_thread *t, const char *name) {
    if (!yc_tasktool_is(name) || !yc_tasktool_offered(t)) return false;
    char words[80];
    yb_snprintf(words, sizeof words, "mcp__ycode__%s ycode: %s", name, name);
    return !yc_still_ask(words);
}

static int64_t now_ms(void) { uv_timeval64_t t; uv_gettimeofday(&t); return t.tv_sec * 1000 + t.tv_usec / 1000; }

static double hold(double secs) {   /* tests: sooner */
    const char *e = getenv("YCODE_TASK_HOLD_SECS");
    return yb_now() + (e && *e ? atof(e) : secs);
}

static char *file_of(const yc_task *k) { char id[32]; yb_snprintf(id, sizeof id, YC_TASK_ID "%lld", (long long)k->id); return yc_task_log(k->thread, id); }

static void on_row(unsigned own, const yc_task *k) {
    yc_owncall_name(own, k->title);
    yc_owncall_ended(own, k->state == YC_TASK_ASKED ? "waiting" : k->state == YC_TASK_ON ? "late" : k->how == YC_BG_END_LEFT ? "" : k->how == YC_BG_END_DONE ? "done" : k->how == YC_BG_END_AGENT || k->how == YC_BG_END_STOPPED ? "stopped" : "error");
    if (k->state == YC_TASK_OVER && k->how != YC_BG_END_LEFT) yc_owncall_took(own, (double)(k->ended - k->began) / 1000);
}

/* what is said of it now, and nothing is left to be told in a message of what it says */
static char *answer(yc_task *k, unsigned own, bool begins, bool *error) {
    char *log = file_of(k), *text = begins && k->state == YC_TASK_ON ? yc_task_began(k, log, now_ms()) : yc_task_stands(k, log, now_ms());
    *error = k->state == YC_TASK_OVER && (k->how == YC_BG_END_LEFT || (begins && k->how == YC_BG_END_FAILED));
    on_row(own, k);
    yc_task_heard(k, false);
    free(log);
    return text;
}

static bool whole(yyjson_val *args, const char *key, int *out) {   /* false: not a number */
    yyjson_val *v = yyjson_obj_get(args, key);
    *out = 0;
    if (!v || yyjson_is_null(v)) return true;
    char *end = NULL;
    const char *s = yyjson_get_str(v);
    const double d = yyjson_is_num(v) ? yyjson_get_num(v) : s ? strtod(s, &end) : -1;
    if (!(d >= 0) || (s && (end == s || *end))) return false;
    *out = d > 1e6 ? 1000000 : d > 0 && d < 1 ? 1 : (int)d;
    return true;
}

static bool blank(const char *s) { return !s || !s[strspn(s, " \t\r\n")]; }

static char *asked(yyjson_val *args, const char **cmd, const char **title, int *every, int *minutes) {   /* what is wrong with it, NULL nothing */
    yyjson_val *c = yyjson_obj_get(args, "command");
    *cmd = yyjson_get_str(c);
    *title = yyjson_get_str(yyjson_obj_get(args, "title"));
    if (blank(*cmd)) return yb_strdup("A command is needed.");
    if (strlen(*cmd) != yyjson_get_len(c)) return yb_strdup("The command has a NUL in it.");
    if (strlen(*cmd) > YC_TASK_COMMAND) return yb_printf("The command is longer than %u KB: put it into a script and run that.", YC_TASK_COMMAND >> 10);
    if (blank(*title)) return yb_strdup("A title is needed: what it is, in a few words.");
    if (!whole(args, "every_seconds", every)) return yb_strdup("every_seconds is a number of seconds, 15 to 3600; leave it out for a command that is run once.");
    if (!whole(args, "minutes", minutes)) return yb_strdup("minutes is a number, 1 to 1440.");
    return NULL;
}

static char *list_of(const yc_thread *t) {
    yc_task *k[16];
    const int n = yc_tasks_each(t, k, 16);
    yb_buf b = { 0 };
    yb_buf_puts(&b, n ? "task\ttitle\tis\tfor\tcommand\n" : "This conversation has no background tasks.");
    for (int i = 0; i < n; i++) { char *l = yc_task_line(k[i], now_ms()); yb_buf_puts(&b, l); free(l); }
    return yb_buf_take(&b);
}

bool yc_tasktool_call(yc_thread *t, const char *name, yyjson_val *args, unsigned own, yc_taskwait *w, char **text, bool *error) {
    memset(w, 0, sizeof *w);
    *text = NULL;
    *error = true;
    if (!yc_tasktool_offered(t)) { *text = yb_strdup("This conversation cannot have background tasks."); return true; }
    w->late = yb_now() + (t->driver == &YA_DRIVER_CLAUDE || t->driver == &YA_DRIVER_CODEX ? ANSWER_LONG : ANSWER_SHORT);
    if (!strcmp(name, "start_task")) {
        const char *cmd, *title;
        int every, minutes;
        if ((*text = asked(args, &cmd, &title, &every, &minutes))) return true;
        yc_task *k = yc_task_start(t, title, cmd, every, minutes, text);
        if (!k) return true;
        w->task = k->id;
        w->begins = true;
        on_row(own, k);
        yc_owncall_say(own);
        return yc_tasktool_poll(t, own, w, text, error);
    }
    int id;
    if (!whole(args, "task", &id)) { *text = yb_strdup("task is a task's number."); return true; }
    const bool stop = yyjson_is_true(yyjson_obj_get(args, "stop"));
    if (!id && stop) { *text = yb_strdup("Which one? Name it with task."); return true; }
    if (!id) { *error = false; *text = list_of(t); return true; }
    yc_task *k = yc_task_of(t, id);
    if (!k) { char *l = list_of(t); *text = yb_printf("No such task of this conversation (those over long ago, or before YCode was started again, are forgotten).\n%s", l); free(l); return true; }
    w->task = k->id;
    yc_task_heard(k, true);
    if (stop) yc_task_stop(k, true);
    if (stop && k->state == YC_TASK_ON) return false;   /* (until its process is gone) */
    *text = answer(k, own, false, error);
    return true;
}

bool yc_tasktool_poll(yc_thread *t, unsigned own, yc_taskwait *w, char **text, bool *error) {
    yc_task *k = yc_task_of(t, w->task);
    *error = true;
    if (!k) { *text = yb_strdup("The task is gone."); return true; }
    yc_task_heard(k, true);
    if (k->state == YC_TASK_ON && !w->until) w->until = hold(k->every ? YC_TASK_HOLD_LOOK : YC_TASK_HOLD);   /* (from when it began: the person may have been asked) */
    const bool looked = w->begins && k->every && k->looks && k->state == YC_TASK_ON && k->next > 0;
    if (k->state == YC_TASK_OVER || looked || (k->state == YC_TASK_ON && yb_now() >= w->until) || yb_now() >= w->late) { *text = answer(k, own, w->begins, error); return true; }
    return false;
}
