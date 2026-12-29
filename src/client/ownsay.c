/* The words of a row of ycode's own tools, as parts (ownsay.h). */
#include "client/ownsay.h"
#include "base/util.h"
#include "present/toolrow.h"
#include <string.h>

#define CMD_SHOWN 80           /* bytes of a command inside a row's words; longer is cut */

bool yc_own_is_server(int tool) { return tool >= YC_OWN_SSH_HOSTS && tool <= YC_OWN_SSH_UPLOAD; }
bool yc_own_is_bot(int tool) { return tool >= YC_OWN_AUTOS && tool <= YC_OWN_REPLY; }
bool yc_own_is_work(int tool) { return tool == YC_OWN_WORKLIST || tool == YC_OWN_SET_WORK; }

typedef struct { const char *now, *done, *fail, *ask; } words;   /* ask: a bot's, its owner is to agree first (end "waiting"); NULL not one that is */
#define W(stem) { "chat-own-" stem "-now", "chat-own-" stem "-done", "chat-own-" stem "-fail", NULL }
#define WA(stem) { "chat-own-" stem "-now", "chat-own-" stem "-done", "chat-own-" stem "-fail", "chat-own-" stem "-ask" }
static const words WORDS[YC_OWN_COUNT] = {
    [YC_OWN_READ] = W("read"), [YC_OWN_START] = W("start"), [YC_OWN_SEND] = W("send"), [YC_OWN_WAIT] = W("wait"), [YC_OWN_STOP] = W("stop"),
    [YC_OWN_TELL] = W("tell"), [YC_OWN_THREADS] = W("threads"), [YC_OWN_ROLES] = W("roles"), [YC_OWN_PROJECTS] = W("projects"), [YC_OWN_SEARCH] = W("search"),
    [YC_OWN_WORKTREE] = W("worktree"), [YC_OWN_LOOK] = W("look"),
    [YC_OWN_SSH_HOSTS] = W("ssh-hosts"),
    [YC_OWN_SSH_EXEC] = { "chat-tool-execute-now", NULL, "chat-tool-execute-failed", NULL },   /* (done: the command alone, as any command's) */
    [YC_OWN_SSH_WAIT] = W("wait"), [YC_OWN_SSH_INPUT] = W("ssh-input"), [YC_OWN_SSH_STOP] = W("stop"), [YC_OWN_SSH_OUTPUT] = W("ssh-output"),
    [YC_OWN_SSH_LIST] = W("ssh-list"), [YC_OWN_SSH_DOWNLOAD] = W("ssh-get"), [YC_OWN_SSH_UPLOAD] = W("ssh-put"),
    [YC_OWN_WORKLIST] = W("worklist"), [YC_OWN_SET_WORK] = W("work"), [YC_OWN_STEPS] = W("steps"),
    [YC_OWN_TASK] = W("task"), [YC_OWN_TASK_CHECK] = W("tasks"),
    [YC_OWN_AUTOS] = W("autos"), [YC_OWN_AUTO_NEW] = WA("auto-new"), [YC_OWN_AUTO_CHANGE] = WA("auto-change"), [YC_OWN_AUTO_DELETE] = WA("auto-delete"),
    [YC_OWN_ASK] = W("ask"), [YC_OWN_PURPOSE] = WA("purpose"), [YC_OWN_REMEMBER] = WA("remember"), [YC_OWN_FORGET] = W("forget"), [YC_OWN_INTRO] = W("intro"), [YC_OWN_REPLY] = W("reply"),
};

bool yc_own_says(int tool) { return tool > 0 && tool < YC_OWN_COUNT && WORDS[tool].now; }

bool yc_own_failed(const yc_own *o, int status) {
    if (o->tool == YC_OWN_LOOK && o->nthreads) return false;   /* (they went: how each did is its own to say) */
    if (o->tool == YC_OWN_WAIT && o->thread) return false;   /* (its error is how that thread's turn ended) */
    if (o->tool == YC_OWN_TASK_CHECK) return status == YA_TASK_FAILED;   /* (nor one that looks at a task that failed) */
    return status == YA_TASK_FAILED || !strcmp(o->end, "error");
}

static void line_of(char *out, size_t cap, const char *s) {   /* its first line that says something */
    if (!s) s = "";
    s += strspn(s, " \n\r\t");
    size_t n = strcspn(s, "\r\n");
    if (n >= cap) n = yb_utf8_cut(s, n, cap - 1);
    memcpy(out, s, n);
    out[n] = 0;
}

static void cut(char *out, size_t cap, const char *s, size_t max) {   /* its first line, max bytes of it and a mark */
    size_t n = strcspn(s, "\r\n"), k = n > max ? yb_utf8_cut(s, n, max) : n;
    yb_snprintf(out, cap, "%.*s%s", (int)k, s, s[k] ? "\xe2\x80\xa6" : "");
}

static const char *last_part(const char *p) {
    const char *b = p;
    for (; *p; p++) if ((*p == '/' || *p == '\\') && p[1]) b = p + 1;
    return b;
}

static bool is_file(int tool) { return tool == YC_OWN_SSH_LIST || tool == YC_OWN_SSH_DOWNLOAD || tool == YC_OWN_SSH_UPLOAD; }

/* a job's answer begins with what it is ("web-1 download /tmp/x"); why, after it */
static const char *job_why(const yc_own *o, const char *s) {
    const char *nl = s ? strchr(s, '\n') : NULL;
    size_t n = strlen(o->host);
    return o->job && nl && n && !strncmp(s, o->host, n) && s[n] == ' ' ? nl + 1 : s;
}

static void server_says(const yc_own *o, const yc_own_row *r, bool running, bool bad, yc_own_say *s) {
    char cmd[200], where[400];
    if (o->name[0]) {   /* "web-1 $ make": the command it is about */
        size_t n = strlen(o->name), k = n > CMD_SHOWN ? yb_utf8_cut(o->name, n, CMD_SHOWN) : n;
        yb_snprintf(cmd, sizeof cmd, "%s $ %.*s%s", o->host, (int)k, o->name, k < n ? "\xe2\x80\xa6" : "");
    } else yb_snprintf(cmd, sizeof cmd, "%s", o->host);
    if (is_file(o->tool)) yb_snprintf(where, sizeof where, "%s %s", o->host, o->path);
    else yb_snprintf(where, sizeof where, "%s", o->tool == YC_OWN_SSH_INPUT ? cmd : o->host);
    s->tk = is_file(o->tool) || o->tool == YC_OWN_SSH_HOSTS ? YA_TK_LIST : YA_TK_EXECUTE;
    if (!running && o->exit_known && o->exit) s->mark = 3;
    yb_snprintf(s->name, sizeof s->name, "%s", o->tool == YC_OWN_SSH_DOWNLOAD || o->tool == YC_OWN_SSH_UPLOAD ? o->host : where);
    s->n = o->nsrvs + (o->tool == YC_OWN_SSH_HOSTS ? o->more : 0);
    if (o->tool == YC_OWN_SSH_EXEC) line_of(s->arg, sizeof s->arg, r->title);
    else if (bad) line_of(s->arg, sizeof s->arg, job_why(o, r->output));
    else if (o->tool == YC_OWN_SSH_INPUT) line_of(s->arg, sizeof s->arg, o->line);
    else if (o->tool == YC_OWN_SSH_LIST) line_of(s->arg, sizeof s->arg, where);
    else if (o->tool == YC_OWN_SSH_DOWNLOAD) line_of(s->arg, sizeof s->arg, last_part(o->path));
    else if (o->tool == YC_OWN_SSH_UPLOAD) line_of(s->arg, sizeof s->arg, o->path);
    else if (o->tool != YC_OWN_SSH_HOSTS) line_of(s->arg, sizeof s->arg, cmd);
    if (running || o->tool == YC_OWN_SSH_HOSTS) return;
    s->ms = o->ms;
    if (o->exit_known && o->exit) { s->how = "chat-tool-exit"; s->how_n = o->exit; }
    else if (o->tool == YC_OWN_SSH_LIST && o->count >= 0) { s->how = "chat-own-ssh-entries"; s->how_n = o->count; }
    else if (!strcmp(o->end, "stopped") && o->tool != YC_OWN_SSH_STOP) s->how = "chat-card-end-stopped";
    else if (o->tool == YC_OWN_SSH_EXEC && !strcmp(o->end, "late")) s->how = "chat-own-ssh-on";   /* (as it was when the agent was answered) */
    else if (!strcmp(o->end, "late") || !strcmp(o->end, "waiting")) s->how = "chat-own-end-late";
}

static void bot_says(const yc_own *o, const yc_own_row *r, bool bad, yc_own_say *s) {
    bool automation = o->tool == YC_OWN_AUTO_NEW || o->tool == YC_OWN_AUTO_CHANGE || o->tool == YC_OWN_AUTO_DELETE;
    s->tk = o->tool == YC_OWN_AUTOS ? YA_TK_LIST : YA_TK_OTHER;
    if (o->tool == YC_OWN_REPLY) {   /* where it said it: the channel's name comes with its end */
        yb_snprintf(s->name, sizeof s->name, "%s", o->name);
        if (!o->name[0]) s->name_id = "chat-own-reply-there";
    }
    if (bad) line_of(s->arg, sizeof s->arg, r->output);
    else if (o->tool != YC_OWN_AUTOS) line_of(s->arg, sizeof s->arg, automation && o->name[0] ? o->name : o->line);
}

/* what was done with the list of work most of all, how many of it (the one: its name follows), how many other changes */
static void work_says(const yc_own *o, const yc_own_row *r, bool running, bool bad, yc_own_say *s) {
    static const char *const did[][2] = {
        { "add", "chat-own-work-add" }, { "return", "chat-own-work-return" }, { "pass", "chat-own-work-pass" }, { "merge", "chat-own-work-merge" }, { "again", "chat-own-work-again" }, { "start", "chat-own-work-start" },
        { "change", "chat-own-work-change" }, { "drop", "chat-own-work-drop" }, { "decide", "chat-own-work-decide" },
        { "stop", "chat-own-work-stop" }, { "go", "chat-own-work-go" }, { "hand", "chat-own-work-hand" }, { "auto", "chat-own-work-auto" } };
    s->tk = YA_TK_LIST;
    if (bad) {   /* why, without the line over the mistakes (core/mcp/leadtool.c) */
        const char *why = r->output ? strstr(r->output, "\n- ") : NULL;
        line_of(s->arg, sizeof s->arg, why ? why + 3 : r->output);
        return;
    }
    if (running) return;
    s->n = o->count > 0 ? o->count : 1;
    if (o->tool == YC_OWN_SET_WORK)
        for (size_t i = 0; i < sizeof did / sizeof did[0]; i++) if (!strcmp(did[i][0], o->did)) s->verb = did[i][1];
    if (o->tool == YC_OWN_WORKLIST && o->item && o->name[0]) s->verb = "chat-own-worklist-one";
    if (o->name[0]) cut(s->name, sizeof s->name, o->name, YC_OWN_SAID);
    s->arg_name = s->name[0] && s->n == 1;
    if (o->tool == YC_OWN_SET_WORK && o->more > 0) { s->how = "chat-own-work-more"; s->how_n = o->more; }
}

/* a background task (docs/design/agent/tasks.md): as it was when its agent was answered */
static void task_says(const yc_own *o, const yc_own_row *r, bool running, bool bad, yc_own_say *s) {
    const bool look = o->tool == YC_OWN_TASK_CHECK, broke = !strcmp(o->end, "error"), ran = broke || !strcmp(o->end, "done") || !strcmp(o->end, "stopped");   /* (ran: over before the answer; one that never ran has no end) */
    s->tk = YA_TK_EXECUTE;
    if (o->name[0]) { cut(s->name, sizeof s->name, o->name, YC_OWN_SAID); s->arg_name = true; }
    if (running) return;
    if (!look && broke && bad) { s->verb = "chat-own-task-broke"; s->ms = o->ms; return; }
    if (bad) { s->arg_name = false; line_of(s->arg, sizeof s->arg, r->output); return; }
    if (look) {
        if (!o->name[0]) return;
        s->verb = "chat-own-tasks-one";
        s->ms = o->ms;
        s->how = !strcmp(o->end, "done") ? "chat-card-end-done" : !strcmp(o->end, "error") ? "chat-card-end-error" : !strcmp(o->end, "stopped") ? "chat-card-end-stopped"
               : !strcmp(o->end, "waiting") ? "chat-card-end-waiting" : !strcmp(o->end, "late") ? "chat-own-tasks-on" : NULL;
    } else if (ran && o->name[0]) {
        s->verb = "chat-own-task-ran";
        s->ms = o->ms;
        if (!strcmp(o->end, "stopped")) s->how = "chat-card-end-stopped";
    }
}

void yc_own_say_of(const yc_own *o, const yc_own_row *r, yc_own_say *s) {
    memset(s, 0, sizeof *s);
    s->ms = -1;
    s->tk = YA_TK_OTHER;
    if (!yc_own_says(o->tool)) return;
    const words *w = &WORDS[o->tool];
    bool running = r->status == YA_TASK_RUNNING || r->status == YA_TASK_PENDING, bad = !running && yc_own_failed(o, r->status);
    s->mark = running ? 1 : bad ? 3 : 2;
    s->verb = running ? w->now : bad ? w->fail : w->ask && !strcmp(o->end, "waiting") ? w->ask : w->done;
    if (yc_own_is_server(o->tool)) { server_says(o, r, running, bad, s); return; }
    if (yc_own_is_bot(o->tool)) { bot_says(o, r, bad, s); return; }
    if (yc_own_is_work(o->tool)) { work_says(o, r, running, bad, s); return; }
    if (o->tool == YC_OWN_TASK || o->tool == YC_OWN_TASK_CHECK) { task_says(o, r, running, bad, s); return; }
    if (o->tool == YC_OWN_STEPS) {
        s->tk = YA_TK_LIST;
        if (bad) line_of(s->arg, sizeof s->arg, r->output);
        else if (!running && o->name[0]) { s->verb = "chat-own-steps-at"; line_of(s->arg, sizeof s->arg, o->name); }
        return;
    }
    if (o->tool == YC_OWN_LOOK) {   /* agents sent to find something out: how many; the one's question */
        s->tk = YA_TK_AGENT;
        s->n = o->nthreads ? o->nthreads : o->nasks;
        if (bad) line_of(s->arg, sizeof s->arg, r->output);
        else if (s->n == 1) line_of(s->arg, sizeof s->arg, o->asks[0]);
        if (!running) s->ms = o->ms;
        return;
    }
    if (o->tool == YC_OWN_SEARCH) {   /* what was looked for, how many places */
        s->tk = YA_TK_SEARCH;
        line_of(s->arg, sizeof s->arg, bad ? r->output : o->line);
        if (!running && !bad && o->count >= 0) { s->how = "chat-own-search-found"; s->how_n = o->count; }
        return;
    }
    bool list = o->tool == YC_OWN_THREADS || o->tool == YC_OWN_ROLES || o->tool == YC_OWN_PROJECTS;
    s->tk = list ? YA_TK_LIST : o->tool == YC_OWN_WORKTREE ? YA_TK_OTHER : YA_TK_AGENT;
    if (!running && !bad && o->tool == YC_OWN_WAIT && !strcmp(o->end, "error")) s->mark = 3;
    else if (s->mark == 2 && o->thread && !r->known) s->mark = 4;
    const char *title = r->known && r->now && *r->now ? r->now : o->name;
    if (*title) cut(s->name, sizeof s->name, title, YC_OWN_SAID);
    else if (o->thread > 0) { s->name_id = "chat-own-nth"; s->name_n = (int)o->thread; }
    bool named = s->name[0] || s->name_id;
    s->n = o->tool == YC_OWN_THREADS ? o->nthreads + o->more : list ? (r->lines >= 0 ? r->lines : yc_own_lines(r->output)) : 0;
    if (bad) {   /* why, without what the verb says already */
        static const char again[] = "The worktree could not be made: ";   /* (core/mcp/treetool.c) */
        const char *why = r->output ? r->output : "";
        line_of(s->arg, sizeof s->arg, strncmp(why, again, sizeof again - 1) ? why : why + sizeof again - 1);
    }
    else if (o->tool == YC_OWN_SEND || o->tool == YC_OWN_TELL) line_of(s->arg, sizeof s->arg, o->line);
    else if (o->tool == YC_OWN_START || o->tool == YC_OWN_WORKTREE) { s->arg_name = named; if (!named) line_of(s->arg, sizeof s->arg, o->line); }
    else if (!list) s->arg_name = true;
    if (!running && !bad && (o->tool == YC_OWN_WAIT || o->tool == YC_OWN_TELL)) {
        s->ms = o->ms;
        s->took_first = true;
        if (o->tool == YC_OWN_WAIT)
            s->how = !strcmp(o->end, "done") ? "chat-card-end-done" : !strcmp(o->end, "error") ? "chat-card-end-error" : !strcmp(o->end, "stopped") ? "chat-card-end-stopped"
                   : !strcmp(o->end, "waiting") ? "chat-card-end-waiting" : !strcmp(o->end, "late") ? "chat-own-end-late" : NULL;
    }
}
