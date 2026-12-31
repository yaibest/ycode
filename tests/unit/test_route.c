/* Every event kind has an audience (proto/route.c): a new EV_* not entered there would go to everyone. Every command kind
 * has a scope (batch 9): one not entered would be refused from every client. */
#include "unit.h"
#include "proto/route.h"

void test_route(void) {
    int missing = 0;
    for (int k = EV_NONE + 1; k < EV_KINDS; k++) if (yc_audience(k) == YC_AUD_NONE) { missing++; printf("  event kind %d has no audience\n", k); }
    CHECK(missing == 0);
    CHECK(yc_audience(CMD_PROMPT) == YC_AUD_NONE && yc_audience(EV_NONE) == YC_AUD_NONE);
    CHECK(yc_audience(EV_TOAST) == YC_AUD_REQUESTER && yc_audience(EV_RES) == YC_AUD_SUBSCRIBERS && yc_audience(EV_HELLO) == YC_AUD_ONE);
    CHECK(yc_client_bit(1) == 1u && yc_client_bit(YC_CLIENTS) == 1u << (YC_CLIENTS - 1) && !yc_client_bit(0) && !yc_client_bit(YC_CLIENTS + 1));
    missing = 0;
    for (int k = CMD_NONE + 1; k < CMD_KINDS; k++) if (yc_cmd_scope(k) == YC_SCOPE_NONE) { missing++; printf("  command kind %d has no scope\n", k); }
    CHECK(missing == 0);
    CHECK(yc_cmd_scope(EV_TOAST) == YC_SCOPE_NONE && yc_cmd_scope(CMD_KINDS) == YC_SCOPE_NONE);
    /* "view" reads only; a remote client's complete quit or raise is refused whatever its grade */
    CHECK(yc_scope_allows(YC_SCOPE_VIEW, CMD_SUB) && !yc_scope_allows(YC_SCOPE_VIEW, CMD_PROMPT) && !yc_scope_allows(YC_SCOPE_VIEW, CMD_TERM_INPUT));
    CHECK(yc_scope_allows(YC_SCOPE_FULL, CMD_PROMPT) && !yc_scope_allows(YC_SCOPE_FULL, CMD_QUIT) && !yc_scope_allows(YC_SCOPE_FULL, CMD_RAISE));
    CHECK(!yc_scope_allows(YC_SCOPE_VIEW, CMD_TOOLS) && yc_scope_allows(YC_SCOPE_FULL, CMD_TOOLS));   /* this machine's files and ports (docs/remote.md) */
    CHECK(yc_scope_allows(YC_SCOPE_LOCAL, CMD_QUIT) && yc_scope_allows(YC_SCOPE_LOCAL, CMD_PROMPT));
}
