/* ASKS: what cannot be taken back is asked about first (kit_confirm; docs/ui.md). On each settings page that deletes at a
 * button: Remove pressed, Cancel: it is still there; pressed again, its action: it is gone. Mock agents only. Shots
 * ask-<which>. */
#include "ui/ui_internal.h"
#include "ui/test/selftest.h"
#include "base/util.h"
#include "os/fs.h"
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
    kit_test_press(k == ASK_ROLE || k == ASK_MCP ? TR(role_delete) : k == ASK_PROVIDER ? TR(settings_provider_remove) : TR(settings_agent_delete), skip);
}

/* AUTOWHEN: an automation on several days of a week at a time: when it runs next is said, by the core; a cron text that is not
 * one is said at once and cannot be saved; saved, it is in words in the list's way and comes back into the form as it was;
 * deleted after the question. Shots auto-weekly, auto-bad, auto-again, auto-delete */
static bool when_test(void) {
    static int phase, next3, bad, words, kept, gone;
    static double at;
    static int64_t bid;
    int preset, minute, na, nr, last;
    unsigned days;
    const char *next;
    bool isbad;
    double now = yb_now();
    if (selftest_shooting()) return true;
    const ui_bot *bot = M.nbots ? &M.bots[0] : NULL;
    bool form = ui_bot_test_auto_form(&preset, &days, &minute, &next, &isbad);
    switch (phase) {
    case 0: ui_bot_test_create("Cron", "mock", "You run on a schedule."); at = now; phase = 1; break;
    case 1:
        if (STILL_WAITING(!bot || bot->project <= 0, at, 20)) break;
        bid = bot->id;
        ui_bot_automation_edit(bid, 0);
        at = now; phase = 2; break;
    case 2:
        if (STILL_WAITING(!form, at, 10)) break;
        ui_bot_test_auto_fill("Tidy up", UI_AUTO_CUSTOM, 0, 0, "61 9 * * *");
        at = now; phase = 3; break;
    case 3:
        if (STILL_WAITING(!isbad, at, 5) || now - at < 0.5) break;
        bad = isbad;
        kit_test_press("auto-save", 0);   /* (off: nothing happens) */
        selftest_shot("auto-bad");
        at = now; phase = 4; break;
    case 4:
        if (now - at < 0.5) break;
        bad = bad && ui_bot_page_test_view(-1) == BOT_VIEW_AUTO;
        ui_bot_test_auto_fill("Tidy up", UI_AUTO_WEEKLY, 0x2a, 9 * 60 + 5, NULL);   /* Monday, Wednesday, Friday 09:05 */
        at = now; phase = 5; break;
    case 5: {
        if (STILL_WAITING(!next[0], at, 5) || now - at < 0.5) break;
        int times = 0;
        for (const char *p = next; (p = strstr(p, "09:05")); p++) times++;
        next3 = times == 3 && !isbad;
        if (!next3) fprintf(stderr, "selftest: autowhen next: %s\n", next);
        selftest_shot("auto-weekly");
        phase = 6; break;
    }
    case 6: kit_test_press("auto-save", 0); at = now; phase = 7; break;
    case 7: {
        if (STILL_WAITING(!ui_bot_test_automations(bid, &na, &nr, &last) || na != 1, at, 10)) break;
        char w[200];
        ui_bot_when_words("5 9 * * 1,3,5", 0, w, sizeof w);
        words = !strcmp(w, "Mon, Wed, Fri 09:05");
        if (!words) fprintf(stderr, "selftest: autowhen words: %s\n", w);
        ui_bot_automation_edit(bid, ui_bot_test_auto_id(bid, 0));
        at = now; phase = 8; break;
    }
    case 8:
        if (STILL_WAITING(!form, at, 10) || now - at < 1) break;
        kept = preset == UI_AUTO_WEEKLY && days == 0x2a && minute == 9 * 60 + 5;
        selftest_shot("auto-again");
        phase = 9; break;
    case 9: kit_test_press(TR(bot_auto_delete), 0); at = now; phase = 10; break;
    case 10: if (now - at < 0.6) break; selftest_shot("auto-delete"); phase = 11; break;
    case 11: kit_test_press("kit-yes", 0); at = now; phase = 12; break;
    case 12:
        if (STILL_WAITING(!ui_bot_test_automations(bid, &na, &nr, &last) || na, at, 10)) break;
        gone = !na;
        fprintf(stderr, "selftest: autowhen bad=%d next=%d words=%d kept=%d gone=%d\n", bad, next3, words, kept, gone);
        selftest_done("YCODE_SELFTEST_AUTOWHEN");
        break;
    }
    return true;
}

/* PAIRS: names and values in a form (kit_pairs). An MCP server's headers: "Name:value" without a space kept (once dropped), one
 * twice not saved, a stored value unchanged by a save, renamed asked for; an agent's variables: saved as they are, a key and a
 * value of two lines kept. Shots pairs-new, pairs-twice, pairs-kept, pairs-agent */
static bool in_file(const char *file, const char *text) {
    char *path = yb_printf("%s/%s", getenv("YCODE_DATA_DIR"), file);
    size_t n = 0;
    char *j = yb_fs_read(path, 1 << 20, &n);
    bool has = j && strstr(j, text);
    free(j); free(path);
    return has;
}
static const ui_agent *paired(void) { for (int i = 0; i < M.nagents; i++) if (M.agents[i].name && !strcmp(M.agents[i].name, "Paired")) return &M.agents[i]; return NULL; }

static bool pairs_test(void) {
    static int phase, colon, twice, kept, renamed, agent;
    static double at;
    if (selftest_shooting()) return true;
    double now = yb_now();
    bool wrong = false;
    int claude;
    kit_pair_list *l;
    switch (phase) {
    case 0: ui_settings_open(SET_PAGE_MCP); at = now; phase = 1; break;
    case 1: if (now - at < 1.0) break; kit_test_press("mcp-add", 0); at = now; phase = 2; break;
    case 2:
        if (now - at < 0.5) break;
        l = ui_mcp_test_form("paired", "https://example.invalid/mcp", &wrong);
        kit_pairs_clear(l);
        kit_pairs_add_lines(l, "Authorization:Bearer pair-secret-1\nX-Trace: ${HOME}", ':');
        at = now; phase = 3; break;
    case 3: if (now - at < 0.5) break; selftest_shot("pairs-new"); phase = 4; break;
    case 4: kit_pairs_add(ui_mcp_test_form(NULL, NULL, &wrong), "x-trace", "again"); at = now; phase = 5; break;
    case 5:
        if (now - at < 0.5) break;
        ui_mcp_test_form(NULL, NULL, &wrong);
        twice = wrong;
        selftest_shot("pairs-twice"); phase = 6; break;
    case 6: kit_test_press("Save", 0); at = now; phase = 7; break;
    case 7:   /* not saved; that row taken out, it is */
        if (now - at < 0.5) break;
        twice = twice && ui_mcp_test(&claude) == 0 && ui_mcp_test_form(NULL, NULL, &wrong)->n == 3;
        ui_mcp_test_form(NULL, NULL, &wrong)->v[2]->name[0] = ui_mcp_test_form(NULL, NULL, &wrong)->v[2]->value[0] = 0;
        at = now; phase = 8; break;
    case 8: if (now - at < 0.3) break; kit_test_press("Save", 0); at = now; phase = 9; break;
    case 9:
        if (STILL_WAITING(!in_file("mcp.json", "Bearer pair-secret-1"), at, 5)) break;
        colon = in_file("mcp.json", "\"Authorization\"") && in_file("mcp.json", "Bearer pair-secret-1") && in_file("mcp.json", "X-Trace");
        at = now; phase = 10; break;
    case 10: if (STILL_WAITING(ui_mcp_test(&claude) < 1, at, 5) || now - at < 0.8) break; kit_test_press(TR(role_edit), 0); at = now; phase = 11; break;
    case 11:
        if (now - at < 0.6) break;
        l = ui_mcp_test_form(NULL, NULL, &wrong);
        kept = l->n == 2 && kit_pair_kept(l->v[0]) && !l->v[0]->value[0] && !wrong;
        kit_pairs_add(l, "X-Two", "second");
        selftest_shot("pairs-kept"); phase = 12; break;
    case 12: kit_test_press("Save", 0); at = now; phase = 13; break;
    case 13:
        if (STILL_WAITING(!in_file("mcp.json", "second"), at, 5)) break;
        kept = kept && in_file("mcp.json", "second") && in_file("mcp.json", "Bearer pair-secret-1") && in_file("mcp.json", "${HOME}");
        at = now; phase = 14; break;
    case 14: if (now - at < 0.8) break; kit_test_press(TR(role_edit), 0); at = now; phase = 15; break;
    case 15:
        if (now - at < 0.6) break;
        l = ui_mcp_test_form(NULL, NULL, &wrong);
        if (l->n) yb_snprintf(l->v[0]->name, sizeof l->v[0]->name, "Proxy-Authorization");
        at = now; phase = 16; break;
    case 16:
        if (now - at < 0.4) break;
        ui_mcp_test_form(NULL, NULL, &wrong);
        renamed = wrong;
        kit_test_press("Cancel", 0);
        ui_cmd(CMD_AGENT_ACCOUNT, 0, 0, "{\"name\":\"Paired\",\"command\":\"/usr/bin/true\",\"driver\":\"acp\",\"args\":[],\"env\":{\"PAIR_API_KEY\":\"sk-pair-123456\",\"PEM\":\"one\\ntwo\",\"MODE\":\"a=b\"}}", NULL, 3, 0);
        ui_settings_open(SET_PAGE_AGENTS);
        at = now; phase = 17; break;
    case 17: if (STILL_WAITING(!paired(), at, 10) || now - at < 0.8) break; if (paired()) ui_agent_test_edit(paired()->id); at = now; phase = 18; break;
    case 18: if (now - at < 0.6) break; agent = paired() && paired()->nenv == 3 && paired()->env[0].kept && !paired()->disabled; selftest_shot("pairs-agent"); phase = 19; break;
    case 19: kit_test_press("agent-save", 0); at = now; phase = 20; break;
    case 20: if (now - at < 1.0) break; if (paired()) ui_agent_test_switch(paired()->id); at = now; phase = 21; break;
    case 21:   /* saved from the dialog, then by its switch */
        if (STILL_WAITING(!(paired() && paired()->disabled), at, 10)) break;
        agent = agent && paired() && paired()->disabled && in_file("agents.json", "sk-pair-123456") && in_file("agents.json", "one\\ntwo") && in_file("agents.json", "a=b");
        fprintf(stderr, "selftest: pairs colon=%d twice=%d kept=%d renamed=%d agent=%d\n", colon, twice, kept, renamed, agent);
        ui_settings_test_close();
        selftest_done("YCODE_SELFTEST_PAIRS");
        break;
    }
    return true;
}

bool selftest_asks(void) {
    if (getenv("YCODE_SELFTEST_PAIRS")) return pairs_test();
    if (getenv("YCODE_SELFTEST_AUTOWHEN")) return when_test();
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
