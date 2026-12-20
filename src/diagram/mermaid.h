/* Mermaid diagrams (```mermaid in Markdown) as scenes to draw: the kind told by its first line, then
 * parsed and laid out (each kind in its own file of this layer). The common kinds: flowchart (graph),
 * sequenceDiagram, classDiagram, stateDiagram(-v2), erDiagram, gantt, pie, journey, timeline, gitGraph
 * and mindmap. Others (and a source that does not parse) give false: shown as code. */
#ifndef YB_DIAGRAM_MERMAID_H
#define YB_DIAGRAM_MERMAID_H
#include "diagram/scene.h"

enum {
    YB_MERMAID_NONE = 0, YB_MERMAID_FLOWCHART, YB_MERMAID_SEQUENCE, YB_MERMAID_CLASS, YB_MERMAID_STATE, YB_MERMAID_ER,
    YB_MERMAID_GANTT, YB_MERMAID_PIE, YB_MERMAID_JOURNEY, YB_MERMAID_TIMELINE, YB_MERMAID_GIT, YB_MERMAID_MINDMAP
};

int yb_mermaid_kind(const char *code, size_t n);   /* YC_MERMAID_*, from the first line with text */
/* the scene of a diagram (out cleared first); false: not a kind drawn here, or nothing in it */
bool yb_mermaid_build(const char *code, size_t n, yb_dmeasure measure, void *user, yb_dscene *out);

#endif
