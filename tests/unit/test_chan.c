/* A remote connection's channels (proto/chan.c): records in any pieces; a terminal's output on its own channel; a big
 * frame on the bulk one, and its key's next frames after it until they are handed over; past the keys followed, every
 * keyed frame until the bulk channel is handed over whole. */
#include "unit.h"
#include "proto/chan.h"
#include "base/util.h"
#include <string.h>

static int nrec, chs[8];
static size_t lens[8];
static void rec(void *u, int ch, const char *p, size_t len) { (void)u; (void)p; if (nrec < 8) { chs[nrec] = ch; lens[nrec] = len; } nrec++; }

static yc_msg *res(int rk, int64_t id, int how) { yc_msg *m = yc_msg_new(EV_RES); m->i1 = rk; m->thread = id; m->i3 = how; return m; }

void test_chan(void) {
    char buf[64];
    yc_chan_head(buf, YC_CH_TERM, 3); memcpy(buf + 5, "abc", 3);
    yc_chan_head(buf + 8, YC_CH_CREDIT, 5); buf[13] = YC_CH_BULK; buf[14] = 1; buf[15] = buf[16] = buf[17] = 0;
    yc_chan_reader r = { 0 };
    for (int i = 0; i < 18; i++) CHECK(yc_chan_read(&r, buf + i, 1, rec, NULL));
    CHECK(nrec == 2 && chs[0] == YC_CH_TERM && lens[0] == 3 && chs[1] == YC_CH_CREDIT && lens[1] == 5);
    char bad[5];
    yc_chan_head(bad, 9, 0);
    CHECK(!yc_chan_read(&r, bad, 5, rec, NULL));
    yc_chan_reader_free(&r);

    yc_chan_sticky st;
    memset(&st, 0, sizeof st);
    yc_msg *t = yc_msg_new(EV_TERM_DATA), *small = res(RK_DIR, 1, RES_SNAP), *big = res(RK_FILE, 1, RES_SNAP), *delta = res(RK_FILE, 1, RES_DELTA);
    CHECK(yc_chan_pick(&st, t, 10) == YC_CH_TERM);
    CHECK(yc_chan_pick(&st, small, 100) == YC_CH_MAIN);
    CHECK(yc_chan_pick(&st, big, YC_CH_BULK_FROM + 1) == YC_CH_BULK);
    yc_chan_wrote(&st, big, YC_CH_BULK_FROM + 1);
    CHECK(yc_chan_pick(&st, delta, 50) == YC_CH_BULK);   /* its delta after its snapshot, not ahead of it */
    yc_chan_wrote(&st, delta, 50);
    CHECK(yc_chan_pick(&st, small, 100) == YC_CH_MAIN);  /* another key is not held */
    yc_chan_handed(&st, YC_CH_BULK_FROM + 1);
    CHECK(yc_chan_pick(&st, delta, 50) == YC_CH_BULK);   /* (its delta not handed over yet) */
    yc_chan_wrote(&st, delta, 50);
    yc_chan_handed(&st, 100);
    CHECK(yc_chan_pick(&st, delta, 50) == YC_CH_MAIN);   /* all handed over: back to the main channel */
    for (int i = 0; i < YC_CH_STICKY + 1; i++) { yc_msg *k = res(RK_FILE, 100 + i, RES_SNAP); CHECK(yc_chan_pick(&st, k, YC_CH_BULK_FROM + 1) == YC_CH_BULK); yc_chan_wrote(&st, k, YC_CH_BULK_FROM + 1); yc_msg_free(k); }
    CHECK(st.overflow && yc_chan_pick(&st, small, 10) == YC_CH_BULK);
    yc_chan_handed(&st, st.written - st.handed);
    CHECK(!st.overflow && st.n == 0 && yc_chan_pick(&st, small, 10) == YC_CH_MAIN);
    /* files and ports: from the opening's answer to its close on one channel, whatever their size (a file's OPENED on the bulk one: the
     * client's own bytes go there from the first) */
    for (int ch = 0; ch < YC_TOOLCHS; ch++) for (int op = YC_TOOLS_OPENED; op <= YC_TOOLS_PONG; op++) {
        yc_msg *k = yc_msg_new(EV_TOOLS);
        k->i1 = op; k->i2 = ch;
        bool way = op == YC_TOOLS_OPENED || op == YC_TOOLS_BYTES || op == YC_TOOLS_CLOSE;
        int want = !way || ch == YC_TOOLCH_FS ? YC_CH_MAIN : ch == YC_TOOLCH_FILES ? YC_CH_BULK : YC_CH_TERM;
        CHECK(yc_chan_pick(&st, k, 10) == want && yc_chan_pick(&st, k, 60000) == want);
        yc_msg_free(k);
    }
    yc_msg_free(t); yc_msg_free(small); yc_msg_free(big); yc_msg_free(delta);
}
