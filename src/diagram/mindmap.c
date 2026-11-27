/* Mermaid's mind map syntax (https://mermaid.js.org/syntax/mindmap.html), what of it a picture needs:
 * the tree by indentation, the shapes, <br> in a text, "quoted" and `markdown` texts as their text.
 * ::icon(...), :::classes and %% comments are skipped. The layout is not Mermaid's (a force layout,
 * different every time): a tidy tree, the root's children shared between its two sides. */
#include "diagram/mindmap.h"
#include <string.h>

/* ---- parsing ---- */

static const char *trim_end(const char *s, const char *e) { while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--; return e; }

/* the line's indentation (a tab four) and its text from the first non-blank */
static int indent_of(const char *s, const char *e, const char **t) {
    int ind = 0;
    while (s < e && (*s == ' ' || *s == '\t')) { ind += *s == '\t' ? 4 : 1; s++; }
    *t = s;
    return ind;
}

static bool starts(const char *s, const char *e, const char *w) { size_t n = strlen(w); return (size_t)(e - s) >= n && !memcmp(s, w, n); }

bool yc_mindmap_is(const char *code, size_t n) {
    if (!code) return false;
    const char *p = code, *end = code + n;
    bool front = false, first = true;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p)), *e = nl ? nl : end, *t;
        indent_of(p, e, &t);
        e = trim_end(t, e);
        if (t < e) {
            if (first && e - t == 3 && starts(t, e, "---")) front = true;
            else if (front) { if (e - t == 3 && starts(t, e, "---")) front = false; }
            else if (!starts(t, e, "%%")) return e - t == 7 && starts(t, e, "mindmap");
            first = false;
        }
        p = nl ? nl + 1 : end;
    }
    return false;
}

/* the text into the map's own, cleaned: quotes and backticks around it off, <br> a newline */
static int keep_text(yc_mindmap *m, const char *s, const char *e, const char **out) {
    while (s < e && (*s == ' ' || *s == '\t')) s++;
    e = trim_end(s, e);
    if (e - s >= 2 && *s == '"' && e[-1] == '"') { s++; e--; }
    if (e - s >= 2 && *s == '`' && e[-1] == '`') { s++; e--; }
    char *o = m->text + m->used;
    size_t room = YC_MM_TEXT - m->used, k = 0;
    for (const char *p = s; p < e && k < room; p++) {
        if (*p == '<' && (starts(p, e, "<br>") || starts(p, e, "<br/>") || starts(p, e, "<br />"))) {
            o[k++] = '\n';
            p += starts(p, e, "<br>") ? 3 : starts(p, e, "<br/>") ? 4 : 5;
            continue;
        }
        o[k++] = *p == '\t' ? ' ' : *p;
    }
    if (s + k < e && k == room) m->cut = true;
    m->used += k;
    *out = o;
    return (int)k;
}

/* a node line: [id] then a shape around the text, or the whole line as text */
static int shape_of(const char *t, const char *e, const char **ts, const char **te) {
    static const struct { const char *open, *close; int shape; } S[] = {
        { "((", "))", YC_MM_CIRCLE }, { "))", "((", YC_MM_BANG }, { "{{", "}}", YC_MM_HEXAGON },
        { "(", ")", YC_MM_ROUNDED }, { ")", "(", YC_MM_CLOUD }, { "[", "]", YC_MM_SQUARE } };
    for (const char *p = t; p < e; p++) {
        if (*p != '(' && *p != ')' && *p != '[' && *p != '{') continue;
        for (size_t k = 0; k < sizeof S / sizeof S[0]; k++) {
            size_t ol = strlen(S[k].open), cl = strlen(S[k].close);
            if (!starts(p, e, S[k].open)) continue;
            const char *c = NULL;   /* the last closer after it */
            for (const char *q = e - cl; q >= p + ol; q--) if (!memcmp(q, S[k].close, cl)) { c = q; break; }
            if (!c) continue;
            *ts = p + ol;
            *te = c;
            return S[k].shape;
        }
        break;   /* an opener with no closer: the line is text */
    }
    *ts = t;
    *te = e;
    return YC_MM_PLAIN;
}

bool yc_mindmap_parse(const char *code, size_t n, yc_mindmap *m) {
    memset(m, 0, offsetof(yc_mindmap, text));
    m->used = 0;
    if (!yc_mindmap_is(code, n)) return false;
    const char *p = code, *end = code + n;
    bool header = false, front = false, first = true;
    struct { int indent, node; } stack[YC_MM_DEPTH + 1];
    int depth = 0, branches = 0;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p)), *e = nl ? nl : end, *t;
        int ind = indent_of(p, e, &t);
        e = trim_end(t, e);
        p = nl ? nl + 1 : end;
        if (t >= e) continue;
        if (first && e - t == 3 && starts(t, e, "---")) { front = true; first = false; continue; }
        first = false;
        if (front) { if (e - t == 3 && starts(t, e, "---")) front = false; continue; }
        if (starts(t, e, "%%")) continue;
        if (!header) { header = true; continue; }   /* "mindmap" */
        if (starts(t, e, "::icon(") || starts(t, e, ":::")) continue;   /* on the node before: not drawn */
        if (m->count == YC_MM_NODES) { m->cut = true; break; }
        const char *cls = NULL;   /* ":::classes" after the node: off */
        for (const char *q = t; q + 2 < e; q++) if (q[0] == ':' && q[1] == ':' && q[2] == ':') { cls = q; break; }
        if (cls) e = trim_end(t, cls);
        if (t >= e) continue;
        const char *ts, *te;
        int shape = shape_of(t, e, &ts, &te);
        while (depth > 0 && stack[depth - 1].indent >= ind) depth--;   /* the parent: the nearest line indented less */
        int parent = depth > 0 ? stack[depth - 1].node : m->count ? 0 : -1;   /* another line at the root's: under the root */
        if (parent >= 0 && m->n[parent].depth >= YC_MM_DEPTH) parent = m->n[parent].parent;   /* too deep: beside the deepest */
        yc_mm_node *nd = &m->n[m->count];
        nd->parent = parent;
        nd->depth = parent < 0 ? 0 : m->n[parent].depth + 1;
        nd->shape = shape;
        nd->branch = nd->depth == 0 ? -1 : nd->depth == 1 ? branches++ : m->n[parent].branch;
        nd->len = keep_text(m, ts, te, &nd->text);
        if (depth > YC_MM_DEPTH) depth = YC_MM_DEPTH;   /* full: the deepest line's place taken over */
        stack[depth].indent = ind;
        stack[depth].node = m->count;
        depth++;
        m->count++;
    }
    return m->count > 0;
}

/* ---- the layout ---- */

typedef struct { yc_mindmap *m; int first[YC_MM_NODES], next[YC_MM_NODES]; float sub[YC_MM_NODES]; float gx, gy; } lay;

static float subtree(lay *L, int i) {   /* the height a node and what hangs on it take */
    float kids = 0;
    int k = 0;
    for (int c = L->first[i]; c >= 0; c = L->next[c], k++) kids += subtree(L, c);
    if (k) kids += L->gy * (float)(k - 1);
    float h = L->m->n[i].h;
    return L->sub[i] = kids > h ? kids : h;
}

/* node i with its near edge at x (its left on the right side, its right on the left), centered on cy */
static void place(lay *L, int i, float x, float cy, int side) {
    yc_mm_node *nd = &L->m->n[i];
    nd->side = side;
    nd->x = side > 0 ? x : x - nd->w;
    nd->y = cy - nd->h / 2;
    float total = 0;
    int k = 0;
    for (int c = L->first[i]; c >= 0; c = L->next[c], k++) total += L->sub[c];
    if (k) total += L->gy * (float)(k - 1);
    float y = cy - total / 2, edge = side > 0 ? nd->x + nd->w + L->gx : nd->x - L->gx;
    for (int c = L->first[i]; c >= 0; c = L->next[c]) { place(L, c, edge, y + L->sub[c] / 2, side); y += L->sub[c] + L->gy; }
}

void yc_mindmap_layout(yc_mindmap *m, yc_mm_measure measure, void *user, float gap_x, float gap_y) {
    static lay L;   /* large; the UI thread's (one layout at a time) */
    L.m = m; L.gx = gap_x; L.gy = gap_y;
    for (int i = 0; i < m->count; i++) {   /* the boxes: the text and room around it for the shape */
        yc_mm_node *nd = &m->n[i];
        float w = 0, h = 0;
        if (measure) measure(user, nd->text, nd->len, nd->depth, &w, &h);
        float px = nd->shape == YC_MM_PLAIN ? 6 : 14, py = nd->shape == YC_MM_PLAIN ? 4 : 8;
        nd->w = w + 2 * px;
        nd->h = h + 2 * py;
        if (nd->shape == YC_MM_CIRCLE || nd->shape == YC_MM_BANG) { float d = (nd->w > nd->h ? nd->w : nd->h); nd->w = nd->h = d; }
        if (nd->shape == YC_MM_HEXAGON) nd->w += nd->h * 0.5f;
        L.first[i] = L.next[i] = -1;
    }
    for (int i = m->count - 1; i > 0; i--) {   /* children lists, in order */
        int pa = m->n[i].parent;
        if (pa < 0 || pa >= i) continue;
        L.next[i] = L.first[pa];
        L.first[pa] = i;
    }
    if (!m->count) { m->width = m->height = 0; return; }
    for (int i = 0; i < m->count; i++) if (m->n[i].parent < 0) subtree(&L, i);
    /* the root's children to the side with less on it so far, right first; each side's own order kept */
    yc_mm_node *root = &m->n[0];
    root->x = -root->w / 2; root->y = -root->h / 2; root->side = 0;
    int sides[2][YC_MM_NODES], ns[2] = { 0, 0 };
    float hs[2] = { 0, 0 };
    for (int c = L.first[0]; c >= 0; c = L.next[c]) { int s = hs[0] <= hs[1] ? 0 : 1; sides[s][ns[s]++] = c; hs[s] += L.sub[c] + gap_y; }
    for (int s = 0; s < 2; s++) {
        float total = hs[s] > 0 ? hs[s] - gap_y : 0, y = -total / 2;
        float edge = s == 0 ? root->x + root->w + gap_x * 1.5f : root->x - gap_x * 1.5f;
        for (int k = 0; k < ns[s]; k++) { int c = sides[s][k]; place(&L, c, edge, y + L.sub[c] / 2, s == 0 ? 1 : -1); y += L.sub[c] + gap_y; }
    }
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < m->count; i++) {
        yc_mm_node *nd = &m->n[i];
        if (nd->x < x0) x0 = nd->x;
        if (nd->y < y0) y0 = nd->y;
        if (nd->x + nd->w > x1) x1 = nd->x + nd->w;
        if (nd->y + nd->h > y1) y1 = nd->y + nd->h;
    }
    for (int i = 0; i < m->count; i++) { m->n[i].x -= x0; m->n[i].y -= y0; }
    m->width = x1 - x0;
    m->height = y1 - y0;
}
