/* Tabs: threads, files and diffs side by side in the main card's top bar.
 * The active tab fills the main card. A file opened with one click is a
 * preview tab (its name a step lighter, replaced by the next preview) until it is
 * edited, double clicked or opened again.
 *
 * The look is Winc's (https://github.com/DEEIX-AI/Winc,
 * crates/winc-app/src/view/workspace/top_bar.rs, draw_tab, Apache-2.0): 26
 * high, 4 apart, as wide as the name plus 57 (icon 10 in, the name 7 after
 * it, the close button 16 wide 6 from the right), 80 to 180; the current one
 * filled, the others plain with a 14 high divider between two of them. */
#include "ui/ui_internal.h"

#define TAB_GROW 0.15   /* a new tab growing in: Winc's TAB_SLIDE */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#define TAB_CHROME (10.0f + 12.0f + 7.0f + 6.0f + 16.0f + 6.0f)
#define TAB_DIVIDER 14.0f
#define MAX_TABS UI_MAX_TABS
#define MORE_BUTTON 24.0f   /* the menu of every tab, when they do not all fit */

static struct {
    int64_t last_selected;   /* M.selected when the tabs last looked */
    int drag;                /* the tab pressed, -1 none */
    float drag_x0;
    bool dragging;           /* moved far enough to be a drag: it swaps places as it passes a neighbour's middle */
    bool out;                /* dragged off its strip: dropped on a pane, it goes there or splits it */
    bool cancelled;          /* Esc while dragging: it stays where it was; nothing more until the button is let go */
    float grab_dx, grab_dy;  /* where in the tab it was pressed: the lifted tab keeps that point under the pointer */
    float press_y;
    double owner_seen;       /* when the dragged tab's own strip last handled it */
    /* the lifted tab: drawn at the pointer over everything; its top eases between the strip and the pointer */
    bool lift_out;           /* T.out when its ease began */
    float lift_from_x, lift_from;   /* where it was then, as an offset from the pointer */
    kit_clock lift_clock;
    cui_rect lift;           /* last frame, for the self test */
    /* a tab moved over by the dragged one slides to its new place (and the gap left by the dragged one) */
    float slide[MAX_TABS];
    kit_clock slide_clock[MAX_TABS];
    int slide_ntabs;         /* M.ntabs when they were set: a tab opened or closed renumbers them, and they are dropped */
    cui_rect rects[MAX_TABS];
    int shown_was[YC_PANES]; /* each pane's shown tab when it was last scrolled into sight (uid + 1, 0 none) */
    cui_rect strip[YC_PANES];
    cui_rect more[YC_PANES]; /* the menu of every tab last frame (w 0: they all fit), for the self test */
} T = { .drag = -1 };

/* a tab closed with its button: drawn a moment longer where it was, narrowing to nothing in 150 ms
 * while the ones after it slide over (Winc's TAB_SLIDE) */
static struct { bool on; int leaf, pos; float w; double at; } GHOST;

/* the tab strip's tabs last frame, for the self test */
cui_rect ui_tabs_rect(int i) { return i >= 0 && i < M.ntabs ? T.rects[i] : (cui_rect){ 0 }; }
/* self test: a pane's menu of every tab last frame (w 0: they all fit) */
cui_rect ui_tabs_test_more(int leaf) { return leaf >= 0 && leaf < YC_PANES ? T.more[leaf] : (cui_rect){ 0 }; }
bool ui_tabs_test_ghost(void);

/* where a tab dragged off its strip would land: another pane's strip (into that pane), else the pane under the pointer
 * and the side within a third of its edge (ui_pane_at); -1 nowhere (let go there, it stays) */
static int strip_at(cui_vec2 m, int from) {   /* another pane's strip under the pointer, -1 none */
    for (int l = 0; l < YC_PANES; l++) {
        cui_rect s = T.strip[l];
        if (l == from || s.w <= 0 || m.x < s.x || m.x >= s.x + s.w || m.y < s.y - KIT_TAB_GAP || m.y >= s.y + s.h + KIT_TAB_GAP) continue;
        for (int i = 0; i < M.ntabs; i++) if (M.tabs[i].pane == l) return l;   /* a strip still drawn: its pane has tabs */
    }
    return -1;
}

static int drop_target(cui_vec2 m, int from, int *side) {
    *side = -1;
    int l = strip_at(m, from);
    if (l >= 0) return l;
    l = ui_pane_at(m, side);
    if (l == from) {   /* its own pane: only an edge splits it, and not when it is the pane's one tab */
        int n = 0;
        for (int i = 0; i < M.ntabs; i++) n += M.tabs[i].pane == from;
        if (*side < 0 || n <= 1) return -1;
    }
    return l;
}

/* a tab being dragged over the panes: where it would land, for the overlay */
bool ui_tabs_drop_hint(cui_vec2 m, cui_rect *out) {
    if (T.drag < 0 || T.drag >= M.ntabs || !T.out || T.cancelled || !T.dragging) return false;
    int side = -1, leaf = drop_target(m, M.tabs[T.drag].pane, &side);
    if (leaf < 0) return false;
    cui_rect r = ui_pane_rect(leaf);
    if (side == 0) { r.x += r.w / 2; r.w /= 2; }
    else if (side == 1) { r.y += r.h / 2; r.h /= 2; }
    else if (side == 2) r.w /= 2;
    else if (side == 3) r.h /= 2;
    *out = r;
    return true;
}

#define TAB_SLIDE 0.15f   /* a tab sliding to its new place as the dragged one passes it */
#define LIFT_EASE 0.12f   /* the lifted tab leaving its strip for the pointer, or back */

/* the part of a slide still to go: added to where the tab is laid out */
static float slide_left(cui_ctx *ui, int i) {
    if (i < 0 || i >= MAX_TABS || T.slide[i] == 0) return 0;
    if (T.slide_ntabs != M.ntabs || kit_clock_done(ui, T.slide_clock[i])) { T.slide[i] = 0; return 0; }
    return T.slide[i] * (1 - kit_clock_progress(ui, T.slide_clock[i]));
}

static void slide_start(cui_ctx *ui, int i, float by) {
    if (i < 0 || i >= MAX_TABS) return;
    if (T.slide_ntabs != M.ntabs) { memset(T.slide, 0, sizeof T.slide); T.slide_ntabs = M.ntabs; }
    T.slide[i] = slide_left(ui, i) + by;
    T.slide_clock[i] = kit_clock_start(ui, TAB_SLIDE);
}

static void swap_tabs(int a, int b) {
    ui_tab t = M.tabs[a];
    M.tabs[a] = M.tabs[b];
    M.tabs[b] = t;
    if (M.active_tab == a) M.active_tab = b;
    else if (M.active_tab == b) M.active_tab = a;
}

/* a thread's tab by the thread; a file's by its root and path; a diff by the thread whose turns it
 * shows, or (thread 0) by the root whose working tree it shows */
static int find_tab(int kind, int64_t thread, int64_t root, const char *path) {
    for (int i = 0; i < M.ntabs; i++) {
        ui_tab *t = &M.tabs[i];
        if (t->kind != kind) continue;
        if (kind == TAB_THREAD && t->thread == thread) return i;
        if (kind == TAB_DIFF && t->thread == thread && (thread || t->root == root)) return i;
        if (kind == TAB_FILE && t->root == root && t->path && path && !strcmp(t->path, path)) return i;
        if (kind == TAB_DRAFT && t->root == root) return i;
    }
    return -1;
}

/* a Markdown file's tab starts as the setting says (12-10); the others (a CSV's table) as source */
static int first_mode(int kind, const char *path) {
    return kind == TAB_FILE && ui_file_markdown(path) ? ui_pref(PREF_MD_MODE) : FILE_MODE_SOURCE;
}

uint32_t ui_tab_uid(void) {   /* a tab's own number (ui_tab's uid): counted up, never reused */
    static uint32_t next;
    return ++next;
}

static int add_tab(int kind, int64_t thread, int64_t root, const char *path, bool preview) {
    int pane = ui_pane_focused();
    /* a new preview replaces the focused pane's old one in its place */
    if (preview)
        for (int i = 0; i < M.ntabs; i++)
            if (M.tabs[i].preview && M.tabs[i].pane == pane) {
                free(M.tabs[i].path);
                M.tabs[i] = (ui_tab){ kind, thread, root, path ? yc_strdup(path) : NULL, true };
                M.tabs[i].uid = ui_tab_uid();
                M.tabs[i].pane = pane;
                M.tabs[i].mode = first_mode(kind, path);
                return i;
            }
    if (M.ntabs == MAX_TABS) { yc_replace(&M.toast_text, TR(tabs_too_many)); M.toast_tone = 2; return M.active_tab; }   /* B5: said, not silent */
    M.tabs = realloc(M.tabs, sizeof *M.tabs * (size_t)(M.ntabs + 1));
    int at = M.active_tab >= 0 && M.active_tab < M.ntabs ? M.active_tab + 1 : M.ntabs;
    memmove(&M.tabs[at + 1], &M.tabs[at], sizeof *M.tabs * (size_t)(M.ntabs - at));
    M.tabs[at] = (ui_tab){ kind, thread, root, path ? yc_strdup(path) : NULL, preview };
    M.tabs[at].uid = ui_tab_uid();
    M.tabs[at].pane = pane;
    M.tabs[at].mode = first_mode(kind, path);
    M.tabs[at].opened = yc_now();
    M.ntabs++;
    return at;
}

void ui_tab_activate(int i) {
    if (i < 0 || i >= M.ntabs) return;
    M.active_tab = i;
    ui_pane_show(i);
    ui_tab *t = &M.tabs[i];
    /* a thread's tab selects it; a diff of another thread's turns too. A file is its folder's, not a
     * thread's: the selection stays (any thread on the folder reaches it; C: the page stays) */
    ui_thread *own = model_thread(t->thread), *sel = model_thread(M.selected);
    if (t->kind == TAB_THREAD && own) M.selected = t->thread;
    if (t->kind == TAB_DRAFT) {   /* the project's draft: no thread selected */
        ui_project *p = model_root_project(t->root);
        M.selected = 0;
        if (p) { M.current_project = p->id; M.draft_project = p->id; }
    }
    else if (t->kind == TAB_DIFF && own && !(sel && sel->root == own->root)) M.selected = t->thread;
    T.last_selected = M.selected;
    if (t->kind == TAB_FILE && (!M.files.path || strcmp(M.files.path, t->path))) ui_files_open(t->root, t->path);
    if (t->kind == TAB_FILE) { ui_editor_focus_next(); M.files.tree_focused = false; }
    if (t->kind == TAB_FILE || t->kind == TAB_DIFF) M.panel_front = true;   /* C: a file or a diff opened or picked is where the person went */
    if (t->kind == TAB_DIFF && own && M.diff_thread != own->id) ui_load_changes(own, 0);
    if (t->kind == TAB_DIFF && !t->thread && (M.diff_thread || M.diff_root != t->root)) ui_load_root_changes(t->root);
}

void ui_tab_open_thread(int64_t thread) {
    if (ui_lay()->thread_page) {   /* C: a thread is the page, not a tab */
        if (model_thread(thread)) M.selected = T.last_selected = thread;
        return;
    }
    ui_thread *t = model_thread(thread);
    int i = find_tab(TAB_THREAD, thread, 0, NULL);
    if (i < 0) i = add_tab(TAB_THREAD, thread, t ? t->root : 0, NULL, false);
    ui_tab_activate(i);
}

void ui_tab_open_file(int64_t root, const char *path, bool preview) {
    if (!root || !path) return;
    ui_picker_note_opened(path);   /* quick open lists it first next time */
    int i = find_tab(TAB_FILE, 0, root, path);
    if (i >= 0) { if (!preview) M.tabs[i].preview = false; }
    else i = add_tab(TAB_FILE, 0, root, path, preview);
    ui_tab_activate(i);
}

void ui_tab_open_draft(int64_t root) {
    if (!root) return;
    int i = find_tab(TAB_DRAFT, 0, root, NULL);
    if (i < 0) i = add_tab(TAB_DRAFT, 0, root, NULL, false);
    ui_tab_activate(i);
}

/* thread 0: the root's working tree (its changes against HEAD), with no thread on it needed */
void ui_tab_open_diff(int64_t thread, int64_t root) {
    ui_thread *t = model_thread(thread);
    if (t) root = t->root;
    if (!root) return;
    int i = find_tab(TAB_DIFF, t ? thread : 0, root, NULL);
    if (i < 0) i = add_tab(TAB_DIFF, t ? thread : 0, root, NULL, false);
    ui_tab_activate(i);
}

void ui_tab_close(int i) {
    if (i < 0 || i >= M.ntabs) return;
    int pane = M.tabs[i].pane;
    bool was_active = i == M.active_tab;
    free(M.tabs[i].path);
    memmove(&M.tabs[i], &M.tabs[i + 1], sizeof *M.tabs * (size_t)(M.ntabs - i - 1));
    M.ntabs--;
    if (M.active_tab > i || M.active_tab >= M.ntabs) M.active_tab--;
    if (M.active_tab < 0 && M.ntabs) M.active_tab = 0;
    bool page = ui_lay()->thread_page;   /* C: the threads' tabs are hidden, never the one to go to */
    if (was_active && M.ntabs) {   /* the next tab of the same pane, else the one before it; else another pane's */
        int best = -1;
        for (int k = i; k < M.ntabs && best < 0; k++) if (M.tabs[k].pane == pane && !(page && M.tabs[k].kind == TAB_THREAD)) best = k;
        for (int k = i - 1; k >= 0 && best < 0; k--) if (M.tabs[k].pane == pane && !(page && M.tabs[k].kind == TAB_THREAD)) best = k;
        if (best < 0) {
            for (int k = 0; k < M.ntabs && best < 0; k++) if (M.tabs[k].shown && !(page && M.tabs[k].kind == TAB_THREAD)) best = k;
        }
        if (best >= 0) M.active_tab = best;
        else if (page) M.active_tab = -1;
    }
    ui_panes_prune();
    if (M.ntabs && M.active_tab >= 0) ui_tab_activate(M.active_tab);
    else if (!ui_lay()->thread_page) { M.active_tab = -1; M.selected = 0; T.last_selected = 0; }
    else M.active_tab = -1;   /* C: the page keeps its thread */
}

/* a file or folder renamed, or gone: the tabs of it and of what it held follow */
static bool under(const char *path, const char *top) {
    size_t n = strlen(top);
    return path && !strncmp(path, top, n) && (path[n] == 0 || path[n] == '/');
}

void ui_tabs_renamed(int64_t root, const char *from, const char *to) {
    for (int i = 0; i < M.ntabs; i++) {
        ui_tab *t = &M.tabs[i];
        if (t->kind != TAB_FILE || t->root != root || !under(t->path, from)) continue;
        char *now = yc_printf("%s%s", to, t->path + strlen(from));
        free(t->path);
        t->path = now;
        if (i == M.active_tab && M.files.path && under(M.files.path, from)) yc_replace(&M.files.path, now);
    }
}

void ui_tabs_removed(int64_t root, const char *path) {
    for (int i = M.ntabs - 1; i >= 0; i--)
        if (M.tabs[i].kind == TAB_FILE && M.tabs[i].root == root && under(M.tabs[i].path, path)) ui_tab_close(i);
}

ui_tab *ui_tab_active(void) { return M.active_tab >= 0 && M.active_tab < M.ntabs ? &M.tabs[M.active_tab] : NULL; }

/* Keeps the tabs in step with the model: a deleted thread's own tabs go (its conversation, its
 * turns' diff), and a folder's when no project or thread is on it any more (a worktree's thread
 * deleted); a file's stay while its folder is there. A thread selected elsewhere (the list, a new
 * thread) gets its tab. */
void ui_tabs_sync(void) {
    for (int i = M.ntabs - 1; i >= 0; i--)
        if ((M.tabs[i].thread && !model_thread(M.tabs[i].thread)) || (M.tabs[i].root && !model_root_in_use(M.tabs[i].root))) {
            free(M.tabs[i].path);
            memmove(&M.tabs[i], &M.tabs[i + 1], sizeof *M.tabs * (size_t)(M.ntabs - i - 1));
            M.ntabs--;
            if (M.active_tab >= i) M.active_tab--;
        }
    if (M.active_tab < 0 && M.ntabs) M.active_tab = 0;
    static bool was_thread_page;
    if (was_thread_page && !ui_lay()->thread_page && M.selected) T.last_selected = 0;   /* back to A: the page's thread gets its tab */
    was_thread_page = ui_lay()->thread_page;
    if (M.selected != T.last_selected) {
        T.last_selected = M.selected;
        if (ui_lay()->thread_page) { M.panel_front = false; return; }   /* C: no tab for it; the page's new thread in front */
        ui_tab *a = ui_tab_active();
        if (M.selected && !(a && a->thread == M.selected && a->kind == TAB_THREAD)) ui_tab_open_thread(M.selected);
    }
}

/* ---- the strip ---- */

typedef struct {
    char name[128];
    int kind;
    bool active, hovered, close_hovered, preview, busy, divider, modified;
    char file[128];          /* the name the file icon is picked by */
    char folder[128];        /* same-named files: the folders that tell them apart, after the name */
    float trail;             /* the gap after the tab, inside its canvas so the divider there is not clipped */
    float dx;                /* sliding to its place: drawn this far from it */
    bool lifted;             /* being dragged: its place an empty slot, the tab itself at the pointer */
} tab_paint;

static void tab_title(const ui_tab *t, char *out, size_t cap) {
    ui_thread *th = model_thread(t->thread);
    if (t->kind == TAB_THREAD) yc_snprintf(out, cap, "%s", th && th->title ? th->title : TR(common_thread));
    else if (t->kind == TAB_DRAFT) yc_snprintf(out, cap, "%s", TR(draft_title));
    else if (t->kind == TAB_DIFF) yc_snprintf(out, cap, "%s", TR(common_changes));
    else {
        const char *slash = t->path ? strrchr(t->path, '/') : NULL;
        yc_snprintf(out, cap, "%s", slash ? slash + 1 : t->path ? t->path : "");
    }
}

static void paint_tab(cui_ctx *ui, cui_rect r, void *user) {
    const tab_paint *t = user;
    const kit_palette *p = kit_pal();
    r.w -= t->trail;
    r.x += t->dx;
    if (t->lifted) { cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_TAB), kit_c(p->hover)); return; }
    if (t->active) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_TAB), kit_c(p->tab_fill));
    else if (t->hovered) cui_draw_rect(ui, r, CUI_CORNERS(KIT_RADIUS_TAB), kit_c(p->hover));
    if (t->divider) cui_draw_rect(ui, (cui_rect){ r.x + r.w + KIT_TAB_GAP / 2 - 0.5f, r.y + (r.h - TAB_DIVIDER) / 2, 1, TAB_DIVIDER },
                                  CUI_CORNERS(0), kit_c(p->tab_divider));
    float cy = r.y + r.h / 2, ix = r.x + 10;
    cui_color muted = kit_c(p->text_muted);
    if (t->kind == TAB_FILE) ui_icon_file(ui, ix, cy, t->file, p->dark);
    else if (t->kind == TAB_DIFF) kit_icon_git(ui, ix + 6, cy, 1.0f, kit_c(p->accent));
    else if (t->kind == TAB_PSEUDO_TERM) kit_icon_terminal(ui, ix + 6, cy, t->active ? kit_c(p->text) : muted);
    else kit_icon_sessions(ui, ix + 6, cy, 0.86f, t->active ? kit_c(p->text) : muted);
    float tx = ix + 12 + 7, right = r.x + r.w - 6 - 16 - 6;
    cui_push_clip(ui, (cui_rect){ tx, r.y, right - tx, r.h });
    cui_vec2 at = { tx, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, r.y, r.h) };
    /* a preview tab (replaced by the next one): its name a step lighter, not slanted */
    kit_color name_c = t->preview ? (t->active ? p->text_muted : p->text_dim) : t->active ? p->text : p->text_muted;
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, at, kit_c(name_c), t->name, -1);
    if (t->folder[0]) {
        float fx = tx + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, t->name, -1).width + 6;
        cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ fx, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) }, kit_c(p->text_dim),
                      t->folder, -1);
    }
    cui_pop_clip(ui);
    cui_rect close = { r.x + r.w - 6 - 16, r.y + (r.h - 16) / 2, 16, 16 };
    if (t->modified && !t->hovered) {   /* unsaved edits: a dot where the close button goes */
        cui_draw_circle(ui, (cui_vec2){ close.x + 8, close.y + 8 }, 3, kit_c(p->modified_dot));
    } else if (t->busy && !t->hovered) {
        /* a running agent: the arc of a spinner where the close button goes */
        kit_icon_refresh(ui, close.x + 8, close.y + 8, (float)cui_time(ui) * 1.25f, kit_c(p->accent));
        cui_request_wakeup(ui, 1.0f / 30);
    } else if (t->hovered || t->active) {
        if (t->close_hovered) cui_draw_rect(ui, close, CUI_CORNERS(8), kit_c(p->hover));
        kit_icon_close(ui, close.x + 8, close.y + 8, 6.5f, kit_c(t->close_hovered ? p->text_muted : p->text_dim));
    }
}

/* a tab not of M.tabs, in a strip's look (C's terminals in the panel): 1 clicked, 2 its close clicked */
/* its width with the gap after it, as ui_tabs_pseudo lays it out (a bar counting its room) */
float ui_tabs_pseudo_width(cui_ctx *ui, const char *title) {
    float w = (float)(int)(cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, title, -1).width + TAB_CHROME + 0.999f);
    return (w < KIT_TAB_MIN ? KIT_TAB_MIN : w) + KIT_TAB_GAP;
}

int ui_tabs_pseudo(cui_ctx *ui, const char *id, const char *title, bool active) {
    tab_paint tp;
    memset(&tp, 0, sizeof tp);
    yc_snprintf(tp.name, sizeof tp.name, "%s", title);
    tp.kind = TAB_PSEUDO_TERM;
    tp.active = active;
    tp.hovered = kit_hovering(ui, id);
    tp.trail = KIT_TAB_GAP;
    cui_rect last = cui_get_rect(ui, cui_make_id(ui, id));
    cui_vec2 m = cui_mouse_pos(ui);
    cui_rect x = { last.x + last.w - tp.trail - 6 - 16, last.y + (last.h - 16) / 2, 16, 16 };
    tp.close_hovered = tp.hovered && m.x >= x.x && m.x < x.x + x.w && m.y >= x.y && m.y < x.y + x.h;
    float w = ui_tabs_pseudo_width(ui, tp.name) - KIT_TAB_GAP;
    cui_canvas_result r = kit_painted(ui, id, CUI_PX(w + tp.trail), CUI_PX(KIT_TAB_HEIGHT), paint_tab, &tp, sizeof tp);
    return r.clicked ? (tp.close_hovered ? 2 : 1) : 0;
}

/* the dragged tab at the pointer, over the page: the current tab's look, raised by a shadow; dimmed where letting go
 * would leave it where it was */
typedef struct { tab_paint tp; cui_rect r; bool nowhere; } lift_paint;

static void paint_lift(cui_ctx *ui, cui_rect full, void *user) {
    (void)full;
    lift_paint *l = user;
    const kit_palette *p = kit_pal();
    cui_draw_shadow(ui, l->r, CUI_CORNERS(KIT_RADIUS_TAB), 12, 0, (cui_vec2){ 0, 3 }, kit_c(p->shadow));
    cui_draw_rect_border(ui, l->r, CUI_CORNERS(KIT_RADIUS_TAB), kit_c(p->popup_bg), kit_c(p->popup_border), 1);
    paint_tab(ui, l->r, &l->tp);
    if (l->nowhere) cui_draw_rect(ui, l->r, CUI_CORNERS(KIT_RADIUS_TAB), kit_c(kit_alpha(p->popup_bg, 0.45f)));
}

/* the dragged tab at the pointer: along its strip it keeps to the strip (and within it); off it, it goes with the
 * pointer, held where it was pressed. Between the two it eases (LIFT_EASE). */
static void lift_tab(cui_ctx *ui, int leaf, const tab_paint *src, float w, cui_rect strip, cui_vec2 m) {
    lift_paint l;
    l.tp = *src;
    l.tp.active = true;
    l.tp.hovered = l.tp.close_hovered = l.tp.divider = l.tp.lifted = false;
    l.tp.trail = l.tp.dx = 0;
    float x = m.x - T.grab_dx, y = m.y - T.grab_dy;   /* off the strip */
    float sx = x, sy = strip.y;                       /* along it */
    if (sx > strip.x + strip.w - w) sx = strip.x + strip.w - w;
    if (sx < strip.x) sx = strip.x;
    /* as offsets from the pointer, so the ease follows it */
    cui_vec2 on = { sx - m.x, sy - m.y }, off = { x - m.x, y - m.y }, to = T.out ? off : on;
    if (T.out != T.lift_out) {
        cui_vec2 was = T.lift_out ? off : on;
        float p = kit_clock_progress(ui, T.lift_clock);   /* from where it is now, partway through an ease */
        T.lift_from_x = T.lift_from_x + (was.x - T.lift_from_x) * p;
        T.lift_from = T.lift_from + (was.y - T.lift_from) * p;
        T.lift_out = T.out;
        T.lift_clock = kit_clock_start(ui, LIFT_EASE);
    } else if (kit_clock_done(ui, T.lift_clock)) {
        T.lift_from_x = to.x;
        T.lift_from = to.y;
    }
    l.r = (cui_rect){ m.x + kit_clock_between(ui, T.lift_clock, T.lift_from_x, to.x), m.y + kit_clock_between(ui, T.lift_clock, T.lift_from, to.y), w,
                      KIT_TAB_HEIGHT };
    int side;
    l.nowhere = T.out && drop_target(m, leaf, &side) < 0;
    T.lift = l.r;
    cui_paint_overlay(ui, paint_lift, &l, sizeof l);
}

/* self test: the lifted tab last frame (w 0: none) */
cui_rect ui_tabs_test_lift(void) { return T.lift; }

static tab_paint ghost_paint;

static void tab_ghost(cui_ctx *ui) {
    double g = (yc_now() - GHOST.at) / TAB_GROW;
    if (g >= 1) { GHOST.on = false; return; }
    float e = 1 - (float)((1 - g) * (1 - g) * (1 - g)), w = roundf(GHOST.w * (1 - e));
    ghost_paint.trail = 0;
    if (w >= 1) cui_canvas(ui, "tab-ghost", CUI_PX(w), CUI_PX(KIT_TAB_HEIGHT), paint_tab, &ghost_paint, sizeof ghost_paint);
    cui_request_wakeup(ui, 0);
}

static int test_pick = -1;   /* self test: this tab as clicked in its strip */
void ui_tabs_test_pick(int i) { test_pick = i; }

void ui_tabs_strip(cui_ctx *ui, int leaf, float max_w) {
    static cui_rect closes[MAX_TABS];
    static double last_click;
    static int last_tab = -1;
    cui_vec2 mouse = cui_mouse_pos(ui);
    int close_tab = -1, pick = -1, pin = -1, close_k = -1;
    static tab_paint ghost_tp;
    int drawn_last = -1;
    int list[MAX_TABS], nl = 0, shown = ui_pane_tab(leaf);   /* this pane's tabs, in order */
    for (int i = 0; i < M.ntabs; i++)   /* C: the threads are pages, not the panel's tabs */
        if (M.tabs[i].pane == leaf && !(ui_lay()->thread_page && (M.tabs[i].kind == TAB_THREAD || M.tabs[i].kind == TAB_DRAFT))) list[nl++] = i;
    /* first every tab's paint and width; then the run of them that fits, the shown one in it */
    static tab_paint tps[MAX_TABS];
    static float ws[MAX_TABS];
    for (int k = 0; k < nl; k++) {
        int i = list[k], next = k + 1 < nl ? list[k + 1] : -1;
        ui_tab *t = &M.tabs[i];
        tab_paint tp;
        memset(&tp, 0, sizeof tp);
        tab_title(t, tp.name, sizeof tp.name);
        yc_snprintf(tp.file, sizeof tp.file, "%s", tp.name);
        tp.kind = t->kind;
        tp.active = i == shown;
        tp.preview = t->preview;
        ui_thread *th = model_thread(t->thread);
        tp.busy = t->kind == TAB_THREAD && th && ui_thread_busy(th);
        tp.modified = t->kind == TAB_FILE && ui_editor_dirty(t->root, t->path);
        char id[32];
        yc_snprintf(id, sizeof id, "tab-%u", (unsigned)t->uid);
        tp.hovered = kit_hovering(ui, id);
        tp.close_hovered = tp.hovered && mouse.x >= closes[i].x && mouse.x < closes[i].x + closes[i].w && mouse.y >= closes[i].y &&
                           mouse.y < closes[i].y + closes[i].h;
        /* the divider: between two tabs neither of which is current or hovered */
        tp.divider = next >= 0 && !tp.active && next != shown && !tp.hovered;
        /* same-named files: the folders that tell them apart */
        char folder[128] = "";
        if (t->kind == TAB_FILE && t->path) {
            const char *others[MAX_TABS];
            int no = 0;
            for (int j = 0; j < M.ntabs; j++) {
                ui_tab *o = &M.tabs[j];
                if (j == i || o->kind != TAB_FILE || !o->path) continue;
                char on[128];
                tab_title(o, on, sizeof on);
                if (!strcmp(on, tp.name)) others[no++] = o->path;
            }
            if (no) kit_distinct_folder(t->path, others, no, folder, sizeof folder);
        }
        /* Winc's tab_labels: as wide as the text, 80 to 180; a name cut in the middle, the folder at most 40 % of the room */
        float text = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, tp.name, -1).width;
        if (folder[0]) text += 6 + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, folder, -1).width;
        float w = (float)(int)(text + TAB_CHROME + 0.999f);
        if (w < KIT_TAB_MIN) w = KIT_TAB_MIN;
        if (w > KIT_TAB_MAX) w = KIT_TAB_MAX;
        float room = w - TAB_CHROME;
        char full[128];
        yc_snprintf(full, sizeof full, "%s", tp.name);
        if (!folder[0]) kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, full, room, true, tp.name, sizeof tp.name);
        else {
            float fw = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, folder, -1).width;
            if (fw > room * 0.4f) fw = room * 0.4f;
            kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, full, room - 6 - fw, true, tp.name, sizeof tp.name);
            float left = room - 6 - cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, tp.name, -1).width;
            float whole = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, folder, -1).width;
            if (left >= (whole < 24 ? whole : 24)) kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, folder, left, true, tp.folder, sizeof tp.folder);
        }
        tps[k] = tp;
        ws[k] = w;
    }
    /* more than fit: every tab in a strip of the room less the menu's, scrolled smoothly by the wheel (CUI's strip
     * scroll area); the menu and what comes after the strip stay where they are */
    int lo = 0, hi = nl - 1, ks = 0;
    for (int k = 0; k < nl; k++) if (list[k] == shown) ks = k;
    float total = 0, at_shown = 0;
    for (int k = 0; k < nl; k++) {
        if (k == ks) at_shown = total;
        total += ws[k] + (k + 1 < nl ? KIT_TAB_GAP : 0);
    }
    bool overflow = max_w > 0 && total > max_w && nl > 1;
    float view = max_w - MORE_BUTTON - KIT_TAB_GAP;
    if (view < KIT_TAB_MIN) view = KIT_TAB_MIN;
    char sid[24];
    yc_snprintf(sid, sizeof sid, "tabs-scroll-%d", leaf);
    int hidden = 0;
    if (overflow) {   /* the shown tab brought into sight when it changes (opened, picked from the menu); else the wheel's */
        cui_scroll_info si = cui_scroll_get(ui, sid);
        int uid = ks < nl ? (int)M.tabs[list[ks]].uid + 1 : 0;
        if (uid != T.shown_was[leaf] && si.view_w > 0) {
            /* asked again each frame until it is there: a tab just opened is not in the last layout's content yet,
             * and grows for TAB_GROW, so the first ask is cut to the old end */
            float w = ws[ks] < si.view_w ? ws[ks] : si.view_w, want = si.x;
            if (at_shown < si.x) want = at_shown;
            else if (at_shown + w > si.x + si.view_w) want = at_shown + w - si.view_w;
            if (fabsf(want - si.x) < 0.5f) T.shown_was[leaf] = uid;
            else cui_scroll_to_x(ui, sid, want);
        }
        float pos = 0;
        for (int k = 0; k < nl; k++) {   /* not wholly in sight: counted in the menu's tooltip */
            if (pos < si.x - 0.5f || pos + ws[k] > si.x + si.view_w + 0.5f) hidden++;
            pos += ws[k] + KIT_TAB_GAP;
        }
    } else T.shown_was[leaf] = 0;
    cui_row(ui, .gap = 0, .align = CUI_ALIGN_CENTER) {
    if (overflow)
        cui_scroll_begin(ui, &(cui_scroll_opts){ .id = sid, .horizontal = true, .strip = true, .width = CUI_PX(view), .height = CUI_PX(KIT_TAB_HEIGHT) });
    cui_row(ui, .gap = 0, .align = CUI_ALIGN_CENTER) {   /* each tab's canvas holds the gap after it */
    for (int k = lo; k <= hi && k < nl; k++) {
        int i = list[k];
        ui_tab *t = &M.tabs[i];
        tab_paint tp = tps[k];
        float w = ws[k];
        char id[32];
        yc_snprintf(id, sizeof id, "tab-%u", (unsigned)t->uid);
        if (GHOST.on && GHOST.leaf == leaf && GHOST.pos == k) tab_ghost(ui);
        drawn_last = k;
        if (overflow && w > view) w = view;
        if (t->opened > 0) {   /* a new tab grows to its width (Winc's TAB_SLIDE), the ones after it making room */
            double g = (yc_now() - t->opened) / TAB_GROW;
            if (g < 1) { float e = 1 - (float)((1 - g) * (1 - g) * (1 - g)); w = roundf(w * e); cui_request_wakeup(ui, 0); }
            else t->opened = 0;
        }
        tp.trail = k < hi ? KIT_TAB_GAP : 0;
        if (k == hi) tp.divider = false;
        tp.lifted = i == T.drag && T.dragging && !T.cancelled;
        tp.dx = slide_left(ui, i);
        if (tp.lifted || (k + 1 <= hi && list[k + 1] == T.drag && T.dragging && !T.cancelled)) tp.divider = false;   /* none against the slot */
        cui_canvas_result r = cui_canvas_ex(ui, id, CUI_PX(w + tp.trail), CUI_PX(KIT_TAB_HEIGHT), paint_tab, &tp, sizeof tp,
                                            &(cui_canvas_opts){ .unclipped = tp.dx != 0 });   /* sliding: drawn past its own box */
        r.rect.w -= tp.trail;
        T.rects[i] = r.rect;
        if (r.pressed && !tp.close_hovered && T.drag < 0 && !T.cancelled) {   /* pressed holds while down */
            T.drag = i;
            T.drag_x0 = mouse.x;
            T.press_y = mouse.y;
            T.grab_dx = mouse.x - r.rect.x;
            T.grab_dy = mouse.y - r.rect.y;
            T.dragging = T.out = false;
        }
        closes[i] = (cui_rect){ r.rect.x + r.rect.w - 22, r.rect.y + (r.rect.h - 16) / 2, 16, 16 };
        if (r.clicked) {
            if (tp.close_hovered) { close_tab = i; close_k = k; ghost_tp = tp; GHOST.w = w; }
            else {
                double now = cui_time(ui);
                if (last_tab == i && now - last_click < 0.35) pin = i;
                last_click = now;
                last_tab = i;
                pick = i;
            }
        }
        if (r.hovered && !tp.close_hovered && t->kind == TAB_FILE && t->path) kit_tooltip(ui, t->path, UI_K_NONE);
    }
    if (GHOST.on && GHOST.leaf == leaf && GHOST.pos > drawn_last) tab_ghost(ui);   /* the last one closed */
    }
    if (overflow) cui_scroll_end(ui);
    if (overflow) {   /* every tab of the pane, those out of sight too */
        char more[24];
        TRF(more, sizeof more, tabs_more, TN("n", hidden));
        cui_gap(ui, KIT_TAB_GAP);
        kit_dropdown(ui, more, .icon = CUI_ICON_ELLIPSIS, .tip = more, .placement = CUI_PLACE_BOTTOM_END, .width = 260) {
            for (int k = 0; k < nl; k++) {
                cui_push_id_int(ui, k);
                if (kit_menu_item(ui, tps[k].name, .checked = list[k] == shown)) pick = list[k];
                cui_pop_id(ui);
            }
        }
    }
    }
    if (overflow) {   /* the strip in sight (its tabs scroll inside it) and the menu */
        cui_rect v = cui_get_rect(ui, cui_make_id(ui, sid));
        T.strip[leaf] = (cui_rect){ v.x, v.y, v.w + KIT_TAB_GAP + MORE_BUTTON, v.h };
        T.more[leaf] = (cui_rect){ v.x + v.w + KIT_TAB_GAP, v.y, MORE_BUTTON, v.h };
    } else if (nl > 0) {   /* where the strip was, for a drag next frame (a pane may have no tab yet) */
        cui_rect a = T.rects[list[0]], b = T.rects[list[nl - 1]];
        T.strip[leaf] = (cui_rect){ a.x, a.y, b.x + b.w - a.x, a.h };
    } else T.strip[leaf] = (cui_rect){ 0 };
    if (!overflow) T.more[leaf] = (cui_rect){ 0 };
    if (T.drag >= 0 && T.drag < M.ntabs && M.tabs[T.drag].pane == leaf) {   /* dragging a tab: along its strip, or out over the panes */
        int d = T.drag, at = -1;
        for (int k = 0; k < nl; k++) if (list[k] == d) at = k;
        cui_rect self = T.rects[d], strip = T.strip[leaf];
        T.owner_seen = cui_time(ui);
        if (T.dragging && !T.cancelled && cui_key_pressed(ui, CUI_KEY_ESCAPE)) { T.cancelled = true; T.out = false; }
        if (T.cancelled) {   /* Esc: nothing more from this press */
            pick = close_tab = pin = -1;
            if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) { T.drag = -1; T.cancelled = T.dragging = T.out = false; }
        } else if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
            if (T.out) {   /* dropped on a pane: into it, or split it at that edge */
                int side = -1, target = drop_target(mouse, leaf, &side);
                if (target == leaf && nl == 1) target = -1;   /* the strip's one tab (a C page's threads not counted) */
                if (target >= 0 && side >= 0) target = ui_pane_split(target, side, d);
                else if (target >= 0) ui_pane_move(d, target);
                if (target >= 0) {
                    for (int k = 0; k < M.ntabs; k++) if (M.tabs[k].pane == target && M.tabs[k].shown) ui_tab_activate(k);
                }
            }
            T.drag = -1;
            T.dragging = T.out = false;
        } else {
            if (!T.dragging && hypotf(mouse.x - T.drag_x0, mouse.y - T.press_y) > 4) {
                T.dragging = true;
                T.lift_out = false;
                T.lift_from_x = T.lift_from = 0;
                T.lift_clock = kit_clock_start(ui, 0);
            }
            if (T.dragging) {   /* off its strip: past a tab's height above or below it, past its pane's room, or on another strip */
                float right = strip.x + (max_w > 0 ? max_w : strip.w) + KIT_TAB_HEIGHT;
                bool near = mouse.y >= strip.y - KIT_TAB_HEIGHT && mouse.y < strip.y + strip.h + KIT_TAB_HEIGHT && mouse.x >= strip.x - KIT_TAB_HEIGHT &&
                            mouse.x < right;
                T.out = !near || strip_at(mouse, leaf) >= 0;   /* back near its strip, it is put in order there again */
            }
            if (T.dragging && at >= 0) lift_tab(ui, leaf, &tps[at], self.w, strip, mouse);
            if (T.dragging && !T.out && at >= 0) {
                /* with a neighbour in sight only: the others' places are from an earlier frame. The one passed slides
                 * across the dragged one's width; the empty slot across the one passed. */
                if (at + 1 < nl && at + 1 <= hi && mouse.x - T.grab_dx + self.w > T.rects[list[at + 1]].x + T.rects[list[at + 1]].w / 2) {
                    int n = list[at + 1];
                    float wn = T.rects[n].w;
                    swap_tabs(d, n);
                    slide_start(ui, d, self.w + KIT_TAB_GAP);
                    slide_start(ui, n, -(wn + KIT_TAB_GAP));
                    T.drag = n;
                } else if (at > 0 && at - 1 >= lo && mouse.x - T.grab_dx < T.rects[list[at - 1]].x + T.rects[list[at - 1]].w / 2) {
                    int n = list[at - 1];
                    float wn = T.rects[n].w;
                    swap_tabs(d, n);
                    slide_start(ui, d, -(self.w + KIT_TAB_GAP));
                    slide_start(ui, n, wn + KIT_TAB_GAP);
                    T.drag = n;
                }
            }
            if (T.dragging) pick = close_tab = pin = -1;
        }
    } else if (T.drag >= 0 && (T.drag >= M.ntabs || (!cui_mouse_down(ui, CUI_MOUSE_LEFT) && cui_time(ui) - T.owner_seen > 0.25))) {
        /* another strip: the release is the dragged tab's strip's to handle (it may be drawn later this frame); only when
         * that strip is no longer drawn does the drag end here */
        T.drag = -1;
        T.dragging = T.out = T.cancelled = false;
    }
    if (T.drag < 0 || !T.dragging || T.cancelled) T.lift = (cui_rect){ 0 };
    if (pin >= 0) M.tabs[pin].preview = false;
    for (int k = 0; k < nl && test_pick >= 0; k++) if (list[k] == test_pick) { pick = test_pick; test_pick = -1; }
    if (pick >= 0) {
        ui_tab_activate(pick);
        if (ui_lay()->thread_page) M.panel_term = false;   /* C: a tab clicked is what the panel shows, in place of the terminal */
    }
    if (close_tab >= 0) {
        GHOST.on = true;
        GHOST.leaf = leaf;
        GHOST.pos = close_k;
        GHOST.at = yc_now();
        ghost_paint = ghost_tp;
        ghost_paint.hovered = ghost_paint.close_hovered = ghost_paint.active = false;
        ui_tab_close(close_tab);
    }
}

bool ui_tabs_test_ghost(void) { return GHOST.on; }   /* self test: a closed tab still narrowing */
