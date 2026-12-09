/* A project tile's state and one-shot animations (ui/kit/tilefx.c, batch 14 D2; docs/design/product/project-dock.md). */
#include "unit.h"
#include "ui/kit/tilefx.h"
#include <stdlib.h>

void test_tilefx(void) {
    /* the highest wins: waiting > error > review > running > not seen > idle */
    CHECK(tile_state(0, 0, 0, 0, 0) == TILE_IDLE);
    CHECK(tile_state(0, 0, 0, 0, 2) == TILE_UNSEEN);
    CHECK(tile_state(1, 0, 0, 0, 2) == TILE_RUNNING);
    CHECK(tile_state(1, 0, 1, 0, 2) == TILE_REVIEW);
    CHECK(tile_state(1, 0, 1, 1, 2) == TILE_ERROR);
    CHECK(tile_state(1, 3, 1, 1, 2) == TILE_WAITING);

    tile_book *b = calloc(1, sizeof *b);
    float t;
    /* first seen: no animation, whatever its state */
    CHECK(tile_note(b, 7, TILE_WAITING, 10.0) == TILE_FX_NONE);
    CHECK(tile_fx_now(b, 7, 10.0, &t) == TILE_FX_NONE);
    /* the same state again: nothing; a change: its animation, running for its length */
    CHECK(tile_note(b, 7, TILE_WAITING, 12.0) == TILE_FX_NONE);
    CHECK(tile_note(b, 7, TILE_RUNNING, 12.0) == TILE_FX_RING_IN);
    CHECK(tile_note(b, 7, TILE_WAITING, 14.0) == TILE_FX_BOUNCE);
    CHECK(tile_fx_now(b, 7, 14.4, &t) == TILE_FX_BOUNCE && t > 0.45f && t < 0.55f);
    CHECK(tile_fx_now(b, 7, 14.0 + TILE_FX_BOUNCE_S, &t) == TILE_FX_NONE && t == 0);   /* ended: cleared */
    /* back and forth within TILE_QUIET_S: no animation, only the first */
    CHECK(tile_note(b, 7, TILE_ERROR, 20.0) == TILE_FX_SHAKE);
    CHECK(tile_note(b, 7, TILE_REVIEW, 20.5) == TILE_FX_NONE);
    CHECK(tile_note(b, 7, TILE_UNSEEN, 21.0) == TILE_FX_NONE);
    CHECK(tile_note(b, 7, TILE_REVIEW, 23.0) == TILE_FX_POP);
    CHECK(tile_note(b, 7, TILE_UNSEEN, 25.0) == TILE_FX_RIPPLE);
    CHECK(tile_note(b, 7, TILE_IDLE, 27.0) == TILE_FX_NONE);   /* idle: none */
    /* another key keeps its own */
    CHECK(tile_note(b, 8, TILE_IDLE, 27.0) == TILE_FX_NONE && tile_note(b, 8, TILE_ERROR, 29.0) == TILE_FX_SHAKE);
    CHECK(tile_fx_now(b, 7, 29.0, &t) == TILE_FX_NONE);
    /* forgotten: seen afresh next time */
    tile_forget(b, 8);
    CHECK(tile_note(b, 8, TILE_WAITING, 40.0) == TILE_FX_NONE);
    /* full: a new one is not remembered and never animates; the ones in keep theirs */
    for (int64_t k = 100; b->n < TILE_KEYS; k++) tile_note(b, k, TILE_IDLE, 50.0);
    CHECK(tile_note(b, 99999, TILE_IDLE, 50.0) == TILE_FX_NONE && tile_note(b, 99999, TILE_WAITING, 60.0) == TILE_FX_NONE);
    CHECK(tile_note(b, 7, TILE_WAITING, 60.0) == TILE_FX_BOUNCE);
    free(b);
}
