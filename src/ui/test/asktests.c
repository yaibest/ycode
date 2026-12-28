/* ASKS: what cannot be taken back is asked about first (kit_confirm; docs/ui.md). On each settings page that deletes at a
 * button: Remove pressed, Cancel: it is still there; pressed again, its action: it is gone. Mock agents only. Shots
 * ask-<which>. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ASK_ROLE, ASK_MCP, ASK_PROVIDER, ASK_AGENT, ASKS };
static const char *const ASK_NAME[ASKS] = { "role", "mcp", "provider", "agent" };
static const int ASK_PAGE[ASKS] = { SET_PAGE_ROLES, SET_PAGE_MCP, SET_PAGE_ACCOUNTS, SET_PAGE_AGENTS };

static bool named(const char *name) { for (int i = 0; i < M.nagents; i++) if (M.agents[i].name && !strcmp(M.agents[i].name, name)) return true; return false; }
static bool there(int k) {
    int claude;
    if (k == ASK_ROLE) { const ui_role *rs; int n = ui_roles(&rs); for (int i = 0; i < n; i++) if (!strcmp(rs[i].name, "Asked")) return true; return false; }
    if (k == ASK_MCP) return ui_mcp_test(&claude) > 0;
    if (k == ASK_PROVIDER) return named("Asked provider");
    return named("Asked agent");
}
static void make(int k) {
    if (k == ASK_ROLE) ui_role_test_save("Asked", "mock", "It is asked about.");
    if (k == ASK_MCP) ui_mcp_test_add("asked", "python3", "");
    if (k == ASK_PROVIDER) { ui_provider_test_fill("mock-claude", 0, "Asked provider", "http://127.0.0.1:9", "a-key"); ui_provider_test_save(); }
    if (k == ASK_AGENT) ui_agent_test_new("Asked agent", "/usr/bin/true", "acp", "");
}
static void press(int k) {
    int skip = 0;   /* (the mock agents' rows come before it) */
    for (int i = 0; k == ASK_AGENT && i < M.nagents && strcmp(M.agents[i].name, "Asked agent"); i++) skip += M.agents[i].user && !M.agents[i].builtin;
    kit_test_press(k == ASK_ROLE || k == ASK_MCP ? "delete" : k == ASK_PROVIDER ? TR(settings_provider_remove) : TR(settings_agent_delete), skip);
}

bool selftest_asks(void) {
    if (!getenv("YCODE_SELFTEST_ASKS")) return false;
    static int k, phase, kept, gone;
    static double at;
    if (selftest_shooting()) return true;
    double now = yb_now();
    switch (phase) {
    case 0: ui_settings_open(ASK_PAGE[k]); make(k); at = now; phase = 1; break;
    case 1: if (STILL_WAITING(!there(k), at, 10) || now - at < 0.8) break; press(k); at = now; phase = 2; break;
    case 2: {
        if (now - at < 0.5) break;
        char s[32];
        yb_snprintf(s, sizeof s, "ask-%s", ASK_NAME[k]);
        selftest_shot(s); phase = 3; break;
    }
    case 3: kit_test_press("kit-no", 0); at = now; phase = 4; break;
    case 4: if (now - at < 0.8) break; if (there(k)) kept++; press(k); at = now; phase = 5; break;
    case 5: if (now - at < 0.4) break; kit_test_press("kit-yes", 0); at = now; phase = 6; break;
    case 6:
        if (STILL_WAITING(there(k), at, 5)) break;
        if (!there(k)) gone++; else fprintf(stderr, "selftest: asks: %s is still there\n", ASK_NAME[k]);
        phase = 0;
        if (++k < ASKS) break;
        fprintf(stderr, "selftest: asks kept=%d gone=%d\n", kept, gone);
        ui_settings_test_close();
        selftest_done("YCODE_SELFTEST_ASKS");
        break;
    }
    return true;
}
