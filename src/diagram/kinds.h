/* The kinds' builders (mermaid.c calls them): each parses its source and lays it out into the scene. */
#ifndef YC_DIAGRAM_KINDS_H
#define YC_DIAGRAM_KINDS_H
#include "diagram/scene.h"
#include "diagram/dparse.h"

typedef bool (*yc_dkind_fn)(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_flowchart(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_sequence(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_class(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_state(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_er(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_gantt(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_pie(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_journey(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_timeline(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_git(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);
bool yc_dg_mindmap(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *s);

/* sizes shared by the kinds, in points */
#define YC_DG_WRAP 200.0f       /* a node's text wraps past this */
#define YC_DG_LABEL_WRAP 160.0f /* an edge's label */

/* a box's size for its text by shape (the shape's room around it), and the outline edges meet (layered.h) */
void yc_dg_shape_size(int shape, float tw, float th, float *w, float *h, int *bound);

#endif
