/* Every event kind has an audience (proto/route.c): a new EV_* not entered there would go to everyone. */
#include "unit.h"
#include "proto/route.h"

void test_route(void) {
    int missing = 0;
    for (int k = EV_NONE + 1; k < EV_KINDS; k++) if (yc_audience(k) == YC_AUD_NONE) { missing++; printf("  event kind %d has no audience\n", k); }
    CHECK(missing == 0);
    CHECK(yc_audience(CMD_PROMPT) == YC_AUD_NONE && yc_audience(EV_NONE) == YC_AUD_NONE);
    CHECK(yc_audience(EV_TOAST) == YC_AUD_REQUESTER && yc_audience(EV_RES) == YC_AUD_SUBSCRIBERS && yc_audience(EV_HELLO) == YC_AUD_ONE);
    CHECK(yc_client_bit(1) == 1u && yc_client_bit(YC_CLIENTS) == 1u << (YC_CLIENTS - 1) && !yc_client_bit(0) && !yc_client_bit(YC_CLIENTS + 1));
}
