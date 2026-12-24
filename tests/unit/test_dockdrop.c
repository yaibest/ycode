/* ui/views/dockdrop.c: where something dragged in the Dock goes (docs/design/product/spaces.md SP5) */
#include "unit.h"
#include "ui/views/dockdrop.h"

/* the panel at 100,300, 600 wide: space 1 (projects 21..24, two lines of three cells 180 x 34), space 2 (31), space 3
 * empty, the projects in none (11, 12); under them the box for a new space */
static drop_tile T[24];
static drop_in I;

static void cell(int *n, int64_t id, int64_t space, int col, float y) { T[(*n)++] = (drop_tile){ DT_CELL, id, space, { 220 + 182.0f * (float)col, y, 180, 34 } }; }

static void panel(int64_t dragged) {
    int n = 0;
    T[n++] = (drop_tile){ DT_ROW, 1, 1, { 100, 300, 600, 79 } };
    T[n++] = (drop_tile){ DT_HEAD, 1, 1, { 108, 300, 108, 34 } };
    for (int i = 0; i < 4; i++) cell(&n, 21 + i, 1, i % 3, 300 + 36.0f * (float)(i / 3));
    T[n++] = (drop_tile){ DT_ROW, 2, 2, { 100, 379, 600, 43 } };
    cell(&n, 31, 2, 0, 379);
    T[n++] = (drop_tile){ DT_ROW, 3, 3, { 100, 422, 600, 43 } };
    T[n++] = (drop_tile){ DT_ROW, 0, 0, { 100, 465, 600, 34 } };
    cell(&n, 11, 0, 0, 465);
    cell(&n, 12, 0, 1, 465);
    T[n++] = (drop_tile){ DT_NEW, 0, 0, { 110, 506, 580, 30 } };
    I = (drop_in){ .t = T, .n = n, .panel = true, .dock = { 100, 292, 600, 250 }, .id = dragged };
}

static drop_out at(float x, float y) { I.x = x; I.y = y; return dock_drop(&I); }

#define IS(o, k, s, b) ((o).kind == (k) && (o).space == (s) && (o).before == (b))

void test_dockdrop(void) {
    drop_out o;
    panel(12);   /* a project in none */
    o = at(230, 310); CHECK(IS(o, DROP_ORDER, 1, 21));            /* on a cell of another row: before it */
    o = at(410, 310); CHECK(IS(o, DROP_ORDER, 1, 22));
    o = at(500, 345); CHECK(IS(o, DROP_ORDER, 1, 0));             /* the empty part of a row, its name: last */
    o = at(120, 310); CHECK(IS(o, DROP_ORDER, 1, 0));
    o = at(400, 440); CHECK(IS(o, DROP_ORDER, 3, 0));             /* an empty space */
    o = at(230, 480); CHECK(IS(o, DROP_ORDER, 0, 11));            /* its own row: the others shift to the place it leaves */
    CHECK(at(410, 480).kind == DROP_KEEP);                        /* its own place; the rest of its own row */
    CHECK(at(650, 480).kind == DROP_KEEP);
    CHECK(at(300, 520).kind == DROP_NEW);
    CHECK(at(300, 296).kind == DROP_KEEP);                        /* the panel's edge */
    CHECK(at(300, 100).kind == DROP_NONE && at(90, 310).kind == DROP_NONE);
    panel(21);   /* the first of four */
    o = at(410, 310); CHECK(IS(o, DROP_ORDER, 1, 23));            /* 22's place: 22 goes back one */
    o = at(230, 345); CHECK(IS(o, DROP_ORDER, 1, 0));             /* the last one's */
    panel(24);
    o = at(410, 310); CHECK(IS(o, DROP_ORDER, 1, 22));
    panel(77);   /* one with no cell shown (its row folded) */
    o = at(230, 390); CHECK(IS(o, DROP_ORDER, 2, 31));

    panel(2);    /* a space, by its name: past another's middle */
    I.space = true;
    CHECK(at(120, 350).kind == DROP_KEEP);                        /* over the high row above, its lower half: not yet */
    o = at(120, 320); CHECK(IS(o, DROP_SPACES, 0, 1));
    CHECK(at(120, 430).kind == DROP_KEEP);
    o = at(120, 460); CHECK(IS(o, DROP_SPACES, 0, 0));            /* past the last space's middle */
    CHECK(at(120, 390).kind == DROP_KEEP && at(120, 480).kind == DROP_KEEP && at(300, 520).kind == DROP_KEEP);   /* itself; the ones in none stay last; a box is for projects */
    CHECK(at(120, 100).kind == DROP_NONE);

    /* the strip, across: 40 wide, 8 apart: 5, 6, 7 */
    drop_tile s[3];
    for (int i = 0; i < 3; i++) s[i] = (drop_tile){ DT_PROJECT, 5 + i, 0, { 100 + 48.0f * (float)i, 500, 40, 40 } };
    I = (drop_in){ .t = s, .n = 3, .dock = { 90, 470, 200, 80 }, .id = 5 };
    CHECK(at(120, 520).kind == DROP_KEEP);
    o = at(168, 520); CHECK(IS(o, DROP_ORDER, DROP_NO_SPACE, 7));
    o = at(280, 480); CHECK(IS(o, DROP_ORDER, DROP_NO_SPACE, 0)); /* past the last one: its place */
    I.id = 7;
    o = at(95, 520); CHECK(IS(o, DROP_ORDER, DROP_NO_SPACE, 5));
    CHECK(at(300, 520).kind == DROP_NONE);
    /* down, the rail */
    for (int i = 0; i < 3; i++) s[i].r = (cui_rect){ 9, 40 + 46.0f * (float)i, 34, 34 };
    I.vertical = true; I.dock = (cui_rect){ 0, 30, 76, 600 };
    o = at(26, 100); CHECK(IS(o, DROP_ORDER, DROP_NO_SPACE, 6));
    I.n = 0;
    CHECK(at(26, 100).kind == DROP_KEEP);                         /* nothing there */
}
