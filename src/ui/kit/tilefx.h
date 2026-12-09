/* A project tile's state and its one-shot animations (docs/design/product/project-dock.md "状态和动画", batch 14 D2),
 * without CUI: which state a project shows, and whether its change starts an animation now. kit_tile (kit.h) paints
 * from it. Pure (unit tested: tests/unit/test_tilefx.c). */
#ifndef YC_UI_TILEFX_H
#define YC_UI_TILEFX_H

#include <stdbool.h>
#include <stdint.h>

/* in rising priority: a project shows its highest */
enum { TILE_IDLE = 0, TILE_UNSEEN, TILE_RUNNING, TILE_REVIEW, TILE_ERROR, TILE_WAITING };
int tile_state(int running, int waiting, int review, int error, int unseen);

/* the one-shot animations a state starts when a project enters it */
enum { TILE_FX_NONE = 0, TILE_FX_BOUNCE, TILE_FX_SHAKE, TILE_FX_POP, TILE_FX_RIPPLE, TILE_FX_RING_IN };
#define TILE_FX_BOUNCE_S 0.8    /* two bounces */
#define TILE_FX_SHAKE_S 0.32
#define TILE_FX_POP_S 0.2
#define TILE_FX_RIPPLE_S 0.7
#define TILE_FX_RING_IN_S 0.2
#define TILE_QUIET_S 1.5        /* a project's state changing again within this: no animation (back and forth flickers) */
#define TILE_KEYS 256           /* projects remembered (UI_DOCK_PROJECTS); past it a new one is not, and never animates */

typedef struct { int64_t key; int state; double changed; int fx; double fx_at; } tile_mem;
typedef struct { tile_mem m[TILE_KEYS]; int n; } tile_book;

/* this frame's state of `key`: remembered; the animation it starts now, TILE_FX_NONE when none (first seen: never) */
int tile_note(tile_book *b, int64_t key, int state, double now);
/* its running animation and how far it is, 0..1; TILE_FX_NONE when none (ended ones cleared) */
int tile_fx_now(tile_book *b, int64_t key, double now, float *t);
void tile_forget(tile_book *b, int64_t key);   /* the project went */
double tile_fx_length(int fx);

#endif
