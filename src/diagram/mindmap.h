/* Mermaid mind maps (```mermaid with "mindmap" first): the tree its indentation makes, and a layout of
 * it, the root in the middle and its branches to either side. A pure library (diagram layer): no files,
 * no threads, no drawing; the text's size comes from the caller (yb_mm_measure). The source is
 * untrusted (a Markdown file, an agent's reply): bounded, any bytes taken (tests/fuzz/fuzz_mindmap.c). */
#ifndef YB_DIAGRAM_MINDMAP_H
#define YB_DIAGRAM_MINDMAP_H
#include <stdbool.h>
#include <stddef.h>

#define YB_MM_NODES 512          /* more: the rest is left out (m->cut says so) */
#define YB_MM_DEPTH 16           /* deeper: hung on the node at this depth */
#define YB_MM_TEXT (32u << 10)   /* the nodes' text, all of it; past it a node keeps a cut text */

/* a node's shape as Mermaid writes it: text, [text], (text), ((text)), ))text((, )text(, {{text}} */
enum { YB_MM_PLAIN = 0, YB_MM_SQUARE, YB_MM_ROUNDED, YB_MM_CIRCLE, YB_MM_BANG, YB_MM_CLOUD, YB_MM_HEXAGON };

typedef struct {
    int parent;          /* -1 the root */
    int depth;           /* 0 the root */
    int shape;           /* YC_MM_* */
    int branch;          /* which of the root's children it is under, -1 the root */
    int side;            /* +1 right of the root, -1 left, 0 the root */
    const char *text;    /* in the map's own text: <br> as '\n', quotes and backticks taken off; not NUL ended */
    int len;
    float x, y, w, h;    /* after yb_mindmap_layout: its box, from the map's top left */
} yb_mm_node;

typedef struct {
    yb_mm_node n[YB_MM_NODES];
    int count;
    bool cut;            /* nodes or text left out */
    float width, height; /* the whole map, after the layout */
    size_t used;
    char text[YB_MM_TEXT];
} yb_mindmap;

/* the first line with text (comments and a --- front matter skipped) says "mindmap" */
bool yb_mindmap_is(const char *code, size_t n);
/* the nodes of a mind map's source; false when it is not one or has no node */
bool yb_mindmap_parse(const char *code, size_t n, yb_mindmap *m);

/* a node's text as drawn at depth `depth`: its width and height */
typedef void (*yb_mm_measure)(void *user, const char *text, int len, int depth, float *w, float *h);
/* the boxes: each child gap_x beside its parent, siblings gap_y apart, the root's children shared
 * between its two sides by their height; then the whole moved to start at (0, 0) */
void yb_mindmap_layout(yb_mindmap *m, yb_mm_measure measure, void *user, float gap_x, float gap_y);

#endif
