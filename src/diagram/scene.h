/* A diagram as things to draw (diagram layer: no drawing here, views/diagram.c paints it): boxes in a
 * shape with text, lines with ends, free text, pie wedges, in points from the scene's top left. Every
 * Mermaid kind (mermaid.c) is parsed and laid out into one. Bounded: past the pools a diagram is cut
 * (scene.cut), never grown. The text's size comes from the caller (yb_dmeasure), who draws it the same. */
#ifndef YB_DIAGRAM_SCENE_H
#define YB_DIAGRAM_SCENE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YB_DS_ITEMS 4096
#define YB_DS_POINTS 16384
#define YB_DS_TEXT (64u << 10)

enum { YB_DI_BOX = 1, YB_DI_LINE, YB_DI_TEXT, YB_DI_WEDGE };
/* box shapes */
enum {
    YB_DS_RECT = 0, YB_DS_ROUND, YB_DS_STADIUM, YB_DS_CIRCLE, YB_DS_DCIRCLE, YB_DS_DIAMOND, YB_DS_HEXAGON, YB_DS_CYLINDER,
    YB_DS_SUBROUTINE, YB_DS_PARALLEL, YB_DS_PARALLEL_ALT, YB_DS_TRAPEZOID, YB_DS_TRAPEZOID_ALT, YB_DS_ASYM, YB_DS_DOT,
    YB_DS_BULLSEYE, YB_DS_BAR, YB_DS_NOTE, YB_DS_ACTOR, YB_DS_UNDERLINE, YB_DS_PLAIN
};
/* colors, as roles the painter maps to the theme */
enum {
    YB_DC_NONE = 0, YB_DC_NODE, YB_DC_CLUSTER, YB_DC_NOTE, YB_DC_ACCENT, YB_DC_MUTED, YB_DC_CRIT, YB_DC_DONE, YB_DC_ACTIVE,
    YB_DC_LINE, YB_DC_TEXT, YB_DC_BG, YB_DC_GRID, YB_DC_ON_ACCENT, YB_DC_TEXT_MUTED, YB_DC_PAL = 32, YB_DC_SOLID = 64   /* PAL + k: the k-th hue as a tint; SOLID + k: as it is */
};
/* text roles: size and weight */
enum { YB_DT_NORMAL = 0, YB_DT_BOLD, YB_DT_TITLE, YB_DT_SMALL };
enum { YB_DA_LEFT = 0, YB_DA_CENTER, YB_DA_RIGHT };
/* a line's ends */
enum {
    YB_DE_NONE = 0, YB_DE_ARROW, YB_DE_OPEN, YB_DE_TRIANGLE, YB_DE_DIAMOND, YB_DE_DIAMOND_O, YB_DE_CIRCLE, YB_DE_CROSS,
    YB_DE_ER_ONE, YB_DE_ER_ZERO_ONE, YB_DE_ER_MANY, YB_DE_ER_ZERO_MANY, YB_DE_HALF
};

typedef struct {
    uint8_t kind;          /* YC_DI_* */
    uint8_t shape;         /* a box's */
    uint8_t fill, stroke;  /* YC_DC_*: a box's fill and border, a line's color, a text's color, a wedge's fill */
    uint8_t role, align;   /* text: YC_DT_*, YC_DA_* */
    uint8_t end0, end1;    /* a line's ends: YC_DE_* */
    uint8_t dashed, thick, curve, bold_border;   /* a line dotted, thick; curve 1: smooth through its points, 2: its 4 points a cubic Bezier's; a box's border */
    uint8_t tcolor;        /* a box's text color, YC_DC_*; 0: the text's */
    float x, y, w, h;      /* a box or a text's box; a wedge: center x, y, radius w, (h unused) */
    float a0, a1;          /* a wedge's angles (radians, from 12 o'clock clockwise) */
    float wrap;            /* the width the text was measured to wrap at, 0 none */
    int text, len;         /* into the scene's text, -1 none */
    int pts, npts;         /* a line's points (x, y pairs) into the scene's points */
} yb_ditem;

typedef struct {
    yb_ditem item[YB_DS_ITEMS];
    int n;
    float pt[YB_DS_POINTS * 2];
    int npt;
    char text[YB_DS_TEXT];
    size_t ntext;
    float width, height;
    bool cut;
} yb_dscene;

/* the size text takes, wrapped at `wrap` (0: only at its line breaks) */
typedef void (*yb_dmeasure)(void *user, const char *s, int n, int role, float wrap, float *w, float *h);

void yb_ds_init(yb_dscene *s);
int yb_ds_text_keep(yb_dscene *s, const char *t, int n);   /* into the scene's text: its offset, -1 cut */
int yb_ds_box(yb_dscene *s, int shape, float x, float y, float w, float h, int fill, int stroke, const char *t, int n, int role, float wrap);
int yb_ds_text(yb_dscene *s, float x, float y, float w, float h, const char *t, int n, int role, int align, int color);
int yb_ds_line(yb_dscene *s, const float *xy, int npts, int color, bool dashed, bool thick, int end0, int end1, int curve);
int yb_ds_wedge(yb_dscene *s, float cx, float cy, float r, float a0, float a1, int fill);
/* the scene's size from what is in it, all moved to start at (margin, margin) */
void yb_ds_finish(yb_dscene *s, float margin);

#endif
