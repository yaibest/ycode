/* Accounts of one CLI kept apart (core/agent/isolate.c, plan 28). */
#include "unit.h"
#include "core/agent/isolate.h"
#include "core/agent/logintext.h"
#include "base/util.h"
#include "os/fs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *at(const char *dir, const char *name) { return yb_printf("%s/%s", dir, name); }
static void put(const char *dir, const char *name, const char *text) {
    char *p = at(dir, name);
    CHECK(yb_fs_write_atomic(p, text, strlen(text), YB_FS_FILE_PRIVATE, NULL));
    free(p);
}
static bool holds(const char *dir, const char *name, const char *text) {
    char *p = at(dir, name), *got = yb_fs_read(p, 4096, NULL);
    bool is = got && !strcmp(got, text);
    free(p);
    free(got);
    return is;
}

/* AC2: an account reads the global instructions, and nothing of its own is written over */
static void instructions(const char *work) {
    char *global = at(work, "global"), *acc = at(work, "acc"), *own = at(work, "own"), *rules = at(work, "global/rules");
    const char *all[] = { global, acc, own };
    for (int i = 0; i < 3; i++) CHECK(yb_fs_mkdirs(all[i], YB_FS_PRIVATE, NULL));
    CHECK(!yc_claude_instructions_missing(acc, global));   /* there are none to read */
    put(global, "CLAUDE.md", "be brief");
    CHECK(yb_fs_mkdirs(rules, YB_FS_PRIVATE, NULL));
    put(rules, "r.md", "a rule");
    CHECK(yc_claude_instructions_missing(acc, global));
    CHECK(!yc_claude_instructions_missing(global, global));
    int e = 0;
    CHECK(yc_claude_instructions_link(acc, global, &e) && !e);
    CHECK(holds(acc, "CLAUDE.md", "@~/.claude/CLAUDE.md\n") && holds(acc, "rules/r.md", "a rule"));
    CHECK(!yc_claude_instructions_missing(acc, global));
    CHECK(yc_claude_instructions_link(acc, global, &e));   /* again: nothing to do */
    put(own, "CLAUDE.md", "its own");
    CHECK(!yc_claude_instructions_missing(own, global));
    CHECK(yc_claude_instructions_link(own, global, &e) && holds(own, "CLAUDE.md", "its own"));
    CHECK(yc_claude_instructions_link(global, global, &e) && holds(global, "CLAUDE.md", "be brief"));   /* the folder itself: no import of itself */
    char *gone = at(work, "gone/deeper");
    e = 0;
    CHECK(!yc_claude_instructions_link(gone, global, &e) && e);   /* a folder that is not there: said */
    free(gone); free(global); free(acc); free(own); free(rules);
}

/* AC3: what each CLI's account starts with */
static void one(const char *cli, const char *env, const char *cmd_env, const char *arg) {
    const yc_isolate *w = yc_isolate_named(cli);
    CHECK(w && !strcmp(w->cli, cli));
    for (int command = 0; w && command < 2; command++) {
        char *set[YC_ISOLATE_SET + 1] = { NULL };
        int n = yc_isolate_env(w, "/acc", command, set);
        CHECK(n <= YC_ISOLATE_SET);
        yb_buf b = { 0 };
        yb_buf_puts(&b, "");
        for (int i = 0; i < n; i++) {
            if (strncmp(set[i], "USERPROFILE=", 12)) { yb_buf_puts(&b, set[i]); yb_buf_puts(&b, ";"); }
            free(set[i]);
        }
        CHECK(!strcmp(b.p, command ? cmd_env : env));
        yb_buf_free(&b);
        CHECK(yc_isolate_env(w, NULL, command, set) == 0);   /* the CLI's own folder: nothing said */
    }
    char *got = yc_isolate_arg(w, "/acc");
    CHECK(arg ? got && !strcmp(got, arg) : !got);
    CHECK(!yc_isolate_arg(w, NULL));
    free(got);
    CHECK(w && w->drop && w->drop[0]);
    CHECK(w && !w->sessions == !w->def_home);
}

static void table(void) {
    one("claude", "CLAUDE_CONFIG_DIR=/acc;", "CLAUDE_CONFIG_DIR=/acc;", NULL);
    one("codex", "CODEX_HOME=/acc;", "CODEX_HOME=/acc;", NULL);
    one("agy", "AGY_CLI_FORCE_FILE_TOKEN_STORAGE=1;", "AGY_CLI_FORCE_FILE_TOKEN_STORAGE=1;HOME=/acc;", "--gemini-dir=/acc/.gemini");
    one("grok", "GROK_HOME=/acc;", "GROK_HOME=/acc;", NULL);
    CHECK(!yc_isolate_named("omp") && !yc_isolate_named(NULL) && !yc_isolate_named(""));
    static const struct { const char *cmd, *cli; } BY[] = { { "agy", "agy" }, { "/opt/bin/agy", "agy" }, { "C:\\x\\agy.exe", "agy" }, { "agy2", NULL }, { "/agy/x", NULL },
        { "grok", "grok" }, { "claude", NULL } /* (known by its driver) */, { "", NULL }, { NULL, NULL } };
    for (size_t i = 0; i < sizeof BY / sizeof BY[0]; i++) {
        const yc_isolate *w = yc_isolate_of_program(BY[i].cmd);
        CHECK(BY[i].cli ? w && !strcmp(w->cli, BY[i].cli) : !w);
    }
    char *agy[] = { "agy", "acp", "--gemini-dir=/a", NULL }, *mock[] = { "python3", "grok.py", "agent", "--no-leader", "stdio", NULL }, *bare[] = { "agy", NULL }, *named[] = { "acp", "x", NULL };
    CHECK(yc_isolate_serve_at(yc_isolate_named("agy"), agy) == 1 && yc_isolate_serve_at(yc_isolate_named("grok"), mock) == 2);
    CHECK(yc_isolate_serve_at(yc_isolate_named("agy"), bare) == 1 && yc_isolate_serve_at(yc_isolate_named("agy"), named) == 2);
    CHECK(yc_isolate_serve_at(yc_isolate_named("claude"), agy) == 3 && yc_isolate_serve_at(NULL, agy) == 3);
}

/* what the login commands print: read as it comes, a piece not whole not taken */
static void texts(void) {
    static const char AGY[] = "Open this URL in a browser to sign in with Google:\n\n  https://accounts.google.com/o/oauth2/auth?a=b&c=d\n\n"
                              "Paste the authorization code (or full callback URL) and press Enter:";
    static const char GROK[] = "\x1b[1mTo sign in, open this URL in your browser:\x1b[0m\n\n  \x1b[36mhttps://accounts.x.ai/oauth2/device?user_code=ABCD-1234\x1b[0m\n\n"
                               "Confirm this code in your browser:\n\n  \x1b[1mABCD-1234\x1b[0m\n\nWaiting for authorization...";
    for (int g = 0; g < 2; g++) {
        const char *t = g ? GROK : AGY;
        size_t n = g ? sizeof GROK - 1 : sizeof AGY - 1;
        yc_login_said s;
        for (size_t k = 0; k <= n; k++) {
            yc_login_read(t, k, &s);
            CHECK(!s.url || !strcmp(s.url, g ? "https://accounts.x.ai/oauth2/device?user_code=ABCD-1234" : "https://accounts.google.com/o/oauth2/auth?a=b&c=d"));
            CHECK(!s.user_code || !strcmp(s.user_code, "ABCD-1234"));
            if (k == n) CHECK(s.url && !s.user_code == !g && s.wants_code == !g);
            free(s.url); free(s.user_code);
        }
    }
    static const struct { const char *cli; int status; const char *text; int in; const char *email; } ST[] = {
        { "agy", 0, "Signed in as you.x@example.com (Google OAuth).\n", 1, "you.x@example.com" }, { "agy", 0, "Signed in with an API key.\n", 1, NULL },
        { "agy", 1, "Error: not signed in; run 'agy login' to sign in\n", 0, NULL }, { "agy", 1, "Error: the network is down\n", -1, NULL }, { "agy", 0, "", -1, NULL },
        { "grok", 0, "You are not authenticated.\n\nDefault model: x\n", 0, NULL }, { "grok", 0, "Default model: grok-5\n", 1, NULL }, { "grok", 1, "error: no such command\n", -1, NULL },
        { "omp", 0, "Signed in", -1, NULL },
    };
    for (size_t i = 0; i < sizeof ST / sizeof ST[0]; i++) {
        char *email = NULL;
        CHECK(yc_login_state(ST[i].cli, ST[i].status, ST[i].text, strlen(ST[i].text), &email) == ST[i].in);
        CHECK(ST[i].email ? email && !strcmp(email, ST[i].email) : !email);
        free(email);
    }
    char *why = yc_login_why("one\n\x1b[31mError: no\x1b[0m\n\n", 24);
    CHECK(why && !strcmp(why, "Error: no"));
    free(why);
    CHECK(!yc_login_why("", 0) && !yc_login_why("\xff\xfe", 2));
    char *t = yc_isolate_terminal(yc_isolate_named("grok"), "/a b"), *c = yc_isolate_terminal(yc_isolate_named("claude"), "/a");
    CHECK(t && !strcmp(t, "GROK_HOME='/a b' grok login") && c && !strcmp(c, "CLAUDE_CONFIG_DIR=/a claude"));
    free(t); free(c);
}

void test_isolate(void) {
    static const char *const LOST[] = { "Not logged in \xc2\xb7 Please run /login", "Failed to authenticate. API Error: 401 {\"type\":\"error\"}", "unexpected status 401 Unauthorized: Missing bearer",
                                        "Your access token could not be refreshed because your refresh token was already used. Please log out and sign in again.", "Authentication required", "OAuth token has expired" };
    for (size_t i = 0; i < sizeof LOST / sizeof LOST[0]; i++) CHECK(yc_login_lost(LOST[i], strlen(LOST[i])));
    static const char *const KEPT[] = { "", "API Error: 529 Overloaded", "You've hit your limit \xc2\xb7 resets 3pm", "process exited with status 1", "connection refused", "4010 files changed" };
    for (size_t i = 0; i < sizeof KEPT / sizeof KEPT[0]; i++) CHECK(!yc_login_lost(KEPT[i], strlen(KEPT[i])));

    static const char *const NET[] = { "API Error: Connection dropped (ECONNRESET). A VPN, firewall, or security software can cause this.", "API Error: Connection error.", "API Error: Request timed out.", "TypeError: fetch failed",
                                       "API Error: 529 {\"type\":\"error\",\"error\":{\"type\":\"overloaded_error\"}}", "stream disconnected before completion: error sending request for url (https://x/v1)", "getaddrinfo ENOTFOUND api.anthropic.com" };
    for (size_t i = 0; i < sizeof NET / sizeof NET[0]; i++) CHECK(yc_net_dropped(NET[i], strlen(NET[i])));
    static const char *const OWN[] = { "", "process exited with status 1", "You've hit your limit \xc2\xb7 resets 3pm", "API Error: 400 prompt is too long", "Failed to authenticate. API Error: 401 connection error", "Not logged in",
                                       "API Error: 429 rate_limit_error", "5290 files changed" };
    for (size_t i = 0; i < sizeof OWN / sizeof OWN[0]; i++) CHECK(!yc_net_dropped(OWN[i], strlen(OWN[i])));
    int all = 0, tries = 0;
    for (int s; (s = yc_net_wait(tries)); tries++) { CHECK(s >= 60 && s <= 900); all += s; }
    CHECK(tries == 24 && all > 4 * 3600 && all < 6 * 3600 && !yc_net_wait(-1));

    table();
    texts();
    char buf[256], *work = unit_tmpdir(buf, sizeof buf, "ycode-isolate");
    CHECK(work != NULL);
    if (!work) return;
    instructions(work);
    unit_rmtree(work);
}
