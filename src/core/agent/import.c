/* Reading an agent CLI's own session files into items (import.h). */
#include "core/agent/import.h"
#include "proto/msg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *jstr(yyjson_val *o, const char *key) {
    yyjson_val *v = yyjson_obj_get(o, key);
    return yyjson_is_str(v) ? yyjson_get_str(v) : NULL;
}

/* ---- Claude Code's tools ---- */

const char *yc_claude_tool_kind(const char *name) {
    if (!name) return "other";
    if (!strcmp(name, "Read") || !strcmp(name, "NotebookRead")) return "read";
    if (!strcmp(name, "Edit") || !strcmp(name, "Write") || !strcmp(name, "MultiEdit") || !strcmp(name, "NotebookEdit")) return "edit";
    if (!strcmp(name, "Bash") || !strcmp(name, "BashOutput") || !strcmp(name, "KillShell")) return "execute";
    if (!strcmp(name, "Grep")) return "search";
    if (!strcmp(name, "Glob") || !strcmp(name, "LS")) return "list";   /* ycode's own beside ACP's kinds: a folder's files listed */
    if (!strcmp(name, "WebFetch") || !strcmp(name, "WebSearch")) return "fetch";
    if (!strcmp(name, "Agent") || !strcmp(name, "Task")) return "agent";   /* a sub-agent (ycode's kind beside ACP's): its steps under it */
    return "other";
}

char *yc_claude_tool_title(const char *cwd, const char *name, yyjson_val *input) {
    const char *keys[] = { "command", "file_path", "path", "pattern", "url", "query", "description", NULL };
    char buf[4096];
    for (int k = 0; keys[k]; k++) {
        const char *v = jstr(input, keys[k]);
        if (!v || !*v) continue;
        if (cwd && *cwd && yc_path_under(cwd, v, buf, sizeof buf)) v = buf;   /* (either separator: "C:\\a\\b.c" on Windows) */
        return yc_printf("%s: %s", name ? name : "Tool", v);
    }
    return yc_strdup(name ? name : "Tool");
}

/* ---- the items ---- */

static char *cut(const char *s, size_t max) {
    if (!s) return NULL;
    size_t n = strlen(s);
    if (n <= max) return yc_strdup(s);
    while (n > max || (n && ((unsigned char)s[n] & 0xC0) == 0x80)) n--;   /* at a character */
    return yc_strndup(s, n);
}

static void item_free(yc_import_item *it) { free(it->text); free(it->title); free(it->input); free(it->output); free(it->id); }

/* a new item; past twice the limit the oldest half goes (amortized), so a long session keeps its end */
static yc_import_item *add(yc_import *im, int kind) {
    if (im->n == 2 * YC_IMPORT_ITEMS) {
        int drop = im->n - YC_IMPORT_ITEMS;
        for (int i = 0; i < drop; i++) { im->turns -= im->items[i].kind == IT_USER; item_free(&im->items[i]); }
        memmove(im->items, im->items + drop, sizeof im->items[0] * (size_t)(im->n - drop));
        im->n -= drop;
        im->dropped += drop;
    }
    if (im->n == im->cap) {
        im->cap = im->cap ? im->cap * 2 : 64;
        im->items = realloc(im->items, sizeof im->items[0] * (size_t)im->cap);
        if (!im->items) abort();
    }
    yc_import_item *it = &im->items[im->n++];
    memset(it, 0, sizeof *it);
    it->kind = kind;
    im->turns += kind == IT_USER;
    return it;
}

/* the text ends the last item of its kind when that is the last item (a reply in several blocks) */
static void add_text(yc_import *im, int kind, const char *s) {
    if (!s) return;
    while (*s == '\n' || *s == ' ') s++;
    if (!*s) return;
    if (kind == IT_USER && !im->title) {
        size_t n = strcspn(s, "\n");
        im->title = cut(s, n < 60 ? n : 60);
        char *nl = strchr(im->title, '\n');
        if (nl) *nl = 0;
    }
    if (im->head_only) return;
    yc_import_item *last = im->n ? &im->items[im->n - 1] : NULL;
    if (last && last->kind == kind && kind != IT_USER) {
        size_t have = strlen(last->text);
        if (have >= YC_IMPORT_TEXT) return;
        char *more = cut(s, YC_IMPORT_TEXT - have);
        char *joined = yc_printf("%s\n\n%s", last->text, more);
        free(more);
        free(last->text);
        last->text = joined;
        return;
    }
    add(im, kind)->text = cut(s, YC_IMPORT_TEXT);
}

static void add_tool(yc_import *im, const char *id, const char *kind, char *title, const char *input) {
    if (im->head_only) { free(title); return; }
    yc_import_item *it = add(im, IT_TOOL);
    it->text = yc_strdup(kind);
    it->title = title;
    it->input = cut(input, YC_IMPORT_TEXT);
    it->id = id ? yc_strdup(id) : NULL;
    it->status = TS_DONE;
}

/* a call's result: on the latest call with its id (looked for among the last few hundred) */
static void tool_result(yc_import *im, const char *id, const char *out, bool failed) {
    if (!id || im->head_only) return;
    for (int i = im->n - 1; i >= 0 && i >= im->n - 400; i--) {
        yc_import_item *it = &im->items[i];
        if (it->kind != IT_TOOL || !it->id || strcmp(it->id, id)) continue;
        free(it->output);
        it->output = cut(out ? out : "", YC_IMPORT_OUT);
        if (failed) it->status = TS_FAILED;
        return;
    }
}

/* the person's words, not what the CLI wrapped around them: <command-...>, <system-reminder>, context
 * blocks, instructions files, "[Request interrupted by user]" */
static bool own_words(const char *s) {
    while (*s == ' ' || *s == '\n') s++;
    return *s && *s != '<' && strncmp(s, "# AGENTS.md instructions", 24) && strncmp(s, "[Request interrupted", 20) &&
           strncmp(s, "Caveat: The messages below", 26);
}

static char *joined_text(yyjson_val *content, const char *type_a, const char *type_b) {
    if (yyjson_is_str(content)) return yc_strdup(yyjson_get_str(content));
    yc_buf b = { 0 };
    size_t i, n;
    yyjson_val *c;
    yyjson_arr_foreach(content, i, n, c) {
        const char *t = jstr(c, "type"), *x = jstr(c, "text");
        if (!x || !t || (strcmp(t, type_a) && (!type_b || strcmp(t, type_b)))) continue;
        if (b.len) yc_buf_puts(&b, "\n");
        yc_buf_puts(&b, x);
        if (b.len > YC_IMPORT_TEXT) break;
    }
    return b.p ? yc_buf_take(&b) : NULL;
}

/* ---- Claude Code: {"type":"user"|"assistant","message":{"content":...},"cwd","sessionId","isSidechain","isMeta"}
 * and {"type":"ai-title","aiTitle"}; a sub-agent's lines (isSidechain) are its own conversation, left out */
static void claude_line(yc_import *im, yyjson_val *o) {
    const char *type = jstr(o, "type");
    if (!type) return;
    const char *sid = jstr(o, "sessionId");
    if (sid && !im->session) im->session = yc_strdup(sid);
    if (!strcmp(type, "ai-title")) {
        const char *t = jstr(o, "aiTitle");
        if (t && *t) { free(im->title); im->title = cut(t, 200); }
        return;
    }
    bool user = !strcmp(type, "user"), assistant = !strcmp(type, "assistant");
    if (!user && !assistant) return;
    const char *cwd = jstr(o, "cwd");
    if (cwd && !im->cwd) im->cwd = yc_strdup(cwd);
    if (yyjson_get_bool(yyjson_obj_get(o, "isSidechain")) || yyjson_get_bool(yyjson_obj_get(o, "isMeta"))) return;
    yyjson_val *content = yyjson_obj_get(yyjson_obj_get(o, "message"), "content");
    if (yyjson_is_str(content)) {
        const char *s = yyjson_get_str(content);
        if (user ? own_words(s) : true) add_text(im, user ? IT_USER : IT_TEXT, s);
        return;
    }
    size_t i, n;
    yyjson_val *b;
    yyjson_arr_foreach(content, i, n, b) {
        const char *bt = jstr(b, "type");
        if (!bt) continue;
        if (!strcmp(bt, "text")) {
            const char *s = jstr(b, "text");
            if (s && (assistant || own_words(s))) add_text(im, user ? IT_USER : IT_TEXT, s);
        } else if (assistant && !strcmp(bt, "thinking")) {
            add_text(im, IT_THOUGHT, jstr(b, "thinking"));
        } else if (assistant && !strcmp(bt, "tool_use")) {
            const char *name = jstr(b, "name");
            yyjson_val *input = yyjson_obj_get(b, "input");
            char *in = input ? yyjson_val_write(input, 0, NULL) : NULL;
            add_tool(im, jstr(b, "id"), yc_claude_tool_kind(name), yc_claude_tool_title(im->cwd, name, input), in);
            free(in);
        } else if (user && !strcmp(bt, "tool_result")) {
            char *out = joined_text(yyjson_obj_get(b, "content"), "text", NULL);
            tool_result(im, jstr(b, "tool_use_id"), out, yyjson_get_bool(yyjson_obj_get(b, "is_error")));
            free(out);
        }
    }
}

/* ---- Codex: {"type":"session_meta","payload":{"id","cwd"}}, {"type":"response_item","payload":{"type":"message",
 * "role","content"} | function_call {name, arguments, call_id} | custom_tool_call {name, input, call_id} | *_output
 * {call_id, output} | reasoning {summary} | web_search_call}; sub-agents' messages (agent_message) left out */
static char *codex_cmd(const char *args) {
    yyjson_doc *d = args ? yyjson_read(args, strlen(args), 0) : NULL;
    yyjson_val *r = yyjson_doc_get_root(d), *c = yyjson_obj_get(r, "cmd");
    if (!c) c = yyjson_obj_get(r, "command");
    char *s = NULL;
    if (yyjson_is_str(c)) s = yc_strdup(yyjson_get_str(c));
    else if (yyjson_is_arr(c)) {   /* ["bash","-lc","make"]: the last is the command line */
        yyjson_val *last = yyjson_arr_get_last(c);
        if (yyjson_is_str(last)) s = yc_strdup(yyjson_get_str(last));
    }
    yyjson_doc_free(d);
    return s;
}

static void codex_line(yc_import *im, yyjson_val *o) {
    const char *type = jstr(o, "type");
    yyjson_val *p = yyjson_obj_get(o, "payload");
    if (!type || !yyjson_is_obj(p)) return;
    if (!strcmp(type, "session_meta")) {
        const char *id = jstr(p, "id"), *cwd = jstr(p, "cwd");
        if (id && !im->session) im->session = yc_strdup(id);
        if (cwd && !im->cwd) im->cwd = yc_strdup(cwd);
        return;
    }
    if (strcmp(type, "response_item")) return;
    const char *pt = jstr(p, "type");
    if (!pt) return;
    if (!strcmp(pt, "message")) {
        const char *role = jstr(p, "role");
        if (!role) return;
        yyjson_val *content = yyjson_obj_get(p, "content");
        if (!strcmp(role, "assistant")) {
            char *s = joined_text(content, "output_text", NULL);
            add_text(im, IT_TEXT, s);
            free(s);
        } else if (!strcmp(role, "user")) {   /* each block on its own: the context ones are not the person's */
            size_t i, n;
            yyjson_val *b;
            yyjson_arr_foreach(content, i, n, b) {
                const char *s = jstr(b, "text");
                if (s && own_words(s)) add_text(im, IT_USER, s);
            }
        }
    } else if (!strcmp(pt, "reasoning")) {
        char *s = joined_text(yyjson_obj_get(p, "summary"), "summary_text", NULL);
        add_text(im, IT_THOUGHT, s);
        free(s);
    } else if (!strcmp(pt, "function_call") || !strcmp(pt, "custom_tool_call")) {
        const char *name = jstr(p, "name"), *args = jstr(p, !strcmp(pt, "function_call") ? "arguments" : "input");
        const char *kind = "other";
        char *title = NULL;
        if (name && (!strcmp(name, "exec_command") || !strcmp(name, "shell") || !strcmp(name, "local_shell") || !strcmp(name, "exec"))) {
            kind = "execute";
            char *cmd = !strcmp(name, "exec") ? NULL : codex_cmd(args);
            title = cmd ? yc_printf("$ %s", cmd) : yc_strdup(name);
            free(cmd);
        } else if (name && !strcmp(name, "apply_patch")) { kind = "edit"; title = yc_strdup("Edit"); }
        else if (name && !strcmp(name, "spawn_agent")) { kind = "agent"; title = yc_strdup("Agent"); }
        else title = yc_strdup(name ? name : "Tool");
        add_tool(im, jstr(p, "call_id"), kind, title, args);
    } else if (!strcmp(pt, "web_search_call")) {
        add_tool(im, jstr(p, "id"), "fetch", yc_strdup("Web search"), NULL);
    } else if (!strcmp(pt, "function_call_output") || !strcmp(pt, "custom_tool_call_output")) {
        yyjson_val *out = yyjson_obj_get(p, "output");
        char *s = yyjson_is_str(out) ? yc_strdup(yyjson_get_str(out)) : joined_text(out, "input_text", "output_text");
        tool_result(im, jstr(p, "call_id"), s, false);
        free(s);
    }
}

bool yc_import_known(const yc_import *im) { return im->session && *im->session && im->cwd && *im->cwd; }

bool yc_import_parse(yc_import *im, int agent, const char *data, size_t len, bool head_only) {
    im->agent = agent;
    im->head_only = head_only;
    const char *p = data, *end = data + len;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t n = nl ? (size_t)(nl - p) : (size_t)(end - p);
        if (n && n <= YC_IMPORT_LINE && *p == '{') {
            yyjson_doc *d = yyjson_read_opts((char *)p, n, YYJSON_READ_STOP_WHEN_DONE, NULL, NULL);
            yyjson_val *o = yyjson_doc_get_root(d);
            if (yyjson_is_obj(o)) {
                if (agent == YC_IMPORT_CLAUDE) claude_line(im, o);
                else codex_line(im, o);
            }
            yyjson_doc_free(d);
        }
        p += n + 1;
        /* the quick look: done once known (Claude's own title may come later in the start read: read on) */
        if (head_only && agent == YC_IMPORT_CODEX && yc_import_known(im) && im->title) break;
    }
    if (im->n > YC_IMPORT_ITEMS) {   /* the newest kept */
        int drop = im->n - YC_IMPORT_ITEMS;
        for (int i = 0; i < drop; i++) { im->turns -= im->items[i].kind == IT_USER; item_free(&im->items[i]); }
        memmove(im->items, im->items + drop, sizeof im->items[0] * (size_t)(im->n - drop));
        im->n -= drop;
        im->dropped += drop;
    }
    return yc_import_known(im);
}

void yc_import_free(yc_import *im) {
    for (int i = 0; i < im->n; i++) item_free(&im->items[i]);
    free(im->items);
    free(im->session); free(im->cwd); free(im->title);
    memset(im, 0, sizeof *im);
}
