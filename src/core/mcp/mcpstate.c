/* ycode's MCP library in the core (batch 8 step 5, docs/design/roles/mcp.md J40, J41, J44, J46): <data dir>/mcp.json
 * read at start (a hand-broken one keeps the last good library, said), written on the IO lane (0600, a temporary
 * file renamed). CMD_MCP: SET (blob a server's JSON; a value "•••" keeps the stored one: the window never has the
 * secrets), DELETE, ENABLE, IMPORT (one of Claude's own, from its file, on the IO lane). RK_MCP: the library with its
 * values masked (made on the loop: small), Claude's own servers of each profile and the repository's .mcp.json (read on
 * the IO lane, a file at most MCP_CLAUDE_READ). Given to sessions: Claude a --mcp-config file of its own (0600), ACP
 * session/new's mcpServers; a role's whitelist (J44), at most YC_MCP_INJECT_MAX, ${VAR} from the login shell. */
#include "core/core_internal.h"
#include "core/mcp/mcplib.h"
#include "core/res.h"
#include "core/sched.h"
#include "base/util.h"
#include "os/env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <uv.h>
#include <yyjson.h>

#define MCP_CLAUDE_READ (16u << 20)   /* .claude.json read for its servers: past it said so, not read */
#define MASK "\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2"   /* "•••": a value the window does not get */

static yc_mcp_lib *L;
void yc_mcp_test(const yc_mcp_server *srv);   /* mcptest.c */

/* J42: the last status each server was seen with, from the sessions (Claude's system/init, Codex's
 * mcpServer/startupStatus/updated): at most SEEN_MAX, the oldest replaced; RK_MCP again at most every SEEN_WAIT ms */
#define SEEN_MAX 64
#define SEEN_WAIT 300
typedef struct { char name[64], status[64], error[200]; int64_t thread, at; } seen_t;   /* thread 0: ycode's own test (mcptest.c) */
static seen_t seen[SEEN_MAX];
static int nseen;
static uv_timer_t seen_timer;
static bool seen_timer_on, seen_due;

static void seen_fire(uv_timer_t *h) { (void)h; seen_due = false; yc_res_invalidate_kind(RK_MCP); }

void yc_mcp_lib_stop(void) {   /* at shutdown */
    if (seen_timer_on && !uv_is_closing((uv_handle_t *)&seen_timer)) uv_close((uv_handle_t *)&seen_timer, NULL);
}

void yc_ev_mcp_status(yc_thread *t, const char *name, const char *status, const char *error) {
    if (t) yc_mcp_seen_set(name, status, error, t->id);
}

void yc_mcp_seen_set(const char *name, const char *status, const char *error, int64_t thread) {
    if (!name || !*name || !status || !strcmp(name, "ycode") || strlen(name) >= sizeof seen[0].name) return;
    int at = -1, oldest = 0;
    for (int i = 0; i < nseen; i++) {
        if (!strcmp(seen[i].name, name)) { at = i; break; }
        if (seen[i].at < seen[oldest].at) oldest = i;
    }
    if (at < 0) at = nseen < SEEN_MAX ? nseen++ : oldest;
    yc_snprintf(seen[at].name, sizeof seen[at].name, "%s", name);
    yc_snprintf(seen[at].status, sizeof seen[at].status, "%s", status);
    yc_snprintf(seen[at].error, sizeof seen[at].error, "%s", error ? error : "");
    for (char *c = seen[at].error; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
    seen[at].thread = thread;
    seen[at].at = (int64_t)time(NULL);
    if (!seen_timer_on) { uv_timer_init(&CORE.loop, &seen_timer); uv_unref((uv_handle_t *)&seen_timer); seen_timer_on = true; }
    if (!seen_due) { seen_due = true; uv_timer_start(&seen_timer, seen_fire, SEEN_WAIT, 0); }
}

static int cli_of(const char *s);   /* J43, below */

static yc_mcp_lib *lib(void) {
    if (!L && !(L = calloc(1, sizeof *L))) abort();
    return L;
}

void yc_mcp_lib_load(void) {
    char *path = yc_printf("%s/mcp.json", CORE.data_dir);
    size_t n = 0;
    char *json = yc_read_file(path, 4u << 20, &n);   /* (at start, before the loop runs) */
    free(path);
    if (!json) return;
    yc_mcp_lib *fresh = calloc(1, sizeof *fresh);
    if (!fresh) abort();
    char *problems = NULL;
    if (yc_mcp_lib_parse(json, n, fresh, &problems)) { yc_mcp_lib_clear(lib()); *L = *fresh; }
    else yc_toast(YC_T("core-mcp-unreadable"), 2);
    if (problems) { yc_toast(problems, 2); free(problems); }
    free(fresh);
    free(json);
}

/* ---- the file ---- */
typedef struct { char *path, *text; size_t n; bool ok; } save_job;

static void save_work(void *u) {
    save_job *j = u;
    char *tmp = yc_printf("%s.tmp", j->path);
    FILE *f = fopen(tmp, "wb");
    j->ok = f != NULL;
    if (f) {
#ifndef _WIN32
        chmod(tmp, 0600);
#endif
        j->ok = fwrite(j->text, 1, j->n, f) == j->n;
        j->ok = fclose(f) == 0 && j->ok;
    }
    if (!j->ok || !yc_rename(tmp, j->path)) { j->ok = false; remove(tmp); }
    free(tmp);
}

static void save_after(void *u, bool ran) {
    save_job *j = u;
    if (!ran || !j->ok) yc_toast(YC_T("core-mcp-save-failed"), 2);
    free(j->path); free(j->text);
    free(j);
}

static void save(void) {
    save_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    j->path = yc_printf("%s/mcp.json", CORE.data_dir);
    j->text = yc_mcp_lib_write(lib(), &j->n);
    if (!j->text) { free(j->path); free(j); return; }
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE, .flags = YC_TASK_KEEP, .serial = "mcp.json" }, save_work, save_after, j);
    yc_res_invalidate_kind(RK_MCP);
}

static yc_mcp_server *find(const char *name) {
    for (int i = 0; name && i < lib()->n; i++) if (!strcmp(L->s[i].name, name)) return &L->s[i];
    return NULL;
}

/* a "NAME=value" / "Name: value" list's value of key, NULL none */
static const char *value_of(char *const *items, int n, const char *key, const char *sep) {
    size_t kl = strlen(key), sl = strlen(sep);
    for (int i = 0; i < n; i++) if (!strncmp(items[i], key, kl) && !strncmp(items[i] + kl, sep, sl)) return items[i] + kl + sl;
    return NULL;
}

static void keep_masked(yc_mcp_server *s, const yc_mcp_server *was, bool env) {   /* "•••": the stored value */
    char **items = env ? s->env : s->headers;
    int n = env ? s->nenv : s->nheaders;
    const char *sep = env ? "=" : ": ";
    for (int i = 0; i < n; i++) {
        const char *at = strstr(items[i], sep);
        if (!at || strcmp(at + strlen(sep), MASK)) continue;
        char *key = yc_strndup(items[i], (size_t)(at - items[i]));
        const char *old = was ? value_of(env ? was->env : was->headers, env ? was->nenv : was->nheaders, key, sep) : NULL;
        char *v = yc_printf("%s%s%s", key, sep, old ? old : "");
        free(items[i]);
        items[i] = v;
        free(key);
    }
}

/* ---- importing one of Claude's own (its file read off the loop) ---- */
typedef struct { char *file, *project, *name; yc_mcp_server got; bool found; } import_job;

static void import_work(void *u) {
    import_job *j = u;
    size_t n = 0;
    char *json = yc_read_file(j->file, MCP_CLAUDE_READ, &n);
    if (!json) return;
    yc_mcp_server *all = calloc(64, sizeof *all);
    if (!all) abort();
    int k = yc_mcp_import_claude(json, n, j->project, all, 64);
    for (int i = 0; i < k; i++) {
        if (!j->found && !strcmp(all[i].name, j->name)) { j->got = all[i]; j->found = true; memset(&all[i], 0, sizeof all[i]); }
        else yc_mcp_server_free(&all[i]);
    }
    free(all);
    free(json);
}

static void import_after(void *u, bool ran) {
    import_job *j = u;
    if (ran && j->found) {
        if (find(j->got.name)) { yc_toast(YC_T("core-mcp-name-taken"), 2); yc_mcp_server_free(&j->got); }
        else if (lib()->n == YC_MCP_LIB_MAX) { yc_toast(YC_T("core-mcp-too-many"), 2); yc_mcp_server_free(&j->got); }
        else { j->got.enabled = true; j->got.from_claude = true; L->s[L->n++] = j->got; save(); }
    } else yc_toast(YC_T("core-mcp-import-failed"), 2);
    free(j->file); free(j->project); free(j->name);
    free(j);
}

/* CMD_MCP: i1 YC_MCP_SET (blob a server), _DELETE / _ENABLE (s1 its name, i2 on), _IMPORT (s1 Claude's server's name,
 * s2 its file, s3 the project it is under, NULL the top) */
void yc_mcp_command(int op, const char *s1, const char *s2, const char *s3, int i2, const char *blob, size_t nblob) {
    if (op == YC_MCP_SET && blob) {
        yc_mcp_server s;
        const char *why = NULL;
        if (!yc_mcp_server_parse(blob, nblob, &s, &why)) { yc_toast(why ? why : YC_T("core-mcp-bad-value"), 2); return; }
        yc_mcp_server *was = find(s.name);
        keep_masked(&s, was, true);
        keep_masked(&s, was, false);
        if (was) { s.from_claude = was->from_claude; yc_mcp_server_free(was); *was = s; }
        else if (lib()->n == YC_MCP_LIB_MAX) { yc_toast(YC_T("core-mcp-too-many"), 2); yc_mcp_server_free(&s); return; }
        else L->s[L->n++] = s;
        save();
    } else if (op == YC_MCP_DELETE && s1) {
        for (int i = 0; i < lib()->n; i++)
            if (!strcmp(L->s[i].name, s1)) {
                yc_mcp_server_free(&L->s[i]);
                memmove(&L->s[i], &L->s[i + 1], sizeof L->s[0] * (size_t)(L->n - i - 1));
                L->n--;
                memset(&L->s[L->n], 0, sizeof L->s[0]);
                save();
                break;
            }
    } else if (op == YC_MCP_ENABLE && s1) {
        yc_mcp_server *s = find(s1);
        if (s) { s->enabled = i2 != 0; save(); }
    } else if (op == YC_MCP_OWN && s1 && s2) {   /* J43 */
        int c = cli_of(s1);
        if (c < 0 || !yc_mcp_own_name_ok(s2)) return;
        bool off = yc_mcp_own_off(c, s2);
        if (i2 && off) {   /* on again */
            for (int k = 0; k < L->noff[c]; k++)
                if (!strcmp(L->own_off[c][k], s2)) { memmove(L->own_off[c][k], L->own_off[c][k + 1], sizeof L->own_off[c][0] * (size_t)(L->noff[c] - k - 1)); L->noff[c]--; break; }
        } else if (!i2 && !off) {
            if (L->noff[c] == YC_MCP_OWN_OFF_MAX) { yc_toast(YC_T("core-mcp-too-many"), 2); return; }
            yc_snprintf(L->own_off[c][L->noff[c]++], YC_MCP_NAME_MAX + 1, "%s", s2);
        } else return;
        save();
        if (c == YC_MCP_CLI_CLAUDE) yc_mcp_own_refresh();
    } else if (op == YC_MCP_LOGIN && s1 && s2) {   /* J45 */
        yc_mcp_oauth_start(s1, s2);
    } else if (op == YC_MCP_LOGIN_CANCEL) {
        yc_mcp_oauth_cancel();
    } else if (op == YC_MCP_TEST && s1) {
        yc_mcp_test(find(s1));
    } else if (op == YC_MCP_IMPORT && s1 && s2) {
        import_job *j = calloc(1, sizeof *j);
        if (!j) abort();
        j->name = yc_strdup(s1);
        j->file = yc_strdup(s2);
        j->project = s3 && *s3 ? yc_strdup(s3) : NULL;
        yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_VISIBLE }, import_work, import_after, j);
    }
}

/* ---- J43: a CLI's own servers off in ycode's sessions (CMD_MCP YC_MCP_OWN: s1 "claude" or "codex", s2 its name,
 * i2 1 on). Kept in mcp.json; the CLI's files are not written. Claude: its own servers as its .claude.json has them
 * (user scope and the project's), read on the IO lane into OWNC (per file and project, at start, after a change and
 * before Claude sessions); a session with any of them off gets --strict-mcp-config and the rest written into its
 * library file (the repository's .mcp.json, claude.ai's connectors and plugins' servers are not: said on the page).
 * Not read yet: that session starts as before. Codex: enabled = false in the thread's config (drv_codex.c) ---- */
static int cli_of(const char *s) { return s && !strcmp(s, "claude") ? YC_MCP_CLI_CLAUDE : s && !strcmp(s, "codex") ? YC_MCP_CLI_CODEX : -1; }

bool yc_mcp_own_off(int cli, const char *name) {
    if (cli < 0 || cli >= YC_MCP_CLIS || !name) return false;
    for (int k = 0; k < lib()->noff[cli]; k++) if (!strcmp(L->own_off[cli][k], name)) return true;
    return false;
}

bool yc_mcp_own_off_any(int cli) { return cli >= 0 && cli < YC_MCP_CLIS && lib()->noff[cli] > 0; }

#define OWNC_MAX 33   /* (file, project) pairs read: each Claude file's user scope and the first 32 projects' */
typedef struct { char *file, *project; yc_mcp_server *s; int n; } own_entry;
static own_entry OWNC[OWNC_MAX];
static int nownc;
static bool own_busy, own_again;
typedef struct { own_entry e[OWNC_MAX]; int n; } own_job;

static void own_clear(own_entry *e, int n) {
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < e[i].n; k++) yc_mcp_server_free(&e[i].s[k]);
        free(e[i].s); free(e[i].file); free(e[i].project);
        memset(&e[i], 0, sizeof e[i]);
    }
}

static void own_work(void *u) {
    own_job *j = u;
    char *text = NULL, *text_of = NULL;
    size_t tn = 0;
    for (int i = 0; i < j->n; i++) {
        own_entry *e = &j->e[i];
        if (!text_of || strcmp(text_of, e->file)) { free(text); text = yc_read_file(e->file, MCP_CLAUDE_READ, &tn); text_of = e->file; }
        e->s = calloc(64, sizeof *e->s);
        if (!e->s) abort();
        e->n = text ? yc_mcp_import_claude(text, tn, e->project, e->s, 64) : 0;
    }
    free(text);
}

static void own_after(void *u, bool ran) {
    own_job *j = u;
    own_busy = false;
    if (ran) { own_clear(OWNC, nownc); memcpy(OWNC, j->e, sizeof j->e[0] * (size_t)j->n); nownc = j->n; }
    else own_clear(j->e, j->n);
    free(j);
    if (own_again) { own_again = false; yc_mcp_own_refresh(); }
}

void yc_mcp_own_refresh(void) {
    if (own_busy) { own_again = true; return; }
    own_job *j = calloc(1, sizeof *j);
    if (!j) abort();
    const char *home = yc_home_dir();
    for (int i = 0; ; i++) {   /* each Claude profile's .claude.json, once */
        const yc_agent *a = yc_agent_nth(i);
        if (!a) break;
        if (a->disabled || a->driver != &YC_DRIVER_CLAUDE) continue;
        char *file = a->home ? yc_printf("%s/.claude.json", a->home) : home ? yc_printf("%s/.claude.json", home) : NULL;
        bool dup = false;
        for (int k = 0; file && k < j->n && !dup; k++) dup = !strcmp(j->e[k].file, file);
        if (!file || dup) { free(file); continue; }
        if (j->n < OWNC_MAX) j->e[j->n++].file = yc_strdup(file);   /* its user scope (a folder not a project) */
        int np = 0;
        for (yc_project *p = CORE.projects; p && j->n < OWNC_MAX && np < 32; p = p->next, np++) {
            j->e[j->n].file = yc_strdup(file);
            j->e[j->n++].project = yc_strdup(p->path);
        }
        free(file);
    }
    if (!j->n) { free(j); return; }
    own_busy = true;
    yc_sched(&(yc_task_opts){ .lane = YC_LANE_IO, .prio = YC_PRIO_BACKGROUND }, own_work, own_after, j);
}

static const own_entry *own_for(const char *file, const char *cwd) {   /* the project's entry, else the user scope's */
    const own_entry *user = NULL;
    for (int i = 0; i < nownc; i++) {
        if (strcmp(OWNC[i].file, file)) continue;
        if (!OWNC[i].project) user = &OWNC[i];
        else if (cwd && !strcmp(OWNC[i].project, cwd)) return &OWNC[i];
    }
    return user;
}

/* ---- RK_MCP ---- */
static void put_masked(yyjson_mut_doc *d, yyjson_mut_val *o, const char *key, char *const *items, int n, const char *sep) {
    yyjson_mut_val *arr = yyjson_mut_arr(d);   /* names only: the values are masked */
    for (int i = 0; i < n; i++) {
        const char *at = strstr(items[i], sep);
        if (at) yyjson_mut_arr_append(arr, yyjson_mut_strncpy(d, items[i], (size_t)(at - items[i])));
    }
    yyjson_mut_obj_add_val(d, o, key, arr);
}

static void put_server(yyjson_mut_doc *d, yyjson_mut_val *arr, const yc_mcp_server *s, const char *where) {
    yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
    yyjson_mut_obj_add_strcpy(d, o, "name", s->name);
    yyjson_mut_obj_add_str(d, o, "transport", s->transport == YC_MCP_HTTP ? "http" : "stdio");
    if (s->command) yyjson_mut_obj_add_strcpy(d, o, "command", s->command);
    if (s->url) yyjson_mut_obj_add_strcpy(d, o, "url", s->url);
    yyjson_mut_val *a = yyjson_mut_arr(d);
    for (int k = 0; k < s->nargs; k++) yyjson_mut_arr_add_strcpy(d, a, s->args[k]);
    yyjson_mut_obj_add_val(d, o, "args", a);
    put_masked(d, o, "env", s->env, s->nenv, "=");
    put_masked(d, o, "headers", s->headers, s->nheaders, ": ");
    yyjson_mut_obj_add_bool(d, o, "enabled", s->enabled);
    if (s->from_claude) yyjson_mut_obj_add_bool(d, o, "from_claude", true);
    if (where) yyjson_mut_obj_add_strcpy(d, o, "where", where);
}

/* extra (the loop's): the library's JSON line, then "claude \t file \t profile" lines, then "repo \t file" */
char *yc_mcp_extra(const char *root) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, arr);
    for (int i = 0; i < lib()->n; i++) put_server(d, arr, &L->s[i], NULL);
    char *libj = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    yc_buf b = { 0 };
    yc_buf_puts(&b, libj ? libj : "[]");
    yc_buf_puts(&b, "\n");
    free(libj);
    const char *home = yc_home_dir();
    for (int i = 0; ; i++) {   /* each Claude profile's .claude.json (default: ~/.claude.json) */
        const yc_agent *a = yc_agent_nth(i);
        if (!a) break;
        if (a->disabled || a->driver != &YC_DRIVER_CLAUDE) continue;
        char *file = a->home ? yc_printf("%s/.claude.json", a->home) : home ? yc_printf("%s/.claude.json", home) : NULL;
        if (!file) continue;
        char *seen = yc_printf("claude\t%s\t", file);   /* (profiles sharing a home: the file once) */
        bool dup = false;
        for (size_t at = 0, sl = strlen(seen); !dup && at + sl <= b.len; at++) dup = !memcmp(b.p + at, seen, sl);
        free(seen);
        if (dup) { free(file); continue; }
        char *line = yc_printf("claude\t%s\t%s\n", file, a->id);
        yc_buf_puts(&b, line);
        free(line);
        free(file);
    }
    for (int i = 0; ; i++) {   /* J43: each Codex profile's config.toml (default: ~/.codex) */
        const yc_agent *a = yc_agent_nth(i);
        if (!a) break;
        if (a->disabled || a->driver != &YC_DRIVER_CODEX) continue;
        char *file = a->home ? yc_printf("%s/config.toml", a->home) : home ? yc_printf("%s/.codex/config.toml", home) : NULL;
        if (!file) continue;
        char *seen = yc_printf("codex\t%s\t", file);
        bool dup = false;
        for (size_t at = 0, sl = strlen(seen); !dup && at + sl <= b.len; at++) dup = !memcmp(b.p + at, seen, sl);
        free(seen);
        if (!dup) { char *line = yc_printf("codex\t%s\t%s\n", file, a->id); yc_buf_puts(&b, line); free(line); }
        free(file);
    }
    static const char *const clis[YC_MCP_CLIS] = { "claude", "codex" };
    for (int c = 0; c < YC_MCP_CLIS; c++) {   /* J43: the names off (the loop's), for the worker */
        if (!L->noff[c]) continue;
        yc_buf_puts(&b, "#off\t");
        yc_buf_puts(&b, clis[c]);
        yc_buf_puts(&b, "\t");
        for (int k = 0; k < L->noff[c]; k++) { if (k) yc_buf_puts(&b, "\x1f"); yc_buf_puts(&b, L->own_off[c][k]); }
        yc_buf_puts(&b, "\n");
    }
    char *login = yc_mcp_oauth_line();   /* J45 */
    if (login) { yc_buf_puts(&b, login); free(login); }
    if (root && *root) { char *line = yc_printf("repo\t%s/.mcp.json\t-\nproject\t%s\t-\n", root, root); yc_buf_puts(&b, line); free(line); }
    for (int i = 0; i < nseen; i++) {   /* J42 */
        char *line = yc_printf("seen\t%s\t%s\t%lld\t%lld\t%s\n", seen[i].name, seen[i].status, (long long)seen[i].thread, (long long)seen[i].at, seen[i].error);
        yc_buf_puts(&b, line);
        free(line);
    }
    char *s = yc_buf_take(&b);
    yc_buf_free(&b);
    return s;
}

/* J40: the library has it already: the same name, the same command and arguments, or the same address */
static bool in_library(yyjson_mut_val *lib, const yc_mcp_server *s) {
    yyjson_mut_val *o;
    size_t i, max;
    yyjson_mut_arr_foreach(lib, i, max, o) {
        const char *name = yyjson_mut_get_str(yyjson_mut_obj_get(o, "name")), *c = yyjson_mut_get_str(yyjson_mut_obj_get(o, "command")),
                   *u = yyjson_mut_get_str(yyjson_mut_obj_get(o, "url"));
        if (name && !strcmp(name, s->name)) return true;
        if (u && s->url && !strcmp(u, s->url)) return true;
        if (c && s->command && !strcmp(c, s->command)) {
            yyjson_mut_val *a = yyjson_mut_obj_get(o, "args");
            bool same = (int)yyjson_mut_arr_size(a) == s->nargs;
            for (int x = 0; same && x < s->nargs; x++) { const char *v = yyjson_mut_get_str(yyjson_mut_arr_get(a, (size_t)x)); same = v && !strcmp(v, s->args[x]); }
            if (same) return true;
        }
    }
    return false;
}

char *yc_res_mcp(const char *root, yc_rkey key, const char *extra, size_t *n, char **err) {
    (void)root; (void)key; (void)err;
    const char *nl = extra ? strchr(extra, '\n') : NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *claude = yyjson_mut_arr(d), *repo = yyjson_mut_arr(d), *codex = yyjson_mut_arr(d);
    char offs[YC_MCP_CLIS][6000];   /* J43: "\x1fa\x1fb\x1f" */
    offs[0][0] = offs[1][0] = 0;
    for (const char *p = nl ? nl + 1 : NULL; p && *p;) {
        size_t len = strcspn(p, "\n");
        if (!strncmp(p, "#off\t", 5)) {
            const char *c = p + 5, *t = memchr(c, '\t', len - 5);
            int ci = t && (size_t)(t - c) == 6 && !strncmp(c, "claude", 6) ? 0 : t && (size_t)(t - c) == 5 && !strncmp(c, "codex", 5) ? 1 : -1;
            if (ci >= 0) yc_snprintf(offs[ci], sizeof offs[ci], "\x1f%.*s\x1f", (int)(len - (size_t)(t + 1 - p)), t + 1);
        }
        p += len;
        if (*p) p++;
    }
    yyjson_mut_doc_set_root(d, o);
    yyjson_doc *ld = nl ? yyjson_read(extra, (size_t)(nl - extra), 0) : NULL;
    yyjson_mut_obj_add_val(d, o, "library", ld ? yyjson_val_mut_copy(d, yyjson_doc_get_root(ld)) : yyjson_mut_arr(d));
    yyjson_doc_free(ld);
    const char *project = NULL;
    char projbuf[1024] = "";
    for (const char *p = nl ? nl + 1 : NULL; p && *p;) {   /* the project's folder first (Claude's own per project) */
        size_t len = strcspn(p, "\n");
        if (!strncmp(p, "project\t", 8)) { yc_snprintf(projbuf, sizeof projbuf, "%.*s", (int)(len - 8 > 0 ? len - 8 : 0), p + 8); char *t = strchr(projbuf, '\t'); if (t) *t = 0; project = projbuf; }
        p += len;
        if (*p) p++;
    }
    yc_mcp_server *all = calloc(64, sizeof *all);
    if (!all) abort();
    for (const char *p = nl ? nl + 1 : NULL; p && *p;) {
        size_t len = strcspn(p, "\n");
        char line[1400];
        yc_snprintf(line, sizeof line, "%.*s", (int)len, p);
        p += len;
        if (*p) p++;
        char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t1 || !t2) continue;
        *t1 = *t2 = 0;
        bool is_claude = !strcmp(line, "claude"), is_repo = !strcmp(line, "repo");
        if (!strcmp(line, "codex")) {   /* J43: its config.toml's servers, by name */
            size_t tn = 0;
            char *toml = yc_read_file(t1 + 1, MCP_CLAUDE_READ, &tn);
            char (*nm)[YC_MCP_NAME_MAX + 1] = toml ? calloc(64, sizeof *nm) : NULL;
            unsigned char http[64] = { 0 };
            int cn = nm ? yc_mcp_codex_names(toml, tn, nm, http, 64) : 0;
            for (int i = 0; i < cn; i++) {
                yyjson_mut_val *x = yyjson_mut_arr_add_obj(d, codex);
                yyjson_mut_obj_add_strcpy(d, x, "name", nm[i]);
                if (http[i]) yyjson_mut_obj_add_bool(d, x, "http", true);   /* J45: one that may need a login */
                yyjson_mut_obj_add_strcpy(d, x, "agent", t2 + 1);
                yyjson_mut_obj_add_strcpy(d, x, "file", t1 + 1);
                char key[YC_MCP_NAME_MAX + 3];
                yc_snprintf(key, sizeof key, "\x1f%s\x1f", nm[i]);
                if (strstr(offs[1], key)) yyjson_mut_obj_add_bool(d, x, "off", true);
            }
            free(nm);
            free(toml);
            continue;
        }
        if (!is_claude && !is_repo) continue;
        size_t fn = 0;
        char *json = yc_read_file(t1 + 1, MCP_CLAUDE_READ, &fn);
        if (!json) continue;
        int k = is_claude ? yc_mcp_import_claude(json, fn, project, all, 64) : yc_mcp_import_claude(json, fn, NULL, all, 64);   /* (.mcp.json: the same "mcpServers") */
        for (int i = 0; i < k; i++) {
            put_server(d, is_claude ? claude : repo, &all[i], t2 + 1);
            yyjson_mut_val *last = yyjson_mut_arr_get_last(is_claude ? claude : repo);
            yyjson_mut_obj_add_strcpy(d, last, "file", t1 + 1);
            if (in_library(yyjson_mut_obj_get(o, "library"), &all[i])) yyjson_mut_obj_add_bool(d, last, "in_ycode", true);   /* J40 */
            if (is_claude) {   /* J43 */
                char key[YC_MCP_NAME_MAX + 3];
                yc_snprintf(key, sizeof key, "\x1f%s\x1f", all[i].name);
                if (strstr(offs[0], key)) yyjson_mut_obj_add_bool(d, last, "off", true);
            }
            yc_mcp_server_free(&all[i]);
        }
        free(json);
    }
    free(all);
    yyjson_mut_obj_add_val(d, o, "claude", claude);
    yyjson_mut_obj_add_val(d, o, "codex", codex);
    yyjson_mut_obj_add_val(d, o, "repo", repo);
    yyjson_mut_val *sv = yyjson_mut_obj(d);   /* J42: {name: {status, thread, at, error}}, the last seen */
    for (const char *p = nl ? nl + 1 : NULL; p && *p;) {
        size_t len = strcspn(p, "\n");
        if (!strncmp(p, "seen\t", 5) && len < 400) {
            char line[400];
            yc_snprintf(line, sizeof line, "%.*s", (int)(len - 5), p + 5);   /* (after "seen\t", to the line's end) */
            char *f[5] = { line, NULL, NULL, NULL, NULL };
            for (int k = 1; k < 5; k++) { f[k] = f[k - 1] ? strchr(f[k - 1], '\t') : NULL; if (f[k]) *f[k]++ = 0; }
            if (f[1] && f[3]) {
                yyjson_mut_val *x = yyjson_mut_obj(d);
                yyjson_mut_obj_add_strcpy(d, x, "status", f[1]);
                yyjson_mut_obj_add_int(d, x, "thread", strtoll(f[2] ? f[2] : "0", NULL, 10));
                yyjson_mut_obj_add_int(d, x, "at", strtoll(f[3], NULL, 10));
                if (f[4] && *f[4]) yyjson_mut_obj_add_strcpy(d, x, "error", f[4]);
                yyjson_mut_obj_add(sv, yyjson_mut_strcpy(d, f[0]), x);
            }
        }
        p += len;
        if (*p) p++;
    }
    yyjson_mut_obj_add_val(d, o, "seen", sv);
    for (const char *p = nl ? nl + 1 : NULL; p && *p;) {   /* J45: the login on its way or just ended */
        size_t len = strcspn(p, "\n");
        if (!strncmp(p, "#login\t", 7) && len < 2400) {
            char line[2400];
            yc_snprintf(line, sizeof line, "%.*s", (int)(len - 7), p + 7);
            char *f[4] = { line, NULL, NULL, NULL };
            for (int k = 1; k < 4; k++) { f[k] = f[k - 1] ? strchr(f[k - 1], '\t') : NULL; if (f[k]) *f[k]++ = 0; }
            if (f[1]) {
                yyjson_mut_val *lg = yyjson_mut_obj(d);
                yyjson_mut_obj_add_strcpy(d, lg, "name", f[0]);
                yyjson_mut_obj_add_int(d, lg, "state", atoi(f[1]));
                if (f[2] && *f[2]) yyjson_mut_obj_add_strcpy(d, lg, "url", f[2]);
                if (f[3] && *f[3]) yyjson_mut_obj_add_strcpy(d, lg, "error", f[3]);
                yyjson_mut_obj_add_val(d, o, "login", lg);
            }
        }
        p += len;
        if (*p) p++;
    }
    if (project) yyjson_mut_obj_add_strcpy(d, o, "project", project);
    char *s = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    return s ? s : yc_strdup("{}");
}

/* ---- J41: to a session ---- */
static char *expand(const char *v) { char *missing = NULL; char *s = yc_agent_expand(v, &missing); free(missing); return s ? s : yc_strdup(v); }

static int given(const yc_thread *t, const yc_mcp_server **out, bool claude) {   /* the library's servers this session gets */
    int k = 0;
    for (int i = 0; i < lib()->n && k < YC_MCP_INJECT_MAX; i++)
        if (L->s[i].enabled && !(claude && L->s[i].from_claude) && yc_role_mcp_allowed(t, L->s[i].name)) out[k++] = &L->s[i];
    return k;
}

static void put_map_expanded(yyjson_mut_doc *d, yyjson_mut_val *o, const char *key, char *const *items, int n, const char *sep) {
    yyjson_mut_val *m = yyjson_mut_obj(d);
    for (int i = 0; i < n; i++) {
        const char *at = strstr(items[i], sep);
        if (!at) continue;
        char *v = expand(at + strlen(sep));
        yyjson_mut_obj_add(m, yyjson_mut_strncpy(d, items[i], (size_t)(at - items[i])), yyjson_mut_strcpy(d, v));
        free(v);
    }
    yyjson_mut_obj_add_val(d, o, key, m);
}

/* Claude: a --mcp-config file of this session's library servers (0600, beside ycode's own), NULL none. *strict:
 * --strict-mcp-config wanted (a role with only its own servers, J44; one of Claude's own turned off, J43): Claude's
 * own that stay (not off, the role's list has them) written in too, as its .claude.json has them */
char *yc_mcp_lib_claude_config(const yc_thread *t, bool *strict) {
    const yc_mcp_server *g[YC_MCP_INJECT_MAX];
    int k = given(t, g, true);
    *strict = yc_role_mcp_only(t);
    const own_entry *own = NULL;
    if (yc_mcp_own_off_any(YC_MCP_CLI_CLAUDE) || *strict) {
        const yc_agent *a = t->agent ? yc_agent_find(t->agent) : NULL;
        const char *home = yc_home_dir();
        char *file = a && a->home ? yc_printf("%s/.claude.json", a->home) : home ? yc_printf("%s/.claude.json", home) : NULL;
        own = file ? own_for(file, yc_thread_cwd((yc_thread *)t)) : NULL;   /* (only read) */
        free(file);
        if (own) *strict = true;   /* (J43: not read yet: as before, nothing turned off this time) */
        yc_mcp_own_refresh();   /* (for the next one: the file may have changed) */
    }
    if ((!k && !(own && *strict)) || !CORE.data_dir) return NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *servers = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_val(d, root, "mcpServers", servers);
    for (int i = 0; own && *strict && i < own->n; i++) {   /* Claude's own that stay: as its file has them (it expands ${VAR} itself) */
        const yc_mcp_server *s = &own->s[i];
        if (yc_mcp_own_off(YC_MCP_CLI_CLAUDE, s->name) || (yc_role_mcp_only(t) && !yc_role_mcp_listed(t, s->name))) continue;
        bool dup = false;
        for (int x = 0; x < k && !dup; x++) dup = !strcmp(g[x]->name, s->name);
        if (dup) continue;
        yyjson_mut_val *o = yyjson_mut_obj(d);
        if (s->transport == YC_MCP_HTTP) {
            yyjson_mut_obj_add_str(d, o, "type", "http");
            yyjson_mut_obj_add_strcpy(d, o, "url", s->url ? s->url : "");
            yyjson_mut_val *h = yyjson_mut_obj(d);
            for (int x = 0; x < s->nheaders; x++) { const char *c = strstr(s->headers[x], ": "); if (c) yyjson_mut_obj_add(h, yyjson_mut_strncpy(d, s->headers[x], (size_t)(c - s->headers[x])), yyjson_mut_strcpy(d, c + 2)); }
            yyjson_mut_obj_add_val(d, o, "headers", h);
        } else {
            yyjson_mut_obj_add_str(d, o, "type", "stdio");
            yyjson_mut_obj_add_strcpy(d, o, "command", s->command ? s->command : "");
            yyjson_mut_val *a = yyjson_mut_arr(d);
            for (int x = 0; x < s->nargs; x++) yyjson_mut_arr_add_strcpy(d, a, s->args[x]);
            yyjson_mut_obj_add_val(d, o, "args", a);
            yyjson_mut_val *e = yyjson_mut_obj(d);
            for (int x = 0; x < s->nenv; x++) { const char *c = strchr(s->env[x], '='); if (c) yyjson_mut_obj_add(e, yyjson_mut_strncpy(d, s->env[x], (size_t)(c - s->env[x])), yyjson_mut_strcpy(d, c + 1)); }
            yyjson_mut_obj_add_val(d, o, "env", e);
        }
        yyjson_mut_obj_add(servers, yyjson_mut_strcpy(d, s->name), o);
    }
    for (int i = 0; i < k; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(d);
        if (g[i]->transport == YC_MCP_HTTP) {
            yyjson_mut_obj_add_str(d, o, "type", "http");
            char *u = expand(g[i]->url);
            yyjson_mut_obj_add_strcpy(d, o, "url", u);
            free(u);
            put_map_expanded(d, o, "headers", g[i]->headers, g[i]->nheaders, ": ");
        } else {
            yyjson_mut_obj_add_str(d, o, "type", "stdio");
            yyjson_mut_obj_add_strcpy(d, o, "command", g[i]->command);
            yyjson_mut_val *a = yyjson_mut_arr(d);
            for (int x = 0; x < g[i]->nargs; x++) { char *v = expand(g[i]->args[x]); yyjson_mut_arr_add_strcpy(d, a, v); free(v); }
            yyjson_mut_obj_add_val(d, o, "args", a);
            put_map_expanded(d, o, "env", g[i]->env, g[i]->nenv, "=");
        }
        yyjson_mut_obj_add(servers, yyjson_mut_strcpy(d, g[i]->name), o);
    }
    size_t n = 0;
    char *text = yyjson_mut_write(d, 0, &n);
    yyjson_mut_doc_free(d);
    char *dir = yc_printf("%s/mcp", CORE.data_dir);
    yc_mkdirs(dir);
    char *path = yc_printf("%s/lib-%lld.json", dir, (long long)t->id), *tmp = yc_printf("%s.tmp", path);
    free(dir);
    FILE *f = text ? fopen(tmp, "wb") : NULL;   /* (small, beside ycode's own config, written the same way) */
    bool ok = f != NULL;
    if (f) {
#ifndef _WIN32
        chmod(tmp, 0600);
#endif
        ok = fwrite(text, 1, n, f) == n;
        ok = fclose(f) == 0 && ok;
    }
    free(text);
    if (!ok || !yc_rename(tmp, path)) { remove(tmp); free(tmp); free(path); return NULL; }
    free(tmp);
    return path;
}

/* ACP: session/new's mcpServers, the library's added (http only where the agent takes it) */
void yc_mcp_lib_acp(const yc_thread *t, void *doc, void *servers, bool http) {
    yyjson_mut_doc *d = doc;
    yyjson_mut_val *arr = servers;
    const yc_mcp_server *g[YC_MCP_INJECT_MAX];
    int k = given(t, g, false);
    for (int i = 0; i < k; i++) {
        if (g[i]->transport == YC_MCP_HTTP && !http) continue;
        yyjson_mut_val *o = yyjson_mut_obj(d), *list = yyjson_mut_arr(d);
        yyjson_mut_obj_add_strcpy(d, o, "name", g[i]->name);
        char *const *items = g[i]->transport == YC_MCP_HTTP ? g[i]->headers : g[i]->env;
        int n = g[i]->transport == YC_MCP_HTTP ? g[i]->nheaders : g[i]->nenv;
        const char *sep = g[i]->transport == YC_MCP_HTTP ? ": " : "=";
        for (int x = 0; x < n; x++) {   /* ACP: [{name, value}] */
            const char *at = strstr(items[x], sep);
            if (!at) continue;
            yyjson_mut_val *kv = yyjson_mut_obj(d);
            yyjson_mut_obj_add(kv, yyjson_mut_str(d, "name"), yyjson_mut_strncpy(d, items[x], (size_t)(at - items[x])));
            char *v = expand(at + strlen(sep));
            yyjson_mut_obj_add_strcpy(d, kv, "value", v);
            free(v);
            yyjson_mut_arr_append(list, kv);
        }
        if (g[i]->transport == YC_MCP_HTTP) {
            yyjson_mut_obj_add_str(d, o, "type", "http");
            char *u = expand(g[i]->url);
            yyjson_mut_obj_add_strcpy(d, o, "url", u);
            free(u);
            yyjson_mut_obj_add_val(d, o, "headers", list);
        } else {
            yyjson_mut_obj_add_strcpy(d, o, "command", g[i]->command);
            yyjson_mut_val *a = yyjson_mut_arr(d);
            for (int x = 0; x < g[i]->nargs; x++) { char *v = expand(g[i]->args[x]); yyjson_mut_arr_add_strcpy(d, a, v); free(v); }
            yyjson_mut_obj_add_val(d, o, "args", a);
            yyjson_mut_obj_add_val(d, o, "env", list);
        }
        yyjson_mut_arr_append(arr, o);
    }
}

/* Codex: thread/start's (and thread/resume's) config.mcp_servers, the library's (checked with codex 0.172 on
 * 2026-12-01: started for that thread only, config.toml untouched); over stdin, so the values are written as they are */
bool yc_mcp_lib_codex(const yc_thread *t, void *doc, void *cfg_v) {
    yyjson_mut_doc *d = doc;
    const yc_mcp_server *g[YC_MCP_INJECT_MAX];
    int k = given(t, g, false);
    if (!k) return false;
    yyjson_mut_val *cfg = cfg_v, *servers = yyjson_mut_obj(d);
    for (int i = 0; i < k; i++) {
        yyjson_mut_val *o = yyjson_mut_obj(d);
        if (g[i]->transport == YC_MCP_HTTP) {
            char *u = expand(g[i]->url);
            yyjson_mut_obj_add_strcpy(d, o, "url", u);
            free(u);
            if (g[i]->nheaders) put_map_expanded(d, o, "http_headers", g[i]->headers, g[i]->nheaders, ": ");
        } else {
            yyjson_mut_obj_add_strcpy(d, o, "command", g[i]->command);
            yyjson_mut_val *a = yyjson_mut_arr(d);
            for (int x = 0; x < g[i]->nargs; x++) { char *v = expand(g[i]->args[x]); yyjson_mut_arr_add_strcpy(d, a, v); free(v); }
            yyjson_mut_obj_add_val(d, o, "args", a);
            if (g[i]->nenv) put_map_expanded(d, o, "env", g[i]->env, g[i]->nenv, "=");
        }
        yyjson_mut_obj_add(servers, yyjson_mut_strcpy(d, g[i]->name), o);
    }
    yyjson_mut_obj_add_val(d, cfg, "mcp_servers", servers);
    return true;
}
