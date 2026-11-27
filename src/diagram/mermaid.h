/* Mermaid diagrams (```mermaid in Markdown) as scenes to draw: the kind told by its first line, then
 * parsed and laid out (each kind in its own file of this layer). The common kinds: flowchart (graph),
 * sequenceDiagram, classDiagram, stateDiagram(-v2), erDiagram, gantt, pie, journey, timeline, gitGraph
 * and mindmap. Others (and a source that does not parse) give false: shown as code. */
#ifndef YC_DIAGRAM_MERMAID_H
#define YC_DIAGRAM_MERMAID_H
#include "diagram/scene.h"

enum {
    YC_MERMAID_NONE = 0, YC_MERMAID_FLOWCHART, YC_MERMAID_SEQUENCE, YC_MERMAID_CLASS, YC_MERMAID_STATE, YC_MERMAID_ER,
    YC_MERMAID_GANTT, YC_MERMAID_PIE, YC_MERMAID_JOURNEY, YC_MERMAID_TIMELINE, YC_MERMAID_GIT, YC_MERMAID_MINDMAP
};

int yc_mermaid_kind(const char *code, size_t n);   /* YC_MERMAID_*, from the first line with text */
/* the scene of a diagram (out cleared first); false: not a kind drawn here, or nothing in it */
bool yc_mermaid_build(const char *code, size_t n, yc_dmeasure measure, void *user, yc_dscene *out);

#endif
