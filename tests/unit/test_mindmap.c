/* Mermaid mind maps (diagram/mindmap.c): the tree by indentation, shapes, texts cleaned, and a layout
 * whose boxes do not overlap, the root's children on both sides. */
#include "unit.h"
#include "diagram/mindmap.h"
#include <stdlib.h>
#include <string.h>

static void measure(void *u, const char *t, int len, int depth, float *w, float *h) {
    (void)u;
    int lines = 1, cur = 0, widest = 0;
    for (int i = 0; i < len; i++) { if (t[i] == '\n') { lines++; cur = 0; } else if (++cur > widest) widest = cur; }
    *w = (float)widest * (depth == 0 ? 9 : 7);
    *h = (float)lines * 17;
}

static bool text_is(const yc_mm_node *n, const char *s) { return n->len == (int)strlen(s) && !memcmp(n->text, s, (size_t)n->len); }

static bool overlap(const yc_mm_node *a, const yc_mm_node *b) {
    return a->x < b->x + b->w - 0.01f && b->x < a->x + a->w - 0.01f && a->y < b->y + b->h - 0.01f && b->y < a->y + a->h - 0.01f;
}

void test_mindmap(void) {
    printf("mind maps: parsed, laid out without overlaps\n");
    static yc_mindmap m;
    const char *src =
        "%% a comment\n"
        "mindmap\n"
        "  root((mindmap))\n"
        "    Origins\n"
        "      Long history\n"
        "      ::icon(fa fa-book)\n"
        "      Popularisation\n"
        "        British popular psychology author Tony Buzan\n"
        "    Research\n"
        "      On effectiveness<br/>and features\n"
        "      id1[On Automatic creation]\n"
        "        Uses\n"
        "            Creative techniques\n"
        "            Strategic planning\n"
        "    Tools\n"
        "      Pen and paper:::urgent\n"
        "      id2{{Mermaid}}\n"
        "      id3))Bang((\n"
        "      id4)Cloud(\n"
        "      id5(\"`**Rounded**`\")\n";
    CHECK(yc_mindmap_is(src, strlen(src)));
    CHECK(!yc_mindmap_is("graph TD\n A-->B\n", 16));
    CHECK(yc_mindmap_is("---\ntitle: x\n---\nmindmap\n  a\n", 28));
    CHECK(yc_mindmap_parse(src, strlen(src), &m) && !m.cut);
    CHECK(m.count == 17);
    CHECK(text_is(&m.n[0], "mindmap") && m.n[0].shape == YC_MM_CIRCLE && m.n[0].parent == -1);
    CHECK(text_is(&m.n[1], "Origins") && m.n[1].depth == 1 && m.n[1].branch == 0);
    CHECK(text_is(&m.n[4], "British popular psychology author Tony Buzan") && m.n[4].depth == 3 && m.n[4].parent == 3 && m.n[4].branch == 0);
    CHECK(text_is(&m.n[6], "On effectiveness\nand features"));   /* <br/> a line break */
    CHECK(text_is(&m.n[7], "On Automatic creation") && m.n[7].shape == YC_MM_SQUARE);
    CHECK(m.n[9].parent == 8 && m.n[10].parent == 8);   /* deeper indented than "Uses": its children */
    CHECK(text_is(&m.n[12], "Pen and paper"));          /* :::classes off */
    CHECK(m.n[13].shape == YC_MM_HEXAGON && m.n[14].shape == YC_MM_BANG && m.n[15].shape == YC_MM_CLOUD);
    CHECK(text_is(&m.n[16], "**Rounded**") && m.n[16].shape == YC_MM_ROUNDED);   /* quotes and backticks off */
    CHECK(m.n[11].branch == 2 && m.n[16].branch == 2);
    yc_mindmap_layout(&m, measure, NULL, 36, 10);
    bool apart = true, inside = true, both = false, right = false, left = false;
    for (int i = 0; i < m.count; i++) {
        inside &= m.n[i].x >= -0.01f && m.n[i].y >= -0.01f && m.n[i].x + m.n[i].w <= m.width + 0.01f && m.n[i].y + m.n[i].h <= m.height + 0.01f;
        for (int j = i + 1; j < m.count; j++) apart &= !overlap(&m.n[i], &m.n[j]);
        if (m.n[i].depth == 1) { right |= m.n[i].side > 0; left |= m.n[i].side < 0; }
        if (m.n[i].depth > 1) inside &= m.n[i].side == m.n[m.n[i].parent].side;
    }
    both = right && left;
    CHECK(apart && inside && both);
    CHECK(m.n[0].side == 0 && m.width > 0 && m.height > 0);
    /* bounded: many lines, deep indentation */
    char *big = malloc(200000);
    size_t k = (size_t)snprintf(big, 200000, "mindmap\n  root\n");
    for (int i = 0; i < 2000 && k < 190000; i++) k += (size_t)snprintf(big + k, 200000 - k, "%*sn%d\n", 4 + (i % 40) * 2, "", i);
    CHECK(yc_mindmap_parse(big, k, &m) && m.cut && m.count == YC_MM_NODES);
    int deepest = 0;
    for (int i = 0; i < m.count; i++) if (m.n[i].depth > deepest) deepest = m.n[i].depth;
    CHECK(deepest <= YC_MM_DEPTH);
    yc_mindmap_layout(&m, measure, NULL, 36, 10);
    CHECK(m.width > 0);
    free(big);
}
