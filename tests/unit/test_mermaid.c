/* Mermaid diagrams (diagram/mermaid.c and the kinds): each common kind builds a scene with what its
 * source has, laid out without overlapping boxes where the kind lays out a graph; others give false. */
#include "unit.h"
#include "diagram/mermaid.h"
#include <stdlib.h>
#include <string.h>

static void measure(void *u, const char *t, int len, int role, float wrap, float *w, float *h) {
    (void)u;
    int lines = 1, cur = 0, widest = 0;
    for (int i = 0; i < len; i++) { if (t[i] == '\n') { lines++; cur = 0; } else if (++cur > widest) widest = cur; }
    float cw = role == 2 ? 8.5f : 7;
    *w = (float)widest * cw;
    if (wrap > 0 && *w > wrap) { lines += (int)(*w / wrap); *w = wrap; }
    *h = (float)lines * 17;
}

static int count(const yc_dscene *s, int kind) { int n = 0; for (int i = 0; i < s->n; i++) n += s->item[i].kind == kind; return n; }
static bool has_text(const yc_dscene *s, const char *t) {
    size_t n = strlen(t);
    for (int i = 0; i < s->n; i++) if (s->item[i].text >= 0 && (size_t)s->item[i].len == n && !memcmp(s->text + s->item[i].text, t, n)) return true;
    return false;
}
static bool box_of(const yc_dscene *s, const char *t, const yc_ditem **out) {
    size_t n = strlen(t);
    for (int i = 0; i < s->n; i++) if (s->item[i].kind == YC_DI_BOX && s->item[i].text >= 0 && (size_t)s->item[i].len == n && !memcmp(s->text + s->item[i].text, t, n)) { *out = &s->item[i]; return true; }
    return false;
}
static bool inside(const yc_dscene *s) {
    for (int i = 0; i < s->n; i++) { const yc_ditem *it = &s->item[i]; if (it->kind == YC_DI_BOX && (it->x < -0.5f || it->y < -0.5f || it->x + it->w > s->width + 0.5f || it->y + it->h > s->height + 0.5f)) return false; }
    return true;
}

static yc_dscene *S;
static bool build(const char *src) { return yc_mermaid_build(src, strlen(src), measure, NULL, S); }

void test_mermaid(void) {
    printf("mermaid: every common kind drawn, others left as code\n");
    S = malloc(sizeof *S);
    const yc_ditem *a, *b, *c;
    CHECK(yc_mermaid_kind("graph LR\nA-->B", 14) == YC_MERMAID_FLOWCHART && yc_mermaid_kind("%%{init: {}}%%\nsequenceDiagram\n", 32) == YC_MERMAID_SEQUENCE);
    CHECK(yc_mermaid_kind("quadrantChart\n", 14) == YC_MERMAID_NONE && !build("quadrantChart\n  x-axis a --> b\n"));

    /* flowchart: shapes, a label, a chain; top to bottom and left to right */
    CHECK(build("flowchart TD\n  A[Start] --> B{Is it?}\n  B -->|Yes| C(Round) --> D([End])\n  B -- No --> D\n"));
    CHECK(box_of(S, "Start", &a) && box_of(S, "Is it?", &b) && box_of(S, "Round", &c) && b->shape == YC_DS_DIAMOND && c->shape == YC_DS_ROUND);
    CHECK(b->y > a->y + a->h && c->y > b->y + b->h);   /* down the ranks */
    CHECK(has_text(S, "Yes") && has_text(S, "No") && count(S, YC_DI_LINE) == 4 && inside(S));
    CHECK(build("graph LR\n  A --> B\n  subgraph one [Group]\n    B --> C\n  end\n  C -.-> A\n  A ==> D & E\n"));
    CHECK(box_of(S, "A", &a) && box_of(S, "B", &b) && b->x > a->x + a->w && has_text(S, "Group"));
    bool dotted = false, thick = false;
    for (int i = 0; i < S->n; i++) { if (S->item[i].kind == YC_DI_LINE) { dotted |= S->item[i].dashed; thick |= S->item[i].thick; } }
    CHECK(dotted && thick);

    /* sequence: participants at the top and bottom, messages, a note, a loop */
    CHECK(build("sequenceDiagram\n  participant A as Alice\n  actor B as Bob\n  A->>+B: Hello\n  loop Every day\n    B-->>-A: Hi\n  end\n  Note over A,B: talk\n"));
    CHECK(has_text(S, "Alice") && has_text(S, "Bob") && has_text(S, "Hello") && has_text(S, "Hi") && has_text(S, "talk") && has_text(S, "loop") && inside(S));
    int actors = 0;
    for (int i = 0; i < S->n; i++) actors += S->item[i].kind == YC_DI_BOX && S->item[i].shape == YC_DS_ACTOR;
    CHECK(actors == 2);   /* the top and the bottom */

    /* class: compartments, inheritance */
    CHECK(build("classDiagram\n  Animal <|-- Duck\n  class Duck{\n    +String beak\n    +swim()\n  }\n  Animal : +int age\n"));
    CHECK(has_text(S, "Animal") && has_text(S, "+String beak") && has_text(S, "+swim()") && has_text(S, "+int age"));
    bool tri = false;
    for (int i = 0; i < S->n; i++) tri |= S->item[i].kind == YC_DI_LINE && (S->item[i].end0 == YC_DE_TRIANGLE || S->item[i].end1 == YC_DE_TRIANGLE);
    CHECK(tri);

    /* state: start and end, a composite, a choice */
    CHECK(build("stateDiagram-v2\n  [*] --> Still\n  Still --> Moving : push\n  state Moving {\n    [*] --> Slow\n    Slow --> Fast\n  }\n  Fast --> [*]\n  state c <<choice>>\n  Still --> c\n"));
    int dots = 0, ends = 0;
    for (int i = 0; i < S->n; i++) { dots += S->item[i].shape == YC_DS_DOT && S->item[i].kind == YC_DI_BOX; ends += S->item[i].shape == YC_DS_BULLSEYE; }
    CHECK(dots == 2 && ends == 1 && has_text(S, "Moving") && has_text(S, "push") && box_of(S, "Slow", &a));

    /* ER: crow's feet, an attribute table */
    CHECK(build("erDiagram\n  CUSTOMER ||--o{ ORDER : places\n  CUSTOMER {\n    string name PK \"the name\"\n  }\n"));
    bool feet = false;
    for (int i = 0; i < S->n; i++) feet |= S->item[i].kind == YC_DI_LINE && S->item[i].end0 == YC_DE_ER_ONE && S->item[i].end1 == YC_DE_ER_ZERO_MANY;
    CHECK(feet && has_text(S, "places") && has_text(S, "name") && has_text(S, "PK") && has_text(S, "the name"));

    /* gantt: bars in order of time */
    CHECK(build("gantt\n  dateFormat YYYY-MM-DD\n  section S\n  First :a1, 2024-01-01, 10d\n  Second :after a1, 5d\n  Done :done, 2024-01-03, 2024-01-05\n"));
    CHECK(has_text(S, "First") && has_text(S, "Second") && has_text(S, "S"));
    int bars = 0;
    float bx[4] = { 0 };
    for (int i = 0; i < S->n; i++) if (S->item[i].kind == YC_DI_BOX && S->item[i].shape == YC_DS_ROUND && bars < 4) bx[bars++] = S->item[i].x;
    CHECK(bars == 3 && bx[1] > bx[0] && bx[2] > bx[0] && bx[2] < bx[1]);

    /* pie: a wedge a slice, all the way round */
    CHECK(build("pie title Pets\n  \"Dogs\" : 386\n  \"Cats\" : 85\n  \"Rats\" : 15\n  \"Bad\" : -3\n"));
    float turn = 0;
    for (int i = 0; i < S->n; i++) if (S->item[i].kind == YC_DI_WEDGE) turn += S->item[i].a1 - S->item[i].a0;
    CHECK(count(S, YC_DI_WEDGE) == 3 && turn > 6.28f && turn < 6.29f && has_text(S, "Pets") && has_text(S, "Dogs"));

    /* journey, timeline, git graph */
    CHECK(build("journey\n  title Day\n  section Work\n    Make tea: 5: Me\n    Do work: 1: Me, Cat\n") && has_text(S, "Make tea") && has_text(S, "Me, Cat") && has_text(S, "5"));
    CHECK(build("timeline\n  title History\n  2002 : LinkedIn\n  2004 : Facebook : Google\n       : Others\n") && has_text(S, "2004") && has_text(S, "Google") && has_text(S, "Others"));
    CHECK(build("gitGraph\n  commit id: \"a\"\n  branch dev\n  commit tag: \"v1\"\n  checkout main\n  merge dev\n") && has_text(S, "main") && has_text(S, "dev") && has_text(S, "v1") && has_text(S, "a"));
    CHECK(build("mindmap\n  root((m))\n    A\n    B\n") && has_text(S, "m") && count(S, YC_DI_BOX) == 3);

    /* bounded: a flowchart past its nodes is cut, still drawn */
    char *big = malloc(400000);
    size_t k = (size_t)snprintf(big, 400000, "graph TD\n");
    for (int i = 0; i < 400 && k < 390000; i++) k += (size_t)snprintf(big + k, 400000 - k, "  n%d --> n%d\n", i, i + 1);
    CHECK(yc_mermaid_build(big, k, measure, NULL, S) && S->n > 0 && inside(S));
    free(big);
    free(S);
}
