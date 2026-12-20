/* The kinds' builders (mermaid.c calls them): each parses its source and lays it out into the scene. */
#ifndef YB_DIAGRAM_KINDS_H
#define YB_DIAGRAM_KINDS_H
#include "diagram/scene.h"
#include "diagram/dparse.h"

typedef bool (*yb_dkind_fn)(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_flowchart(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_sequence(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_class(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_state(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_er(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_gantt(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_pie(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_journey(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_timeline(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_git(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);
bool yb_dg_mindmap(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *s);

/* sizes shared by the kinds, in points */
#define YB_DG_WRAP 200.0f       /* a node's text wraps past this */
#define YB_DG_LABEL_WRAP 160.0f /* an edge's label */

/* a box's size for its text by shape (the shape's room around it), and the outline edges meet (layered.h) */
void yb_dg_shape_size(int shape, float tw, float th, float *w, float *h, int *bound);

#endif
