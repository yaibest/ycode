/* A diagram as things to draw (diagram layer: no drawing here, views/diagram.c paints it): boxes in a
 * shape with text, lines with ends, free text, pie wedges, in points from the scene's top left. Every
 * Mermaid kind (mermaid.c) is parsed and laid out into one. Bounded: past the pools a diagram is cut
 * (scene.cut), never grown. The text's size comes from the caller (yc_dmeasure), who draws it the same. */
#ifndef YC_DIAGRAM_SCENE_H
#define YC_DIAGRAM_SCENE_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_DS_ITEMS 4096
#define YC_DS_POINTS 16384
#define YC_DS_TEXT (64u << 10)

enum { YC_DI_BOX = 1, YC_DI_LINE, YC_DI_TEXT, YC_DI_WEDGE };
/* box shapes */
enum {
    YC_DS_RECT = 0, YC_DS_ROUND, YC_DS_STADIUM, YC_DS_CIRCLE, YC_DS_DCIRCLE, YC_DS_DIAMOND, YC_DS_HEXAGON, YC_DS_CYLINDER,
    YC_DS_SUBROUTINE, YC_DS_PARALLEL, YC_DS_PARALLEL_ALT, YC_DS_TRAPEZOID, YC_DS_TRAPEZOID_ALT, YC_DS_ASYM, YC_DS_DOT,
    YC_DS_BULLSEYE, YC_DS_BAR, YC_DS_NOTE, YC_DS_ACTOR, YC_DS_UNDERLINE, YC_DS_PLAIN
};
/* colors, as roles the painter maps to the theme */
enum {
    YC_DC_NONE = 0, YC_DC_NODE, YC_DC_CLUSTER, YC_DC_NOTE, YC_DC_ACCENT, YC_DC_MUTED, YC_DC_CRIT, YC_DC_DONE, YC_DC_ACTIVE,
    YC_DC_LINE, YC_DC_TEXT, YC_DC_BG, YC_DC_GRID, YC_DC_ON_ACCENT, YC_DC_TEXT_MUTED, YC_DC_PAL = 32, YC_DC_SOLID = 64   /* PAL + k: the k-th hue as a tint; SOLID + k: as it is */
};
/* text roles: size and weight */
enum { YC_DT_NORMAL = 0, YC_DT_BOLD, YC_DT_TITLE, YC_DT_SMALL };
enum { YC_DA_LEFT = 0, YC_DA_CENTER, YC_DA_RIGHT };
/* a line's ends */
enum {
    YC_DE_NONE = 0, YC_DE_ARROW, YC_DE_OPEN, YC_DE_TRIANGLE, YC_DE_DIAMOND, YC_DE_DIAMOND_O, YC_DE_CIRCLE, YC_DE_CROSS,
    YC_DE_ER_ONE, YC_DE_ER_ZERO_ONE, YC_DE_ER_MANY, YC_DE_ER_ZERO_MANY, YC_DE_HALF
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
} yc_ditem;

typedef struct {
    yc_ditem item[YC_DS_ITEMS];
    int n;
    float pt[YC_DS_POINTS * 2];
    int npt;
    char text[YC_DS_TEXT];
    size_t ntext;
    float width, height;
    bool cut;
} yc_dscene;

/* the size text takes, wrapped at `wrap` (0: only at its line breaks) */
typedef void (*yc_dmeasure)(void *user, const char *s, int n, int role, float wrap, float *w, float *h);

void yc_ds_init(yc_dscene *s);
int yc_ds_text_keep(yc_dscene *s, const char *t, int n);   /* into the scene's text: its offset, -1 cut */
int yc_ds_box(yc_dscene *s, int shape, float x, float y, float w, float h, int fill, int stroke, const char *t, int n, int role, float wrap);
int yc_ds_text(yc_dscene *s, float x, float y, float w, float h, const char *t, int n, int role, int align, int color);
int yc_ds_line(yc_dscene *s, const float *xy, int npts, int color, bool dashed, bool thick, int end0, int end1, int curve);
int yc_ds_wedge(yc_dscene *s, float cx, float cy, float r, float a0, float a1, int fill);
/* the scene's size from what is in it, all moved to start at (margin, margin) */
void yc_ds_finish(yc_dscene *s, float margin);

#endif
