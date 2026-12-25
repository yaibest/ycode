/* The agents ycode can drive: built in entries for known CLIs, then the
 * user's own from <data dir>/agents.json:
 *
 *   [{"id": "mine", "name": "My agent", "command": "/path/to/agent", "args": ["--acp"],
 *     "driver": "acp"}]          driver: "acp" (default), "claude" or "codex" (a Claude Code or Codex
 *                                not on PATH, another version of it: {"command": "~/bin/codex-beta",
 *                                "args": ["app-server"], "driver": "codex"})
 *
 * or profiles of another (research/ycode-多账号与多供应商设计.html 2): an account, a provider,
 *
 *   {"id": "claude-ds", "name": "Claude · DeepSeek", "base": "claude-code", "home": "~/.claude-ds",
 *    "env": {"ANTHROPIC_BASE_URL": "https://…", "ANTHROPIC_AUTH_TOKEN": "${DEEPSEEK_API_KEY}"},
 *    "models": [{"value": "deepseek-v4-pro", "name": "DeepSeek V4 Pro"}, "deepseek-v4-flash"]}
 *
 * "cli" ("claude", "codex", "agy", "grok"): which CLI it is, for one known neither by its driver nor by its program's
 * name (its accounts and its quota: agent/isolate.h).
 *
 * `base` gives the command, arguments (its own `args` after them), driver and mark; `home` the config
 * folder the CLI keeps its login and sessions in; `env` variables, `${NAME}` taken from the login
 * shell's environment when it starts (keys stay out of ycode's files and messages); `models` replace
 * the ones the agent reports. Only installed commands are offered; nothing is downloaded or bundled. */
#include "core/agent/isocheck.h"
#include "core/agent/isolate.h"
#include "core/core_internal.h"
#include "os/env.h"
#include "core/res.h"
#include "core/store.h"
#include <uv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_AGENTS 64

typedef struct { const char *id, *name, *cmd, *args[4]; const yc_driver *driver; } builtin;

/* each CLI once, by its own driver where ycode has one (Claude Code's and Codex's: no ACP adapter of them listed) */
static const builtin BUILTINS[] = {
    { "claude-code", "Claude Code", "claude", { NULL }, &YA_DRIVER_CLAUDE },
    { "codex-cli", "Codex", "codex", { "app-server" }, &YA_DRIVER_CODEX },
    { "antigravity", "Antigravity", "agy", { "acp" }, &YA_DRIVER_ACP },
    { "omp", "OMP", "omp", { "acp" }, &YA_DRIVER_ACP },
    { "pi", "Pi", "pi", { "--mode", "rpc" }, &YA_DRIVER_PI },
    { "opencode", "OpenCode", "opencode", { "acp" }, &YA_DRIVER_ACP },
    { "cursor", "Cursor", "cursor-agent", { "acp" }, &YA_DRIVER_ACP },
    { "copilot", "GitHub Copilot", "copilot", { "--acp" }, &YA_DRIVER_ACP },
    { "qwen", "Qwen Code", "qwen", { "--acp" }, &YA_DRIVER_ACP },
    { "goose", "Goose", "goose", { "acp" }, &YA_DRIVER_ACP },
};

static yc_agent g_agents[MAX_AGENTS];
static int g_count;
#define MAX_DIRECT 32   /* the direct list's entries; more in agents.json are left out */
static yc_agent g_direct[MAX_DIRECT];
static int g_ndirect;

static void free_agent(yc_agent *a);
static void clear(void) {
    for (int i = 0; i < g_count; i++) free_agent(&g_agents[i]);
    for (int i = 0; i < g_ndirect; i++) free_agent(&g_direct[i]);
    memset(g_agents, 0, sizeof g_agents);
    memset(g_direct, 0, sizeof g_direct);
    g_count = g_ndirect = 0;
}

static void free_agent(yc_agent *a) {
    {
        free(a->id); free(a->name); free(a->cmd); free(a->detail);
        for (int k = 0; k < 8 && a->args[k]; k++) free(a->args[k]);
        free(a->brand); free(a->base); free(a->home); free(a->models); free(a->continuation);
        free(a->url); free(a->key); free(a->wire); free(a->models_url); free(a->provider); free(a->quota); free(a->quota_cred); free(a->api); free(a->full_arg);
        for (int k = 0; k < YC_AGENT_ENV && a->env[k]; k++) free(a->env[k]);
    }
}

static char *detail_of(const yc_agent *a) {
    if (a->url) return yb_strdup(a->url);   /* a provider: its API */
    yb_buf b = { 0 };
    yb_buf_puts(&b, a->cmd);
    for (int k = 0; k < 8 && a->args[k]; k++) { yb_buf_puts(&b, " "); yb_buf_puts(&b, a->args[k]); }
    return yb_buf_take(&b);
}

/* batch 15 AA8: the argument a CLI starts with to ask for nothing, for one whose ACP session has no such mode; written in
 * agents.json ("full_arg") it is that one's. Known by its command, wherever it is */
#define FULL_ARG_MAX 64
static char *full_arg_of(const char *cmd, const char *said) {
    if (said && said[0] == '-' && strlen(said) <= FULL_ARG_MAX && !strpbrk(said, " \t\r\n")) return yb_strdup(said);
    static const struct { const char *cmd, *arg; } known[] = { { "agy", "--dangerously-skip-permissions" }, { "agy.exe", "--dangerously-skip-permissions" } };
    const char *base = cmd ? cmd : "";
    for (const char *p = base; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) if (!strcmp(base, known[i].cmd)) return yb_strdup(known[i].arg);
    return NULL;
}

const char *yc_agent_full_arg(const yc_agent *a) { return a && a->driver == &YA_DRIVER_ACP ? a->full_arg : NULL; }

static const yc_driver *driver_named(const char *name) {
    if (name && !strcmp(name, "claude")) return &YA_DRIVER_CLAUDE;
    if (name && !strcmp(name, "codex")) return &YA_DRIVER_CODEX;
    if (name && !strcmp(name, "pi")) return &YA_DRIVER_PI;
    return &YA_DRIVER_ACP;
}

/* "~" and "~/x" from the home folder; other paths as they are */
static char *expand_home(const char *p) {
    return p && *p ? yb_path_expand(p) : NULL;
}

static char *expand_dir(const char *p) {   /* a folder of ours (a profile's home): with "/" (yb_path_fwd) */
    char *d = expand_home(p);
    if (d) yb_path_fwd(d);
    return d;
}

/* the models of agents.json, as [{value, name}]: a string is its own name */
static char *models_of(yyjson_val *arr) {
    if (!yyjson_arr_size(arr)) return NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *out = yyjson_mut_arr(d);
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(arr, i, n, x) {
        const char *v = yyjson_is_str(x) ? yyjson_get_str(x) : ya_jstr(x, "value");
        const char *name = yyjson_is_str(x) ? v : ya_jstr(x, "name");
        if (!v || !*v || yyjson_mut_arr_size(out) >= 64) continue;   /* MODELS: more are left out */
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "value", v);
        yyjson_mut_obj_add_strcpy(d, o, "name", name && *name ? name : v);
        yyjson_mut_arr_append(out, o);
    }
    yyjson_mut_doc_set_root(d, out);
    char *json = yyjson_mut_arr_size(out) ? yyjson_mut_write(d, 0, NULL) : NULL;
    yyjson_mut_doc_free(d);
    return json;
}

/* agents.json's entry for a built-in, {"id", "enabled", "args", "env"}: switched off, arguments after its own,
 * variables of its own (${NAME} from the shell, as a profile's) */
static void override(yc_agent *a, yyjson_val *o) {
    yyjson_val *en = yyjson_obj_get(o, "enabled");
    if (yyjson_is_bool(en)) a->disabled = !yyjson_get_bool(en);
    int k = 0;
    while (k < 7 && a->args[k]) k++;
    size_t j, m;
    yyjson_val *x, *ek, *ev;
    yyjson_arr_foreach(yyjson_obj_get(o, "args"), j, m, x)
        if (k < 7 && yyjson_is_str(x) && *yyjson_get_str(x)) { a->args[k++] = yb_strdup(yyjson_get_str(x)); a->nown_args++; }
    int e = 0;
    while (e < YC_AGENT_ENV && a->env[e]) e++;
    yyjson_val *env = yyjson_obj_get(o, "env");
    if (yyjson_is_obj(env)) yyjson_obj_foreach(env, j, m, ek, ev) {
        const char *name = yyjson_get_str(ek), *value = yyjson_get_str(ev);
        if (name && value && *name && !strchr(name, '=') && e < YC_AGENT_ENV) a->env[e++] = yb_printf("%s=%s", name, value);
    }
    if (ya_jstr(o, "full_arg")) { free(a->full_arg); a->full_arg = full_arg_of(a->cmd, ya_jstr(o, "full_arg")); }
    a->user = true;   /* it has an entry: "reset" takes it out */
    free(a->detail);
    a->detail = detail_of(a);
}

/* AC3: its CLI's row (isolate.h): the one agents.json names, else by its driver, its program, its base's */
static const yc_isolate *iso_of(const yc_agent *a, const char *said, const yc_agent *base) {
    const yc_isolate *w = yc_isolate_named(said);
    if (!w && a->driver == &YA_DRIVER_CLAUDE) w = yc_isolate_named("claude");
    if (!w && a->driver == &YA_DRIVER_CODEX) w = yc_isolate_named("codex");
    if (!w && a->driver == &YA_DRIVER_ACP) w = yc_isolate_of_program(a->cmd);
    return w ? w : base && base->driver == a->driver ? base->iso : NULL;
}

/* one entry of agents.json into a (zeroed): false when it names no command and no base there is */
static bool from_json(yc_agent *a, yyjson_val *o) {
    const char *id = ya_jstr(o, "id"), *cmd = ya_jstr(o, "command"), *base_id = ya_jstr(o, "base");
    const yc_agent *base = base_id ? yc_agent_find(base_id) : NULL;
    if (!id || (!cmd && !base)) return false;
    a->id = yb_strdup(id);
    a->name = yb_strdup(ya_jstr(o, "name") ? ya_jstr(o, "name") : id);
    a->user = true;
    yyjson_val *en = yyjson_obj_get(o, "enabled");
    if (yyjson_is_bool(en)) a->disabled = !yyjson_get_bool(en);
    int k = 0;
    if (base) {   /* its command, arguments, driver, mark, and a profile's home, variables and models */
        a->base = yb_strdup(base->id);
        a->cmd = yb_strdup(cmd ? cmd : base->cmd);
        if (!cmd) for (; k < 7 && base->args[k]; k++) a->args[k] = yb_strdup(base->args[k]);
        a->driver = base->driver;
        a->brand = yb_strdup(base->brand ? base->brand : base->id);
        a->home = yb_strdup(base->home);
        a->models = yb_strdup(base->models);
        a->url = yb_strdup(base->url); a->key = yb_strdup(base->key); a->wire = yb_strdup(base->wire); a->models_url = yb_strdup(base->models_url);
        a->provider = yb_strdup(base->provider);
        a->quota = yb_strdup(base->quota); a->quota_cred = yb_strdup(base->quota_cred);
        for (int e = 0; e < YC_AGENT_ENV && base->env[e]; e++) a->env[e] = yb_strdup(base->env[e]);
    } else {   /* a CLI of its own: a name on PATH or a path ("~/" from the home folder), on any of the three protocols */
        a->cmd = expand_home(cmd);
        a->driver = &YA_DRIVER_ACP;
    }
    size_t j, m;
    yyjson_val *x;
    yyjson_arr_foreach(yyjson_obj_get(o, "args"), j, m, x)
        if (k < 7 && yyjson_is_str(x)) a->args[k++] = yb_strdup(yyjson_get_str(x));
    a->full_arg = ya_jstr(o, "full_arg") || !base || cmd ? full_arg_of(a->cmd, ya_jstr(o, "full_arg")) : yb_strdup(base->full_arg);
    if (ya_jstr(o, "driver")) a->driver = driver_named(ya_jstr(o, "driver"));
    if (!a->brand)   /* Claude Code or Codex at a path of its own: their mark; another: none of its own (its id) */
        a->brand = yb_strdup(a->driver == &YA_DRIVER_CLAUDE ? "claude-code" : a->driver == &YA_DRIVER_CODEX ? "codex-cli" : id);
    if (ya_jstr(o, "brand")) yb_replace(&a->brand, ya_jstr(o, "brand"));
    if (ya_jstr(o, "home")) { free(a->home); a->home = expand_dir(ya_jstr(o, "home")); }
    if (ya_jstr(o, "url") && *ya_jstr(o, "url")) yb_replace(&a->url, ya_jstr(o, "url"));
    if (ya_jstr(o, "key")) yb_replace(&a->key, ya_jstr(o, "key"));
    if (ya_jstr(o, "wire")) yb_replace(&a->wire, ya_jstr(o, "wire"));
    if (ya_jstr(o, "models_url") && *ya_jstr(o, "models_url")) yb_replace(&a->models_url, ya_jstr(o, "models_url"));
    if (ya_jstr(o, "provider") && *ya_jstr(o, "provider")) yb_replace(&a->provider, ya_jstr(o, "provider"));
    yyjson_val *q = yyjson_obj_get(o, "quota");   /* batch 13: kept as written, read where it is used (usage/quota.c) */
    if (yyjson_is_obj(q)) { char *t = yyjson_val_write(q, 0, NULL); if (t) { free(a->quota); a->quota = t; } }
    if (ya_jstr(o, "quota_cred")) yb_replace(&a->quota_cred, ya_jstr(o, "quota_cred"));
    yyjson_val *lan = yyjson_obj_get(o, "allow_lan_http");
    if (yyjson_is_bool(lan)) a->allow_lan = yyjson_get_bool(lan);
    char *models = models_of(yyjson_obj_get(o, "models"));
    if (models) { free(a->models); a->models = models; }
    yyjson_val *env = yyjson_obj_get(o, "env"), *ek, *ev;
    if (yyjson_is_obj(env)) yyjson_obj_foreach(env, j, m, ek, ev) {
        const char *name = yyjson_get_str(ek), *value = yyjson_get_str(ev);
        if (!name || !value || !*name || strchr(name, '=')) continue;
        int e = 0;   /* the base's of the same name replaced */
        while (e < YC_AGENT_ENV && a->env[e] && !(strncmp(a->env[e], name, strlen(name)) == 0 && a->env[e][strlen(name)] == '=')) e++;
        if (e == YC_AGENT_ENV) continue;
        free(a->env[e]);
        a->env[e] = yb_printf("%s=%s", name, value);
    }
    a->iso = iso_of(a, ya_jstr(o, "cli"), base);
    a->detail = detail_of(a);
    return true;
}

void yc_agents_load(void) {
    clear();
    for (size_t i = 0; i < sizeof BUILTINS / sizeof BUILTINS[0]; i++) {
        yc_agent *a = &g_agents[g_count++];
        a->id = yb_strdup(BUILTINS[i].id);
        a->name = yb_strdup(BUILTINS[i].name);
        a->cmd = yb_strdup(BUILTINS[i].cmd);
        for (int k = 0; k < 4 && BUILTINS[i].args[k]; k++) a->args[k] = yb_strdup(BUILTINS[i].args[k]);
        a->driver = BUILTINS[i].driver;
        a->brand = yb_strdup(BUILTINS[i].id);
        a->builtin = true;
        a->full_arg = full_arg_of(a->cmd, NULL);
        a->iso = iso_of(a, NULL, NULL);
        a->detail = detail_of(a);
    }
    char *path = yb_printf("%s/agents.json", CORE.data_dir);
    size_t len = 0;
    char *json = yb_fs_read(path, 1 << 20, &len);
    free(path);
    yyjson_doc *d = json ? yyjson_read(json, len, 0) : NULL;
    yyjson_val *arr = yyjson_doc_get_root(d);
    size_t i, n;
    yyjson_val *o;
    yyjson_arr_foreach(arr, i, n, o) {
        if (g_count >= MAX_AGENTS) break;
        const char *id = ya_jstr(o, "id");
        yc_agent *same = NULL;
        for (int k = 0; id && k < g_count; k++) if (!strcmp(g_agents[k].id, id)) same = &g_agents[k];
        if (same && same->builtin && !ya_jstr(o, "command") && !ya_jstr(o, "base")) { override(same, o); continue; }   /* a built-in's settings */
        if (!id || same) continue;   /* a second of an id: the first stays */
        const char *api = ya_jstr(o, "api");
        if (api && !ya_jstr(o, "base") && !ya_jstr(o, "command")) {   /* AP3: an endpoint asked directly, no CLI */
            bool dup = false;
            for (int k = 0; k < g_ndirect; k++) dup |= !strcmp(g_direct[k].id, id);
            if (dup || g_ndirect >= MAX_DIRECT || (strcmp(api, "chat") && strcmp(api, "messages")) || !ya_jstr(o, "url")) continue;
            yc_agent *a = &g_direct[g_ndirect++];
            a->id = yb_strdup(id);
            a->name = yb_strdup(ya_jstr(o, "name") ? ya_jstr(o, "name") : id);
            a->api = yb_strdup(api);
            a->url = yb_strdup(ya_jstr(o, "url"));
            a->key = yb_strdup(ya_jstr(o, "key"));
            a->provider = yb_strdup(ya_jstr(o, "provider"));
            a->brand = yb_strdup(ya_jstr(o, "brand") ? ya_jstr(o, "brand") : id);
            a->models = models_of(yyjson_obj_get(o, "models"));
            yyjson_val *lan = yyjson_obj_get(o, "allow_lan_http");
            a->allow_lan = yyjson_is_bool(lan) && yyjson_get_bool(lan);
            yyjson_val *en = yyjson_obj_get(o, "enabled");
            a->disabled = yyjson_is_bool(en) && !yyjson_get_bool(en);
            a->user = true;
            continue;
        }
        yc_agent *a = &g_agents[g_count];
        if (from_json(a, o)) g_count++;
        else memset(a, 0, sizeof *a);
    }
    yyjson_doc_free(d);
    free(json);
}

const yc_agent *yc_agent_find(const char *id) {
    for (int i = 0; i < g_count; i++)
        if (id && !strcmp(g_agents[i].id, id)) return &g_agents[i];
    return NULL;
}

const yc_agent *yc_direct_find(const char *id) {
    for (int i = 0; i < g_ndirect; i++)
        if (id && !strcmp(g_direct[i].id, id)) return &g_direct[i];
    return NULL;
}

const yc_agent *yc_direct_nth(int i) { return i >= 0 && i < g_ndirect ? &g_direct[i] : NULL; }

int yc_direct_api(const yc_agent *a) {
    if (!a || a->disabled || !a->url || !*a->url) return 0;
    if (a->api) return !strcmp(a->api, "messages") ? 2 : 1;   /* (llm.h: YA_LLM_MESSAGES 2, YA_LLM_CHAT 1) */
    if (a->driver == &YA_DRIVER_CLAUDE) return 2;
    if (a->driver == &YA_DRIVER_CODEX) return 1;   /* AP2: Chat Completions whatever its wire (test direct says whether it works) */
    return 0;
}

const yc_agent *yc_direct_resolve(const char *spec) {
    if (!spec || !*spec) return NULL;
    const char *id = !strncmp(spec, "api:", 4) ? spec + 4 : spec;
    const yc_agent *a = yc_direct_find(id);
    if (!a) a = yc_agent_find(id);
    return yc_direct_api(a) ? a : NULL;
}

/* ---- a profile's environment (research/ycode-多账号与多供应商设计.html 2) ---- */

/* A Claude Code session that started ycode (its terminal) exports these: an agent started with them takes itself
 * for part of that session (its id, messaging socket, effort). t3code's ClaudeHome.ts has the list. */
static const char *const HOST_SESSION[] = {
    "CLAUDECODE", "CLAUDE_CODE_SESSION_ID", "CLAUDE_CODE_HOST_SESSION_ID", "CLAUDE_CODE_CHILD_SESSION", "CLAUDE_CODE_SESSION_ATTENDED",
    "CLAUDE_CODE_MESSAGING_SOCKET", "CLAUDE_CODE_MESSAGING_TOKEN", "CLAUDE_CODE_EXECPATH", "CLAUDE_CODE_DESKTOP_APP_VERSION",
    "CLAUDE_EFFORT", "CLAUDE_PID", "CLAUDE_AGENT_SDK_VERSION",
};

/* raw with each ${NAME} from the login shell's environment; NULL and *missing (its name) when one is not set */
static const char *login_var(const char *name, void *u) { (void)u; return yb_env_ready() ? yb_env_get(name) : NULL; }
static char *expand_vars(const char *raw, char **missing) { return yb_expand_vars(raw, login_var, NULL, missing); }

char *yc_agent_expand(const char *raw, char **missing) { return expand_vars(raw, missing); }

char **yc_agent_env(const yc_agent *a, char **extra, char **err) {
    if (a->home && !yc_isocheck_ok(a, err)) return NULL;   /* AC4: not in a folder that may not be one of its own */
    return yc_agent_env_at(a, a->home, false, extra, err);
}

char **yc_agent_command_env(const yc_agent *a, bool over, char **err) {
    if (a->home && !yc_isocheck_ok(a, err)) return NULL;
    char **env = yc_agent_env_at(a, a->home, true, NULL, err), **shell = yb_env_list();
    if (!env || !over || !a->iso || !a->home) return env;
    int n = 0, more = 0;
    while (env[n]) n++;
    for (int i = 0; shell && shell[i]; i++) more += yb_env_dropped(shell[i], a->iso->drop);
    env = realloc(env, sizeof *env * (size_t)(n + more + 1));
    if (!env) abort();
    int own = n;
    for (int i = 0; shell && shell[i]; i++) {
        if (!yb_env_dropped(shell[i], a->iso->drop)) continue;
        size_t nl = strcspn(shell[i], "=") + 1;
        bool set = false;
        for (int k = 0; k < own && !set; k++) set = !strncmp(env[k], shell[i], nl);   /* (the account's own) */
        if (!set) env[n++] = yb_printf("%.*s", (int)nl, shell[i]);
    }
    env[n] = NULL;
    return env;
}

char **yc_agent_env_at(const yc_agent *a, const char *home, bool command, char **extra, char **err) {
    const char *drop[32];
    int nd = 0;
    for (size_t i = 0; i < sizeof HOST_SESSION / sizeof HOST_SESSION[0]; i++) drop[nd++] = HOST_SESSION[i];
    const yc_isolate *w = a->iso;
    if (w && (home || (w->drop_own_env && (a->env[0] || a->url)))) for (int i = 0; w->drop[i] && nd < 31; i++) drop[nd++] = w->drop[i];
    drop[nd] = NULL;
    char *set[YC_AGENT_ENV + 40];   /* the profile's, its home (YC_ISOLATE_SET) and provider (7), extra (at most 15) */
    int ns = yc_isolate_env(w, home, command, set);
    if (a->url) {   /* a provider's API: Claude Code by its variables, Codex by -c options (yc_agent_codex_args) and the key here */
        char *missing = NULL, *key = a->key ? expand_vars(a->key, &missing) : yb_strdup("");
        if (!key) {
            if (err) *err = yc_t("core-agent-env-missing", a->name, missing ? missing : "?");
            free(missing);
            for (int q = 0; q < ns; q++) free(set[q]);
            return NULL;
        }
        if (a->driver == &YA_DRIVER_CLAUDE) {
            char *model = yc_agent_default_model(a);
            set[ns++] = yb_printf("ANTHROPIC_BASE_URL=%s", a->url);
            set[ns++] = yb_printf("ANTHROPIC_AUTH_TOKEN=%s", key);
            set[ns++] = yb_strdup("CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC=1");   /* nothing to Anthropic's own services */
            if (model) {   /* its aliases (sub-agents, the small model's background calls) to a model this API has */
                set[ns++] = yb_printf("ANTHROPIC_DEFAULT_OPUS_MODEL=%s", model);
                set[ns++] = yb_printf("ANTHROPIC_DEFAULT_SONNET_MODEL=%s", model);
                set[ns++] = yb_printf("ANTHROPIC_DEFAULT_HAIKU_MODEL=%s", model);
                set[ns++] = yb_printf("ANTHROPIC_SMALL_FAST_MODEL=%s", model);
            }
            free(model);
        } else if (a->driver == &YA_DRIVER_CODEX) set[ns++] = yb_printf("YCODE_PROVIDER_KEY=%s", key);
        free(key);
    }
    for (int k = 0; k < YC_AGENT_ENV && a->env[k]; k++) {
        size_t nl = strcspn(a->env[k], "=");
        char *missing = NULL, *v = expand_vars(a->env[k] + nl + 1, &missing);
        if (!v) {
            if (err) *err = yc_t("core-agent-env-missing", a->name, missing ? missing : "?");
            free(missing);
            for (int q = 0; q < ns; q++) free(set[q]);
            return NULL;
        }
        set[ns++] = yb_printf("%.*s=%s", (int)nl, a->env[k], v);
        free(v);
    }
    for (int k = 0; extra && extra[k] && ns < YC_AGENT_ENV + 39; k++) set[ns++] = yb_strdup(extra[k]);
    set[ns] = NULL;
    char **env = yb_env_edit(drop, set);
    for (int q = 0; q < ns; q++) free(set[q]);
    return env;
}

char *yc_agent_default_model(const yc_agent *a) {
    yyjson_doc *d = a && a->models ? yyjson_read(a->models, strlen(a->models), 0) : NULL;
    char *m = yb_strdup(ya_jstr(yyjson_arr_get_first(yyjson_doc_get_root(d)), "value"));
    yyjson_doc_free(d);
    return m;
}

/* The model a provider's session starts on: the one its last session in this thread had (a restart after hibernating),
 * else its first. Agents without models of their own: NULL, their own default */
char *yc_agent_start_model(const yc_agent *a, const char *config_json) {
    if (!a || !a->url) return NULL;
    yyjson_doc *d = config_json ? yyjson_read(config_json, strlen(config_json), 0) : NULL;
    size_t i, n;
    yyjson_val *o;
    char *m = NULL;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o)
        if (ya_jstr(o, "category") && !strcmp(ya_jstr(o, "category"), "model") && ya_jstr(o, "currentValue") && strcmp(ya_jstr(o, "currentValue"), "default"))
            m = yb_strdup(ya_jstr(o, "currentValue"));
    yyjson_doc_free(d);
    return m ? m : yc_agent_default_model(a);
}

/* a TOML string: quoted, its quotes and backslashes escaped (Codex reads -c values as TOML) */
static char *toml_str(const char *s) {
    yb_buf b = { 0 };
    yb_buf_puts(&b, "\"");
    for (; s && *s; s++) {
        if (*s == '"' || *s == '\\') yb_buf_append(&b, "\\", 1);
        if ((unsigned char)*s >= 0x20) yb_buf_append(&b, s, 1);
    }
    yb_buf_puts(&b, "\"");
    return yb_buf_take(&b);
}

/* A provider for Codex: a model provider of its own on the command line (its config.toml untouched), the key in
 * YCODE_PROVIDER_KEY (yc_agent_env), not in the arguments. Returns how many it put in out (malloc'd each). */
int yc_agent_codex_args(const yc_agent *a, char **out, int max) {
    if (!a || !a->url || a->driver != &YA_DRIVER_CODEX || max < 10) return 0;
    char *name = toml_str(a->name), *url = toml_str(a->url), *wire = toml_str(a->wire && !strcmp(a->wire, "chat") ? "chat" : "responses");
    int n = 0;
    out[n++] = yb_strdup("-c"); out[n++] = yb_strdup("model_provider=\"ycode\"");
    out[n++] = yb_strdup("-c"); out[n++] = yb_printf("model_providers.ycode.name=%s", name);
    out[n++] = yb_strdup("-c"); out[n++] = yb_printf("model_providers.ycode.base_url=%s", url);
    out[n++] = yb_strdup("-c"); out[n++] = yb_strdup("model_providers.ycode.env_key=\"YCODE_PROVIDER_KEY\"");
    out[n++] = yb_strdup("-c"); out[n++] = yb_printf("model_providers.ycode.wire_api=%s", wire);
    free(name); free(url); free(wire);
    return n;
}

/* the first ${NAME} it uses that the login shell does not have, NULL none (malloc'd) */
static char *missing_var(const char *const *env) {   /* NAME=value each, NULL ended */
    for (int k = 0; k < YC_AGENT_ENV && env[k]; k++) {
        char *missing = NULL, *v = expand_vars(env[k] + strcspn(env[k], "=") + 1, &missing);
        free(v);
        if (missing) return missing;
    }
    return NULL;
}

/* Where its CLI keeps sessions, the real path (links undone): two agents with the same one continue each
 * other's sessions (research/ycode-多账号与多供应商设计.html 3). An ACP agent's is its own. */
const char *yc_agent_continuation(const yc_agent *a) {
    yc_agent *w = (yc_agent *)a;   /* computed once: the folder is not looked at again */
    if (w->continuation) return w->continuation;
    const char *var = a->iso && a->iso->sessions ? a->iso->home_env : NULL;
    if (!var) { w->continuation = yb_printf("%s:%s", a->driver->id, a->id); return w->continuation; }
    char *dir = NULL;
    if (a->home) dir = yb_strdup(a->home);
    for (int k = 0; !dir && k < YC_AGENT_ENV && a->env[k]; k++)   /* a profile's own variable */
        if (!strncmp(a->env[k], var, strlen(var)) && a->env[k][strlen(var)] == '=') dir = expand_vars(a->env[k] + strlen(var) + 1, NULL);
    if (!dir && yb_env_ready() && yb_env_get(var) && !(a->user && (a->home || a->env[0]))) dir = yb_strdup(yb_env_get(var));
    if (!dir) dir = expand_dir(a->iso->def_home);
    char *sessions = yb_printf("%s/%s", dir, a->iso->sessions);
    uv_fs_t req;
    const char *real = sessions;
    if (uv_fs_realpath(NULL, &req, sessions, NULL) == 0 && req.ptr) real = req.ptr;   /* a few stats: a local folder */
    w->continuation = yb_printf("%s:%s", a->driver->id, real);
    uv_fs_req_cleanup(&req);
    free(sessions);
    free(dir);
    return w->continuation;
}

/* RK_AGENTS's data: which are installed needs the login shell's PATH. The catalog as JSON, made on the loop (where
 * it is loaded and refreshed) for RK_AGENTS' computation on the pool: each agent's fields, its variables as written
 * (to see whether the login shell has the ones they use). The variables and the key stay in the core: RK_AGENTS
 * sends only whether they can be filled and the key's hint */
char *yc_key_hint(const char *key);
static char *key_hint(const char *key) { return yc_key_hint(key); }
char *yc_key_hint(const char *key) {
    if (!key || !*key) return NULL;
    if (strstr(key, "${")) return yb_strdup(key);   /* from the shell: its name is no secret */
    size_t n = strlen(key);
    return yb_printf("\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2%s", n > 8 ? key + n - 4 : "");   /* "••••abcd" */
}

char *yc_agents_snapshot(void) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    for (int i = 0; i < g_count + g_ndirect; i++) {
        const yc_agent *a = i < g_count ? &g_agents[i] : &g_direct[i - g_count];
        yyjson_mut_val *o = yyjson_mut_obj(d);
        const char *f[][2] = { { "id", a->id }, { "name", a->name }, { "detail", a->detail }, { "driver", a->driver ? a->driver->id : "api" }, { "cmd", a->cmd },
                               { "brand", a->brand }, { "base", a->base }, { "home", a->home }, { "url", a->url }, { "wire", a->wire },
                               { "models_url", a->models_url }, { "key", a->key }, { "provider", a->provider }, { "quota", a->quota }, { "cli", a->iso ? a->iso->cli : NULL } };
        for (size_t k = 0; k < sizeof f / sizeof f[0]; k++) if (f[k][1]) yyjson_mut_obj_add_strcpy(d, o, f[k][0], f[k][1]);
        char *login = yc_isolate_terminal(a->iso, a->home);
        if (login) yyjson_mut_obj_add_strcpy(d, o, "login_cmd", login);
        free(login);
        if (a->user) yyjson_mut_obj_add_bool(d, o, "user", true);
        if (a->quota_cred) yyjson_mut_obj_add_bool(d, o, "quota_cred_set", true);   /* (its value stays here) */
        if (a->disabled) yyjson_mut_obj_add_bool(d, o, "disabled", true);
        if (a->builtin) yyjson_mut_obj_add_bool(d, o, "builtin", true);
        if (a->api) yyjson_mut_obj_add_strcpy(d, o, "api", a->api);
        if (a->allow_lan) yyjson_mut_obj_add_bool(d, o, "allow_lan", true);
        if (yc_direct_api(a)) {   /* AP2: it can be asked directly; what "test direct" found */
            const char *why = NULL;
            int st = yc_direct_state(a->id, &why);
            yyjson_mut_obj_add_int(d, o, "direct", st);
            if (why) yyjson_mut_obj_add_strcpy(d, o, "direct_why", why);
        }
        int na = 0;
        while (na < 8 && a->args[na]) na++;
        yyjson_mut_val *own = yyjson_mut_arr(d);   /* the arguments a person added (a built-in's override, a custom agent's all) */
        for (int k = a->builtin ? na - a->nown_args : 0; k < na; k++) if (k >= 0) yyjson_mut_arr_add_strcpy(d, own, a->args[k]);
        yyjson_mut_obj_add_val(d, o, "args", own);
        yyjson_mut_val *env = yyjson_mut_arr(d);
        for (int k = 0; k < YC_AGENT_ENV && a->env[k]; k++) yyjson_mut_arr_add_strcpy(d, env, a->env[k]);
        yyjson_mut_obj_add_val(d, o, "env", env);
        yyjson_doc *md = a->models ? yyjson_read(a->models, strlen(a->models), 0) : NULL;
        if (md) yyjson_mut_obj_add_val(d, o, "models", yyjson_val_mut_copy(d, yyjson_doc_get_root(md)));
        yyjson_doc_free(md);
        yyjson_mut_arr_append(arr, o);
    }
    yyjson_mut_doc_set_root(d, arr);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return json ? json : yb_strdup("[]");
}

/* RK_AGENTS, on the pool: the snapshot's agents as JSON [{id, name, detail, driver, available, brand, base, home, user,
 * missing, url, wire, models_url, key_hint, models}], available when its command is on PATH (a stat in each of PATH's
 * folders, for each agent: not on the loop) and the variables it uses are set (missing: the first that is not) */
/* a variable whose value is a secret by its name (an API key, a token): the window gets its hint, not its value */
bool yc_env_name_secret(const char *name, size_t n) {
    static const char *const WORDS[] = { "KEY", "TOKEN", "SECRET", "PASSWORD", "AUTH" };
    for (size_t w = 0; w < sizeof WORDS / sizeof WORDS[0]; w++) {
        size_t wl = strlen(WORDS[w]);
        for (size_t i = 0; i + wl <= n; i++) if (!strncmp(name + i, WORDS[w], wl)) return true;
    }
    return false;
}
#define secret_name yc_env_name_secret

char *yc_res_agents(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)err;
    yyjson_doc *in = extra ? yyjson_read(extra, strlen(extra), 0) : NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    size_t i, cnt;
    yyjson_val *a;
    yyjson_arr_foreach(yyjson_doc_get_root(in), i, cnt, a) {
        char **found = yb_env_command(ya_jstr(a, "cmd") ? ya_jstr(a, "cmd") : "");   /* (an npm .cmd on Windows too, L4) */
        char *exe = found ? found[0] : NULL;
        const char *env[YC_AGENT_ENV + 2] = { 0 };
        int ne = 0;
        size_t j, m;
        yyjson_val *x;
        yyjson_arr_foreach(yyjson_obj_get(a, "env"), j, m, x) if (ne < YC_AGENT_ENV && yyjson_is_str(x)) env[ne++] = yyjson_get_str(x);
        char *keyvar = ya_jstr(a, "key") ? yb_printf("KEY=%s", ya_jstr(a, "key")) : NULL;   /* a key from the shell counts too */
        if (keyvar) env[ne++] = keyvar;
        char *missing = missing_var(env);
        free(keyvar);
        yyjson_mut_val *o = yyjson_mut_obj(d);
        static const char *const COPY[] = { "id", "name", "detail", "driver", "cmd", "brand", "base", "home", "url", "wire", "models_url", "provider", "quota",
                                            "api", "direct_why", "cli", "login_cmd" };
        for (size_t k = 0; k < sizeof COPY / sizeof COPY[0]; k++)
            if (ya_jstr(a, COPY[k])) yyjson_mut_obj_add_strcpy(d, o, COPY[k], ya_jstr(a, COPY[k]));
        bool off = yyjson_get_bool(yyjson_obj_get(a, "disabled"));
        bool api_only = ya_jstr(a, "api") != NULL;   /* (no command to find: it is there when its key can be filled) */
        yyjson_mut_obj_add_bool(d, o, "available", (exe != NULL || api_only) && !missing && !off);   /* switched off: not offered anywhere */
        if (yyjson_get_bool(yyjson_obj_get(a, "allow_lan"))) yyjson_mut_obj_add_bool(d, o, "allow_lan", true);
        if (yyjson_is_int(yyjson_obj_get(a, "direct"))) yyjson_mut_obj_add_int(d, o, "direct", yyjson_get_int(yyjson_obj_get(a, "direct")));
        yyjson_mut_obj_add_bool(d, o, "installed", exe != NULL);
        if (off) yyjson_mut_obj_add_bool(d, o, "disabled", true);
        if (yyjson_get_bool(yyjson_obj_get(a, "builtin"))) yyjson_mut_obj_add_bool(d, o, "builtin", true);
        if (yyjson_get_bool(yyjson_obj_get(a, "user"))) yyjson_mut_obj_add_bool(d, o, "user", true);
        if (yyjson_get_bool(yyjson_obj_get(a, "quota_cred_set"))) yyjson_mut_obj_add_bool(d, o, "quota_cred_set", true);
        if (yyjson_obj_get(a, "args")) yyjson_mut_obj_add_val(d, o, "args", yyjson_val_mut_copy(d, yyjson_obj_get(a, "args")));
        if (!ya_jstr(a, "url")) {   /* its variables to edit, a value as a hint (a key stays here) */
            yyjson_mut_val *shown = yyjson_mut_arr(d);
            size_t q, qn;
            yyjson_val *ev;
            yyjson_arr_foreach(yyjson_obj_get(a, "env"), q, qn, ev) {
                const char *kv = yyjson_get_str(ev);
                if (!kv) continue;
                size_t nl = strcspn(kv, "=");
                char *hint = secret_name(kv, nl) ? key_hint(kv[nl] ? kv + nl + 1 : "") : yb_strdup(kv[nl] ? kv + nl + 1 : "");
                char *line = yb_printf("%.*s=%s", (int)nl, kv, hint ? hint : "");
                yyjson_mut_arr_add_strcpy(d, shown, line);
                free(line); free(hint);
            }
            yyjson_mut_obj_add_val(d, o, "env", shown);
        }
        if (missing) yyjson_mut_obj_add_strcpy(d, o, "missing", missing);
        if (ya_jstr(a, "home") && ya_jstr(a, "driver") && !strcmp(ya_jstr(a, "driver"), "claude")) {   /* AC2: an account that does not read ~/.claude/CLAUDE.md */
            char *global = expand_dir("~/.claude");
            if (yc_claude_instructions_missing(ya_jstr(a, "home"), global)) yyjson_mut_obj_add_bool(d, o, "no_instructions", true);
            free(global);
        }
        char *hint = key_hint(ya_jstr(a, "key"));
        if (hint) yyjson_mut_obj_add_strcpy(d, o, "key_hint", hint);
        free(hint);
        if (yyjson_obj_get(a, "models")) yyjson_mut_obj_add_val(d, o, "models", yyjson_val_mut_copy(d, yyjson_obj_get(a, "models")));
        yyjson_mut_arr_append(arr, o);
        yb_env_free_list(found);
        free(missing);
    }
    yyjson_doc_free(in);
    yyjson_mut_doc_set_root(d, arr);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    *n = json ? strlen(json) : 0;
    return json;
}

char **yc_agent_argv(const yc_agent *a, char **err) { return yc_agent_argv_at(a, a->home, err); }

char **yc_agent_command(const yc_agent *a, const char *const *words, char **err) {
    char **base = yc_agent_argv_at(a, NULL, err);
    if (!base) return NULL;
    int n = yc_isolate_serve_at(a->iso, base), m = 0;
    if (!a->iso && n > 1 && !strcmp(base[n - 1], "acp")) n--;   /* (omp: no row of its own, its server's word the same) */
    while (words && words[m]) m++;
    char **argv = calloc((size_t)(n + m + 1), sizeof *argv);
    if (!argv) abort();
    for (int i = 0; i < n; i++) argv[i] = yb_strdup(base[i]);
    for (int i = 0; i < m; i++) argv[n + i] = yb_strdup(words[i]);
    yc_argv_free(base);
    return argv;
}

char **yc_agent_argv_at(const yc_agent *a, const char *home, char **err) {
    char **head = yb_env_command(a->cmd);   /* the program, or node and the script of an npm .cmd shim (Windows, L4) */
    if (!head) {
        if (err) *err = yb_printf("%s is not installed (could not find `%s` on PATH).", a->name, a->cmd);
        return NULL;
    }
    char **argv = calloc(12, sizeof(char *));   /* (the program 2, its arguments 8, its account's folder, NULL) */
    if (!argv) abort();
    int n = 0;
    for (; head[n]; n++) argv[n] = head[n];
    free(head);   /* (its strings now argv's) */
    for (int k = 0; k < 8 && a->args[k]; k++) argv[n++] = yb_strdup(a->args[k]);
    argv[n] = yc_isolate_arg(a->iso, home);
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

/* K6: written at the next flush (state.c's, once a second, and at shutdown), not at each change; put together from the
 * kept JSON (each checked when it came in), not parsed again */
static bool opts_dirty;

static void opts_save(void) { opts_dirty = true; }

void yc_agent_opts_flush(void) {
    if (!opts_dirty) return;
    opts_dirty = false;
    yb_buf b = { 0 };
    yb_buf_puts(&b, "{");
    for (int i = 0; i < nopts; i++) {
        yyjson_mut_doc *kd = yyjson_mut_doc_new(NULL);   /* the agent's id as a JSON string (escaped) */
        yyjson_mut_doc_set_root(kd, yyjson_mut_str(kd, OPTS[i].agent));
        char *key = yyjson_mut_write(kd, 0, NULL);
        yyjson_mut_doc_free(kd);
        if (!key) continue;
        if (i) yb_buf_puts(&b, ",");
        yb_buf_puts(&b, key);
        yb_buf_puts(&b, ":");
        yb_buf_puts(&b, OPTS[i].json);
        free(key);
    }
    yb_buf_puts(&b, "}");
    if (b.p) yc_store_put_ui("agent_options", b.p);
    free(b.p);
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
        OPTS[i].agent = yb_strdup(agent);
        OPTS[i].json = NULL;
        nopts++;
    }
    yb_replace(&OPTS[i].json, json);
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

/* BT3: full access that is an argument its process started with (yc_agent_full_arg) is that session's, not what its next one
 * starts with: a report of it kept with the mode the last one had, else the agent's own first asking one. NULL: as it is */
static char *without_full(yyjson_doc *d, const char *last) {
    size_t i, n, j, m;
    yyjson_val *o, *v;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, o) {
        if (!ya_jstr(o, "id") || strcmp(ya_jstr(o, "id"), "mode") || !ya_jstr(o, "currentValue") || strcmp(ya_jstr(o, "currentValue"), YC_FULL_ARG_MODE)) continue;
        char *before = yc_config_current(last, "mode");
        const char *to = before && strcmp(before, YC_FULL_ARG_MODE) ? before : NULL;
        yyjson_arr_foreach(yyjson_obj_get(o, "options"), j, m, v) if (!to && yc_mode_rank(ya_jstr(v, "value")) == 1) to = ya_jstr(v, "value");
        if (!to) to = ya_jstr(yyjson_arr_get_first(yyjson_obj_get(o, "options")), "value");
        yyjson_mut_doc *md = yyjson_doc_mut_copy(d, NULL);
        yyjson_mut_val *mo = yyjson_mut_arr_get(yyjson_mut_doc_get_root(md), i);
        yyjson_mut_obj_remove_key(mo, "currentValue");
        if (to) yyjson_mut_obj_add_strcpy(md, mo, "currentValue", to);
        char *s = yyjson_mut_write(md, 0, NULL);
        yyjson_mut_doc_free(md);
        free(before);
        return s;
    }
    return NULL;
}

void yc_agent_opts_put(const char *agent, const char *config_json) {
    if (!agent || !config_json || strlen(config_json) > AGENT_OPTS_MAX) return;
    for (int i = 0; i < nopts; i++)
        if (!strcmp(OPTS[i].agent, agent) && !strcmp(OPTS[i].json, config_json)) return;   /* the same again */
    yyjson_doc *ok = yyjson_read(config_json, strlen(config_json), 0);   /* K6: checked once here (the save puts them together as they are) */
    if (!ok) return;
    char *plain = without_full(ok, yc_agent_opts_of(agent));
    yyjson_doc_free(ok);
    if (plain) {
        const char *had = yc_agent_opts_of(agent);
        if (had && !strcmp(had, plain)) { free(plain); return; }
    }
    opts_set(agent, plain ? plain : config_json);
    free(plain);
    opts_save();
    yc_res_invalidate((yc_rkey){ RK_AGENTOPTS, 0, 0, (char *)agent });
}

const char *yc_agent_opts_of(const char *agent) {
    for (int i = 0; agent && i < nopts; i++) if (!strcmp(OPTS[i].agent, agent)) return OPTS[i].json;
    return NULL;
}

char *yc_res_agentopts_now(yc_rkey key, size_t *n, char **err) {
    (void)err;
    if (key.path && !strcmp(key.path, "pick:")) {   /* the person's last agent for a new thread (catalog.c) */
        char *a = yc_prefs_agent();
        if (a) *n = strlen(a);
        return a;
    }
    if (key.path && !strchr(key.path, ':')) {   /* "agent" or "agent \t model", id a thread or 0: the options worked out */
        const char *tab = strchr(key.path, '\t');
        char *agent = tab ? yb_strndup(key.path, (size_t)(tab - key.path)) : yb_strdup(key.path);
        const yc_thread *t = key.id > 0 ? yc_thread_get(key.id) : NULL;
        char *json = yc_catalog_options(agent, tab ? tab + 1 : NULL, t, key.n);
        free(agent);
        if (json) { *n = strlen(json); return json; }
    }
    for (int i = 0; key.path && i < nopts; i++)
        if (!strcmp(OPTS[i].agent, key.path)) { *n = strlen(OPTS[i].json); return yb_strdup(OPTS[i].json); }
    char *own = key.path ? yc_agent_models_option(yc_agent_find(key.path), NULL) : NULL;   /* a profile's models, before any report */
    if (own) *n = strlen(own);
    return own;   /* NULL: not reported yet, invalidated when it is */
}

/* ---- a profile's models (research/ycode-多账号与多供应商设计.html 2) ---- */

/* A provider profile's thinking levels for a model, as a configOption from models.dev (malloc'd JSON); NULL when the
 * profile is not one ycode can place there, or models.dev has no levels for the model. The agent's own report is
 * what ycode shows when it has one: this is for a model the agent does not know (docs/agents-accounts.md). */
static char *meta_thought(const yc_agent *a, const char *model) {
    const ya_meta_provider *p = NULL;
    ya_meta *m = yc_meta_agent(a, &p);
    if (!m) return NULL;
    char *json = model && *model ? yc_meta_thought_option(m, p, model, NULL) : NULL;
    yc_meta_unref(m);
    return json;
}

/* a JSON option into an array of a document being built */
static void append_option(yyjson_mut_doc *d, yyjson_mut_val *arr, char *json) {
    yyjson_doc *jd = json ? yyjson_read(json, strlen(json), 0) : NULL;
    if (jd) {
        yyjson_mut_arr_append(arr, yyjson_val_mut_copy(d, yyjson_doc_get_root(jd)));
        yyjson_doc_free(jd);
    }
    free(json);
}

/* its models as a configOption, current (or the first) in effect: for a draft of it before any session reported */
char *yc_agent_models_option(const yc_agent *a, const char *current) {
    yyjson_doc *md = a && a->models ? yyjson_read(a->models, strlen(a->models), 0) : NULL;
    yyjson_val *ml = yyjson_doc_get_root(md);
    if (!yyjson_arr_size(ml)) { yyjson_doc_free(md); return NULL; }
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d), *m = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, m, "id", "model");
    yyjson_mut_obj_add_str(d, m, "name", "Model");
    yyjson_mut_obj_add_str(d, m, "category", "model");
    yyjson_mut_obj_add_str(d, m, "type", "select");
    yyjson_mut_val *opts = yyjson_mut_arr(d);
    bool has = false;
    size_t i, n;
    yyjson_val *x;
    yyjson_arr_foreach(ml, i, n, x) {
        const char *v = ya_jstr(x, "value");
        yyjson_mut_arr_append(opts, yyjson_val_mut_copy(d, x));
        has |= current && v && !strcmp(v, current);
    }
    if (current && *current && !has) {   /* the session's own, outside the list */
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strcpy(d, o, "value", current);
        yyjson_mut_obj_add_strcpy(d, o, "name", current);
        yyjson_mut_arr_append(opts, o);
    }
    const char *in_effect = current && *current ? current : ya_jstr(yyjson_arr_get_first(ml), "value");
    yyjson_mut_obj_add_strcpy(d, m, "currentValue", in_effect ? in_effect : "");
    yyjson_mut_obj_add_val(d, m, "options", opts);
    yyjson_mut_arr_append(arr, m);
    append_option(d, arr, meta_thought(a, in_effect));   /* a provider's: its levels, before any session reported */
    yyjson_mut_doc_set_root(d, arr);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yyjson_doc_free(md);
    return json;
}

/* A session's report with a profile's models in place of the model option the agent gave (a third party's endpoint:
 * Claude Code lists Anthropic's whatever it talks to), the model in effect kept. NULL: no models of its own, as is */
char *yc_agent_config_models(const yc_agent *a, const char *config_json) {
    if (!a || !a->models || !config_json) return NULL;
    yyjson_doc *d = yyjson_read(config_json, strlen(config_json), 0);
    yyjson_val *root = yyjson_doc_get_root(d);
    if (!yyjson_is_arr(root)) { yyjson_doc_free(d); return NULL; }
    const char *current = NULL;
    size_t i, n;
    yyjson_val *o;
    yyjson_arr_foreach(root, i, n, o)
        if (ya_jstr(o, "category") && !strcmp(ya_jstr(o, "category"), "model")) current = ya_jstr(o, "currentValue");
    if (current && !strcmp(current, "default")) current = NULL;   /* the agent's own default: the first of ours */
    /* The model in effect, and whether the agent's own list has it. A third party's model is not in Codex's or
     * Claude Code's list (codex 0.172 lists OpenAI's eleven whatever the provider), so the thinking levels and the
     * speeds it reported belong to another model: they are left out, and models.dev's levels take their place. */
    yyjson_doc *pd = yyjson_read(a->models, strlen(a->models), 0);
    const char *in_effect = current && *current ? current : ya_jstr(yyjson_arr_get_first(yyjson_doc_get_root(pd)), "value");
    bool agent_knows = false;
    size_t j, k;
    yyjson_val *x, *y;
    yyjson_arr_foreach(root, i, n, o) {
        if (!ya_jstr(o, "category") || strcmp(ya_jstr(o, "category"), "model")) continue;
        yyjson_val *list = yyjson_obj_get(o, "options");
        if (!yyjson_is_arr(list)) continue;
        yyjson_arr_foreach(list, j, k, x) {   /* flat, or grouped as [{name, options: [...]}] */
            yyjson_val *group = yyjson_obj_get(x, "options");
            if (yyjson_is_arr(group)) {
                size_t q, qn;
                yyjson_arr_foreach(group, q, qn, y) agent_knows |= ya_jstr(y, "value") && in_effect && !strcmp(ya_jstr(y, "value"), in_effect);
            } else agent_knows |= ya_jstr(x, "value") && in_effect && !strcmp(ya_jstr(x, "value"), in_effect);
        }
    }
    char *mo = yc_agent_models_option(a, current);
    yyjson_doc *md = mo ? yyjson_read(mo, strlen(mo), 0) : NULL;
    yyjson_mut_doc *out = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(out);
    bool put = false;
    yyjson_arr_foreach(root, i, n, o) {
        const char *cat = ya_jstr(o, "category");
        bool model = cat && !strcmp(cat, "model");
        if (model && !put) { yyjson_mut_arr_append(arr, yyjson_val_mut_copy(out, yyjson_arr_get_first(yyjson_doc_get_root(md)))); put = true; }
        else if (!model) {
            if (!agent_knows && cat && (!strcmp(cat, "thought_level") || !strcmp(cat, "_speed"))) continue;
            yyjson_mut_arr_append(arr, yyjson_val_mut_copy(out, o));
        }
    }
    if (!put && md) yyjson_mut_arr_append(arr, yyjson_val_mut_copy(out, yyjson_arr_get_first(yyjson_doc_get_root(md))));
    if (!agent_knows) append_option(out, arr, meta_thought(a, in_effect));
    yyjson_doc_free(pd);
    yyjson_mut_doc_set_root(out, arr);
    char *json = yyjson_mut_write(out, 0, NULL);
    yyjson_mut_doc_free(out);
    yyjson_doc_free(md);
    yyjson_doc_free(d);
    free(mo);
    return json;
}

const yc_agent *yc_agent_nth(int i) { return i >= 0 && i < g_count ? &g_agents[i] : NULL; }   /* (batch 8: the roster) */
