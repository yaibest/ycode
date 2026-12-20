/* The main card's panes: a binary split tree whose leaves each show one of
 * their tabs. Every tab belongs to a leaf (ui_tab.pane) and one tab per leaf
 * is shown there (ui_tab.shown); the focused leaf is the active tab's.
 *
 * The rules are Winc's (https://github.com/DEEIX-AI/Winc), crates/winc-editor/src/panes.rs
 * and crates/winc-app/src/app/workspace/panes.rs, Apache-2.0, rewritten here: a 1 px divider
 * that takes the pointer 3 px either side, at least 160 per pane, and a tab dropped within a
 * third of a pane's edge splits it there. The first row of panes keeps its tabs in the top bar
 * (Winc's PaneRects); the others have a row of tabs of their own. */
#include "ui/ui_internal.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PANE_MIN 160.0f
#define DIVIDER_HIT 3.0f

enum { NODE_LEAF = 0, NODE_ROW, NODE_COLUMN };   /* a row: side by side; a column: one above the other */

typedef struct {
    int kind;
    float ratio;                 /* the first child's share */
    int a, b;                    /* children (nodes) */
    int leaf;                    /* NODE_LEAF: its number, 0 .. YC_PANES - 1 */
} pane_node;

static struct {
    pane_node n[2 * YC_PANES];
    bool used_node[2 * YC_PANES];
    int root;
    cui_rect leaf_rect[YC_PANES];   /* last frame, the content under each leaf's own tabs */
    cui_rect body;                  /* last frame, the whole body */
    int drag_node;                  /* a divider being dragged, -1 none */
    bool was_down;
} P = { .root = -1, .drag_node = -1 };

static int new_node(pane_node v) {
    for (int i = 0; i < 2 * YC_PANES; i++)
        if (!P.used_node[i]) { P.used_node[i] = true; P.n[i] = v; return i; }
    return -1;
}

static void ensure_root(void) {
    if (P.root >= 0) return;
    memset(P.used_node, 0, sizeof P.used_node);
    P.root = new_node((pane_node){ NODE_LEAF, 0.5f, -1, -1, 0 });
}

static int leaf_node(int leaf) {
    for (int i = 0; i < 2 * YC_PANES; i++) if (P.used_node[i] && P.n[i].kind == NODE_LEAF && P.n[i].leaf == leaf) return i;
    return -1;
}

static int parent_of(int node) {
    for (int i = 0; i < 2 * YC_PANES; i++)
        if (P.used_node[i] && P.n[i].kind != NODE_LEAF && (P.n[i].a == node || P.n[i].b == node)) return i;
    return -1;
}

int ui_panes_count(void) {
    ensure_root();
    int k = 0;
    for (int i = 0; i < 2 * YC_PANES; i++) k += P.used_node[i] && P.n[i].kind == NODE_LEAF;
    return k;
}

int ui_pane_focused(void) {
    ui_tab *t = ui_tab_active();
    return t ? t->pane : 0;
}

/* the tab a leaf shows, -1 none */
int ui_pane_tab(int leaf) {
    int any = -1;
    bool c = ui_lay()->thread_page;   /* C: threads are pages, a pane in its panel shows files and changes only */
    for (int i = 0; i < M.ntabs; i++) {
        if (M.tabs[i].pane != leaf) continue;
        if (c && (M.tabs[i].kind == TAB_THREAD || M.tabs[i].kind == TAB_DRAFT)) continue;
        if (M.tabs[i].shown) return i;
        if (any < 0) any = i;
    }
    return any;
}

/* tab i becomes the one its leaf shows */
void ui_pane_show(int i) {
    if (i < 0 || i >= M.ntabs) return;
    for (int k = 0; k < M.ntabs; k++) if (M.tabs[k].pane == M.tabs[i].pane) M.tabs[k].shown = k == i;
}

static int free_leaf(void) {
    for (int l = 0; l < YC_PANES; l++) if (leaf_node(l) < 0) return l;
    return -1;
}

/* where a leaf is, as fractions of the body (x, y, w, h) */
static bool frac_of(int node, int want, float x, float y, float w, float h, float out[4]) {
    const pane_node *n = &P.n[node];
    if (n->kind == NODE_LEAF) {
        if (n->leaf != want) return false;
        out[0] = x; out[1] = y; out[2] = w; out[3] = h;
        return true;
    }
    if (n->kind == NODE_ROW)
        return frac_of(n->a, want, x, y, w * n->ratio, h, out) || frac_of(n->b, want, x + w * n->ratio, y, w * (1 - n->ratio), h, out);
    return frac_of(n->a, want, x, y, w, h * n->ratio, out) || frac_of(n->b, want, x, y + h * n->ratio, w, h * (1 - n->ratio), out);
}

/* a leaf in the first row has its tabs in the top bar */
bool ui_pane_in_top_row(int leaf) {
    ensure_root();
    float f[4];
    return frac_of(P.root, leaf, 0, 0, 1, 1, f) && f[1] < 1e-4f;
}

/* the first row's leaves, left to right, and their shares of the width */
int ui_panes_top_row(int *leaves, float *shares) {
    ensure_root();
    int k = 0;
    for (int l = 0; l < YC_PANES; l++) {
        float f[4];
        if (leaf_node(l) < 0 || !frac_of(P.root, l, 0, 0, 1, 1, f) || f[1] >= 1e-4f) continue;
        int at = k;
        while (at > 0) {
            float g[4];
            frac_of(P.root, leaves[at - 1], 0, 0, 1, 1, g);
            if (g[0] <= f[0]) break;
            leaves[at] = leaves[at - 1];
            shares[at] = shares[at - 1];
            at--;
        }
        leaves[at] = l;
        shares[at] = f[2];
        k++;
    }
    return k;
}

/* tab moves into a new leaf beside `leaf` (side: 0 right, 1 below, 2 left, 3 above); the new leaf, -1 when none is free */
int ui_pane_split(int leaf, int side, int tab) {
    ensure_root();
    int node = leaf_node(leaf), fresh = free_leaf();
    if (node < 0 || fresh < 0 || tab < 0 || tab >= M.ntabs) return -1;
    int from = M.tabs[tab].pane;
    int moved = new_node((pane_node){ NODE_LEAF, 0.5f, -1, -1, fresh });
    int kept = new_node(P.n[node]);
    if (moved < 0 || kept < 0) return -1;
    bool first = side >= 2;
    P.n[node] = (pane_node){ side == 0 || side == 2 ? NODE_ROW : NODE_COLUMN, 0.5f, first ? moved : kept, first ? kept : moved, -1 };
    M.tabs[tab].pane = fresh;
    kit_editor_move(from, fresh, M.tabs[tab].root, M.tabs[tab].path);
    ui_pane_show(tab);
    ui_panes_prune();
    return fresh;
}

/* tab moves into another leaf, shown there */
void ui_pane_move(int tab, int leaf) {
    if (tab < 0 || tab >= M.ntabs || M.tabs[tab].pane == leaf || leaf_node(leaf) < 0) return;
    int from = M.tabs[tab].pane;
    M.tabs[tab].pane = leaf;
    kit_editor_move(from, leaf, M.tabs[tab].root, M.tabs[tab].path);
    ui_pane_show(tab);
    int left = ui_pane_tab(from);   /* the leaf it left shows another of its tabs */
    if (left >= 0) ui_pane_show(left);
    ui_panes_prune();
}

/* leaves with no tabs go (the last one stays), and tabs of leaves that are gone come to the first */
void ui_panes_prune(void) {
    ensure_root();
    for (int i = 0; i < M.ntabs; i++)
        if (M.tabs[i].pane < 0 || M.tabs[i].pane >= YC_PANES || leaf_node(M.tabs[i].pane) < 0) M.tabs[i].pane = P.n[P.root].kind == NODE_LEAF ? P.n[P.root].leaf : 0;
    for (bool again = true; again;) {
        again = false;
        for (int l = 0; l < YC_PANES; l++) {
            int node = leaf_node(l);
            if (node < 0 || node == P.root || ui_pane_tab(l) >= 0) continue;
            int parent = parent_of(node), sibling = P.n[parent].a == node ? P.n[parent].b : P.n[parent].a;
            P.n[parent] = P.n[sibling];   /* the sibling takes the parent's place */
            P.used_node[sibling] = false;
            P.used_node[node] = false;
            kit_editor_release(l);
            again = true;
            break;
        }
    }
    if (P.n[P.root].kind == NODE_LEAF && P.n[P.root].leaf != 0 && !M.ntabs) P.n[P.root].leaf = 0;
}

/* ---- the tree, saved with the window's state ---- */

static void tree_text(int node, char *out, size_t cap) {
    const pane_node *n = &P.n[node];
    size_t l = strlen(out);
    if (n->kind == NODE_LEAF) { yb_snprintf(out + l, cap - l, "%d", n->leaf); return; }
    yb_snprintf(out + l, cap - l, "%c%.3f(", n->kind == NODE_ROW ? 'r' : 'c', n->ratio);
    tree_text(n->a, out, cap);
    l = strlen(out);
    yb_snprintf(out + l, cap - l, ",");
    tree_text(n->b, out, cap);
    l = strlen(out);
    yb_snprintf(out + l, cap - l, ")");
}

/* "0", or "r0.500(0,c0.400(1,2))" */
void ui_panes_save(char *out, size_t cap) {
    ensure_root();
    out[0] = 0;
    tree_text(P.root, out, cap);
}

static int tree_parse(const char **s, int depth) {
    if (depth > 8) return -1;
    if (**s >= '0' && **s <= '9') {
        int leaf = **s - '0';
        (*s)++;
        if (leaf >= YC_PANES || leaf_node(leaf) >= 0) return -1;
        return new_node((pane_node){ NODE_LEAF, 0.5f, -1, -1, leaf });
    }
    if (**s != 'r' && **s != 'c') return -1;
    int kind = **s == 'r' ? NODE_ROW : NODE_COLUMN;
    (*s)++;
    char *end;
    float ratio = strtof(*s, &end);
    if (end == *s || *end != '(' || !(ratio > 0.05f && ratio < 0.95f)) return -1;
    *s = end + 1;
    int a = tree_parse(s, depth + 1);
    if (a < 0 || **s != ',') return -1;
    (*s)++;
    int b = tree_parse(s, depth + 1);
    if (b < 0 || **s != ')') return -1;
    (*s)++;
    return new_node((pane_node){ kind, ratio, a, b, -1 });
}

void ui_panes_load(const char *text) {
    memset(P.used_node, 0, sizeof P.used_node);
    P.root = -1;
    const char *s = text ? text : "";
    int root = tree_parse(&s, 0);
    if (root < 0 || *s) { memset(P.used_node, 0, sizeof P.used_node); P.root = -1; ensure_root(); }
    else P.root = root;
    ui_panes_prune();
}

/* ---- drawing ---- */

typedef struct { bool vertical, hot; } divider_paint;

static void paint_divider(cui_ctx *ui, cui_rect r, void *user) {
    const divider_paint *d = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect(ui, r, CUI_CORNERS(0), kit_c(d->hot ? p->accent : p->separator));
}

/* where the pointer would take the divider of a split, as the first child's share */
static void drag_divider(cui_ctx *ui, int node, cui_rect whole) {
    pane_node *n = &P.n[node];
    cui_vec2 m = cui_mouse_pos(ui);
    float size = n->kind == NODE_ROW ? whole.w : whole.h, at = n->kind == NODE_ROW ? m.x - whole.x : m.y - whole.y;
    if (size <= 2 * PANE_MIN) return;
    float r = at / size, lo = PANE_MIN / size, hi = 1 - lo;
    n->ratio = r < lo ? lo : r > hi ? hi : r;
}

static void draw_node(cui_ctx *ui, int node, void (*leaf_fn)(cui_ctx *, int)) {
    pane_node *n = &P.n[node];
    if (n->kind == NODE_LEAF) {
        char id[16];
        yb_snprintf(id, sizeof id, "pane-%d", n->leaf);
        cui_id bid = cui_make_id(ui, id);
        cui_box(ui, .id = id, .width = CUI_FILL, .height = CUI_FILL, .clip = true) {
            cui_push_id_int(ui, n->leaf);
            leaf_fn(ui, n->leaf);
            cui_pop_id(ui);
        }
        P.leaf_rect[n->leaf] = cui_get_rect(ui, bid);
        return;
    }
    char id[16];
    yb_snprintf(id, sizeof id, "split-%d", node);
    cui_id sid = cui_make_id(ui, id);
    cui_rect whole = cui_get_rect(ui, sid);
    bool row = n->kind == NODE_ROW;
    /* sizes in pixels from last frame's room: weights would only share what the contents leave over */
    float room = row ? whole.w : whole.h;
    cui_size first = room > 1 ? CUI_PX(floorf((room - 1) * n->ratio)) : CUI_GROW(n->ratio);
    cui_box(ui, .id = id, .dir = row ? CUI_ROW : CUI_COLUMN, .width = CUI_FILL, .height = CUI_FILL, .clip = true) {
        cui_box(ui, .width = row ? first : CUI_FILL, .height = row ? CUI_FILL : first, .clip = true) { draw_node(ui, n->a, leaf_fn); }
        char did[16];
        yb_snprintf(did, sizeof did, "divider-%d", node);
        cui_vec2 m = cui_mouse_pos(ui);
        cui_rect last = cui_get_rect(ui, cui_make_id(ui, did));
        bool close_by = row ? fabsf(m.x - (last.x + 0.5f)) <= DIVIDER_HIT + 0.5f && m.y >= last.y && m.y < last.y + last.h
                        : fabsf(m.y - (last.y + 0.5f)) <= DIVIDER_HIT + 0.5f && m.x >= last.x && m.x < last.x + last.w;
        bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
        if (close_by && down && !P.was_down && P.drag_node < 0) P.drag_node = node;
        if (P.drag_node == node) { if (down) drag_divider(ui, node, whole); else P.drag_node = -1; }
        if (close_by || P.drag_node == node) cui_set_cursor(ui, row ? CUI_CURSOR_RESIZE_EW : CUI_CURSOR_RESIZE_NS);
        divider_paint dp = { !row, P.drag_node == node };
        kit_painted(ui, did, row ? CUI_PX(1) : CUI_FILL, row ? CUI_FILL : CUI_PX(1), paint_divider, &dp, sizeof dp);
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .clip = true) { draw_node(ui, n->b, leaf_fn); }
    }
}

/* a tab dragged over the panes: the part it would take, tinted. It moves from one part to the next in HINT_MOVE
 * and fades in and out in HINT_FADE, rather than jumping. */
#define HINT_MOVE 0.12f
#define HINT_FADE 0.12f
typedef struct { cui_rect r; float a; } hint_paint;

static void paint_hint(cui_ctx *ui, cui_rect r, void *user) {
    (void)r;
    const hint_paint *h = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect_border(ui, h->r, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(kit_alpha(p->accent, 0.12f * h->a)), kit_c(kit_alpha(p->accent, 0.6f * h->a)), 1);
}

static struct {
    bool on;            /* a target last frame */
    cui_rect from, to;  /* moving from, to */
    kit_clock move, fade;
} H;

static cui_rect hint_now(cui_ctx *ui) {
    float k = kit_clock_progress(ui, H.move);
    return (cui_rect){ H.from.x + (H.to.x - H.from.x) * k, H.from.y + (H.to.y - H.from.y) * k, H.from.w + (H.to.w - H.from.w) * k,
                       H.from.h + (H.to.h - H.from.h) * k };
}

/* the hint this frame: false when there is nothing to draw */
static bool hint_step(cui_ctx *ui, hint_paint *out) {
    cui_rect target;
    bool dropping = ui_tabs_drop_hint(cui_mouse_pos(ui), &target);
    float a0 = kit_clock_linear(ui, H.fade);   /* the fade so far, linear so a turn halfway mirrors it: up when on, down when off */
    if (dropping != H.on) {
        H.fade = kit_clock_start(ui, HINT_FADE);
        H.fade.start -= (1 - a0) * HINT_FADE;   /* a turn halfway through goes back from where it is */
        if (dropping && a0 >= 1) H.from = H.to = target, H.move = kit_clock_start(ui, 0);   /* appearing: where it is, not sliding in */
        H.on = dropping;
    }
    if (dropping && memcmp(&target, &H.to, sizeof target)) {
        H.from = hint_now(ui);
        H.to = target;
        H.move = kit_clock_start(ui, HINT_MOVE);
    }
    float f = kit_clock_linear(ui, H.fade);
    out->a = H.on ? f : 1 - f;
    out->r = hint_now(ui);
    return out->a > 0.01f;
}

void ui_panes_draw(cui_ctx *ui, void (*leaf_fn)(cui_ctx *, int)) {
    ensure_root();
    ui_panes_prune();
    hint_paint hint;
    bool dropping = hint_step(ui, &hint);
    cui_box(ui, .id = "panes", .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL) { draw_node(ui, P.root, leaf_fn); }
        if (dropping)
            cui_canvas_ex(ui, "drop-hint", CUI_FILL, CUI_FILL, paint_hint, &hint, sizeof hint, &(cui_canvas_opts){ .no_input = true });
    }
    P.body = cui_get_rect(ui, cui_make_id(ui, "panes"));
    bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    if (down && !P.was_down && P.drag_node < 0 && ui_panes_count() > 1) {   /* a press in another pane focuses it */
        cui_vec2 m = cui_mouse_pos(ui);
        for (int l = 0; l < YC_PANES; l++) {
            cui_rect r = P.leaf_rect[l];
            if (leaf_node(l) < 0 || l == ui_pane_focused() || m.x < r.x || m.x >= r.x + r.w || m.y < r.y || m.y >= r.y + r.h) continue;
            int t = ui_pane_tab(l);
            if (t >= 0) ui_tab_activate(t);
        }
    }
    P.was_down = down;
}

cui_rect ui_pane_rect(int leaf) { return leaf >= 0 && leaf < YC_PANES ? P.leaf_rect[leaf] : (cui_rect){ 0 }; }

/* the leaf under a point and, for a tab dropped there, the side within a third of its edge
 * (0 right, 1 below, 2 left, 3 above; -1 the middle: into that leaf) */
int ui_pane_at(cui_vec2 m, int *side) {
    for (int l = 0; l < YC_PANES; l++) {
        cui_rect r = P.leaf_rect[l];
        if (leaf_node(l) < 0 || m.x < r.x || m.x >= r.x + r.w || m.y < r.y || m.y >= r.y + r.h) continue;
        float fx = (m.x - r.x) / r.w, fy = (m.y - r.y) / r.h;
        float d[4] = { 1 - fx, 1 - fy, fx, fy };   /* right, below, left, above */
        int best = -1;
        float least = 1.0f / 3;
        for (int k = 0; k < 4; k++) if (d[k] < least) { least = d[k]; best = k; }
        if (side) *side = best;
        return l;
    }
    return -1;
}
