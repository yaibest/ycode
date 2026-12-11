/* A project tile's state and its one-shot animations (docs/design/product/project-dock.md "状态和动画", batch 14 D2),
 * without CUI: which state a project shows, and whether its change starts an animation now. kit_tile (kit.h) paints
 * from it. Pure (unit tested: tests/unit/test_tilefx.c). */
#ifndef YC_UI_TILEFX_H
#define YC_UI_TILEFX_H

#include <stdbool.h>
#include <stdint.h>

/* in rising priority: the most pressing of a project's (the status bar handle's dot, its "+N"). 12-11: an error above
 * waiting; "done, not seen" is gone into "to review" (a turn ended, not looked at, with or without changes) */
enum { TILE_IDLE = 0, TILE_RUNNING, TILE_REVIEW, TILE_WAITING, TILE_ERROR, TILE_STATES };
int tile_state(int running, int waiting, int review, int error);

/* 12-11: what a tile shows, in three places of its own, so one does not hide another (a thread running while another
 * waits to be reviewed showed only the review): running (the light round its outline), an ask in its top corner
 * (an error over waiting) and to review in its bottom corner. A set of TILE_BIT(state) */
#define TILE_BIT(state) (1u << (state))
#define TILE_ASKS (TILE_BIT(TILE_WAITING) | TILE_BIT(TILE_ERROR))
#define TILE_RESULTS TILE_BIT(TILE_REVIEW)
unsigned tile_parts(int running, int waiting, int review, int error);
int tile_top(unsigned parts);   /* its most pressing, TILE_IDLE for none */

/* the one-shot animations a state starts when a project enters it */
/* (12-11: waiting none, its badge just appears: the bounce was too much) */
enum { TILE_FX_NONE = 0, TILE_FX_SHAKE, TILE_FX_POP, TILE_FX_RING_IN };
#define TILE_FX_SHAKE_S 0.32
#define TILE_FX_POP_S 0.2
#define TILE_FX_RING_IN_S 0.2
#define TILE_QUIET_S 1.5        /* a project's parts changing again within this: no animation (back and forth flickers) */
#define TILE_KEYS 256           /* projects remembered (UI_DOCK_PROJECTS); past it a new one is not, and never animates */

typedef struct { int64_t key; unsigned parts; double changed; int fx; double fx_at; } tile_mem;
typedef struct { tile_mem m[TILE_KEYS]; int n; } tile_book;

/* this frame's parts of `key`: remembered; the animation a part coming on starts now (the most pressing of those that
 * came on together and play one), TILE_FX_NONE when none (first seen: never; parts only going: none) */
int tile_note(tile_book *b, int64_t key, unsigned parts, double now);
/* its running animation and how far it is, 0..1; TILE_FX_NONE when none (ended ones cleared) */
int tile_fx_now(tile_book *b, int64_t key, double now, float *t);
void tile_forget(tile_book *b, int64_t key);   /* the project went */
double tile_fx_length(int fx);

/* where the running light is on an outline `per` round (points from its top left, clockwise) at clock t: a lap every
 * `lap` seconds, as a share of the way round, so an outline growing or shrinking (the Dock magnifying a tile, the
 * composer growing a line) carries the light along with it. (12-10: it was t * speed mod per, and with per changing
 * every frame the light leapt about it: t * speed is hundreds of laps, each per changed moving it by that many.) The
 * tiles' ring and the composer's glow (kit_glow_paint) */
float tile_beam_along(double t, double lap, float per);

#endif
