/* ui/views/dockdrop.c: every line of the drag table (docs/design/product/spaces.md SP5) */
#include "unit.h"
#include "ui/views/dockdrop.h"

/* the bottom Dock: spaces 1, 2; projects 11, 12, 13 in none; tiles 40 wide, 8 apart, from x 100, y 500. The grid of 1
 * (projects 21..24, two rows of three, cells of 90 x 98) at 80,250 */
static drop_tile T[16];
static drop_in I;

static void setup(int64_t dragged) {
    int n = 0;
    float x = 100;
    for (int i = 0; i < 2; i++, x += 48) T[n++] = (drop_tile){ DT_SPACE, 1 + i, 1 + i, { x, 500, 40, 40 } };
    x += 9;   /* the line between */
    for (int i = 0; i < 3; i++, x += 48) T[n++] = (drop_tile){ DT_PROJECT, 11 + i, 0, { x, 500, 40, 40 } };
    for (int i = 0; i < 4; i++) T[n++] = (drop_tile){ DT_CELL, 21 + i, 1, { 90 + 90.0f * (float)(i % 3), 290 + 98.0f * (float)(i / 3), 90, 98 } };
    I = (drop_in){ .t = T, .n = n, .dock = { 90, 470, 320, 80 }, .grid = { 80, 250, 290, 250 - 14 }, .grid_space = 1, .merge = true, .id = dragged };
}

static drop_out at(float x, float y, double rested) {   /* there, having rested that long */
    I.x = x; I.y = y; I.rest_on = 0; I.rested = 0;
    drop_out o = dock_drop(&I);
    I.rest_on = o.on; I.rested = rested;
    return dock_drop(&I);
}

void test_dockdrop(void) {
    drop_out o;
    setup(12);
    /* a space's tile: at once, rested */
    o = at(120, 520, 0.1);
    CHECK(o.kind == DROP_INTO && o.space == 1);
    o = at(168, 520, 0.6);
    CHECK(o.kind == DROP_OPEN && o.space == 2);
    /* between two spaces' tiles: nothing takes a project; right of the last: the first of those in none */
    o = at(144, 520, 1);
    CHECK(o.kind == DROP_NONE);
    o = at(193, 520, 1);
    CHECK(o.kind == DROP_ORDER && o.space == 0 && o.before == 11);
    /* another in none: its edges, its middle at once and rested */
    float t11 = 205, t13 = 301;
    o = at(t11 + 4, 520, 1);
    CHECK(o.kind == DROP_ORDER && o.space == 0 && o.before == 11);
    o = at(t11 + 36, 520, 1);
    CHECK(o.kind == DROP_ORDER && o.before == 13);              /* after 11: before 13 (12 is the one dragged) */
    o = at(t11 + 20, 520, 0.2);
    CHECK(o.kind == DROP_WAIT && o.over == 11 && o.before == 11);
    o = at(t13 + 20, 520, 0.2);
    CHECK(o.kind == DROP_WAIT && o.before == 0);                /* its place taken: the last */
    o = at(t13 + 20, 520, 0.6);
    CHECK(o.kind == DROP_MERGE && o.over == 13);
    CHECK(at(t11 + 48 + 20, 520, 1).kind == DROP_KEEP);         /* its own place */
    o = at(t13 + 60, 520, 1);                                   /* past the last (the "+") */
    CHECK(o.kind == DROP_ORDER && o.space == 0 && o.before == 0);
    /* rested on another before: the time does not count here */
    I.x = t13 + 20; I.y = 520; I.rest_on = 12345; I.rested = 9;
    CHECK(dock_drop(&I).kind == DROP_WAIT);
    /* into the grid: before the cell it is on; past the last: last */
    o = at(90 + 90 + 45, 330, 0);
    CHECK(o.kind == DROP_ORDER && o.space == 1 && o.before == 22);
    o = at(320, 420, 0);
    CHECK(o.kind == DROP_ORDER && o.space == 1 && o.before == 0);
    CHECK(at(600, 100, 1).kind == DROP_NONE);                   /* elsewhere */
    I.merge = false;                                            /* no room for one more: only the order */
    o = at(t13 + 20, 520, 1);
    CHECK(o.kind == DROP_ORDER && o.before == 0);

    setup(22);   /* from the grid */
    o = at(90 + 180 + 45, 330, 0);
    CHECK(o.kind == DROP_ORDER && o.space == 1 && o.before == 24);   /* 23's place: 23 goes back one */
    o = at(90 + 45, 330, 0);
    CHECK(o.kind == DROP_ORDER && o.before == 21);
    CHECK(at(90 + 90 + 45, 330, 0).kind == DROP_KEEP);
    CHECK(at(320, 420, 0).kind == DROP_KEEP);                   /* past the last, in its own space: as it is */
    o = at(t11 + 4, 520, 0);                                    /* out of the space */
    CHECK(o.kind == DROP_ORDER && o.space == 0 && o.before == 11);
    o = at(168, 520, 0);                                        /* to another */
    CHECK(o.kind == DROP_INTO && o.space == 2);
    o = at(t11 + 20, 520, 1);
    CHECK(o.kind == DROP_MERGE && o.over == 11);

    setup(1);    /* a space's tile */
    I.space = true;
    o = at(168, 520, 0);
    CHECK(o.kind == DROP_SPACES && o.before == 0);
    CHECK(at(120, 520, 0).kind == DROP_KEEP && at(t11 + 20, 520, 1).kind == DROP_KEEP && at(120, 330, 1).kind == DROP_NONE);
    I.id = 2;
    o = at(120, 520, 0);
    CHECK(o.kind == DROP_SPACES && o.before == 1);

    /* one space at a time, in the rail: the switch at the top, the shown space's projects under it */
    drop_tile v[4] = { { DT_SWITCH, 7, 7, { 10, 40, 34, 34 } }, { DT_PROJECT, 31, 7, { 10, 100, 34, 34 } }, { DT_PROJECT, 32, 7, { 10, 146, 34, 34 } },
                       { DT_PROJECT, 33, 7, { 10, 192, 34, 34 } } };
    I = (drop_in){ .t = v, .n = 4, .vertical = true, .dock = { 0, 30, 52, 600 }, .dock_space = 7, .id = 31 };
    o = at(27, 163, 1);
    CHECK(o.kind == DROP_ORDER && o.space == 7 && o.before == 33);
    CHECK(at(27, 57, 0.1).kind == DROP_NONE && at(27, 57, 0.6).kind == DROP_LIST);
    o = at(27, 500, 0);
    CHECK(o.kind == DROP_ORDER && o.space == 7 && o.before == 0);
    drop_tile w[6];
    for (int i = 0; i < 4; i++) w[i] = v[i];
    w[4] = (drop_tile){ DT_SPACE, 8, 8, { 70, 60, 200, 28 } };   /* the list's rows */
    w[5] = (drop_tile){ DT_SPACE, 7, 7, { 70, 88, 200, 28 } };
    I.t = w; I.n = 6; I.grid = (cui_rect){ 60, 50, 220, 80 }; I.grid_space = 0;
    o = at(150, 70, 0);
    CHECK(o.kind == DROP_INTO && o.space == 8);
    CHECK(at(150, 55, 0).kind == DROP_NONE);
    /* no tile at all; a tile of no size */
    I.n = 0; I.grid.w = 0;
    o = at(27, 100, 0);
    CHECK(o.kind == DROP_ORDER && o.space == 7);
}
