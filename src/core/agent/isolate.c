/* Accounts of one CLI kept apart (isolate.h). */
#include "core/agent/isolate.h"
#include "base/util.h"
#include "os/fs.h"
#include <uv.h>
#include <stdlib.h>
#include <string.h>

#define GLOBAL_IMPORT "@~/.claude/CLAUDE.md\n"   /* Claude Code's own way to read another file: followed at each start */

/* the login shell's of a CLI's family go with an account of its own: no key or endpoint of another one */
static const char *const CLAUDE_DROP[] = { "ANTHROPIC_*", "CLAUDE_CONFIG_DIR", "CLAUDE_CODE_USE_*", "CLAUDE_SECURESTORAGE_CONFIG_DIR", NULL };
static const char *const CODEX_DROP[] = { "OPENAI_*", "CODEX_HOME", "CODEX_API_KEY", NULL };
static const char *const AGY_DROP[] = { "GEMINI_API_KEY", "GOOGLE_API_KEY", "GOOGLE_GENAI_*", "AGY_ACCOUNT", "AGY_ADC_AUTH", NULL };
static const char *const GROK_DROP[] = { "GROK_HOME", "XAI_API_KEY", "GROK_LEADER_SOCKET", NULL };

static const char *const AGY_STATUS[] = { "login", "--status", NULL };
static const char *const AGY_LOGIN[] = { "login", "--no-browser", NULL };      /* prints the page's address, reads the code it gives */
static const char *const GROK_STATUS[] = { "models", NULL };                  /* says first when nobody is logged in */
static const char *const GROK_LOGIN[] = { "login", "--device-auth", NULL };    /* prints an address and a code, waits by itself */
static const char *const GROK_LOGOUT[] = { "logout", NULL };

static const yc_isolate TABLE[] = {
    { .cli = "claude", .home_env = "CLAUDE_CONFIG_DIR", .drop = CLAUDE_DROP, .drop_own_env = true, .def_home = "~/.claude", .sessions = "projects", .terminal = "claude" },
    { .cli = "codex", .home_env = "CODEX_HOME", .drop = CODEX_DROP, .drop_own_env = true, .def_home = "~/.codex", .sessions = "sessions", .terminal = "codex login" },
    /* its login is in the keychain whatever its folder is, unless the variable (in none of its documents) puts it there */
    { .cli = "agy", .program = "agy", .home_arg = "--gemini-dir=", .home_sub = "/.gemini", .set = "AGY_CLI_FORCE_FILE_TOKEN_STORAGE=1",
      .command_home = true, .drop = AGY_DROP, .serve = "acp", .check = true, .terminal = "agy login",
      .status = AGY_STATUS, .login = AGY_LOGIN },   /* (no logout: whether it leaves the keychain's login alone was not tried) */
    { .cli = "grok", .program = "grok", .home_env = "GROK_HOME", .drop = GROK_DROP, .serve = "agent", .terminal = "grok login",
      .status = GROK_STATUS, .login = GROK_LOGIN, .logout = GROK_LOGOUT },
};

const yc_isolate *yc_isolate_named(const char *cli) {
    for (size_t i = 0; cli && i < sizeof TABLE / sizeof TABLE[0]; i++) if (!strcmp(TABLE[i].cli, cli)) return &TABLE[i];
    return NULL;
}

const yc_isolate *yc_isolate_of_program(const char *cmd) {
    const char *base = cmd ? cmd : "";
    for (const char *p = base; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
    for (size_t i = 0; i < sizeof TABLE / sizeof TABLE[0]; i++) {
        size_t n = TABLE[i].program ? strlen(TABLE[i].program) : 0;
        if (n && !strncmp(base, TABLE[i].program, n) && (!base[n] || !strcmp(base + n, ".exe"))) return &TABLE[i];
    }
    return NULL;
}

int yc_isolate_env(const yc_isolate *w, const char *home, bool command, char **set) {
    int n = 0;
    if (!w || !home) return 0;
    if (w->home_env) set[n++] = yb_printf("%s=%s", w->home_env, home);
    if (w->set) set[n++] = yb_strdup(w->set);
    if (command && w->command_home) {
        set[n++] = yb_printf("HOME=%s", home);
#ifdef _WIN32
        set[n++] = yb_printf("USERPROFILE=%s", home);
#endif
    }
    return n;
}

char *yc_isolate_arg(const yc_isolate *w, const char *home) {
    return w && home && w->home_arg ? yb_printf("%s%s%s", w->home_arg, home, w->home_sub ? w->home_sub : "") : NULL;
}

char *yc_isolate_terminal(const yc_isolate *w, const char *home) {
    if (!w || !home || !w->terminal) return NULL;
    char *set[YC_ISOLATE_SET];
    int n = yc_isolate_env(w, home, true, set);
    yb_buf b = { 0 };
    for (int i = 0; i < n; i++) {
        char *v = strchr(set[i], '=');
        bool quote = v && strpbrk(v, " \t'\"$&;()*?[]<>|`!#") && !strchr(v, '\'');
        if (quote) *v++ = 0;
        yb_buf_puts(&b, set[i]);
        if (quote) { yb_buf_puts(&b, "='"); yb_buf_puts(&b, v); yb_buf_puts(&b, "'"); }
        yb_buf_puts(&b, " ");
        free(set[i]);
    }
    yb_buf_puts(&b, w->terminal);
    return yb_buf_take(&b);
}

int yc_isolate_serve_at(const yc_isolate *w, char *const *argv) {
    int n = 0;
    for (; argv[n]; n++) if (n && w && w->serve && !strcmp(argv[n], w->serve)) return n;
    return n;
}

static bool there(const char *dir, const char *name) {
    char *p = yb_printf("%s/%s", dir, name);
    bool is = yb_fs_kind_of(p, false) != YB_FS_NONE;   /* (a link that leads nowhere is there too: the person's) */
    free(p);
    return is;
}

/* one folder under two names (a link, another spelling): a file there would import itself */
static bool same_folder(const char *a, const char *b) {
    uv_fs_t ra, rb;
    bool ga = uv_fs_realpath(NULL, &ra, a, NULL) == 0 && ra.ptr, gb = uv_fs_realpath(NULL, &rb, b, NULL) == 0 && rb.ptr;
    bool same = !strcmp(a, b) || (ga && gb && !strcmp(ra.ptr, rb.ptr));
    uv_fs_req_cleanup(&ra);
    uv_fs_req_cleanup(&rb);
    return same;
}

bool yc_claude_instructions_missing(const char *home, const char *global) {
    if (!home || !global || there(home, "CLAUDE.md")) return false;
    return (there(global, "CLAUDE.md") || there(global, "rules")) && !same_folder(home, global);
}

bool yc_claude_instructions_link(const char *home, const char *global, int *err) {
    int e = 0;
    bool ok = true;
    if (same_folder(home, global)) return true;
    if (!there(home, "CLAUDE.md")) {   /* (written though there is no global one yet: read once there is) */
        char *p = yb_printf("%s/CLAUDE.md", home);
        ok = yb_fs_write_atomic(p, GLOBAL_IMPORT, strlen(GLOBAL_IMPORT), YB_FS_FILE_PRIVATE, &e);
        free(p);
    }
    if (ok && there(global, "rules") && !there(home, "rules")) {
        char *from = yb_printf("%s/rules", global), *at = yb_printf("%s/rules", home);
        ok = yb_fs_link_dir(from, at, &e);
        free(from);
        free(at);
    }
    if (!ok && err) *err = e;
    return ok;
}
