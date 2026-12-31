/* The window of a tools channel (proto/toolflow.h): what may be on its way, a taker's nonsense, the files' window following
 * what the way carries; and which channel of a connection its frames go on (proto/chan.h). */
#include "unit.h"
#include "proto/chan.h"
#include "proto/msg.h"
#include "proto/toolflow.h"
#include <string.h>

/* a way of `bw` bytes a second and `rtt` ms: sends all it may, each 10 ms what was taken; the window after s seconds */
static uint32_t run(double bw, int rtt, double s) {
    yc_tflow f;
    yc_tflow_init(&f, YC_TOOLCH_FILES);
    yc_tflow_rtt(&f, rtt);
    double carried = 0, now = 100;
    uint64_t late[64] = { 0 };   /* (what had arrived this many steps ago is what has been said) */
    int lag = rtt / 10 < 63 ? rtt / 10 : 63, k = 0;
    for (; now < 100 + s; now += 0.01) {
        while (yc_tflow_room(&f, 65000)) yc_tflow_sent(&f, 65000);
        carried += bw * 0.01;
        if (carried > (double)f.sent) carried = (double)f.sent;
        late[k % 64] = (uint64_t)carried;
        uint64_t said = k >= lag ? late[(k - lag) % 64] : 0;
        k++;
        if (said >= f.taken) CHECK(yc_tflow_taken(&f, said, now));
        CHECK(f.sent - f.taken <= f.win || f.sent - f.taken <= 65000 || f.win < YC_TFLOW_MAX);
    }
    return f.win;
}

void test_toolflow(void) {
    yc_tflow f;
    yc_tflow_init(&f, YC_TOOLCH_FS);
    CHECK(f.win == YC_TFLOW_FS && yc_tflow_room(&f, 100));
    CHECK(yc_tflow_room(&f, 10u << 20));             /* (nothing on its way: one always goes) */
    yc_tflow_sent(&f, YC_TFLOW_FS - 10);
    CHECK(yc_tflow_room(&f, 10) && !yc_tflow_room(&f, 11));
    CHECK(!yc_tflow_taken(&f, YC_TFLOW_FS, 1));      /* more than was sent */
    CHECK(yc_tflow_taken(&f, 1000, 1) && yc_tflow_room(&f, 1010));
    CHECK(!yc_tflow_taken(&f, 999, 1));              /* less than before */
    yc_tflow_init(&f, YC_TOOLCH_FWD);
    CHECK(f.win == YC_TFLOW_FWD && !f.sent);

    CHECK(run(200e3, 40, 5) == YC_TFLOW_MIN);        /* slow: no more than the least before everything else */
    uint32_t mid = run(5e6, 100, 5);
    CHECK(mid > 900u << 10 && mid < 2u << 20);       /* 5 MB/s at 100 ms: a quarter of a second of it */
    CHECK(run(200e6, 100, 5) == YC_TFLOW_MAX);

    yc_chan_sticky st;
    memset(&st, 0, sizeof st);
    yc_msg *m = yc_msg_new(EV_TOOLS);
    m->i1 = YC_TOOLS_BYTES;
    m->i2 = YC_TOOLCH_FILES;
    CHECK(yc_chan_pick(&st, m, 100) == YC_CH_BULK && yc_chan_pick(&st, m, 66000) == YC_CH_BULK);
    m->i2 = YC_TOOLCH_FWD;
    CHECK(yc_chan_pick(&st, m, 100) == YC_CH_TERM && yc_chan_pick(&st, m, 66000) == YC_CH_TERM);   /* (its bytes in order whatever their size) */
    m->i2 = YC_TOOLCH_FS;
    CHECK(yc_chan_pick(&st, m, 100) == YC_CH_MAIN && yc_chan_pick(&st, m, 66000) == YC_CH_MAIN);
    m->i1 = YC_TOOLS_TAKEN;
    m->i2 = YC_TOOLCH_FILES;
    CHECK(yc_chan_pick(&st, m, 100) == YC_CH_MAIN);
    yc_msg_free(m);
}
