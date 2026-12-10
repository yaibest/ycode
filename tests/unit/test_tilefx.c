/* A project tile's state and one-shot animations (ui/kit/tilefx.c, batch 14 D2; docs/design/product/project-dock.md). */
#include "unit.h"
#include "ui/kit/tilefx.h"
#include <math.h>
#include <stdlib.h>

void test_tilefx(void) {
    /* the most pressing (the handle's dot): waiting > error > review > running > not seen > idle */
    CHECK(tile_state(0, 0, 0, 0, 0) == TILE_IDLE);
    CHECK(tile_state(0, 0, 0, 0, 2) == TILE_UNSEEN);
    CHECK(tile_state(1, 0, 0, 0, 2) == TILE_RUNNING);
    CHECK(tile_state(1, 0, 1, 0, 2) == TILE_REVIEW);
    CHECK(tile_state(1, 0, 1, 1, 2) == TILE_ERROR);
    CHECK(tile_state(1, 3, 1, 1, 2) == TILE_WAITING);
    /* 12-11: the parts, each in its own place: running with a thread to review shows both (it showed only the review);
     * one ask (waiting over an error), one result (review over not seen) */
    const unsigned RUN = TILE_BIT(TILE_RUNNING), WAIT = TILE_BIT(TILE_WAITING), ERR = TILE_BIT(TILE_ERROR),
                   REV = TILE_BIT(TILE_REVIEW), NEW = TILE_BIT(TILE_UNSEEN);
    CHECK(tile_parts(0, 0, 0, 0, 0) == 0 && tile_top(0) == TILE_IDLE);
    CHECK(tile_parts(2, 0, 1, 0, 0) == (RUN | REV));
    CHECK(tile_parts(1, 3, 1, 1, 2) == (RUN | WAIT | REV));
    CHECK(tile_parts(1, 0, 0, 1, 2) == (RUN | ERR | NEW));
    CHECK(tile_parts(0, 0, 0, 0, 4) == NEW && tile_top(NEW) == TILE_UNSEEN);
    CHECK(tile_top(RUN | REV) == TILE_REVIEW && tile_top(RUN | NEW) == TILE_RUNNING);
    CHECK(tile_top((RUN | WAIT | REV) & (TILE_ASKS | TILE_RESULTS)) == TILE_WAITING);

    tile_book *b = calloc(1, sizeof *b);
    float t;
    /* first seen: no animation, whatever it shows */
    CHECK(tile_note(b, 7, WAIT, 10.0) == TILE_FX_NONE);
    CHECK(tile_fx_now(b, 7, 10.0, &t) == TILE_FX_NONE);
    /* the same again: nothing; a part coming on: its animation, running for its length */
    CHECK(tile_note(b, 7, WAIT, 12.0) == TILE_FX_NONE);
    CHECK(tile_note(b, 7, RUN, 12.0) == TILE_FX_RING_IN);
    CHECK(tile_note(b, 7, ERR, 14.0) == TILE_FX_SHAKE);
    CHECK(tile_fx_now(b, 7, 14.16, &t) == TILE_FX_SHAKE && t > 0.45f && t < 0.55f);
    CHECK(tile_fx_now(b, 7, 14.0 + TILE_FX_SHAKE_S, &t) == TILE_FX_NONE && t == 0);   /* ended: cleared */
    CHECK(tile_note(b, 7, WAIT, 17.0) == TILE_FX_NONE);   /* 12-11: waiting plays nothing (its badge appears) */
    /* back and forth within TILE_QUIET_S: no animation, only the first */
    CHECK(tile_note(b, 7, ERR, 20.0) == TILE_FX_SHAKE);
    CHECK(tile_note(b, 7, REV, 20.5) == TILE_FX_NONE);
    CHECK(tile_note(b, 7, NEW, 21.0) == TILE_FX_NONE);
    CHECK(tile_note(b, 7, REV, 23.0) == TILE_FX_POP);
    CHECK(tile_note(b, 7, NEW, 25.0) == TILE_FX_RIPPLE);
    CHECK(tile_note(b, 7, 0, 27.0) == TILE_FX_NONE);   /* idle: none */
    /* 12-11: a part coming on beside others plays its own; several at once, the most pressing; one going, none */
    CHECK(tile_note(b, 7, RUN, 30.0) == TILE_FX_RING_IN);
    CHECK(tile_note(b, 7, RUN | REV, 32.0) == TILE_FX_POP);   /* (the running stays) */
    CHECK(tile_note(b, 7, RUN | REV | WAIT, 34.0) == TILE_FX_NONE);
    CHECK(tile_note(b, 7, REV | WAIT, 36.0) == TILE_FX_NONE);   /* the run ended: nothing plays */
    CHECK(tile_note(b, 7, RUN | ERR | NEW, 38.0) == TILE_FX_SHAKE);
    CHECK(tile_note(b, 7, 0, 40.0) == TILE_FX_NONE);
    CHECK(tile_note(b, 7, WAIT | REV, 42.0) == TILE_FX_POP);   /* (waiting plays nothing: the review's pop) */
    CHECK(tile_note(b, 7, 0, 44.0) == TILE_FX_NONE);
    /* another key keeps its own */
    CHECK(tile_note(b, 8, 0, 27.0) == TILE_FX_NONE && tile_note(b, 8, ERR, 29.0) == TILE_FX_SHAKE);
    CHECK(tile_fx_now(b, 7, 41.0, &t) == TILE_FX_NONE);
    /* forgotten: seen afresh next time */
    tile_forget(b, 8);
    CHECK(tile_note(b, 8, WAIT, 40.0) == TILE_FX_NONE);
    /* full: a new one is not remembered and never animates; the ones in keep theirs */
    for (int64_t k = 100; b->n < TILE_KEYS; k++) tile_note(b, k, 0, 50.0);
    CHECK(tile_note(b, 99999, 0, 50.0) == TILE_FX_NONE && tile_note(b, 99999, WAIT, 60.0) == TILE_FX_NONE);
    CHECK(tile_note(b, 7, ERR, 60.0) == TILE_FX_SHAKE);
    free(b);

    /* the running light (12-10): late in the hour, the outline growing 188 -> 284 a point a frame (the Dock magnifying
     * a tile) moves it along with the outline, never more than a few points a frame; the two passes (outlines 8 apart)
     * stay at the same share of the way */
    double clock = 3500.0;
    float was = tile_beam_along(clock, 4.8, 188), most = 0;
    for (int i = 1; i <= 96; i++) {
        float per = 188.0f + (float)i, at = tile_beam_along(clock + i / 120.0, 4.8, per);
        float step = fabsf(at - was);
        if (step > per / 2) step = per - step;   /* (round the corner of the lap) */
        if (step > most) most = step;
        was = at;
        CHECK(fabsf(at / per - tile_beam_along(clock + i / 120.0, 4.8, per + 8) / (per + 8)) < 1e-4f);
    }
    CHECK(most < 3.0f);
    CHECK(tile_beam_along(3600.0, 4.8, 188) < 0.01f || tile_beam_along(3600.0, 4.8, 188) > 187.99f);   /* the hour: a whole lap */
    CHECK(tile_beam_along(1.2, 4.8, 200) > 49.99f && tile_beam_along(1.2, 4.8, 200) < 50.01f);
    CHECK(tile_beam_along(1.0, 0, 200) == 0);
}
