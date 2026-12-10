/* roles.json (core/agent/roles_json.c, batch 8 step 1): the rules a role keeps, what is left out and why, and the
 * file written and read back. */
#include "unit.h"
#include "core/agent/roles.h"
#include <stdlib.h>
#include <string.h>

void test_roles(void) {
    yc_roles *rs = calloc(1, sizeof *rs), *back = calloc(1, sizeof *back);
    char *problems = NULL;
    const char *json =
        "{ // comments allowed, as in agents.json\n"
        "  \"roles\": [\n"
        "    {\"id\": \"reviewer\", \"name\": \"Code reviewer\", \"agent\": \"claude-code\", \"model\": \"opus\", \"background\": \"You review.\","
        "     \"skill\": \"careful reviews\", \"skills\": [\"lint\"], \"dispatch\": true, \"model_free\": true},\n"
        "    {\"id\": \"bad id\", \"name\": \"x\"},\n"
        "    {\"id\": \"slash\", \"name\": \"a/b\"},\n"
        "    {\"id\": \"reviewer\", \"name\": \"Twice\"},\n"
        "  ],\n"
        "  \"agents\": {\"codex-cli\": {\"skill\": \"fast edits\", \"callable\": false, \"model\": \"gpt-mini\", \"effort\": \"low\"}}\n"
        "}\n";
    CHECK(yc_roles_parse(json, strlen(json), rs, &problems));
    CHECK(rs->n == 1 && !strcmp(rs->r[0].id, "reviewer") && !strcmp(rs->r[0].name, "Code reviewer") && rs->r[0].enabled);
    CHECK(rs->r[0].callable && rs->r[0].dispatch && rs->r[0].worktree && rs->r[0].nskills == 1);   /* defaults: callable, worktree */
    CHECK(problems && strstr(problems, "core-role-bad-id") && strstr(problems, "core-role-bad-name"));   /* the second "reviewer" quietly */
    CHECK(rs->nagents == 1 && !strcmp(rs->agents[0].id, "codex-cli") && !rs->agents[0].callable);
    CHECK(rs->r[0].model_free && rs->agents[0].model && !strcmp(rs->agents[0].model, "gpt-mini") && !strcmp(rs->agents[0].effort, "low"));   /* sent work: its start */
    size_t n = 0;
    char *out = yc_roles_write(rs, &n);
    CHECK(out && yc_roles_parse(out, n, back, NULL) && back->n == 1 && !strcmp(back->r[0].background, "You review.") && back->nagents == 1);
    CHECK(back->r[0].model_free && back->agents[0].model && !strcmp(back->agents[0].model, "gpt-mini") && back->agents[0].effort && !strcmp(back->agents[0].effort, "low"));
    free(out);
    free(problems);
    CHECK(!yc_roles_parse("{not json", 9, back, NULL));   /* the caller keeps the last good ones */
    {   /* J7: "sessions" on unless written off; off kept over a write and a read */
        const char *j2 = "{\"roles\":[{\"id\":\"a\",\"name\":\"A\"},{\"id\":\"b\",\"name\":\"B\",\"sessions\":false,\"bot\":false}]}";   /* (12-10: "bot" too) */
        yc_roles_clear(back);
        CHECK(yc_roles_parse(j2, strlen(j2), back, NULL) && back->n == 2 && back->r[0].sessions && !back->r[1].sessions && back->r[0].bot && !back->r[1].bot);
        size_t n2 = 0;
        char *o2 = yc_roles_write(back, &n2);
        yc_roles *b2 = calloc(1, sizeof *b2);
        CHECK(o2 && b2 && yc_roles_parse(o2, n2, b2, NULL) && b2->n == 2 && b2->r[0].sessions && !b2->r[1].sessions && b2->r[0].bot && !b2->r[1].bot);
        if (b2) { yc_roles_clear(b2); free(b2); }
        free(o2);
    }
    CHECK(yc_role_name_ok("评审") && !yc_role_name_ok("a.b") && !yc_role_name_ok("") && !yc_role_name_ok("x\ny"));
    CHECK(yc_role_id_ok("a-1") && !yc_role_id_ok("a_1") && !yc_role_id_ok("0123456789012345678901234567890123"));
    char *big = malloc(YC_ROLE_BG_MAX + 200);   /* a background past the limit: refused, said why */
    if (big) {
        int k = snprintf(big, 100, "{\"roles\":[{\"id\":\"b\",\"name\":\"B\",\"background\":\"");
        memset(big + k, 'x', YC_ROLE_BG_MAX + 1);
        snprintf(big + k + YC_ROLE_BG_MAX + 1, 20, "\"}]}");
        yc_roles_clear(back);
        CHECK(yc_roles_parse(big, strlen(big), back, &problems) && back->n == 0 && problems && strstr(problems, "core-role-background-long"));
        free(problems);
        free(big);
    }
    yc_roles_clear(rs);
    yc_roles_clear(back);
    free(rs);
    free(back);
}
