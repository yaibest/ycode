/* The agents ycode can drive: built in entries for known CLIs, then the
 * user's own from <data dir>/agents.json:
 *
 *   [{"id": "mine", "name": "My agent", "command": "/path/to/agent", "args": ["--acp"],
 *     "driver": "acp"}]          driver: "acp" (default), "claude" or "codex"
 *
 * Only installed commands are offered; nothing is downloaded or bundled. */
#include "core/core_internal.h"
#include "os/env.h"
#include "core/res.h"
#include "core/store.h"
#include <stdlib.h>
#include <string.h>

#define MAX_AGENTS 64

typedef struct { const char *id, *name, *cmd, *args[4]; const yc_driver *driver; } builtin;

static const builtin BUILTINS[] = {
    { "claude-code", "Claude Code", "claude", { NULL }, &YC_DRIVER_CLAUDE },
    { "codex-cli", "Codex", "codex", { "app-server" }, &YC_DRIVER_CODEX },
    { "omp", "OMP", "omp", { "acp" }, &YC_DRIVER_ACP },
    { "opencode", "OpenCode", "opencode", { "acp" }, &YC_DRIVER_ACP },
    { "claude", "Claude Agent (ACP)", "claude-agent-acp", { NULL }, &YC_DRIVER_ACP },
    { "codex", "Codex (ACP)", "codex-acp", { NULL }, &YC_DRIVER_ACP },
    { "gemini", "Gemini CLI", "gemini", { "--acp" }, &YC_DRIVER_ACP },
    { "cursor", "Cursor", "cursor-agent", { "acp" }, &YC_DRIVER_ACP },
    { "copilot", "GitHub Copilot", "copilot", { "--acp" }, &YC_DRIVER_ACP },
    { "qwen", "Qwen Code", "qwen", { "--acp" }, &YC_DRIVER_ACP },
    { "goose", "Goose", "goose", { "acp" }, &YC_DRIVER_ACP },
};

static yc_agent g_agents[MAX_AGENTS];
static int g_count;

static void clear(void) {
    for (int i = 0; i < g_count; i++) {
        yc_agent *a = &g_agents[i];
        free(a->id); free(a->name); free(a->cmd); free(a->detail);
        for (int k = 0; k < 8 && a->args[k]; k++) free(a->args[k]);
    }
    memset(g_agents, 0, sizeof g_agents);
    g_count = 0;
}

static char *detail_of(const yc_agent *a) {
    yc_buf b = { 0 };
    yc_buf_puts(&b, a->cmd);
    for (int k = 0; k < 8 && a->args[k]; k++) { yc_buf_puts(&b, " "); yc_buf_puts(&b, a->args[k]); }
    return yc_buf_take(&b);
}

static const yc_driver *driver_named(const char *name) {
    if (name && !strcmp(name, "claude")) return &YC_DRIVER_CLAUDE;
    if (name && !strcmp(name, "codex")) return &YC_DRIVER_CODEX;
    return &YC_DRIVER_ACP;
}

void yc_agents_load(void) {
    clear();
    for (size_t i = 0; i < sizeof BUILTINS / sizeof BUILTINS[0]; i++) {
        yc_agent *a = &g_agents[g_count++];
        a->id = yc_strdup(BUILTINS[i].id);
        a->name = yc_strdup(BUILTINS[i].name);
        a->cmd = yc_strdup(BUILTINS[i].cmd);
        for (int k = 0; k < 4 && BUILTINS[i].args[k]; k++) a->args[k] = yc_strdup(BUILTINS[i].args[k]);
        a->driver = BUILTINS[i].driver;
        a->detail = detail_of(a);
    }
    char *path = yc_printf("%s/agents.json", CORE.data_dir);
    size_t len = 0;
    char *json = yc_read_file(path, 1 << 20, &len);
    free(path);
    yyjson_doc *d = json ? yyjson_read(json, len, 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(d);
    size_t i, n;
    yyjson_val *o;
    yyjson_arr_foreach(arr, i, n, o) {
        const char *id = yc_jstr(o, "id"), *cmd = yc_jstr(o, "command");
        if (!id || !cmd || g_count >= MAX_AGENTS) continue;
        yc_agent *a = &g_agents[g_count++];
        a->id = yc_strdup(id);
        a->name = yc_strdup(yc_jstr(o, "name") ? yc_jstr(o, "name") : id);
        a->cmd = yc_strdup(cmd);
        size_t j, m;
        yyjson_val *x;
        int k = 0;
        yyjson_arr_foreach(yyjson_obj_get(o, "args"), j, m, x)
            if (k < 7 && yyjson_is_str(x)) a->args[k++] = yc_strdup(yyjson_get_str(x));
        a->driver = driver_named(yc_jstr(o, "driver"));
        a->detail = detail_of(a);
    }
    yyjson_doc_free(d);
    free(json);
}

const yc_agent *yc_agent_find(const char *id) {
    for (int i = 0; i < g_count; i++)
        if (id && !strcmp(g_agents[i].id, id)) return &g_agents[i];
    return NULL;
}

/* RK_AGENTS's data: which are installed needs the login shell's PATH */
/* the catalog as text, on the loop (where it is loaded and refreshed): "id \x1f name \x1f detail \x1f
 * driver \x1f command" a line each, for RK_AGENTS' computation on the pool */
char *yc_agents_snapshot(void) {
    yc_buf b = { 0 };
    for (int i = 0; i < g_count; i++) {
        const char *f[5] = { g_agents[i].id, g_agents[i].name, g_agents[i].detail, g_agents[i].driver->id, g_agents[i].cmd };
        for (int k = 0; k < 5; k++) {
            for (const char *c = f[k] ? f[k] : ""; *c; c++) if (*c != '\x1f' && *c != '\n') yc_buf_append(&b, c, 1);
            yc_buf_append(&b, k < 4 ? "\x1f" : "\n", 1);
        }
    }
    return b.len ? yc_buf_take(&b) : yc_strdup("");
}

/* RK_AGENTS, on the pool: the snapshot's agents as JSON [{id,name,detail,driver,available}], available
 * when its command is on PATH (a stat in each of PATH's folders, for each agent: not on the loop) */
char *yc_res_agents(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)err;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (const char *line = extra; line && *line;) {
        const char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line) : strlen(line);
        char *f[5] = { 0 };
        int k = 0;
        for (const char *s = line, *end = line + len; k < 5 && s <= end; k++) {
            const char *sep = memchr(s, '\x1f', (size_t)(end - s));
            size_t fl = sep ? (size_t)(sep - s) : (size_t)(end - s);
            f[k] = yc_strndup(s, fl);
            s += fl + 1;
            if (!sep) { k++; break; }
        }
        if (k == 5) {
            char *exe = yc_env_which(f[4]);
            yyjson_mut_val *o = yyjson_mut_obj(d);
            yyjson_mut_obj_add_strcpy(d, o, "id", f[0]);
            yyjson_mut_obj_add_strcpy(d, o, "name", f[1]);
            yyjson_mut_obj_add_strcpy(d, o, "detail", f[2]);
            yyjson_mut_obj_add_strcpy(d, o, "driver", f[3]);
            yyjson_mut_obj_add_bool(d, o, "available", exe != NULL);
            yyjson_mut_arr_append(arr, o);
            free(exe);
        }
        for (int i = 0; i < 5; i++) free(f[i]);
        if (!nl) break;
        line = nl + 1;
    }
    yyjson_mut_doc_set_root(d, arr);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    *n = json ? strlen(json) : 0;
    return json;
}

char **yc_agent_argv(const yc_agent *a, char **err) {
    char *exe = yc_env_which(a->cmd);
    if (!exe) {
        if (err) *err = yc_printf("%s is not installed (could not find `%s` on PATH).", a->name, a->cmd);
        return NULL;
    }
    char **argv = calloc(10, sizeof(char *));
    argv[0] = exe;
    int n = 1;
    for (int k = 0; k < 8 && a->args[k]; k++) argv[n++] = yc_strdup(a->args[k]);
    return argv;
}

void yc_argv_free(char **argv) {
    if (!argv) return;
    for (int i = 0; argv[i]; i++) free(argv[i]);
    free(argv);
}

/* ---- the options each agent reported last (RK_AGENTOPTS) ----
 * A draft has no session, so nothing reports its agent's mode, model or level: what a session of that
 * agent reported last stands for them (research/ycode-对话页优化设计.html 2.2). Kept in memory and in
 * the store (ui_state "agent_options", {agent: [options]}), written when it changes (a small write). */
#define AGENT_OPTS 32          /* agents remembered; past it, the oldest written goes */
#define AGENT_OPTS_MAX 65536   /* one agent's options as JSON; a longer report is not kept */
static struct { char *agent, *json; } OPTS[AGENT_OPTS];
static int nopts;

static void opts_save(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    for (int i = 0; i < nopts; i++) {
        yyjson_doc *v = yyjson_read(OPTS[i].json, strlen(OPTS[i].json), 0);
        if (v) yyjson_mut_obj_add_val(d, o, OPTS[i].agent, yyjson_val_mut_copy(d, yyjson_doc_get_root(v)));
        yyjson_doc_free(v);
    }
    yyjson_mut_doc_set_root(d, o);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    if (json) yc_store_put_ui("agent_options", json);
    free(json);
}

static void opts_set(const char *agent, const char *json) {
    int i = 0;
    while (i < nopts && strcmp(OPTS[i].agent, agent)) i++;
    if (i == nopts) {
        if (nopts == AGENT_OPTS) {   /* the oldest goes */
            free(OPTS[0].agent); free(OPTS[0].json);
            memmove(&OPTS[0], &OPTS[1], sizeof OPTS[0] * (AGENT_OPTS - 1));
            i = --nopts;
        }
        OPTS[i].agent = yc_strdup(agent);
        OPTS[i].json = NULL;
        nopts++;
    }
    yc_replace(&OPTS[i].json, json);
}

void yc_agent_opts_load(void) {
    char *saved = yc_store_get_ui("agent_options");
    yyjson_doc *d = saved ? yyjson_read(saved, strlen(saved), 0) : NULL;
    size_t i, n;
    yyjson_val *k, *v, *root = yyjson_doc_get_root(d);
    if (yyjson_is_obj(root)) yyjson_obj_foreach(root, i, n, k, v) {   /* the macro steps past a NULL object's first key: not with none */
        char *json = yyjson_is_arr(v) ? yyjson_val_write(v, 0, NULL) : NULL;
        if (json && strlen(json) <= AGENT_OPTS_MAX) opts_set(yyjson_get_str(k), json);
        free(json);
    }
    yyjson_doc_free(d);
    free(saved);
}

void yc_agent_opts_put(const char *agent, const char *config_json) {
    if (!agent || !config_json || strlen(config_json) > AGENT_OPTS_MAX) return;
    for (int i = 0; i < nopts; i++)
        if (!strcmp(OPTS[i].agent, agent) && !strcmp(OPTS[i].json, config_json)) return;   /* the same again */
    opts_set(agent, config_json);
    opts_save();
    yc_res_invalidate((yc_rkey){ RK_AGENTOPTS, 0, 0, (char *)agent });
}

char *yc_res_agentopts_now(yc_rkey key, size_t *n, char **err) {
    (void)err;
    for (int i = 0; key.path && i < nopts; i++)
        if (!strcmp(OPTS[i].agent, key.path)) { *n = strlen(OPTS[i].json); return yc_strdup(OPTS[i].json); }
    return NULL;   /* not reported yet: invalidated when it is */
}
