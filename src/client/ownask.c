/* A request to call one of ycode's own tools, as rows (ownask.h). */
#include "client/ownask.h"
#include <stdlib.h>
#include <string.h>

yc_own_asked yc_own_ask_read(const char *title, const char *text, size_t len, yyjson_doc **doc) {
    yc_own_asked a = { yc_own_titled(title), false, NULL };
    *doc = NULL;
    if (!a.tool || !text) return a;
    size_t at = 0;
    if (len && text[0] != '{') {
        while (at + 2 < len && memcmp(text + at, "\n\n{", 3)) at++;
        at = at + 2 < len ? at + 2 : len;
    }
    if (at < len) {
        *doc = yyjson_read(text + at, len - at, 0);
        a.cut = !*doc;
    }
    a.args = yyjson_doc_get_root(*doc);
    if (!yyjson_is_obj(a.args)) a.args = NULL;
    return a;
}

static const char *const KIND[YC_OWN_COUNT] = {
    [YC_OWN_READ] = "chat-own-ask-read", [YC_OWN_START] = "chat-own-ask-start", [YC_OWN_SEND] = "chat-own-ask-send", [YC_OWN_WAIT] = "chat-own-ask-wait",
    [YC_OWN_STOP] = "chat-own-ask-stop", [YC_OWN_TELL] = "chat-own-ask-tell", [YC_OWN_THREADS] = "chat-own-ask-threads", [YC_OWN_ROLES] = "chat-own-ask-roles",
    [YC_OWN_PROJECTS] = "chat-own-ask-projects", [YC_OWN_SEARCH] = "chat-own-ask-search", [YC_OWN_WORKTREE] = "chat-own-ask-worktree", [YC_OWN_LOOK] = "chat-own-ask-look",
    [YC_OWN_WORKLIST] = "chat-own-ask-worklist", [YC_OWN_SET_WORK] = "chat-own-ask-work", [YC_OWN_STEPS] = "chat-own-ask-steps",
    [YC_OWN_TASK] = "chat-own-ask-run", [YC_OWN_TASK_CHECK] = "chat-own-ask-tasks",
};

static const char *str(yyjson_val *o, const char *k) { const char *s = yyjson_get_str(yyjson_obj_get(o, k)); return s ? s : ""; }

/* a string that is one in C too: past a NUL inside it a person would not see the rest */
static bool plain_str(yyjson_val *v) { return yyjson_is_str(v) && strlen(yyjson_get_str(v)) == yyjson_get_len(v); }

static int64_t thread_id(yyjson_val *v) { return yyjson_is_uint(v) && yyjson_get_uint(v) <= INT64_MAX ? (int64_t)yyjson_get_uint(v) : 0; }

/* one of look_into's: an object with its question, or (from some) the question alone */
static const char *question(yyjson_val *task) { return yyjson_is_str(task) ? yyjson_get_str(task) : str(task, "question"); }

void yc_own_ask_short_of(const yc_own_asked *a, yc_own_ask_short *s) {
    memset(s, 0, sizeof *s);
    if (!a->tool) return;
    s->kind = KIND[a->tool] ? KIND[a->tool] : "chat-own-ask-other";
    s->tool = yc_own_name(a->tool);
    s->thread = thread_id(yyjson_obj_get(a->args, "thread_id"));
    const char *said = a->tool == YC_OWN_LOOK ? question(yyjson_arr_get_first(yyjson_obj_get(a->args, "tasks"))) : a->tool == YC_OWN_START ? str(a->args, "task") : a->tool == YC_OWN_TASK ? str(a->args, "title") : a->tool == YC_OWN_SEARCH ? str(a->args, "query") : a->tool == YC_OWN_SET_WORK ? str(yyjson_arr_get_first(yyjson_obj_get(a->args, "add")), "title") : a->tool == YC_OWN_WORKTREE || !s->thread ? str(a->args, "name") : "";
    said += strspn(said, " \n\r\t");
    size_t n = strcspn(said, "\r\n");
    if (!s->thread) yb_snprintf(s->what, sizeof s->what, "%.*s", (int)(n < sizeof s->what ? n : sizeof s->what), said);
}

bool yc_own_ask_plain(int tool) {
    return tool == YC_OWN_READ || tool == YC_OWN_WAIT || tool == YC_OWN_THREADS || tool == YC_OWN_ROLES || tool == YC_OWN_PROJECTS || tool == YC_OWN_SEARCH || tool == YC_OWN_STOP || tool == YC_OWN_AUTOS || tool == YC_OWN_WORKLIST || tool == YC_OWN_STEPS || tool == YC_OWN_TASK_CHECK;
}

/* ---- the rows ---- */

static yc_own_ask_row *put(yc_own_ask_rows *b, const char *label, const char *value) {
    static yc_own_ask_row over;   /* (never read: past the cap the arguments go as one) */
    yc_own_ask_row *r = b->n < YC_OWN_ASK_ROWS ? &b->r[b->n++] : &over;
    memset(r, 0, sizeof *r);
    r->label = label;
    r->at = b->pool.len;
    yb_buf_append(&b->pool, value, strlen(value) + 1);
    return r;
}
static void put_text(yc_own_ask_rows *b, const char *label, const char *text, const char *var, const char *value) {
    yc_own_ask_row *r = put(b, label, value);
    r->text = text;
    r->var = var;
}

/* who does it: the role or the agent, its model, its effort, as given */
static void put_who(yc_own_ask_rows *b, yyjson_val *a, const yc_own_ask_know *k) {
    const char *role = str(a, "role"), *agent = str(a, "agent"), *more[3] = { "", str(a, "model"), str(a, "effort") }, *on = NULL;
    const char *rname = *role && k->role ? k->role(k->u, role, &on) : NULL;
    const char *id = *agent ? agent : *role ? (rname ? "" : role) : k->self ? k->self : "";   /* (an agent named as if it were a role is one) */
    const char *aname = *id && k->agent ? k->agent(k->u, id) : NULL;
    if (*role && *agent) more[0] = aname ? aname : agent;
    else if (rname && on && *on) { const char *n = k->agent ? k->agent(k->u, on) : NULL; more[0] = n ? n : ""; }
    char who[400];
    size_t n = (size_t)yb_snprintf(who, sizeof who, "%s", rname ? rname : *role && *agent ? role : aname ? aname : id);
    for (int i = 0; i < 3 && n < sizeof who; i++) if (*more[i]) n += (size_t)yb_snprintf(who + n, sizeof who - n, " \xc2\xb7 %s", more[i]);
    put(b, "chat-own-ask-who", who);
}

static void put_start(yc_own_ask_rows *b, yyjson_val *a, const yc_own_ask_know *k) {
    put_who(b, a, k);
    const char *mode = str(a, "mode"), *name = *mode && k->mode ? k->mode(k->u, mode) : NULL;
    if (*mode) put(b, "chat-own-ask-mode", name ? name : mode);
    else put_text(b, "chat-own-ask-mode", "chat-own-ask-mode-same", NULL, "");
    yyjson_val *w = yyjson_obj_get(a, "worktree");
    if (yyjson_is_str(w)) put(b, "chat-own-ask-where", yyjson_get_str(w))->path = true;
    else put_text(b, "chat-own-ask-where", !w && *str(a, "role") ? "chat-own-ask-where-role" : w && !yyjson_get_bool(w) ? "chat-own-ask-where-folder" : "chat-own-ask-where-new", NULL, "");
}

/* create_worktree: its branch, where it starts, the changes, the setup */
static void put_tree(yc_own_ask_rows *b, yyjson_val *a, const yc_own_ask_know *k) {
    const char *base = str(a, "base"), *name = str(a, "name");
    if (k->branch) put(b, "chat-own-ask-branch", k->branch);
    else if (*name) yb_snprintf(put(b, NULL, name)->key, sizeof b->r[0].key, "name");
    if (*base) put(b, "chat-own-ask-base", base);
    else if (k->from) put_text(b, "chat-own-ask-base", "chat-own-ask-base-now", "branch", k->from);
    else put_text(b, "chat-own-ask-base", "chat-own-ask-base-head", NULL, "");
    put_text(b, "chat-own-ask-carry", yyjson_get_bool(yyjson_obj_get(a, "carry")) ? "chat-own-ask-carry-yes" : "chat-own-ask-carry-no", NULL, "");
    if (k->setup) put_text(b, "chat-own-ask-setup", k->agreed ? "chat-own-ask-setup-runs" : "chat-own-ask-setup-not", "command", k->setup);
}

/* look_into: a row for each question, in the code or on the web, with whatever else was said of it under it by its own name */
static bool looks_plain(yyjson_val *tasks) {   /* false: not what the tool takes; it is shown as the agent wrote it */
    size_t i, n = yyjson_arr_size(tasks);
    yyjson_val *v;
    if (!n || n > YC_OWN_ASKS) return false;
    yyjson_arr_foreach(tasks, i, n, v) if (!plain_str(v) && !plain_str(yyjson_obj_get(v, "question"))) return false;
    return true;
}
static void put_looks(yc_own_ask_rows *b, yyjson_val *tasks, const yc_own_ask_know *k) {
    size_t i, n, j, m;
    yyjson_val *t, *kv, *v;
    yyjson_arr_foreach(tasks, i, n, t) {
        yyjson_val *kind = yyjson_obj_get(t, "kind");
        bool web = yyjson_equals_str(kind, "web"), known = !kind || web || yyjson_equals_str(kind, "code");
        bool more = false;
        yb_buf w = { 0 };
        yb_buf_puts(&w, question(t));
        yyjson_obj_foreach(t, j, m, kv, v) {
            const char *key = yyjson_get_str(kv), *name = NULL;
            if (v == yyjson_obj_get(t, "question") || (known && v == kind)) continue;
            if (!strcmp(key, "project") && k->project) name = k->project(k->u, thread_id(v));
            char *json = name || plain_str(v) ? NULL : yyjson_val_write(v, 0, NULL);
            yb_buf_puts(&w, more ? "\n- " : "\n\n- ");   /* (a list: the window draws it as Markdown) */
            more = true;
            yb_buf_puts(&w, *key ? key : "?");
            yb_buf_puts(&w, ": ");
            yb_buf_puts(&w, name ? name : json ? json : yyjson_is_str(v) ? yyjson_get_str(v) : "");
            free(json);
        }
        yb_buf_append(&w, "", 1);
        put(b, web ? "chat-own-ask-look-web" : "chat-own-ask-look-code", w.p)->block = true;
        yb_buf_free(&w);
    }
}

/* start_task: what it is, how often it is looked at and how long it may take, in words; its command whole (put_args) */
static void put_task(yc_own_ask_rows *b, yyjson_val *a) {
    static const char *const keys[][3] = { { "every_seconds", "chat-own-ask-every", "chat-own-ask-seconds" }, { "minutes", "chat-own-ask-limit", "chat-own-ask-minutes" } };
    if (plain_str(yyjson_obj_get(a, "title"))) put(b, "chat-own-ask-what", str(a, "title"));
    for (int i = 0; i < 2; i++) {
        yyjson_val *v = yyjson_obj_get(a, keys[i][0]);
        if (!yyjson_is_uint(v)) continue;
        char num[24];
        yb_snprintf(num, sizeof num, "%llu", (unsigned long long)yyjson_get_uint(v));
        put_text(b, keys[i][1], keys[i][2], "n", num);
    }
}

static const struct { const char *key, *label; } LABELS[] = {
    { "thread_id", "chat-own-ask-thread" }, { "task", "chat-own-ask-task" }, { "message", "chat-own-ask-message" }, { "project", "chat-own-ask-project" },
    { "notify", "chat-own-ask-notify" }, { "steer", "chat-own-ask-steer" }, { "reply_to", "chat-own-ask-reply-to" },
};

/* by the rows above; only what they read as they read it: one of another kind (a number for "base") is said below */
static bool said_already(int tool, const char *key, yyjson_val *v) {
    static const char *const start[] = { "role", "agent", "model", "effort", "mode" }, *const tree[] = { "name", "base" };
    if (tool == YC_OWN_START) {
        if (plain_str(v)) for (int i = 0; i < 5; i++) if (!strcmp(key, start[i])) return true;
        if (!strcmp(key, "worktree") && (plain_str(v) || yyjson_is_bool(v))) return true;
    }
    if (tool == YC_OWN_TASK && plain_str(v) && !strcmp(key, "title")) return true;
    if (tool == YC_OWN_TASK && yyjson_is_uint(v) && (!strcmp(key, "every_seconds") || !strcmp(key, "minutes"))) return true;
    if (tool == YC_OWN_LOOK && !strcmp(key, "tasks")) return looks_plain(v);
    if (tool == YC_OWN_WORKTREE) {
        if (plain_str(v)) for (int i = 0; i < 2; i++) if (!strcmp(key, tree[i])) return true;
        if (!strcmp(key, "carry") && yyjson_is_bool(v)) return true;
    }
    return false;
}

static void put_args(yc_own_ask_rows *b, const yc_own_asked *a, const yc_own_ask_know *k) {
    size_t i, n;
    yyjson_val *kv, *v;
    if (!a->args) return;
    if (yyjson_obj_size(a->args) > YC_OWN_ASK_ROWS - 8) {   /* (no tool of ycode's has so many) */
        char *all = yyjson_val_write(a->args, YYJSON_WRITE_PRETTY, NULL);
        put(b, "chat-own-ask-all", all ? all : "")->block = true;
        free(all);
        return;
    }
    yyjson_obj_foreach(a->args, i, n, kv, v) {
        const char *key = yyjson_get_str(kv), *label = NULL;
        if (said_already(a->tool, key, v)) continue;
        for (size_t j = 0; j < sizeof LABELS / sizeof LABELS[0]; j++) if (!strcmp(LABELS[j].key, key)) label = LABELS[j].label;
        const bool runs = a->tool == YC_OWN_TASK && !strcmp(key, "command");
        if (runs) label = "chat-own-ask-command";
        int64_t id = !strcmp(key, "thread_id") ? thread_id(v) : 0;
        yc_own_ask_row *r;
        if (id > 0) {
            const char *title = k->thread ? k->thread(k->u, id) : NULL;
            char num[24];
            yb_snprintf(num, sizeof num, "%lld", (long long)id);
            r = put(b, label, title ? title : num);
            if (!title) { r->text = "chat-own-nth"; r->var = "n"; }
            r->thread = id;
        } else if (yyjson_is_bool(v)) {
            r = put(b, label, "");
            r->text = yyjson_get_bool(v) ? "chat-own-ask-yes" : "chat-own-ask-no";
        } else {
            char *json = plain_str(v) ? NULL : yyjson_val_write(v, 0, NULL);   /* (a NUL in one is written \u0000) */
            const char *value = json ? json : yyjson_is_str(v) ? yyjson_get_str(v) : "";
            r = put(b, label, value);
            r->block = !strcmp(key, "task") || !strcmp(key, "message") || runs || strlen(value) > YC_OWN_ASK_LONG || strchr(value, '\n');
            r->code = runs;
            free(json);
        }
        if (!label) yb_snprintf(r->key, sizeof r->key, "%s", *key ? key : "?");
    }
}

void yc_own_ask_rows_of(const yc_own_asked *a, const yc_own_ask_know *k, yc_own_ask_rows *b) {
    static const yc_own_ask_know none = { 0 };
    if (!k) k = &none;
    b->n = 0;
    b->pool.len = 0;
    if (a->tool == YC_OWN_START && a->args) put_start(b, a->args, k);
    if (a->tool == YC_OWN_WORKTREE && !a->cut) put_tree(b, a->args, k);
    if (a->tool == YC_OWN_TASK) put_task(b, a->args);
    if (a->tool == YC_OWN_LOOK && looks_plain(yyjson_obj_get(a->args, "tasks"))) put_looks(b, yyjson_obj_get(a->args, "tasks"), k);
    put_args(b, a, k);
    yc_own_ask_row all[YC_OWN_ASK_ROWS];
    int n = 0;
    for (int pass = 0; pass < 2; pass++) for (int i = 0; i < b->n; i++) if (b->r[i].block == (pass == 1)) all[n++] = b->r[i];
    memcpy(b->r, all, sizeof all[0] * (size_t)n);
}
