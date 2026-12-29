/* A call of ycode's own MCP tools read from its row (owntool.h). */
#include "client/owntool.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

static const char *const NAMES[YC_OWN_COUNT] = {
    [YC_OWN_READ] = "read_thread", [YC_OWN_START] = "start_thread", [YC_OWN_SEND] = "send_to_thread", [YC_OWN_WAIT] = "wait_thread",
    [YC_OWN_STOP] = "stop_thread", [YC_OWN_TELL] = "tell_driver", [YC_OWN_THREADS] = "list_threads", [YC_OWN_ROLES] = "list_roles",
    [YC_OWN_PROJECTS] = "list_projects", [YC_OWN_SEARCH] = "search_threads", [YC_OWN_WORKTREE] = "create_worktree", [YC_OWN_LOOK] = "look_into", [YC_OWN_SSH_HOSTS] = "ssh_hosts",
    [YC_OWN_SSH_EXEC] = "ssh_exec", [YC_OWN_SSH_WAIT] = "ssh_wait", [YC_OWN_SSH_INPUT] = "ssh_input", [YC_OWN_SSH_STOP] = "ssh_stop",
    [YC_OWN_SSH_OUTPUT] = "ssh_output", [YC_OWN_SSH_LIST] = "ssh_list", [YC_OWN_SSH_DOWNLOAD] = "ssh_download", [YC_OWN_SSH_UPLOAD] = "ssh_upload",
    [YC_OWN_WORKLIST] = "worklist", [YC_OWN_SET_WORK] = "set_work", [YC_OWN_STEPS] = "set_steps",
    [YC_OWN_TASK] = "start_task", [YC_OWN_TASK_CHECK] = "check_task",
    [YC_OWN_AUTOS] = "list_automations", [YC_OWN_AUTO_NEW] = "create_automation", [YC_OWN_AUTO_CHANGE] = "update_automation",
    [YC_OWN_AUTO_DELETE] = "delete_automation", [YC_OWN_ASK] = "ask_owner", [YC_OWN_PURPOSE] = "set_purpose", [YC_OWN_REMEMBER] = "remember", [YC_OWN_INTRO] = "set_project_intro",
    [YC_OWN_FORGET] = "forget", [YC_OWN_REPLY] = "reply" };

const char *yc_own_name(int tool) { return tool > 0 && tool < YC_OWN_COUNT ? NAMES[tool] : ""; }

int yc_own_named(const char *name, size_t n) {
    for (int i = 1; name && i < YC_OWN_COUNT; i++) if (strlen(NAMES[i]) == n && !memcmp(NAMES[i], name, n)) return i;
    return 0;
}

static size_t word(const char *s) {   /* a tool's name's letters */
    size_t n = 0;
    while ((s[n] >= 'a' && s[n] <= 'z') || s[n] == '_') n++;
    return n;
}

int yc_own_titled(const char *title) {
    if (!title) return 0;
    const char *at = NULL;
    if (!strncmp(title, "mcp__ycode__", 12)) at = title + 12;
    else if (!strncmp(title, "ycode: ", 7)) at = title + 7;
    else if (!strncmp(title, "$ mcp__ycode_", 13)) at = title + (title[13] == '_' ? 14 : 13);
    if (!at) return 0;
    size_t n = word(at);
    char end = at[n];
    return end == 0 || end == ' ' || end == ':' || end == '\n' ? yc_own_named(at, n) : 0;
}

/* a string into a field: its first line only when one, cut at a whole character, controls made spaces */
static void field(char *out, size_t cap, const char *s, size_t n, bool one_line) {
    size_t from = 0;
    while (one_line && from < n && (s[from] == ' ' || s[from] == '\n' || s[from] == '\r' || s[from] == '\t')) from++;
    s += from;
    n -= from;
    if (one_line) for (size_t i = 0; i < n; i++) if (s[i] == '\n' || s[i] == '\r') { n = i; break; }
    if (n >= cap) n = yb_utf8_cut(s, n, cap - 1);
    for (size_t i = 0; i < n; i++) out[i] = (unsigned char)s[i] < 0x20 || s[i] == 0x7f ? ' ' : s[i];
    out[n] = 0;
}
static void take(char *out, size_t cap, yyjson_val *o, const char *key) {
    yyjson_val *v = yyjson_obj_get(o, key);
    if (yyjson_is_str(v)) field(out, cap, yyjson_get_str(v), yyjson_get_len(v), true);
}
static int64_t id_of(yyjson_val *v) {   /* a positive number; 0 anything else */
    if (!yyjson_is_int(v)) return 0;
    int64_t x = yyjson_is_uint(v) && yyjson_get_uint(v) > INT64_MAX ? 0 : yyjson_get_sint(v);
    return x > 0 ? x : 0;
}

static bool from_core(const char *detail, yc_own *o) {
    if (!detail || !strstr(detail, "\"own\"")) return false;   /* (most rows have none: not parsed) */
    size_t len = strlen(detail);
    yyjson_doc *d = yyjson_read(detail, len, 0);
    yyjson_val *w = yyjson_obj_get(yyjson_doc_get_root(d), "own"), *t = yyjson_obj_get(w, "t"), *v;
    int tool = yyjson_is_str(t) ? yc_own_named(yyjson_get_str(t), yyjson_get_len(t)) : 0;
    if (!tool) { yyjson_doc_free(d); return false; }
    o->tool = tool;
    o->told = true;
    o->thread = id_of(yyjson_obj_get(w, "thread"));
    size_t i, n;
    yyjson_arr_foreach(yyjson_obj_get(w, "threads"), i, n, v) {
        if (o->nthreads == YC_OWN_IDS) break;
        if (id_of(v)) o->threads[o->nthreads++] = id_of(v);
    }
    int64_t more = id_of(yyjson_obj_get(w, "more"));
    o->more = more > 1000000 ? 1000000 : (int)more;
    o->wt = id_of(yyjson_obj_get(w, "wt"));
    o->job = id_of(yyjson_obj_get(w, "job"));
    o->log = id_of(yyjson_obj_get(w, "log"));
    o->automation = id_of(yyjson_obj_get(w, "auto"));
    o->ask = id_of(yyjson_obj_get(w, "ask"));
    take(o->srv, sizeof o->srv, w, "srv");
    yyjson_arr_foreach(yyjson_obj_get(w, "srvs"), i, n, v) {
        const char *s = yyjson_get_str(v);
        if (o->nsrvs == YC_OWN_IDS) break;
        if (s && *s && strlen(s) < YC_OWN_SRV) yb_snprintf(o->srvs[o->nsrvs++], YC_OWN_SRV, "%s", s);
    }
    int64_t count = yyjson_is_int(yyjson_obj_get(w, "n")) ? yyjson_get_sint(yyjson_obj_get(w, "n")) : -1;
    if (count >= 0 && count < INT32_MAX) o->count = (int)count;
    take(o->host, sizeof o->host, w, "host");
    take(o->path, sizeof o->path, w, "path");
    take(o->to, sizeof o->to, w, "to");
    take(o->name, sizeof o->name, w, "name");
    take(o->end, sizeof o->end, w, "end");
    take(o->did, sizeof o->did, w, "did");
    o->item = id_of(yyjson_obj_get(w, "item"));
    yyjson_arr_foreach(yyjson_obj_get(w, "items"), i, n, v) {   /* [number, its title] */
        yyjson_val *name = yyjson_arr_get(v, 1);
        if (o->nworks == YC_OWN_WORKS) break;
        if (!id_of(yyjson_arr_get_first(v))) continue;
        o->works[o->nworks].id = id_of(yyjson_arr_get_first(v));
        if (yyjson_is_str(name)) field(o->works[o->nworks].name, sizeof o->works[0].name, yyjson_get_str(name), yyjson_get_len(name), true);
        o->nworks++;
    }
    v = yyjson_obj_get(w, "exit");
    if (yyjson_is_int(v) && yyjson_get_sint(v) > -100000 && yyjson_get_sint(v) < 100000) { o->exit_known = true; o->exit = (int)yyjson_get_sint(v); }
    v = yyjson_obj_get(w, "ms");
    if (yyjson_is_num(v) && yyjson_get_num(v) >= 0 && yyjson_get_num(v) < 1e10) o->ms = (long)yyjson_get_num(v);
    yyjson_doc_free(d);
    return true;
}

/* its arguments: what it is about where the core did not say, and what was said, which the core leaves here */
static void from_input(const char *input, yc_own *o) {
    if (!input || input[0] != '{') return;
    size_t len = strlen(input);
    yyjson_doc *d = len <= YC_OWN_INPUT_MAX ? yyjson_read(input, len, 0) : NULL;
    yyjson_val *a = yyjson_doc_get_root(d);
    if (yyjson_is_obj(yyjson_obj_get(a, "arguments"))) a = yyjson_obj_get(a, "arguments");   /* (a driver that gives the call whole) */
    if (!o->told) {
        o->thread = id_of(yyjson_obj_get(a, "thread_id"));
        o->job = id_of(yyjson_obj_get(a, "job"));
        if (o->tool == YC_OWN_AUTO_CHANGE || o->tool == YC_OWN_AUTO_DELETE) o->automation = id_of(yyjson_obj_get(a, "id"));
        take(o->host, sizeof o->host, a, "host");
        take(o->path, sizeof o->path, a, "path");
    }
    if (o->tool == YC_OWN_LOOK) {
        size_t i, n;
        yyjson_val *v;
        yyjson_arr_foreach(yyjson_obj_get(a, "tasks"), i, n, v) {
            if (o->nasks == YC_OWN_ASKS) break;
            yyjson_val *q = yyjson_is_str(v) ? v : yyjson_obj_get(v, "question");
            const char *kind = yyjson_get_str(yyjson_obj_get(v, "kind"));
            if (yyjson_is_str(q)) field(o->asks[o->nasks], sizeof o->asks[0], yyjson_get_str(q), yyjson_get_len(q), true);
            if (kind && !strcmp(kind, "web")) o->web |= 1u << o->nasks;
            o->nasks++;
        }
        if (o->nasks) memcpy(o->line, o->asks[0], sizeof o->asks[0]);
    }
    static const char *const said[] = { "message", "task", "question", "text", "name", "purpose", "command", "query" };
    for (size_t k = 0; k < sizeof said / sizeof said[0] && !o->line[0]; k++) take(o->line, sizeof o->line, a, said[k]);
    yyjson_doc_free(d);
}

/* an older row's answer: the thread it started, the threads it listed */
static void from_output(const char *out, yc_own *o) {
    if (!out) return;
    if (o->tool == YC_OWN_START) {
        const char *p = strstr(out, "Started thread ");   /* (the answer's first words; Codex's rows had JSON around them) */
        if (p && p - out < 64) { long long id = strtoll(p + 15, NULL, 10); o->thread = id > 0 ? id : 0; }
        return;
    }
    if (o->tool != YC_OWN_THREADS || strncmp(out, "id\t", 3)) return;
    for (const char *l = strchr(out, '\n'); l && l[1]; l = strchr(l + 1, '\n')) {
        char *end;
        long long id = strtoll(l + 1, &end, 10);
        if (id <= 0 || *end != '\t') continue;
        if (o->nthreads < YC_OWN_IDS) o->threads[o->nthreads++] = id;
        else if (o->more < 1000000) o->more++;
    }
}

bool yc_own_read(const char *title, const char *input, const char *output, const char *detail, yc_own *o) {
    memset(o, 0, sizeof *o);
    o->ms = -1;
    o->count = -1;
    if (!from_core(detail, o)) {
        o->tool = yc_own_titled(title);
        if (!o->tool) return false;
        from_input(input, o);
        from_output(output, o);
        return true;
    }
    from_input(input, o);
    return true;
}

int yc_own_tool_of(const char *title, const char *detail) {
    int tool = yc_own_titled(title);
    const char *own = !tool && detail ? strstr(detail, "\"own\":{") : NULL, *t = own ? strstr(own, "\"t\":\"") : NULL;   /* (as the core writes it) */
    return t ? yc_own_named(t + 5, word(t + 5)) : tool;
}

bool yc_own_hands_out(const char *text, size_t n, int own, const char *detail) {
    if (own >= YC_OWN_AUTO_NEW && own <= YC_OWN_PURPOSE) {   /* (as the core writes it: "own":{"t":"...","auto":12) */
        const char *o = detail ? strstr(detail, "\"own\":{\"t\":") : NULL;
        return o && (strstr(o, ",\"auto\":") || strstr(o, ",\"ask\":"));
    }
    if (own == YC_OWN_SET_WORK) return detail && strstr(detail, "\"own\":{\"t\":\"set_work\",\"did\":\"add\"");
    return own == YC_OWN_START || own == YC_OWN_WORKTREE || own == YC_OWN_LOOK || (text && n >= 5 && !memcmp(text, "agent", 5) && (n == 5 || text[5] == '\t' || text[5] == '\n'));
}

static const char *line_after(const char *p) {   /* the next line that is one of the list's, from the newline before it */
    for (; p && p[1]; p = strchr(p + 1, '\n'))
        if (p[1] != '\n' && p[1] != '\r' && p[1] != '(' && p[1] != ' ' && p[1] != '\t') return p + 1;
    return NULL;
}
int yc_own_lines(const char *out) {
    int n = 0;
    for (const char *l = line_after(out ? strchr(out, '\n') : NULL); l; l = line_after(strchr(l, '\n'))) n++;
    return n;
}
const char *yc_own_line(const char *out, int k, size_t *n) {
    *n = 0;
    for (const char *l = line_after(out ? strchr(out, '\n') : NULL); l; l = line_after(strchr(l, '\n')))
        if (k-- == 0) { *n = strcspn(l, "\n"); return l; }
    return NULL;
}

static size_t find(const char *s, size_t n, const char *what) {   /* where it is in s, n: nowhere */
    size_t w = strlen(what);
    for (size_t i = 0; i + w <= n; i++) if (!memcmp(s + i, what, w)) return i;
    return n;
}
void yc_own_who_read(const char *l, size_t n, yc_own_who *o) {
    memset(o, 0, sizeof *o);
    size_t r = find(l, n, " (role "), a = find(l, n, " (agent "), at = r < a ? r : a;
    field(o->name, sizeof o->name, l, at, true);
    if (at == n) return;
    o->role = r < a;
    size_t id = at + (o->role ? 7 : 8), end = id;
    while (end < n && l[end] != ')') end++;
    if (end == n) return;
    field(o->id, sizeof o->id, l + id, end - id, true);
    size_t what = end + 1;
    if (n - what > 3 && !memcmp(l + what, " - ", 3)) what += 3;
    field(o->what, sizeof o->what, l + what, find(l + what, n - what, " - "), true);
}
void yc_own_project_read(const char *l, size_t n, yc_own_project *o) {   /* "id\tname\tfolder\tthreads working" */
    memset(o, 0, sizeof *o);
    size_t a = find(l, n, "\t"), b = a < n ? a + 1 + find(l + a + 1, n - a - 1, "\t") : n, c = b < n ? b + 1 + find(l + b + 1, n - b - 1, "\t") : n;
    for (size_t i = 0; i < a && l[i] >= '0' && l[i] <= '9' && o->id < INT64_MAX / 10; i++) o->id = o->id * 10 + (l[i] - '0');
    if (a < n) field(o->name, sizeof o->name, l + a + 1, b - a - 1, true);
    if (b < n) {
        size_t from = b + 1, len = c - from, over = len >= sizeof o->folder ? yb_utf8_ceil(l + from, len, len - (sizeof o->folder - 1)) : 0;
        field(o->folder, sizeof o->folder, l + from + over, len - over, true);
    }
}
