/* The files panel: the thread's folder as a tree, folders listed on demand by
 * the core, and a preview of the chosen file (source, rendered Markdown,
 * JSON or an image). Text files over 1 MB open in the editor too, read on a thread of their own. */
#include "proto/link.h"
#include "client/res.h"
#include "ui/ui_internal.h"
#include "ui/desk/rtools.h"
#include "ui/servers.h"
#include <ykit/tree.h>
#include "text/csv.h"
#include <cui/cui_app.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ykit/split.h>

#define TREE_INDENT 14.0f

static struct {
    char *path;                 /* the picture shown (its view's zoom kept while it is) */
    cui_image_view view;
} IMG;

/* a folder of the tree: its RK_DIR, used while the tree shows it (watched: it follows the disk); NULL
 * until it is listed */
static yc_rkey dir_key(const char *path) {
    yc_rkey k = { RK_DIR, M.files.root, 0, path };
    return k;
}

static const ui_dir *find_dir(const char *path) {
    if (!M.files.root) return NULL;
    return ui_res_use(dir_key(path), YC_PRIO_VISIBLE)->data;
}

/* every folder the tree shows, asked again (the Refresh button) */
void ui_files_refresh(void) {
    if (M.files.root) ui_res_refresh(ui_rkey(RK_GITSTATUS, M.files.root));   /* the Refresh button: the letters too */
    ui_res_refresh(dir_key(""));
    for (int i = 0; i < M.files.nopen; i++) ui_res_refresh(dir_key(M.files.open[i]));
}

bool ui_files_test_has(const char *path) {   /* self test: the tree lists path (its folder as listed now) */
    const char *slash = strrchr(path, '/');
    char parent[512];
    yb_snprintf(parent, sizeof parent, "%.*s", slash ? (int)(slash - path) : 0, path);
    const ui_res *r = M.files.root ? ui_res_peek(dir_key(parent)) : NULL;
    const ui_dir *d = r ? r->data : NULL;
    for (int i = 0; d && i < d->n; i++) if (!strcmp(d->names[i], slash ? slash + 1 : path)) return true;
    return false;
}

int ui_files_test_ignored(const char *path) {   /* self test: the tree has path as ignored by git (1) or not (0); -1 not listed yet */
    const char *slash = strrchr(path, '/');
    char parent[512];
    yb_snprintf(parent, sizeof parent, "%.*s", slash ? (int)(slash - path) : 0, path);
    const ui_dir *d = find_dir(parent);
    for (int i = 0; d && i < d->n; i++) if (!strcmp(d->names[i], slash ? slash + 1 : path)) return d->ignored[i];
    return -1;
}

int ui_files_test_more(const char *path, int *listed) {   /* self test (B6): a folder's entries listed and those past the limit */
    const ui_dir *d = find_dir(path);
    if (listed) *listed = d ? d->n : 0;
    return d ? d->more : -1;
}

bool ui_files_test_listed(void) {   /* self test: the tree's root is listed */
    const ui_res *r = M.files.root ? ui_res_peek(dir_key("")) : NULL;
    return r && r->state == RS_READY;
}

static int open_index(const char *path) {
    for (int i = 0; i < M.files.nopen; i++) if (!strcmp(M.files.open[i], path)) return i;
    return -1;
}

static void toggle_open(int64_t root, const char *path) {
    ui_files *F = &M.files;
    int i = open_index(path);
    if (i >= 0) {
        free(F->open[i]);
        F->open[i] = F->open[--F->nopen];
        return;
    }
    F->open = realloc(F->open, sizeof(char *) * (size_t)(F->nopen + 1));
    F->open[F->nopen++] = yb_strdup(path);   /* listed as the tree uses it (find_dir) */
    (void)root;
}

/* the file the files view and the focused pane show: its content is a resource (model_file), used
 * by whoever draws it */
void ui_files_open(int64_t root, const char *path) {
    (void)root;
    ui_files *F = &M.files;
    yb_replace(&F->path, path);
    F->goto_line = F->goto_at = F->goto_len = 0;
    F->markdown_source = false;
}

/* the text of a file as on disk: its copy's, or the editor's base once the editor took the copy's;
 * NULL until it is here (taken and gone: asked for again) */
static const char *shown_text(int64_t root, const char *path, const ui_file_state *fs) {
    if (fs->kind != FILE_TEXT) return NULL;
    if (fs->body) return fs->body;
    const char *base = kit_editor_base(root, path);
    if (base) return base;
    if (fs->taken) model_file_refetch(root, path);
    return NULL;
}

/* the start of a wait for a text whose file is here but whose words are not (the editor took them, they are sent again):
 * the frame before's, when it waited too, else now */
static double text_wait_since(cui_ctx *ui) {
    static double since;
    static uint64_t frame;
    uint64_t f = cui_frame_count(ui);
    if (f - frame > 2 || !since) since = cui_time(ui);
    frame = f;
    return since;
}

/* The tab's file while it is on its way: for 150 ms the pane keeps showing the document it had (the
 * new one, read in a frame or two, takes its place with no empty frame between); after that, code
 * placeholders where the editor will be, and the text fades in over them when it comes */
#define FILE_FADE 0.12
#define FILE_HOLD 0.15
static struct { int64_t root; char *path; bool waited, held; double shown_at, since; } FV;

static char fv_drew;   /* self test: what the file tab drew last: h held, e empty, s placeholders, c content */
char ui_files_test_drew(void) { return fv_drew; }
void ui_files_test_reset(void) { fv_drew = 0; }

static void file_wait(cui_ctx *ui, const ui_file_state *fs) {
    double now = cui_time(ui);
    if (!FV.since) FV.since = fs->since > 0 ? fs->since : now;
    if (now - FV.since < FILE_HOLD && kit_editor_view_held(ui)) { FV.held = true; fv_drew = 'h'; cui_request_wakeup(ui, (float)(FILE_HOLD - (now - FV.since))); return; }
    /* nothing to hold (the first file of the pane, a restored session): placeholders at once; after a hold,
     * from its end. The text fades in over them */
    FV.waited = true;
    fv_drew = 's';
    kit_skeleton_box(ui, "file-wait", CUI_FILL, CUI_FILL, KIT_SKELETON_CODE, UI_CODE_LINE, FV.held ? FV.since : KIT_AT_ONCE(FV.since));
}

/* the content's opacity this frame: 1, or fading in after a wait */
static float file_shown(cui_ctx *ui) {
    double now = cui_time(ui);
    if (FV.waited) { FV.waited = false; FV.shown_at = now; }
    if (FV.shown_at <= 0 || now - FV.shown_at >= FILE_FADE) { FV.shown_at = 0; return 1; }
    cui_request_wakeup(ui, 0);
    float k = (float)((now - FV.shown_at) / FILE_FADE);
    return k < 0.02f ? 0.02f : k;
}

/* the read only view's colors, worked out once per version of the text */
static struct { char *path; uint64_t ver, syn; const char *text; cui_syntax_span *spans; int n; } PV;

static void preview_spans(const char *path, uint64_t ver, const char *text) {
    uint64_t syn = yb_syn_set_version(ui_syn_set());   /* Y5: a new language set colors it again */
    if (PV.path && !strcmp(PV.path, path) && PV.ver == ver && PV.text == text && PV.syn == syn) return;
    PV.syn = syn;
    free(PV.spans);
    PV.spans = NULL;
    PV.n = 0;
    yb_replace(&PV.path, path);
    PV.ver = ver;
    PV.text = text;
    if (text) PV.spans = ui_syntax_spans(ui_syntax_for_path(path, text), text, strlen(text), &PV.n);
}

/* the tree shows a root's folder: kept as it is (open folders, scroll, git letters) while it is that
 * root's, as for every thread on the folder; listed afresh for another root */
static void files_follow(int64_t root) {
    if (M.files.root != root) model_files_reset(root);
}

void ui_show_files(int64_t root) {
    if (!root) return;
    M.diff_open = true;
    M.panel = PANEL_FILES;
    files_follow(root);
}

/* One row of the tree, Winc's (crates/winc-app/src/view/workspace/sidebar.rs,
 * draw_tree_entry): a pill 8 in from the card's edges, indent guides, the
 * chevron at 14 + depth * 16 + 4, the icon 14 after it, the name at 48 +
 * depth * 16; folders in the muted color, files in the text color. */
typedef struct {
    char name[256];
    int depth;
    bool dir, open, selected, hovered, focused;
    float turn;              /* the chevron: 0 closed, 1 open, between while it turns */
    char git;                /* the git letter, 0 none: a folder shows a dot */
    bool agent;              /* the agent changed it this turn: a spark after the name */
    bool ignored;            /* git ignores it: its icon faded, its name dim */
    unsigned char link;      /* UI_LINK_*: a symbolic link, a small arrow on its icon's corner; broken: in red, its name dim */
} tree_row_paint;

#define IGNORED_ICON_ALPHA 0.45f

static kit_color git_color(const kit_palette *p, char letter) {
    switch (letter) {
    case 'M': case 'R': return p->git[KIT_GIT_MODIFIED];
    case 'A': case 'U': return p->git[KIT_GIT_ADDED];
    case 'D': return p->git[KIT_GIT_DELETED];
    default: return p->git[KIT_GIT_CONFLICT];
    }
}

/* the row's icon: a folder or the file's kind, faded when git ignores it; a link's arrow out of its lower left corner */
static void tree_icon(cui_ctx *ui, float x, float cy, void *u) {
    const tree_row_paint *r = u;
    const kit_palette *p = kit_pal();
    if (r->dir) {
        cui_color fc = kit_c(p->folder);
        if (r->ignored) fc.a = (uint8_t)roundf(fc.a * IGNORED_ICON_ALPHA);
        ui_icon_folder(ui, x, roundf(cy - 6), r->open, fc);
    } else ui_icon_file_faded(ui, x + 1.5f, cy, r->name, p->dark, r->ignored ? IGNORED_ICON_ALPHA : 1);
    if (r->link) {
        float bx = roundf(x - 2), by = roundf(cy + 1);
        kit_stroke a[3] = { { KIT_STROKE_LINE, { bx + 0.5f, by + 6.5f, bx + 6, by + 1, 0 } }, { KIT_STROKE_LINE, { bx + 2.5f, by + 1, bx + 6, by + 1, 0 } },
                           { KIT_STROKE_LINE, { bx + 6, by + 1, bx + 6, by + 4.5f, 0 } } };
        kit_stroke_draw(ui, a, 3, KIT_STROKE_W, kit_c(r->link == UI_LINK_BROKEN ? p->git[KIT_GIT_DELETED] : p->text));
    }
}

/* ycode's own mark after an agent's file: a four-pointed spark in the accent */
static void tree_spark(cui_ctx *ui, float x, float cy, void *u) {
    (void)u;
    const kit_palette *p = kit_pal();
    float sx = x + 8, a = 3.5f, b = 1.0f;
    kit_stroke s[4] = { { KIT_STROKE_LINE, { sx, cy - a, sx + b, cy - b, 0 } }, { KIT_STROKE_LINE, { sx + b, cy - b, sx + a, cy, 0 } },
                       { KIT_STROKE_LINE, { sx + a, cy, sx + b, cy + b, 0 } }, { KIT_STROKE_LINE, { sx + b, cy + b, sx, cy + a, 0 } } };
    kit_stroke t[4] = { { KIT_STROKE_LINE, { sx, cy - a, sx - b, cy - b, 0 } }, { KIT_STROKE_LINE, { sx - b, cy - b, sx - a, cy, 0 } },
                       { KIT_STROKE_LINE, { sx - a, cy, sx - b, cy + b, 0 } }, { KIT_STROKE_LINE, { sx - b, cy + b, sx, cy + a, 0 } } };
    kit_stroke_draw(ui, s, 4, KIT_STROKE_W, kit_c(p->accent));
    kit_stroke_draw(ui, t, 4, KIT_STROKE_W, kit_c(p->accent));
}

/* a file's row as YKit's tree row (ykit/tree.h): Winc's git mark at the right end (a file's letter, a dot on a folder
 * with changes in it), the name in the mark's color, dim when ignored or a broken link */
static void paint_tree_row(cui_ctx *ui, cui_rect row, void *user) {
    const tree_row_paint *r = user;
    const kit_palette *p = kit_pal();
    kit_tree_row k = {
        .depth = r->depth, .expandable = r->dir, .turn = r->turn, .selected = r->selected, .focused = r->focused, .hovered = r->hovered,
        .label = r->name,
        .label_color = r->git ? git_color(p, r->git) : r->ignored || r->link == UI_LINK_BROKEN ? p->text_dim : p->text,
        .mark = r->git, .mark_dot = r->dir, .mark_color = r->git ? git_color(p, r->git) : p->text,
        .icon = tree_icon, .after_label = r->agent ? tree_spark : NULL, .u = (void *)r,
    };
    kit_tree_row_paint(ui, row, &k);
}

/* ---- a new file or folder: a field in the tree, at the top of its folder (Winc's tree entry) ---- */

static struct {
    bool on, dir, focus;
    char parent[512];      /* the folder it goes in, "" the root */
    char name[256];
} NEW;

static void parent_of(const char *path, char *out, size_t cap) {
    const char *slash = path ? strrchr(path, '/') : NULL;
    yb_snprintf(out, cap, "%.*s", slash ? (int)(slash - path) : 0, slash ? path : "");
}

/* a name field for a new file or folder in `parent` ("" the root; NULL: beside the file shown,
 * or in the folder clicked last) */
static void new_in(int64_t root, bool dir, const char *parent) {
    if (!root) return;
    memset(&NEW, 0, sizeof NEW);
    NEW.on = NEW.focus = true;
    NEW.dir = dir;
    if (parent) yb_snprintf(NEW.parent, sizeof NEW.parent, "%s", parent);
    else if (M.files.folder_pick && *M.files.folder_pick) yb_snprintf(NEW.parent, sizeof NEW.parent, "%s", M.files.folder_pick);
    else parent_of(M.files.path, NEW.parent, sizeof NEW.parent);
    /* the folders above it open, so the field shows */
    char at[512] = "";
    for (const char *p = NEW.parent; *p;) {
        const char *s = strchr(p, '/');
        size_t n = s ? (size_t)(s - NEW.parent) : strlen(NEW.parent);
        yb_snprintf(at, sizeof at, "%.*s", (int)n, NEW.parent);
        if (open_index(at) < 0) toggle_open(root, at);
        if (!s) break;
        p = s + 1;
    }
}

void ui_files_new(int64_t root, bool dir) { new_in(root, dir, NULL); }

/* A name typed in the tree (a new entry, a rename), as Winc's draw_name_input: no box of its own,
 * the row's pill in the hover color under it, so the line reads as the row it becomes; the
 * indent guides, the icon (the file's kind follows the name as it is typed) and the text where
 * a row's are. */
typedef struct { bool dir, open; int depth; char name[256]; } entry_paint;

static void paint_entry(cui_ctx *ui, cui_rect row, void *user) {
    const entry_paint *e = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect(ui, (cui_rect){ row.x + 8, row.y + 1, row.w - 16, row.h - 2 }, CUI_CORNERS(KIT_RADIUS_ROW), kit_over(p->editor_bg, p->hover));
    float cy = row.y + row.h / 2;
    kit_tree_guides(ui, row, e->depth);
    float x = kit_tree_icon_x(row, e->depth);
    if (e->dir) ui_icon_folder(ui, x, roundf(cy - 6), e->open, kit_c(p->folder));
    else ui_icon_file(ui, x + 1.5f, cy, e->name, p->dark);
}

static int name_field(cui_ctx *ui, const char *id, int depth, bool dir, char *buf, size_t cap, const char *placeholder, bool autofocus) {
    int r = 0;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(KIT_TREE_ROW)) {
        entry_paint e;
        memset(&e, 0, sizeof e);
        e.dir = dir;
        e.depth = depth;
        yb_snprintf(e.name, sizeof e.name, "%s", buf);
        cui_canvas(ui, "entry-pill", CUI_FILL, CUI_FILL, paint_entry, &e, sizeof e);
        cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .pad_left = kit_tree_label_x((cui_rect){ 0 }, depth), .pad_right = 12) {
            r = kit_input(ui, id, buf, cap, .placeholder = placeholder, .autofocus = autofocus, .height = KIT_TREE_ROW - 4);
        }
    }
    return r;
}

/* a rename in place: the row's name becomes a field */
static struct {
    bool on, focus;
    char path[512];        /* what is renamed */
    char name[256];
    char pending[512];     /* sent, the reply not back yet: the old path */
} REN;

/* the reply: the folder listed again; a new file opens; tabs follow a rename and close for the trash */
static void sel_collected(int op, bool ok, const char *path);
static void open_renamed(const char *from, const char *to);

void ui_files_op_done(int64_t root, int op, bool ok, const char *path, const char *error, const char *from) {
    sel_collected(op, ok, path);
    if (!ok) {
        if (error) { yb_replace(&M.toast_text, error); M.toast_tone = 2; }
        if (op == FILE_OP_RENAME) REN.pending[0] = 0;   /* only the rename's own reply ends it */
        return;
    }
    if (!path) return;
    if (op == FILE_OP_RENAME && REN.pending[0]) { ui_tabs_renamed(root, REN.pending, path); open_renamed(REN.pending, path); REN.pending[0] = 0; }
    if (op == FILE_OP_MOVE && from) { ui_tabs_renamed(root, from, path); if (root == M.files.root) open_renamed(from, path); }
    if (op == FILE_OP_TRASH) ui_tabs_removed(root, path);
    if (root != M.files.root) return;
    char parent[512];
    if (op == FILE_OP_MOVE && from) { parent_of(from, parent, sizeof parent); ui_res_refresh(dir_key(parent)); }   /* the folder it left */
    parent_of(path, parent, sizeof parent);
    ui_res_refresh(dir_key(parent));   /* at once, not when the folder's watch tells */
    if (op == FILE_OP_NEW_FILE) ui_tab_open_file(root, path, false);
}

static void rename_entry(cui_ctx *ui, int64_t root, int depth, bool dir) {
    {
        int r = name_field(ui, "ren-name", depth, dir, REN.name, sizeof REN.name, TR(files_new_name), REN.focus);
        REN.focus = false;
        if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) REN.on = false;
        if (r & CUI_SUBMITTED) {
            REN.on = false;
            const char *slash = strrchr(REN.path, '/'), *old = slash ? slash + 1 : REN.path;
            if (REN.name[0] && strcmp(REN.name, old) && !strchr(REN.name, '/') && strcmp(REN.name, ".") && strcmp(REN.name, "..")) {
                char *to = slash ? yb_printf("%.*s/%s", (int)(slash - REN.path), REN.path, REN.name) : yb_strdup(REN.name);
                yb_snprintf(REN.pending, sizeof REN.pending, "%s", REN.path);
                ui_cmd(CMD_FILE_OP, 0, root, REN.path, to, FILE_OP_RENAME, 0);
                free(to);
            }
        }
    }
}

static void new_in(int64_t root, bool dir, const char *parent);

/* ---- several rows selected (Shift for a range, Cmd/Ctrl for one more), dragged to a folder (moved; Option/Alt: copied),
 * files from outside dropped on a folder (copied in). The selection is the window's (R5): the paths, sorted, so a row
 * asks in log n; with one row picked the tree marks the file shown, as before ---- */

#define SEL_MAX 4096           /* rows selected at most: past it a range stops there, a Cmd-click adds none */
#define DRAG_AFTER 4.0f        /* a press moved this far is a drag */
#define DRAG_OPEN_AFTER 0.7    /* a closed folder held over this long opens */
#define DRAG_EDGE 28.0f        /* the pointer this near the tree's top or bottom scrolls it */
#define DRAG_SCROLL 10.0f      /* points a frame */

static struct {
    int64_t root;
    char **p;
    int n;
    bool multi;                /* picked with Shift or Cmd: the tree marks these, not the file shown */
    char anchor[512];          /* a range's other end */
    int collect;               /* replies still to come of a drop: their new paths are selected */
} SEL;

static int sel_find(const char *path, bool *found) {
    int lo = 0, hi = SEL.n;
    while (lo < hi) {
        int mid = (lo + hi) / 2, c = strcmp(SEL.p[mid], path);
        if (!c) { *found = true; return mid; }
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    *found = false;
    return lo;
}

static bool sel_has(const char *path) { bool f; sel_find(path, &f); return f; }

static void sel_clear(void) {
    for (int i = 0; i < SEL.n; i++) free(SEL.p[i]);
    SEL.n = 0;
    SEL.multi = false;
}

static void sel_add(const char *path) {
    bool f;
    int at = sel_find(path, &f);
    if (f || SEL.n >= SEL_MAX) return;
    if (!SEL.p) SEL.p = malloc(sizeof *SEL.p * SEL_MAX);
    if (!SEL.p) abort();
    memmove(&SEL.p[at + 1], &SEL.p[at], sizeof *SEL.p * (size_t)(SEL.n - at));
    SEL.p[at] = yb_strdup(path);
    SEL.n++;
}

static void sel_remove(const char *path) {
    bool f;
    int at = sel_find(path, &f);
    if (!f) return;
    free(SEL.p[at]);
    memmove(&SEL.p[at], &SEL.p[at + 1], sizeof *SEL.p * (size_t)(SEL.n - at - 1));
    SEL.n--;
}

static void sel_only(const char *path) {
    sel_clear();
    sel_add(path);
    yb_snprintf(SEL.anchor, sizeof SEL.anchor, "%s", path);
}

/* is path under (or) folder? */
static bool within(const char *path, const char *folder) {
    size_t n = strlen(folder);
    if (!n) return true;
    return !strncmp(path, folder, n) && (path[n] == 0 || path[n] == '/');
}

/* the flat rows (below) are listed in tree order; a range is the rows between two of them, both in */
typedef struct { char *path, *name; int depth, parent, end; bool dir, open; } flat_row;
static flat_row *FL;
static int nfl;
static int flat_index(const char *path) {
    for (int i = 0; i < nfl; i++) if (FL[i].path && !strcmp(FL[i].path, path)) return i;
    return -1;
}

static void sel_range(const char *to) {
    const char *from = SEL.anchor[0] ? SEL.anchor : M.files.path ? M.files.path : to;
    int a = flat_index(from), b = flat_index(to);
    if (a < 0) a = b;
    if (b < 0) return;
    if (a > b) { int t = a; a = b; b = t; }
    char keep[512];
    yb_snprintf(keep, sizeof keep, "%s", SEL.anchor[0] ? SEL.anchor : from);
    sel_clear();
    for (int i = a; i <= b && SEL.n < SEL_MAX; i++) if (FL[i].path) sel_add(FL[i].path);
    yb_snprintf(SEL.anchor, sizeof SEL.anchor, "%s", keep);
    SEL.multi = true;
}

/* a Cmd-click with one row picked: from that row, when it is a folder clicked (the tree does not mark it) or the file
 * shown; else from the file shown (the row marked) */
static void sel_from_shown(void) {
    char base[512] = "";
    if (SEL.n == 1) {
        int i = flat_index(SEL.p[0]);
        if ((i >= 0 && FL[i].dir) || (M.files.path && !strcmp(M.files.path, SEL.p[0]))) yb_snprintf(base, sizeof base, "%s", SEL.p[0]);
    }
    if (!base[0] && M.files.path) yb_snprintf(base, sizeof base, "%s", M.files.path);
    sel_clear();
    if (base[0]) sel_add(base);
}

/* a row clicked: Shift a range from the anchor, Cmd/Ctrl one in or out, else that row alone (and opened, as before);
 * false when only the selection changed */
static bool sel_click(cui_ctx *ui, const char *child) {
    int mods = cui_key_mods(ui);
    if (mods & CUI_MOD_SHIFT) { sel_range(child); return false; }
    if (mods & CUI_MOD_PRIMARY) {
        if (!SEL.multi) sel_from_shown();
        if (sel_has(child)) sel_remove(child); else sel_add(child);
        yb_snprintf(SEL.anchor, sizeof SEL.anchor, "%s", child);
        SEL.multi = true;
        return false;
    }
    sel_only(child);
    return true;
}

/* the selected rows that are not inside another selected one (a folder moved takes what is in it), at most cap */
static int sel_tops(const char **out, int cap) {
    int n = 0;
    for (int i = 0; i < SEL.n && n < cap; i++) {
        bool inner = false;
        for (int k = 0; k < SEL.n && !inner; k++) inner = k != i && within(SEL.p[i], SEL.p[k]);   /* (sorted: a folder before what is in it) */
        if (!inner) out[n++] = SEL.p[i];
    }
    return n;
}

/* the drag: a press on a row, moved DRAG_AFTER, the rows it carries (the selection when the row is in it, else that row),
 * the folder under the pointer it would go in; files from outside the same way */
static struct {
    bool held, dragging, dropped;
    char press[512];
    bool press_dir;
    cui_vec2 at;
    bool outside;              /* files from the OS over the tree */
    int over;                  /* the target folder's flat row, -1 the root; target_ok false: none */
    bool target_ok, copy;
    char target[512];
    int hover_row;             /* a closed folder held over, since hover_since */
    double hover_since;
    int moves;                 /* self test: drops that sent their operations */
} DR = { .over = -1, .hover_row = -1 };

static cui_rect tree_area;     /* the tree's scroll area, last frame */
static uint64_t tree_area_frame;

/* the rows a drag carries, at most cap */
static int drag_items(const char **out, int cap) {
    if (SEL.multi && sel_has(DR.press)) return sel_tops(out, cap);
    out[0] = DR.press;
    return 1;
}

/* the folder under point m in the tree: a folder's row is it, a file's its folder, below the rows the root */
static void drop_target(cui_vec2 m, const cui_scroll_info *si) {
    DR.target_ok = false;
    DR.over = -1;
    if (m.x < tree_area.x || m.x >= tree_area.x + tree_area.w || m.y < tree_area.y || m.y >= tree_area.y + tree_area.h) return;
    int idx = (int)floorf((m.y - tree_area.y + si->y) / KIT_TREE_ROW);
    const char *target = "";
    if (idx >= 0 && idx < nfl && FL[idx].path) {
        if (FL[idx].dir) { DR.over = idx; target = FL[idx].path; }
        else { DR.over = FL[idx].parent; target = DR.over >= 0 ? FL[DR.over].path : ""; }
    }
    yb_snprintf(DR.target, sizeof DR.target, "%s", target);
    if (DR.outside) { DR.target_ok = true; return; }
    const char *items[SEL_MAX];
    int n = drag_items(items, SEL_MAX), moving = 0;
    for (int i = 0; i < n; i++) {
        if (within(DR.target, items[i])) return;   /* a folder into itself */
        char parent[512];
        parent_of(items[i], parent, sizeof parent);
        moving += strcmp(parent, DR.target) != 0;
    }
    DR.target_ok = DR.copy || moving > 0;   /* all already there: a move does nothing (a copy makes "a 2") */
}

/* let go on the target: a move (a copy with Option/Alt) of each row it carries; the new paths are selected as they come */
static void drop_rows(int64_t root) {
    const char *items[SEL_MAX];
    int n = drag_items(items, SEL_MAX), sent = 0;
    char **copies = malloc(sizeof *copies * (size_t)(n ? n : 1));   /* (the selection is cleared below: the paths kept) */
    if (!copies) abort();
    for (int i = 0; i < n; i++) copies[i] = yb_strdup(items[i]);
    sel_clear();
    for (int i = 0; i < n; i++) {
        char parent[512];
        parent_of(copies[i], parent, sizeof parent);
        if (DR.copy) { ui_cmd(CMD_FILE_OP, 0, root, copies[i], DR.target, FILE_OP_COPY, 0); sent++; }
        else if (strcmp(parent, DR.target)) {
            const char *name = yb_basename(copies[i]);
            char *to = *DR.target ? yb_printf("%s/%s", DR.target, name) : yb_strdup(name);
            ui_cmd(CMD_FILE_OP, 0, root, copies[i], to, FILE_OP_MOVE, 0);
            free(to);
            sent++;
        }
        free(copies[i]);
    }
    free(copies);
    SEL.collect = sent;
    if (DR.target[0] && open_index(DR.target) < 0) toggle_open(root, DR.target);   /* where they went, shown */
    DR.moves++;
}

/* files of this computer let go over a remote project's tree: sent to the folder of it they were let go on (desk/rtools.c) */
static void put_there(cui_ctx *ui, int64_t root, int n) {
    const char *at = model_root_path(root);
    const char **l = malloc(sizeof *l * (size_t)n);
    if (!l) abort();
    int k = 0;
    for (int i = 0; i < n; i++) {
        const char *f = cui_dropped_file(ui, i);
        if (f && *f) l[k++] = f;
    }
    if (at && k) {
        char *dir = DR.target[0] ? yb_printf("%s/%s", at, DR.target) : yb_strdup(at);
        ui_rtools_put(l, k, dir);
        free(dir);
    }
    free(l);
}

/* each frame before the rows: the press held, moved, let go; files from outside over the tree, dropped */
static void drag_update(cui_ctx *ui, int64_t root, const cui_scroll_info *si) {
    DR.dropped = false;
    cui_vec2 m = cui_mouse_pos(ui);
    bool was_outside = DR.outside;
    bool covered = ui_srvfiles_shown();   /* (a server's files are over it: theirs) */
    DR.outside = !DR.held && !covered && cui_file_drag_active(ui);
    int dropped_n = covered ? 0 : cui_dropped_file_count(ui);
    if (DR.outside || dropped_n) {
        DR.outside = true;
        DR.copy = true;
        drop_target(cui_file_drag_pos(ui), si);
        if (dropped_n && DR.target_ok) {   /* taken here: the composer does not attach them too */
            cui_claim_dropped_files(ui);
            if (M.core.remote) put_there(ui, root, dropped_n);   /* (this computer's paths say nothing to that one's core) */
            else {
                for (int i = 0; i < dropped_n; i++) {
                    const char *f = cui_dropped_file(ui, i);
                    if (f && *f) ui_cmd(CMD_FILE_OP, 0, root, f, DR.target, FILE_OP_IMPORT, 0);
                }
                sel_clear();
                SEL.collect = dropped_n;
            }
            if (DR.target[0] && open_index(DR.target) < 0) toggle_open(root, DR.target);
            DR.moves++;
        }
        if (!cui_file_drag_active(ui)) DR.outside = false;
        else cui_request_wakeup(ui, 0);
    } else if (was_outside) DR.target_ok = false;
    if (!DR.held) return;
    if (!DR.dragging && (fabsf(m.x - DR.at.x) > DRAG_AFTER || fabsf(m.y - DR.at.y) > DRAG_AFTER)) DR.dragging = true;
    if (DR.dragging) {
        DR.copy = (cui_key_mods(ui) & CUI_MOD_ALT) != 0;
        drop_target(m, si);
        /* a closed folder held over opens; near the top or bottom the tree scrolls */
        int hr = DR.over >= 0 && !FL[DR.over].open ? DR.over : -1;
        if (hr != DR.hover_row) { DR.hover_row = hr; DR.hover_since = cui_time(ui); }
        else if (hr >= 0 && cui_time(ui) - DR.hover_since >= DRAG_OPEN_AFTER) { toggle_open(root, FL[hr].path); DR.hover_row = -1; }
        if (m.x >= tree_area.x && m.x < tree_area.x + tree_area.w) {
            if (m.y < tree_area.y + DRAG_EDGE && si->y > 0) cui_scroll_to(ui, "tree", fmaxf(0, si->y - DRAG_SCROLL));
            else if (m.y > tree_area.y + tree_area.h - DRAG_EDGE && si->y + si->view_h < si->content_h) cui_scroll_to(ui, "tree", si->y + DRAG_SCROLL);
        }
        if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) { DR.held = DR.dragging = false; DR.target_ok = false; return; }
        cui_set_cursor(ui, DR.target_ok ? CUI_CURSOR_MOVE : CUI_CURSOR_NOT_ALLOWED);
        cui_request_wakeup(ui, 0);
    }
    if (!cui_mouse_down(ui, CUI_MOUSE_LEFT)) {   /* let go: the release is no click */
        DR.dropped = DR.dragging;
        if (DR.dragging && DR.target_ok) drop_rows(root);
        DR.held = DR.dragging = false;
        DR.target_ok = false;
        DR.hover_row = -1;
    }
}

/* the drop's place, over the rows: the folder's row and its open rows tinted and outlined; the root: the whole tree */
typedef struct { cui_rect band; } drop_paint;

static void paint_drop(cui_ctx *ui, cui_rect r, void *user) {
    const drop_paint *d = user;
    const kit_palette *p = kit_pal();
    cui_push_clip(ui, r);
    cui_rect b = d->band;
    cui_draw_rect(ui, b, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(kit_alpha(p->accent, 0.10f)));
    cui_color c = kit_c(p->accent);
    cui_draw_rect(ui, (cui_rect){ b.x, b.y, b.w, 1 }, CUI_CORNERS(0), c);
    cui_draw_rect(ui, (cui_rect){ b.x, b.y + b.h - 1, b.w, 1 }, CUI_CORNERS(0), c);
    cui_draw_rect(ui, (cui_rect){ b.x, b.y, 1, b.h }, CUI_CORNERS(0), c);
    cui_draw_rect(ui, (cui_rect){ b.x + b.w - 1, b.y, 1, b.h }, CUI_CORNERS(0), c);
    cui_pop_clip(ui);
}

/* by the pointer while rows are dragged: the row's name, or how many */
typedef struct { cui_vec2 at; char label[300]; bool dir, many; } ghost_paint;

static void paint_ghost(cui_ctx *ui, cui_rect r, void *user) {
    (void)r;
    const ghost_paint *g = user;
    const kit_palette *p = kit_pal();
    float w = cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, g->label, -1).width + 40, h = KIT_TREE_ROW;
    if (w > 320) w = 320;
    cui_rect b = { g->at.x + 14, g->at.y + 10, w, h };
    cui_draw_rect(ui, (cui_rect){ b.x, b.y + 2, b.w, b.h }, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(kit_alpha(p->shadow, p->shadow.a * 0.6f)));
    cui_draw_rect(ui, b, CUI_CORNERS(KIT_RADIUS_ROW), kit_c(p->popup_bg));
    float cy = b.y + h / 2;
    if (g->dir || g->many) ui_icon_folder(ui, b.x + 8, roundf(cy - 6), false, kit_c(p->folder));
    else ui_icon_file(ui, b.x + 9.5f, cy, g->label, p->dark);
    cui_push_clip(ui, (cui_rect){ b.x + 28, b.y, b.w - 34, b.h });
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ b.x + 28, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, b.y, b.h) }, kit_c(p->text), g->label, -1);
    cui_pop_clip(ui);
}

static void drag_paint(cui_ctx *ui, const cui_scroll_info *si) {
    if (DR.target_ok && (DR.dragging || DR.outside)) {
        drop_paint d;
        cui_rect a = tree_area;
        if (DR.over >= 0 && DR.over < nfl) {
            float top = a.y + (float)DR.over * KIT_TREE_ROW - si->y, bottom = a.y + (float)FL[DR.over].end * KIT_TREE_ROW - si->y;
            d.band = (cui_rect){ a.x + 8, top + 1, a.w - 16, bottom - top - 2 };
        } else d.band = (cui_rect){ a.x + 2, a.y + 1, a.w - 4, a.h - 2 };
        cui_canvas_opts o = { .no_input = true };
        cui_canvas_ex(ui, "tree-drop", CUI_FILL, CUI_FILL, paint_drop, &d, sizeof d, &o);
    }
    if (DR.dragging) {
        ghost_paint g;
        memset(&g, 0, sizeof g);
        g.at = cui_mouse_pos(ui);
        const char *items[SEL_MAX];
        int n = drag_items(items, SEL_MAX);
        g.many = n > 1;
        g.dir = DR.press_dir;
        if (n > 1) TRF(g.label, sizeof g.label, files_drag_items, TN("n", n));
        else yb_snprintf(g.label, sizeof g.label, "%s", yb_basename(DR.press));
        cui_paint_overlay(ui, paint_ghost, &g, sizeof g);
    }
}

/* the composer takes files dropped anywhere: not those dropped on the tree (it builds after or before it) */
bool ui_files_drop_here(cui_ctx *ui) {
    if (!cui_dropped_file_count(ui) || cui_frame_count(ui) > tree_area_frame + 1) return false;
    cui_vec2 m = cui_file_drag_pos(ui);
    return m.x >= tree_area.x && m.x < tree_area.x + tree_area.w && m.y >= tree_area.y && m.y < tree_area.y + tree_area.h;
}

/* self test: rows picked as clicks with these modifiers would; a drag of them let go over a folder ("" the root) */
void ui_files_test_click(cui_ctx *ui, const char *path, int mods) {
    (void)ui;
    if (mods & CUI_MOD_SHIFT) sel_range(path);
    else if (mods & CUI_MOD_PRIMARY) {
        if (!SEL.multi) sel_from_shown();
        if (sel_has(path)) sel_remove(path); else sel_add(path);
        yb_snprintf(SEL.anchor, sizeof SEL.anchor, "%s", path);
        SEL.multi = true;
    } else {   /* as a click: a file opens */
        sel_only(path);
        int i = flat_index(path);
        if (i >= 0 && !FL[i].dir && M.files.root) ui_tab_open_file(M.files.root, path, false);
    }
}
int ui_files_test_selected(const char ***paths) { if (paths) *paths = (const char **)SEL.p; return SEL.multi ? SEL.n : SEL.n ? 1 : 0; }
void ui_files_test_drop(int64_t root, const char *press, const char *folder, bool copy) {
    yb_snprintf(DR.press, sizeof DR.press, "%s", press);
    yb_snprintf(DR.target, sizeof DR.target, "%s", folder);
    DR.copy = copy;
    drop_rows(root);
}
int ui_files_test_drops(void) { return DR.moves; }

/* a drop's replies: each new path selected, the rows it moved or copied marked once they are there */
static void sel_collected(int op, bool ok, const char *path) {
    if (SEL.collect <= 0 || (op != FILE_OP_MOVE && op != FILE_OP_COPY && op != FILE_OP_IMPORT)) return;
    SEL.collect--;
    if (!ok || !path) return;
    sel_add(path);
    SEL.multi = SEL.n > 1 || (M.files.path && strcmp(M.files.path, path));
    yb_snprintf(SEL.anchor, sizeof SEL.anchor, "%s", path);
}

/* folders open under a renamed or moved one stay open where it went */
static void open_renamed(const char *from, const char *to) {
    for (int i = 0; i < M.files.nopen; i++)
        if (within(M.files.open[i], from) && *from) {
            char *now = yb_printf("%s%s", to, M.files.open[i] + strlen(from));
            free(M.files.open[i]);
            M.files.open[i] = now;
        }
}

/* a remote project's file or folder, or all the selected ones, into this computer's downloads */
static void save_here(int64_t root, const char *child) {
    const char *at = model_root_path(root), *tops[SEL_MAX];
    if (!at) return;
    int n = 1;
    if (SEL.multi && SEL.n > 1 && sel_has(child)) n = sel_tops(tops, SEL_MAX);
    else tops[0] = child;
    char **full = malloc(sizeof *full * (size_t)(n ? n : 1));
    if (!full) abort();
    for (int i = 0; i < n; i++) full[i] = yb_printf("%s/%s", at, tops[i]);
    ui_rtools_get((const char *const *)full, n);
    for (int i = 0; i < n; i++) free(full[i]);
    free(full);
}

/* a row's menu, in the order of Winc's tree menu: new, reveal, copy, rename and trash */
static void row_menu(cui_ctx *ui, int64_t root, const char *child, const char *name, bool dir) {
    if (!kit_context_menu_begin(ui, "row-menu")) return;
    char parent[512];
    if (dir) yb_snprintf(parent, sizeof parent, "%s", child);
    else parent_of(child, parent, sizeof parent);
    if (kit_menu_item(ui, TR(files_new_file))) new_in(root, false, parent);
    if (kit_menu_item(ui, TR(files_new_folder))) new_in(root, true, parent);
    kit_menu_separator(ui);
    const char *reveal = TR(files_reveal);
    if (!M.core.remote && kit_menu_item(ui, reveal)) ui_cmd(CMD_FILE_OP, 0, root, child, NULL, FILE_OP_REVEAL, 0);   /* (batch 9: not on another machine) */
    if (ui_rtools_has() && kit_menu_item(ui, TR(files_save_here))) save_here(root, child);
    kit_menu_separator(ui);
    if (kit_menu_item(ui, TR(files_copy_path))) {
        char *full = yb_printf("%s/%s", model_root_path(root), child);
        cui_set_clipboard_text(ui, full);
        free(full);
    }
    if (kit_menu_item(ui, TR(files_copy_relative))) cui_set_clipboard_text(ui, child);
    bool many = SEL.multi && SEL.n > 1 && sel_has(child);   /* the menu of a selected row: for all of them */
    char label[160];
    if (many) {
        TRF(label, sizeof label, files_copy_paths, TN("n", SEL.n));
        if (kit_menu_item(ui, label)) {
            yb_buf b = { 0 };
            for (int i = 0; i < SEL.n; i++) {
                char *full = yb_printf("%s/%s\n", model_root_path(root), SEL.p[i]);
                yb_buf_puts(&b, full);
                free(full);
            }
            char *text = yb_buf_take(&b);
            if (text) { size_t n = strlen(text); if (n) text[n - 1] = 0; cui_set_clipboard_text(ui, text); }
            free(text);
        }
    }
    kit_menu_separator(ui);
    if (!many && kit_menu_item(ui, TR(files_rename))) {
        REN.on = REN.focus = true;
        yb_snprintf(REN.path, sizeof REN.path, "%s", child);
        yb_snprintf(REN.name, sizeof REN.name, "%s", name);
    }
    if (many) {
        TRF(label, sizeof label, files_trash_items, TN("n", SEL.n));
        if (kit_menu_item(ui, label)) {
            const char *tops[SEL_MAX];
            int n = sel_tops(tops, SEL_MAX);
            for (int i = 0; i < n; i++) ui_cmd(CMD_FILE_OP, 0, root, tops[i], NULL, FILE_OP_TRASH, 0);
            sel_clear();
        }
    } else if (kit_menu_item(ui, TR(common_trash))) ui_cmd(CMD_FILE_OP, 0, root, child, NULL, FILE_OP_TRASH, 0);
    kit_menu_end(ui);
}

/* self test: rename and trash, as the menu would */
void ui_files_test_rename(int64_t root, const char *from, const char *to) {
    yb_snprintf(REN.pending, sizeof REN.pending, "%s", from);
    ui_cmd(CMD_FILE_OP, 0, root, from, to, FILE_OP_RENAME, 0);
}
void ui_files_test_trash(int64_t root, const char *path) { ui_cmd(CMD_FILE_OP, 0, root, path, NULL, FILE_OP_TRASH, 0); }

/* self test: a new file in folder, named name, as the field's Enter would */
void ui_files_test_new(int64_t root, const char *folder, const char *name) {
    char *rel = *folder ? yb_printf("%s/%s", folder, name) : yb_strdup(name);
    ui_cmd(CMD_FILE_OP, 0, root, rel, NULL, FILE_OP_NEW_FILE, 0);
    free(rel);
}

/* a name with "/" makes the folders before it too (Winc's placeholder says so); no part "." or "..",
 * none empty */
static bool name_ok(const char *name) {
    if (!*name || *name == '/') return false;
    for (const char *at = name; *at;) {
        const char *slash = strchr(at, '/');
        size_t n = slash ? (size_t)(slash - at) : strlen(at);
        if (!n || (n == 1 && at[0] == '.') || (n == 2 && at[0] == '.' && at[1] == '.')) return false;
        if (!slash) break;
        at = slash + 1;
    }
    return true;
}

static void new_entry(cui_ctx *ui, int64_t root, int depth) {
    {
        int r = name_field(ui, "new-name", depth, NEW.dir, NEW.name, sizeof NEW.name, TR(files_name_hint), NEW.focus);
        NEW.focus = false;
        if (cui_key_pressed(ui, CUI_KEY_ESCAPE)) NEW.on = false;
        if (r & CUI_SUBMITTED) {
            NEW.on = false;
            if (name_ok(NEW.name)) {
                char *rel = *NEW.parent ? yb_printf("%s/%s", NEW.parent, NEW.name) : yb_strdup(NEW.name);
                ui_cmd(CMD_FILE_OP, 0, root, rel, NULL, NEW.dir ? FILE_OP_NEW_DIR : FILE_OP_NEW_FILE, 0);
                free(rel);
            }
        }
    }
}

/* ---- locate the file shown ---- */

static bool locating;

/* the row of target among the visible rows from path down, or -1; *row counts as it goes */
static int row_of(const char *path, const char *target, int *row) {
    const ui_dir *d = find_dir(path);
    if (!d) return -1;
    for (int i = 0; i < d->n; i++) {
        char *child = *path ? yb_printf("%s/%s", path, d->names[i]) : yb_strdup(d->names[i]);
        int at = (*row)++;
        if (!strcmp(child, target)) { free(child); return at; }
        int found = d->dirs[i] && open_index(child) >= 0 ? row_of(child, target, row) : -1;
        free(child);
        if (found >= 0) return found;
    }
    return -1;
}

void ui_files_locate(int64_t root) {
    if (!root || !M.files.path) return;
    ui_group_roots_unfold();
    char at[512];
    for (const char *s = strchr(M.files.path, '/'); s; s = strchr(s + 1, '/')) {
        yb_snprintf(at, sizeof at, "%.*s", (int)(s - M.files.path), M.files.path);
        if (open_index(at) < 0) toggle_open(root, at);
    }
    M.sidebar_view = VIEW_FILES;
    M.sidebar_shown = true;
    locating = true;   /* scrolled once the folders are listed */
}

int ui_files_test_open(void) { return M.files.nopen; }   /* self test: folders open in the tree */
static char fold_probe[256];        /* self test: the folder whose opening to follow */
static float fold_probed = -1;
static const char *test_row_path;   /* self test: whose row's place to keep */
static cui_rect test_row_rect;
static int hovered_rows, hovered_rows_last;   /* tree rows painted hovered this frame and last (self test) */
static cui_rect head_rect;                     /* the Outline header, last frame */
static bool head_hovered;
static cui_scroll_info tree_si;                /* the tree's scroll, last frame */

/* the rows under a folder as if it were open: its entries, and theirs where open */
static int rows_under(const char *path) {
    const ui_dir *d = find_dir(path);
    if (!d) return 0;
    int n = d->n + (NEW.on && !strcmp(NEW.parent, path)) + (d->more > 0);
    for (int i = 0; i < d->n; i++) {
        if (!d->dirs[i]) continue;
        char *child = *path ? yb_printf("%s/%s", path, d->names[i]) : yb_strdup(d->names[i]);
        if (open_index(child) >= 0) n += rows_under(child);
        free(child);
    }
    return n;
}

static const ui_gitstatus *tree_git;   /* this frame's git letters and agent's changes (ui_files_tree) */
static const ui_paths *tree_agent;
static const ui_thread *tree_agent_of;   /* whose turn they are: the selected thread, when it is on the tree's folder */

/* what the agent changed this turn: the selected thread's (a thread's, not the folder's), if it is on the folder */
static const ui_paths *agent_changes(int64_t root) {
    ui_thread *sel = model_thread(M.selected);
    tree_agent_of = sel && sel->root == root ? sel : NULL;
    return model_agent_changes(tree_agent_of, YC_PRIO_VISIBLE);   /* none: an empty list */
}

/* U1: only the rows in view are built (and VT_MARGIN more each side); the rows above and below, whole open folders
 * among them, are a box of their height. Off while a folder opens or closes (its rows' heights move), and for a tree
 * not in a scroll area yet (its first frame) */
#define VT_MARGIN 10
static struct { bool on, folding, folding_last; int row, first, last; float pending; } VT;

static void vt_flush(cui_ctx *ui) {
    if (VT.pending <= 0) return;
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(VT.pending)) {}
    VT.pending = 0;
}

static void vt_begin(const cui_scroll_info *si) {
    VT.folding_last = VT.folding;
    VT.folding = false;
    VT.row = 0;
    VT.pending = 0;
    VT.on = !VT.folding_last && si->view_h > 0;
    VT.first = (int)(si->y / KIT_TREE_ROW) - VT_MARGIN;
    VT.last = (int)((si->y + si->view_h) / KIT_TREE_ROW) + VT_MARGIN;
}

/* this row (and, for an open folder, the n under it) out of view: skipped, its height kept */
static bool vt_skip(int n) {
    if (!VT.on || (VT.row + n >= VT.first && VT.row <= VT.last)) return false;
    VT.row += 1 + n;
    VT.pending += (float)(1 + n) * KIT_TREE_ROW;
    return true;
}

static void tree(cui_ctx *ui, int64_t root, const char *path, int depth) {
    const ui_dir *d = find_dir(path);
    if (NEW.on && !strcmp(NEW.parent, path)) { vt_flush(ui); new_entry(ui, root, depth); VT.row++; }
    if (!d) {   /* being listed: the root's rows at once (the tree is empty); an opened folder's after 150 ms */
        const ui_res *r = ui_res_peek(dir_key(path));
        ui_thread *sel = model_thread(M.selected);
        bool making = sel && sel->root == root && sel->worktree && sel->wt_state == YC_WT_PREPARING;   /* its folder not there yet: listed once made */
        static double making_since;   /* when the wait for its folder began (the skeleton's fade from there) */
        if (!making) making_since = 0;
        else if (!making_since) making_since = cui_time(ui);
        if (making && !*path) kit_skeleton(ui, "tree-wait", 8, KIT_TREE_ROW, 48, KIT_AT_ONCE(making_since));
        else if (r && (r->state == RS_LOADING || r->state == RS_IDLE)) {
            double since = r->state == RS_LOADING ? r->loading_since : cui_time(ui);
            float indent = kit_tree_label_x((cui_rect){ 0 }, depth);
            if (!*path) kit_skeleton(ui, "tree-wait", 8, KIT_TREE_ROW, indent, KIT_AT_ONCE(since));
            else if (cui_time(ui) - since >= 0.15) kit_skeleton(ui, "tree-wait", 1, KIT_TREE_ROW, indent, since);
            else cui_request_wakeup(ui, (float)(0.15 - (cui_time(ui) - since)));
        } else if (r && r->state == RS_ERROR && !*path) {   /* the root not listed: why, and asked again on a click (never a blank tree) */
            cui_column(ui, .width = CUI_FILL, .pad = 8, .gap = 6) {
                kit_text(ui, r->error ? r->error : "", .small = true, .tone = KIT_TONE_MUTED, .fill = true);
                if (kit_link(ui, "tree-retry", TR(common_refresh))) ui_files_refresh();
            }
        }
        return;
    }
    for (int i = 0; i < d->n; i++) {
        char *child = *path ? yb_printf("%s/%s", path, d->names[i]) : yb_strdup(d->names[i]);
        bool open = d->dirs[i] && open_index(child) >= 0;
        if (VT.on && !(REN.on && !strcmp(REN.path, child)) && vt_skip(open ? rows_under(child) : 0)) { free(child); continue; }
        vt_flush(ui);
        VT.row++;
        cui_push_id(ui, child);
        tree_row_paint r;
        memset(&r, 0, sizeof r);
        yb_snprintf(r.name, sizeof r.name, "%s", d->names[i]);
        r.depth = depth;
        r.dir = d->dirs[i];
        r.ignored = d->ignored && d->ignored[i];
        r.link = d->links ? d->links[i] : UI_LINK_NONE;
        r.open = open;
        float fold = d->dirs[i] ? kit_fold_progress(ui, "fold", open) : 0;   /* opening or closing: 160 ms */
        if (fold > 0 && fold < 1) VT.folding = true;   /* moving: the next frame builds every row */
        if (fold_probe[0] && !strcmp(fold_probe, child)) fold_probed = fold;
        r.turn = fold;
        r.selected = SEL.multi ? sel_has(child) : !d->dirs[i] && M.files.path && !strcmp(M.files.path, child);
        r.git = model_git_letter(tree_git, child);
        r.agent = !d->dirs[i] && model_agent_changed(tree_agent, child);
        r.hovered = kit_hovering(ui, "row");
        hovered_rows += r.hovered;
        r.focused = M.files.tree_focused && !kit_editor_focused();
        if (REN.on && !strcmp(REN.path, child)) {
            rename_entry(ui, root, depth, d->dirs[i]);
            if (d->dirs[i] && kit_fold_begin(ui, fold, open, (open || fold > 0 ? (float)rows_under(child) : 0) * KIT_TREE_ROW)) { tree(ui, root, child, depth + 1); kit_fold_end(ui); }
            cui_pop_id(ui);
            free(child);
            continue;
        }
        cui_canvas_result res = kit_painted(ui, "row", CUI_FILL, CUI_PX(KIT_TREE_ROW), paint_tree_row, &r, sizeof r);
        if (test_row_path && !strcmp(test_row_path, child)) test_row_rect = res.rect;
        if (r.hovered) {   /* a name that is cut shows whole */
            float need = kit_tree_label_x((cui_rect){ 0 }, depth) + cui_measure_text(ui, CUI_FONT_BODY, KIT_FONT, r.name, -1).width + (r.agent ? 16 : 0) +
                         (r.git ? 30 : 12);
            ui_reveal(ui, "row", res.rect, 8, need, true, paint_tree_row, &r, sizeof r);
        }
        row_menu(ui, root, child, d->names[i], d->dirs[i]);
        if (r.agent && res.hovered) {
            char tip[300];
            TRF(tip, sizeof tip, files_agent_changed, TS("thread", tree_agent_of && tree_agent_of->title ? tree_agent_of->title : TR(files_this_thread)));
            kit_tooltip(ui, tip, UI_K_NONE);
        } else if (r.link && res.hovered) kit_tooltip(ui, r.link == UI_LINK_BROKEN ? TR(files_symlink_broken) : TR(files_symlink), UI_K_NONE);
        if (res.pressed && !DR.held && cui_mouse_down(ui, CUI_MOUSE_LEFT)) {   /* maybe a drag (drag_update, the next frames) */
            DR.held = true;
            DR.dragging = false;
            DR.at = cui_mouse_pos(ui);
            yb_snprintf(DR.press, sizeof DR.press, "%s", child);
            DR.press_dir = d->dirs[i];
        }
        if (res.clicked && !DR.dragging && !DR.dropped) {
            M.files.tree_focused = true;
            yb_replace(&M.files.folder_pick, d->dirs[i] ? child : path);
            if (!sel_click(ui, child)) { /* Shift or Cmd: only the selection */ }
            else if (d->dirs[i]) toggle_open(root, child);
            else ui_tab_open_file(root, child, ui_pref(PREF_PREVIEW_TABS) && !ui_double_click(ui, child));   /* one click a preview tab (Files > Preview Tabs), two a tab that stays */
        }
        if (d->dirs[i] && kit_fold_begin(ui, fold, open, (open || fold > 0 ? (float)rows_under(child) : 0) * KIT_TREE_ROW)) { tree(ui, root, child, depth + 1); kit_fold_end(ui); }
        cui_pop_id(ui);
        free(child);
    }
    if (d->more > 0 && !vt_skip(0)) {   /* B6: the core listed 4096; the rest said, not hidden */
        vt_flush(ui);
        VT.row++;
        char line[96];
        TRF(line, sizeof line, files_more_not_listed, TN("n", d->more));
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(KIT_TREE_ROW), .align = CUI_ALIGN_CENTER, .pad_left = kit_tree_label_x((cui_rect){ 0 }, depth)) {
            kit_text(ui, line, .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        }
    }    vt_flush(ui);   /* this folder's rows skipped at its end: inside its own fold box */
}

/* self test: a folder opened or closed, as a click does */
void ui_files_test_toggle(int64_t root, const char *path) { toggle_open(root, path); }

/* opens a folder of the tree (self test) */
void ui_files_expand(int64_t root, const char *path) {
    if (root && open_index(path) < 0) toggle_open(root, path);
}

static bool ends_with(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && !strcmp(s + n - m, suffix);
}

/* U19: decoded by the core (RK_IMAGE, its longer side at most 2048 pixels), not on the UI thread; the texture is the
 * picture cache's (look/pictures.c). Waiting: a placeholder; it cannot be read: the reason */
static void image_preview(cui_ctx *ui, int64_t root, const char *rel) {
    if (!IMG.path || strcmp(IMG.path, rel)) { yb_replace(&IMG.path, rel); memset(&IMG.view, 0, sizeof IMG.view); }
    ui_picture pic = ui_picture_use(ui, root, rel, 2048, YC_PRIO_VISIBLE);
    if (pic.state == UI_PIC_LOADING) {
        kit_skeleton_box(ui, "image-wait", CUI_FILL, CUI_FILL, KIT_SKELETON_CODE, UI_CODE_LINE, KIT_AT_ONCE(pic.since > 0 ? pic.since : cui_time(ui)));
        return;
    }
    if (pic.state != UI_PIC_READY || !pic.tex) {
        char buf[256];
        kit_alert(ui, TR(files_image_failed), pic.error ? yc_tr_core(pic.error, buf, sizeof buf) : NULL, KIT_TONE_WARNING);
        return;
    }
    kit_image_view(ui, "image", pic.tex, pic.w, pic.h, &IMG.view);
}

static bool is_csv(const char *path) { return path && (ends_with(path, ".csv") || ends_with(path, ".tsv")); }

bool ui_file_markdown(const char *path) {
    return path && (ends_with(path, ".md") || ends_with(path, ".markdown") || ends_with(path, ".mdx"));
}

bool ui_file_previews(const char *path) {
    return path && (ends_with(path, ".md") || ends_with(path, ".markdown") || ends_with(path, ".mdx") || is_csv(path));
}

/* ---- F14: a CSV or TSV file as a table: the first row its header (kept on top), the others built only in view
 * (cui_virtual_list), the columns as wide as their cells in the first CSV_MEASURE rows (CSV_COL_MIN..MAX), the whole
 * scrolled sideways when wider than the view. The rows are indexed on the UI thread, so only for texts up to
 * CSV_TABLE_MAX bytes (a larger one: its source); again when its version changes ---- */
#define CSV_TABLE_MAX (2u << 20)
#define CSV_MEASURE 200
#define CSV_SHOWN_COLS 48      /* columns shown: past them left out (said in the header) */
#define CSV_CELL 64            /* a cell's text shown: its start */
#define CSV_COL_MIN 48.0f
#define CSV_COL_MAX 320.0f
#define CSV_ROW 26.0f
#define CSV_TYPING (256u << 10)   /* an edited text over this many bytes is indexed again CSV_PAUSE apart at most (typing beside it) */
#define CSV_PAUSE 0.25

/* text: the words indexed, a copy (at most CSV_TABLE_MAX): the editor's change under it */
static struct { int64_t root; char *path; uint64_t ver; char *text; size_t n; double at; uint32_t *rows; int nrows; bool more; int ncols; float w[CSV_SHOWN_COLS]; char sep; } CSV;

typedef struct { int ncols; bool head, odd; float w[CSV_SHOWN_COLS]; char text[CSV_SHOWN_COLS][CSV_CELL]; } csv_paint;

static void paint_csv_row(cui_ctx *ui, cui_rect r, void *user) {
    const csv_paint *c = user;
    const kit_palette *p = kit_pal();
    if (c->head) cui_draw_rect(ui, r, CUI_CORNERS(0), kit_c(p->group_bg));
    else if (c->odd) cui_draw_rect(ui, r, CUI_CORNERS(0), kit_c(kit_alpha(p->text, 0.035f)));   /* (a faint stripe) */
    float x = r.x;
    for (int i = 0; i < c->ncols; i++) {
        cui_push_clip(ui, (cui_rect){ x + 8, r.y, c->w[i] - 12, r.h });
        cui_draw_text(ui, c->head ? CUI_FONT_MEDIUM : CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ x + 8, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, r.y, r.h) },
                      kit_c(c->head ? p->text : p->text_muted), c->text[i], -1);
        cui_pop_clip(ui);
        x += c->w[i];
        cui_draw_rect(ui, (cui_rect){ x - 1, r.y + 4, 1, r.h - 8 }, CUI_CORNERS(0), kit_c(p->separator));
    }
}

static void csv_row(cui_ctx *ui, int i, bool head) {
    csv_paint *c = cui_frame_alloc(ui, sizeof *c);
    memset(c, 0, sizeof *c);
    c->ncols = CSV.ncols;
    c->head = head;
    c->odd = i % 2;
    memcpy(c->w, CSV.w, sizeof c->w);
    size_t end = i + 1 < CSV.nrows ? CSV.rows[i + 1] : CSV.n;
    for (int k = 0; k < CSV.ncols; k++) yb_csv_cell(CSV.text, CSV.rows[i], end, CSV.sep, k, c->text[k], CSV_CELL);
    float total = 0;
    for (int k = 0; k < CSV.ncols; k++) total += CSV.w[k];
    kit_painted(ui, "csv-row", CUI_PX(total), CUI_PX(CSV_ROW), paint_csv_row, c, sizeof *c);
}

static int csv_test_rows = -1, csv_test_cols = -1;   /* self test */
void ui_files_test_csv(int *rows, int *cols) { *rows = csv_test_rows; *cols = csv_test_cols; }

/* a file that is not text (RK_FILEBYTES): its size and its bytes in hex, the first ones of a large file (said) */
static size_t bytes_test_shown;   /* self test: the bytes there were to show last frame */
size_t ui_files_test_bytes(void) { return bytes_test_shown; }

static void bytes_view(cui_ctx *ui, int64_t root, const char *path) {
    const ui_res *r = ui_res_use((yc_rkey){ RK_FILEBYTES, root, 0, path }, YC_PRIO_VISIBLE);
    const char *nl = r->blob ? memchr(r->blob, '\n', r->n) : NULL;
    bytes_test_shown = 0;
    if (ui_res_wait(ui, r, "bytes-wait", 12, UI_CODE_LINE, 0)) return;
    if (!nl) { kit_empty(ui, TR(files_binary), CUI_ICON_FILE, TR(files_binary_desc), NULL); return; }
    const long long size = atoll(r->blob);
    const size_t n = r->n - (size_t)(nl + 1 - r->blob);
    char all[32], first[32];
    ui_srvfile_size(all, sizeof all, (double)size);
    ui_srvfile_size(first, sizeof first, (double)n);
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .gap = 8) {
        cui_box(ui, .width = CUI_FILL, .pad_x = 4) {
            kit_text(ui, (long long)n < size ? TRS(files_binary_first, TS("size", all), TS("first", first)) : TRS(files_binary_size, TS("size", all)),
                     .small = true, .tone = KIT_TONE_DIM, .fill = true);
        }
        cui_push_id(ui, path);   /* (each file its own place and selection) */
        kit_hex(ui, "hex", (const unsigned char *)nl + 1, n, NULL);
        cui_pop_id(ui);
    }
    bytes_test_shown = n;
}

static void csv_preview(cui_ctx *ui, int64_t root, const char *path) {
    /* the document's words when an editor has it (it took the file's copy; unsaved edits too), else the file's: as the
     * Markdown preview's */
    size_t n = 0;
    uint64_t key = 0;
    kit_editor_follow_disk(root, path);
    const char *text = kit_editor_live_text(root, path, &n, &key);
    if (!text) {
        ui_file_state fs = model_file(root, path, YC_PRIO_VISIBLE);
        if (fs.error) { cui_box(ui, .width = CUI_FILL, .pad = 16) { kit_alert(ui, fs.error, NULL, KIT_TONE_WARNING); } return; }
        if (fs.kind == FILE_BINARY) { bytes_view(ui, root, path); return; }
        if (fs.kind == FILE_LARGE) { cui_box(ui, .width = CUI_FILL, .pad = 16) { kit_alert(ui, TR(files_csv_too_large), NULL, KIT_TONE_WARNING); } return; }
        text = shown_text(root, path, &fs);
        if (!text) { cui_box(ui, .width = CUI_FILL, .pad = 12) { kit_skeleton(ui, "csv-wait", 8, CSV_ROW, 0, KIT_AT_ONCE(fs.since > 0 ? fs.since : text_wait_since(ui))); } return; }
        n = fs.body == text ? fs.n : strlen(text);
        key = fs.ver;
    }
    if (n > CSV_TABLE_MAX) { cui_box(ui, .width = CUI_FILL, .pad = 16) { kit_alert(ui, TR(files_csv_too_large), NULL, KIT_TONE_WARNING); } return; }
    bool same = CSV.root == root && CSV.path && !strcmp(CSV.path, path), changed = CSV.ver != key || CSV.n != n;
    double left = same && changed && n > CSV_TYPING ? CSV_PAUSE - (cui_time(ui) - CSV.at) : 0;
    if (left > 0) cui_request_wakeup(ui, (float)left);
    else if (!same || changed) {   /* indexed again */
        CSV.root = root;
        yb_replace(&CSV.path, path);
        CSV.ver = key;
        CSV.at = cui_time(ui);
        free(CSV.text);
        CSV.text = yb_strndup(text, n);
        CSV.n = n;
        CSV.sep = yb_csv_sep(path);
        if (!CSV.rows) CSV.rows = malloc(sizeof(uint32_t) * YB_CSV_ROWS);
        if (!CSV.rows) abort();
        CSV.nrows = yb_csv_rows(CSV.text, CSV.n, CSV.sep, CSV.rows, YB_CSV_ROWS, &CSV.more);
        CSV.ncols = 0;
        for (int i = 0; i < CSV.nrows && i < CSV_MEASURE; i++) {
            size_t end = i + 1 < CSV.nrows ? CSV.rows[i + 1] : CSV.n;
            int nc = yb_csv_cell(CSV.text, CSV.rows[i], end, CSV.sep, -1, NULL, 0);
            if (nc > CSV.ncols) CSV.ncols = nc > CSV_SHOWN_COLS ? CSV_SHOWN_COLS : nc;
        }
        for (int k = 0; k < CSV.ncols; k++) {
            float w = CSV_COL_MIN;
            for (int i = 0; i < CSV.nrows && i < CSV_MEASURE; i++) {
                char cell[CSV_CELL];
                size_t end = i + 1 < CSV.nrows ? CSV.rows[i + 1] : CSV.n;
                yb_csv_cell(CSV.text, CSV.rows[i], end, CSV.sep, k, cell, sizeof cell);
                float cw = cui_measure_text(ui, i ? CUI_FONT_BODY : CUI_FONT_MEDIUM, KIT_FONT_SMALL, cell, -1).width + 20;
                if (cw > w) w = cw;
            }
            CSV.w[k] = w > CSV_COL_MAX ? CSV_COL_MAX : w;
        }
    }
    csv_test_rows = CSV.nrows;
    csv_test_cols = CSV.ncols;
    if (!CSV.nrows) { cui_box(ui, .width = CUI_FILL, .pad = 16) { kit_text(ui, TR(files_csv_empty), .tone = KIT_TONE_DIM); } return; }
    float total = 0;
    for (int k = 0; k < CSV.ncols; k++) total += CSV.w[k];
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
        if (CSV.more) cui_box(ui, .width = CUI_FILL, .pad_x = 12, .pad_y = 4) { kit_text(ui, TRS(files_csv_first, TN("n", CSV.nrows)), .small = true, .tone = KIT_TONE_DIM); }
        cui_scroll(ui, .id = "csv-x", .width = CUI_FILL, .height = CUI_FILL, .horizontal = true) {
            cui_column(ui, .width = CUI_PX(total), .height = CUI_FILL) {
                csv_row(ui, 0, true);   /* the header, kept on top */
                int first = 0, last = 0;
                cui_virtual_list(ui, "csv-rows", CSV.nrows - 1, CSV_ROW, CUI_FILL, &first, &last) {
                    for (int i = first; i < last; i++) { cui_push_id_int(ui, i); csv_row(ui, i + 1, false); cui_pop_id(ui); }
                }
            }
        }
    }
}

/* mdpreview.c: the document's text as it is now when an editor has it (unsaved edits too), else the
 * file's copy. Both asked here, after the editor of the pane was built: a file state read before it
 * may point to text the editor has taken and freed since (a change on disk merged in, in split view).
 * The text not here yet (the editor took it, it is sent again): lines of placeholders */
static uint64_t path_mix(const char *path) {
    uint64_t h = 1469598103934665603ull;
    for (; *path; path++) h = (h ^ (uint8_t)*path) * 1099511628211ull;
    return h;
}

static void markdown_preview(cui_ctx *ui, int64_t root, const char *path, bool follow) {
    static double since;   /* the wait's start, 0 none */
    size_t n = 0;
    uint64_t key = 0;
    if (!follow) {   /* the preview alone: edited as it looks (editor/mdlive.c) */
        ui_file_state fs = model_file(root, path, YC_PRIO_VISIBLE);
        ui_mdlive_sync(ui, root, path, !fs.error && fs.kind == FILE_TEXT);
    }
    kit_editor_follow_disk(root, path);   /* preview only: the editor is not built, its document follows the disk here */
    const char *text = kit_editor_live_text(root, path, &n, &key);
    if (!text) {
        ui_file_state fs = model_file(root, path, YC_PRIO_VISIBLE);
        text = shown_text(root, path, &fs);
        if (text) {
            n = fs.body == text ? fs.n : strlen(text);
            key = fs.body == text && fs.ver ? (fs.ver ^ path_mix(path) ^ (uint64_t)root) & ~(1ull << 62) : 0;   /* (0: hashed) */
        }
    }
    if (text) { since = 0; ui_markdown_preview(ui, text, n, key, follow, root, path); return; }
    if (!since) since = cui_time(ui);
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 32) { kit_skeleton_box(ui, "md-wait", CUI_FILL, CUI_FILL, KIT_SKELETON_TEXT, 24, KIT_AT_ONCE(since)); }
}

static void preview(cui_ctx *ui, int64_t root) {
    ui_files *F = &M.files;
    if (!F->path) {
        kit_empty(ui, TR(files_none_open), CUI_ICON_FILE, TR(files_none_open_desc), NULL);
        return;
    }
    bool json = ends_with(F->path, ".json");
    cui_row(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 6, .gap = 8, .align = CUI_ALIGN_CENTER) {
        kit_text(ui, F->path, .small = true, .medium = true, .fill = true, .nowrap = true);
        if (M.core.remote && kit_icon_button(ui, CUI_ICON_FOLDER_OPEN, TR(files_open_system))) {   /* another machine's: its bytes here first */
            static int fetch_seq;
            yc_msg *m = yc_msg_new(CMD_FETCH_FILE);
            m->thread = root; m->seq = ++fetch_seq; m->s1 = yb_strdup(F->path);
            yc_core_send(m);
            yb_replace(&M.toast_text, TR(files_open_fetching)); M.toast_tone = 1;
        } else if (!M.core.remote && kit_icon_button(ui, CUI_ICON_FOLDER_OPEN, TR(files_open_system))) {
            char *path = yb_printf("%s/%s", model_root_path(root), F->path);
            char *full = yb_file_url(path);
            if (!ui_kept_back("a file in its app")) cui_app_open_url(full);
            free(full); free(path);
        }
    }
    kit_separator(ui);
    ui_file_state fs = model_file(root, F->path, YC_PRIO_VISIBLE);
    cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .pad = 8) {
        if (fs.error) { kit_alert(ui, fs.error, NULL, KIT_TONE_WARNING); continue; }
        if (fs.loading) { kit_skeleton_box(ui, "preview-wait", CUI_FILL, CUI_FILL, KIT_SKELETON_CODE, UI_CODE_LINE, KIT_AT_ONCE(fs.since > 0 ? fs.since : cui_time(ui))); continue; }
        if (fs.kind == FILE_IMAGE) { image_preview(ui, root, F->path); continue; }
        if (fs.kind == FILE_BINARY) { bytes_view(ui, root, F->path); continue; }
        if (fs.kind == FILE_LARGE) { ui_editor_view(ui, root); continue; }
        const char *text = shown_text(root, F->path, &fs);
        if (!text) { kit_skeleton_box(ui, "preview-wait", CUI_FILL, CUI_FILL, KIT_SKELETON_CODE, UI_CODE_LINE, KIT_AT_ONCE(text_wait_since(ui))); continue; }
        if (json) {
            cui_scroll(ui, .id = "json-preview", .width = CUI_FILL, .height = CUI_FILL) { kit_json_view(ui, "json", text); }
        } else {
            /* read only: the buffer is never written */
            preview_spans(F->path, fs.ver, text);
            cui_code_editor(ui, "source", (char *)text, strlen(text) + 1, .lang = ui_lang_for(F->path), .read_only = true, .height = -1,
                            .line_marks = model_marks(F->root, F->path, YC_PRIO_VISIBLE)->m,
                            .line_mark_count = model_marks(F->root, F->path, YC_PRIO_VISIBLE)->n, .spans = PV.spans, .span_count = PV.n);
        }
    }
}

/* The sidebar's files view: the selected thread's folder (its worktree when it has one). */
/* ---- folders that stay at the top while their contents scroll (Winc's tree_sticky,
 * crates/winc-app/src/app/workspace/tree.rs, Apache-2.0) ---- */

#define STICKY_MAX 7

static int capfl;   /* (flat_row, FL and nfl: above, with the selection) */

/* the visible rows in order, as tree() draws them; end: one past the last row inside a folder */
static void flatten(const char *path, int depth, int parent) {
    if (NEW.on && !strcmp(NEW.parent, path)) {   /* the new name's field is a row too */
        if (nfl == capfl) { capfl = capfl ? capfl * 2 : 256; FL = realloc(FL, sizeof *FL * (size_t)capfl); }
        int at = nfl++;
        FL[at] = (flat_row){ NULL, NULL, depth, parent, at + 1, false, false };
    }
    const ui_dir *d = find_dir(path);
    if (!d) return;
    for (int i = 0; i < d->n; i++) {
        if (nfl == capfl) { capfl = capfl ? capfl * 2 : 256; FL = realloc(FL, sizeof *FL * (size_t)capfl); }
        int at = nfl++;
        char *child = *path ? yb_printf("%s/%s", path, d->names[i]) : yb_strdup(d->names[i]);
        bool open = d->dirs[i] && open_index(child) >= 0;
        FL[at] = (flat_row){ child, d->names[i], depth, parent, 0, d->dirs[i], open };
        if (open) flatten(child, depth + 1, at);
        FL[at].end = nfl;
    }
}

static void flat_clear(void) {
    for (int i = 0; i < nfl; i++) free(FL[i].path);
    nfl = 0;
}

/* U1: the flat rows made again only when what they are made of changed: the folders open, each listed folder's version,
 * the new name's field; worked out from those (the open folders, not every row) */
static void flat_update(void) {
    static uint64_t made;
    static int64_t made_root;
    uint64_t g = 1469598103934665603ull;
    const ui_res *r = M.files.root ? ui_res_peek(dir_key("")) : NULL;
    g = (g ^ (r ? r->ver : 0)) * 1099511628211ull;
    for (int i = 0; i < M.files.nopen; i++) {
        for (const char *p = M.files.open[i]; *p; p++) g = (g ^ (unsigned char)*p) * 1099511628211ull;
        const ui_res *o = ui_res_peek(dir_key(M.files.open[i]));
        g = (g ^ (o ? o->ver + 1 : 0)) * 1099511628211ull;
    }
    if (NEW.on) for (const char *p = NEW.parent; *p; p++) g = (g ^ (unsigned char)*p) * 1099511628211ull;
    g = (g ^ (uint64_t)NEW.on) * 1099511628211ull;
    if (g == made && made_root == M.files.root && nfl) return;
    made = g;
    made_root = M.files.root;
    flat_clear();
    flatten("", 0, -1);
}

typedef struct { int index; float y; } sticky_row;

/* pinned folders, outer first: under the n pinned, the row showing next; its folder at level n
 * is pinned next, or itself if it is an open folder whose top went under; a folder whose last
 * row passes its slot is pushed up, and nothing is pinned under it */
static int sticky_rows(float scroll, float view_h, sticky_row *out) {
    int n = 0, max = (int)(view_h * 0.4f / KIT_TREE_ROW);
    if (max > STICKY_MAX) max = STICKY_MAX;
    while (n < max) {
        float top = (float)n * KIT_TREE_ROW;
        int first = (int)((scroll + top) / KIT_TREE_ROW);
        if (first < 0 || first >= nfl) break;
        int index = first;
        if (FL[first].depth > n) {
            while (FL[index].depth > n && FL[index].parent >= 0) index = FL[index].parent;
            if (FL[index].depth != n) break;
        } else if (!(FL[first].depth == n && FL[first].dir && FL[first].open && (float)first * KIT_TREE_ROW - scroll < top - 0.5f)) break;
        if (FL[index].end - index - 1 <= 0) break;
        float bottom = (float)FL[index].end * KIT_TREE_ROW - scroll, y = top < bottom - KIT_TREE_ROW ? top : bottom - KIT_TREE_ROW;
        out[n++] = (sticky_row){ index, y };
        if (y < top) break;
    }
    return n;
}

typedef struct {
    tree_row_paint rows[STICKY_MAX];
    float y[STICKY_MAX];
    int n;
    float bottom;
} sticky_paint;

static void paint_sticky(cui_ctx *ui, cui_rect r, void *user) {
    const sticky_paint *s = user;
    const kit_palette *p = kit_pal();
    /* a soft shadow under the pinned rows, 6 deep */
    for (int k = 0; k < 6; k++)
        cui_draw_rect(ui, (cui_rect){ r.x, r.y + s->bottom + (float)k, r.w, 1 }, CUI_CORNERS(0), kit_c(kit_alpha(p->shadow, p->shadow.a * (1 - (float)k / 6) * 0.5f)));
    for (int i = s->n - 1; i >= 0; i--) {   /* the inner ones first: an outer one pushed up covers them */
        cui_rect row = { r.x, r.y + s->y[i], r.w, KIT_TREE_ROW };
        cui_draw_rect(ui, row, CUI_CORNERS(0), kit_c(p->sidebar_bg));
        paint_tree_row(ui, row, (void *)&s->rows[i]);
    }
}

/* ---- the outline under the tree (Winc's view/workspace/outline.rs, app/workspace/outline.rs,
 * Apache-2.0): a header of 29 (a separator above, a chevron, "Outline"), and open, ten rows of
 * the open file's symbols in the tree's geometry; the one holding the caret marked; a click goes
 * to the symbol ---- */

#define OUTLINE_GAP 2.0f
#define OUTLINE_TOP (1.0f + OUTLINE_GAP)
#define OUTLINE_HEADER (OUTLINE_TOP + KIT_TREE_ROW + OUTLINE_GAP)
#define OUTLINE_ROWS 10                         /* until its top edge is dragged (M.outline_height) */
#define OUTLINE_LEAST (3 * KIT_TREE_ROW)        /* it, and the tree over it, keep this much */

typedef struct { bool open, hovered, lit; float turn; } outline_head_paint;

static void paint_outline_head(cui_ctx *ui, cui_rect r, void *user) {
    const outline_head_paint *h = user;
    const kit_palette *p = kit_pal();
    cui_draw_rect(ui, (cui_rect){ r.x, r.y, r.w, 1 }, CUI_CORNERS(0), kit_c(h->lit ? p->accent : p->separator));
    cui_rect band = { r.x + 8, r.y + OUTLINE_TOP, r.w - 16, r.h - OUTLINE_TOP - OUTLINE_GAP };
    kit_item_band(ui, band, false, false, h->hovered);
    float left = kit_level_chevron(ui, band, 0, h->turn);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT_SMALL, (cui_vec2){ left, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT_SMALL, band.y, band.h) },
                  kit_c(p->text_muted), TR(files_outline), -1);
}

typedef struct {
    char label[200];
    int kind, depth;
    bool current, hovered;
} outline_row_paint;

static void paint_outline_row(cui_ctx *ui, cui_rect row, void *user) {
    const outline_row_paint *o = user;
    const kit_palette *p = kit_pal();
    kit_row_band(ui, row, o->current, false, o->hovered);
    float cy = row.y + row.h / 2;
    kit_tree_guides(ui, row, o->depth);
    /* Winc's symbol_look: the syntax color of names of that kind; headings and sections muted */
    kit_color c = o->kind == YB_SYM_FUNCTION || o->kind == YB_SYM_METHOD ? p->syntax[KIT_SC_FUNCTION]
               : o->kind == YB_SYM_TYPE ? p->syntax[KIT_SC_BUILTIN] : o->kind == YB_SYM_MODULE ? p->syntax[KIT_SC_KEYWORD]
               : o->kind == YB_SYM_VARIABLE ? p->syntax[KIT_SC_PROPERTY] : p->text_muted;
    ui_icon_symbol(ui, kit_tree_icon_x(row, o->depth) + 1.5f, cy - 7.5f, o->kind, kit_c(c));
    float lx = kit_tree_label_x(row, o->depth);
    char shown[200];
    kit_fit_text(ui, CUI_FONT_BODY, KIT_FONT, o->label, row.x + row.w - 12 - lx, true, shown, sizeof shown);
    cui_draw_text(ui, CUI_FONT_BODY, KIT_FONT, (cui_vec2){ lx, kit_text_top(ui, CUI_FONT_BODY, KIT_FONT, row.y, row.h) }, kit_c(p->text), shown, -1);
}

static void outline_rows(cui_ctx *ui, float h);

static void outline_section(cui_ctx *ui) {
    float fold = kit_fold_progress(ui, "outline-fold", M.outline_open);
    static float shown;   /* its rows' height last frame: with the tree's, what the two share */
    float both = tree_area.h + shown, h = M.outline_height > 0 ? M.outline_height : OUTLINE_ROWS * KIT_TREE_ROW;
    kit_grip g = { .id = "outline-grip", .up = true, .min = OUTLINE_LEAST, .most = fmaxf(both - OUTLINE_LEAST, OUTLINE_LEAST), .drag = &M.outline_height };
    float view = ui_aside_view_height(ui) - ui_group_roots_taken();
    if (view > 0) g.most = fmaxf(fminf(g.most, view - OUTLINE_HEADER - OUTLINE_LEAST), OUTLINE_LEAST);   /* (known now, not from the last frame) */
    if (both > 0) h = fminf(h, g.most);   /* (a low window, or dragged in a higher one) */
    g.h = h;
    h = g.h = kit_grip_height(ui, &g);
    bool drags = M.outline_open && fold >= 0.998f;
    outline_head_paint hp = { M.outline_open, kit_hovering(ui, "outline-head"), drags && kit_grip_lit(ui, &g), fold };
    cui_canvas_result hr = { 0 };
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(OUTLINE_HEADER)) {
        hr = kit_painted(ui, "outline-head", CUI_FILL, CUI_PX(OUTLINE_HEADER), paint_outline_head, &hp, sizeof hp);
        if (drags) kit_grip_strip(ui, &g);
    }
    shown = roundf(h * fold);
    head_rect = hr.rect;
    head_hovered = hp.hovered;
    if (hr.clicked) M.outline_open = !M.outline_open;
    if (kit_fold_begin(ui, fold, M.outline_open, h)) { outline_rows(ui, h); kit_fold_end(ui); }
}

/* the symbols, h of them */
static void outline_rows(cui_ctx *ui, float h) {
    ui_tab *tab = ui_tab_active();
    int n = 0;
    const yb_symbol *s = tab && tab->kind == TAB_FILE ? kit_editor_symbols(&n) : NULL;
    if (!n) {
        cui_box(ui, .width = CUI_FILL, .height = CUI_PX(h), .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            kit_text(ui, tab && tab->kind == TAB_FILE ? TR(files_no_symbols) : TR(files_open_for_symbols), .small = true, .tone = KIT_TONE_DIM, .nowrap = true);
        }
        return;
    }
    int caret = kit_editor_caret_line(), current = -1;
    for (int i = 0; i < n; i++) if (s[i].line <= caret) current = i;   /* the last one starting at or above the caret */
    cui_scroll(ui, .id = "outline", .width = CUI_FILL, .height = CUI_PX(h)) {
        for (int i = 0; i < n; i++) {
            outline_row_paint o;
            memset(&o, 0, sizeof o);
            if (s[i].heading) {   /* Markdown headings as written: their #s show the level */
                char marks[8] = "######";
                marks[s[i].heading > 6 ? 6 : s[i].heading] = 0;
                yb_snprintf(o.label, sizeof o.label, "%s %s", marks, s[i].name);
            } else yb_snprintf(o.label, sizeof o.label, "%s", s[i].name);
            o.kind = s[i].kind;
            o.depth = s[i].depth;
            o.current = i == current;
            char id[24];
            yb_snprintf(id, sizeof id, "sym-%d", i);
            o.hovered = kit_hovering(ui, id);
            if (kit_painted(ui, id, CUI_FILL, CUI_PX(KIT_TREE_ROW), paint_outline_row, &o, sizeof o).clicked) {
                M.files.goto_line = s[i].line + 1;
                M.files.goto_at = s[i].col;
                M.files.goto_len = (int)strlen(s[i].name);
                kit_editor_focus_next();
            }
            if (o.hovered) kit_tooltip(ui, yb_symbol_kind_name(s[i].kind), UI_K_NONE);
        }
    }
}

static int last_sticky;   /* how many were pinned last frame (self test) */
static const char *last_sticky_top;
int ui_files_test_sticky(const char **top) { if (top) *top = last_sticky_top; return last_sticky; }
void ui_files_test_scroll(cui_ctx *ui, float y) { cui_scroll_to(ui, "tree", y); }
/* self test: the tree scrolled so its last row in view is cut in half by the Outline header,
 * and a point on the header over that row's hidden half */
bool ui_files_test_cut_row(cui_ctx *ui, float *x, float *y) {
    if (tree_si.view_h <= 0 || head_rect.h <= 0) return false;
    float rest = fmodf(tree_si.view_h, KIT_TREE_ROW);   /* the bottom row shows this much at offset 0 */
    float off = KIT_TREE_ROW * 10 + (KIT_TREE_ROW / 2 - rest);
    if (off < 0) off += KIT_TREE_ROW;
    cui_scroll_to(ui, "tree", off);
    *x = head_rect.x + head_rect.w / 2;
    *y = head_rect.y + 6;
    return true;
}
/* self test: the middle of a path's row in the tree, last frame (asked for once first) */
bool ui_files_test_row_point(const char *path, float *x, float *y) {
    if (!test_row_path || strcmp(test_row_path, path)) { test_row_path = path; test_row_rect = (cui_rect){ 0 }; return false; }
    if (test_row_rect.h <= 0) return false;
    *x = test_row_rect.x + 60;
    *y = test_row_rect.y + test_row_rect.h / 2;
    return true;
}
float ui_files_test_fold(const char *path) { yb_snprintf(fold_probe, sizeof fold_probe, "%s", path); return fold_probed; }
void ui_files_test_hovers(int *rows, bool *head) { *rows = hovered_rows_last; *head = head_hovered; }

static void files_view(cui_ctx *ui) {
    int64_t root = model_view_root();   /* the selected thread's folder, else the current project's */
    if (!root) {
        cui_box(ui, .width = CUI_FILL, .pad = 12) {
            kit_text(ui, TR(files_select_thread), .small = true, .tone = KIT_TONE_MUTED, .fill = true);
        }
        return;
    }
    files_follow(root);
    /* the git letters, and what the agent changed this turn: the core sends them again when the folder changes */
    tree_git = model_git_status(root, YC_PRIO_VISIBLE);
    tree_agent = agent_changes(root);
    if (locating && M.files.path) {
        int row = 0, at = row_of("", M.files.path, &row);
        if (at >= 0) {
            cui_scroll_info si = cui_scroll_get(ui, "tree");
            float y = (float)at * KIT_TREE_ROW, view = si.view_h > 0 ? si.view_h : 400;
            if (y < si.y || y + KIT_TREE_ROW > si.y + view) cui_scroll_to(ui, "tree", y - view / 3 > 0 ? y - view / 3 : 0);
            locating = false;
        }
    }
    flat_update();
    cui_scroll_info si = cui_scroll_get(ui, "tree");
    tree_si = si;
    if (SEL.root != root) { sel_clear(); SEL.anchor[0] = 0; SEL.collect = 0; SEL.root = root; DR.held = DR.dragging = false; }
    drag_update(ui, root, &si);
    if (SEL.multi && M.files.tree_focused && !REN.on && !NEW.on && !DR.dragging && !kit_editor_focused() && cui_key_pressed(ui, CUI_KEY_ESCAPE))
        sel_clear();
    hovered_rows_last = hovered_rows;
    hovered_rows = 0;
    sticky_row st[STICKY_MAX];
    int nst = si.view_h > 0 ? sticky_rows(si.y, si.view_h, st) : 0;
    last_sticky = nst;
    last_sticky_top = nst ? FL[st[0].index].path : NULL;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        {
            cui_canvas_opts area_o = { .no_input = true };   /* where the tree is: the drag's targets (as last frame's) */
            cui_canvas_result area = cui_canvas_ex(ui, "tree-area", CUI_FILL, CUI_FILL, NULL, NULL, 0, &area_o);
            tree_area = area.rect;
            tree_area_frame = cui_frame_count(ui);
        }
        cui_scroll(ui, .id = "tree", .width = CUI_FILL, .height = CUI_FILL) {
            vt_begin(&si);
            tree(ui, root, "", ui_group_roots_level());   /* (its folders a level in under a member of a project group) */
            vt_flush(ui);
        }
        drag_paint(ui, &si);
        if (nst) {
            sticky_paint sp;
            memset(&sp, 0, sizeof sp);
            sp.n = nst;
            for (int i = 0; i < nst; i++) {
                const flat_row *f = &FL[st[i].index];
                tree_row_paint *r = &sp.rows[i];
                yb_snprintf(r->name, sizeof r->name, "%s", f->name ? f->name : "");
                r->depth = f->depth + ui_group_roots_level();
                r->dir = true;
                r->open = true;
                r->turn = 1;
                r->git = f->path ? model_git_letter(tree_git, f->path) : 0;
                sp.y[i] = st[i].y;
                if (st[i].y + KIT_TREE_ROW > sp.bottom) sp.bottom = st[i].y + KIT_TREE_ROW;
            }
            cui_canvas_result c = kit_painted(ui, "sticky", CUI_FILL, CUI_PX(sp.bottom + 6), paint_sticky, &sp, sizeof sp);
            if (c.clicked) {   /* the folder's own row to where it was pinned, then closed */
                float my = c.mouse.y - c.rect.y;
                for (int i = nst - 1; i >= 0; i--)
                    if (my >= st[i].y && my < st[i].y + KIT_TREE_ROW) {
                        const flat_row *f = &FL[st[i].index];
                        cui_scroll_to(ui, "tree", fmaxf(0, (float)st[i].index * KIT_TREE_ROW - st[i].y));
                        if (f->path) toggle_open(root, f->path);
                        break;
                    }
            }
        }
    }
}

/* the tree (a project group: its members' one under another), the outline of the file shown under it */
void ui_files_tree(cui_ctx *ui) {
    if (!model_view_root()) { files_view(ui); return; }
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
        ui_group_roots(ui, files_view, OUTLINE_LEAST);
        outline_section(ui);
    }
}

#define SPLIT_LEAST 220.0f   /* the source and the preview each keep this much, in a narrow panel this part of it */
#define SPLIT_LEAST_SHARE 0.3f
void ui_file_view(cui_ctx *ui) {
    ui_tab *tab = ui_tab_active();
    int64_t root = tab ? tab->root : 0;
    if (!root) return;
    files_follow(root);
    if (!M.files.path || strcmp(M.files.path, tab->path)) ui_files_open(root, tab->path);
    ui_files *F = &M.files;
    int mode = ui_file_previews(tab->path) ? tab->mode : FILE_MODE_SOURCE;
    ui_file_state fs = model_file(root, tab->path, YC_PRIO_VISIBLE);
    if (FV.root != root || !FV.path || strcmp(FV.path, tab->path)) {   /* another file: its own wait and fade */
        FV.root = root;
        yb_replace(&FV.path, tab->path);
        FV.waited = FV.held = false;
        FV.shown_at = FV.since = 0;
    }
    if (F->reveal_path && !fs.loading && F->path && !strcmp(F->reveal_path, F->path)) {   /* a search hit: its line, and the match selected */
        F->goto_line = F->reveal_line;
        F->goto_at = F->reveal_at;
        F->goto_len = F->reveal_len;
        free(F->reveal_path);
        F->reveal_path = NULL;
    }
    bool md = ends_with(F->path, ".md") || ends_with(F->path, ".markdown"), json = ends_with(F->path, ".json");
    (void)md; (void)json;
    bool text = !fs.loading && !fs.error && fs.kind == FILE_TEXT;
    bool code = (text && mode != FILE_MODE_PREVIEW) || (!fs.loading && !fs.error && fs.kind == FILE_LARGE) ||
                (fs.loading && mode != FILE_MODE_PREVIEW && kit_editor_has(root, tab->path));   /* parked: the editor shows it at once */
    if (fs.loading && !code) {   /* on its way: the editor's place keeps its layout, placeholders after 150 ms */
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) { file_wait(ui, &fs); }
        return;
    }
    FV.since = 0;
    FV.held = false;
    fv_drew = 'c';
    float shown = file_shown(ui);
    if (text && mode == FILE_MODE_SPLIT) {   /* the source and the preview side by side */
        const cui_rect laid = cui_get_rect(ui, cui_make_id(ui, "file-room"));
        const float total = laid.w > 0 ? laid.w : ui_main_width(ui), least = fminf(SPLIT_LEAST, total * SPLIT_LEAST_SHARE);
        const float w = roundf(fmaxf(least, fminf(total * (M.preview_share > 0 ? M.preview_share : 0.5f) - 5, total - 5 - least)));
        float dragged = w;   /* (kept as its share: the two keep their parts as the room changes) */
        /* what a box that scrolls sideways has in it does not make it wider (another grows to its content: it would stay as wide as it was
         * guessed at first, or as the panel was before it was made narrower). Nor taller: what is in it is given its height, or the
         * source and the preview would be as tall as their text, with nothing to scroll */
        static float tall;
        if (laid.h != tall) { tall = laid.h; cui_request_wakeup(ui, 0); }
        cui_box_begin(ui, &(cui_box){ .id = "file-room", .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_STRETCH, .scroll_x = true });
        kit_split_begin(ui, &(kit_split_opts){ .box = { .id = "file-split", .height = laid.h > 0 ? CUI_PX(laid.h) : CUI_FILL, .opacity = shown }, .total = total, .size = w, .k = 1, .div = KIT_DIV_GRIP, .div_id = "preview-edge",
                                             .drag = &dragged, .drag_from = w, .drag_min = least, .drag_max = total - 5 - least, .drag_back = true, .drag_round = true,
                                             .other = { .clip = true } }, NULL);
        if (kit_split_part(ui, 0)) { ui_editor_view(ui, root); kit_split_part_end(ui); }
        if (kit_split_part(ui, 1)) {
            tab = ui_tab_active();   /* again: a link followed in the editor opens a tab, and M.tabs may move (realloc) */
            if (tab && tab->root == root && tab->path) {
                if (is_csv(tab->path)) csv_preview(ui, root, tab->path);
                else markdown_preview(ui, root, tab->path, true);   /* scrolled with the source */
            }
            kit_split_part_end(ui);
        }
        kit_split_end(ui);
        cui_box_end(ui);
        if (dragged != w) M.preview_share = (dragged + 5) / total;
        return;
    }
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .opacity = shown) {
        if (code) ui_editor_view(ui, root);   /* Winc's editor: the text right under the tabs */
        else if (text && is_csv(tab->path)) csv_preview(ui, root, tab->path);   /* F14 */
        else if (text) {
            kit_editor_disk_bar(ui, root, tab->path);   /* unsaved edits in conflict with the disk: shown over the preview too */
            markdown_preview(ui, root, tab->path, false);
        }
        else preview(ui, root);
    }
}

void ui_files_panel(cui_ctx *ui, float width) {
    int64_t root = model_view_root();
    if (!root) return;
    if (M.files.root != root) ui_show_files(root);
    cui_column(ui, .width = CUI_PX(width), .height = CUI_FILL, .bg = CUI_COLOR_SURFACE) {
        cui_row(ui, .width = CUI_FILL, .pad_x = 14, .pad_y = 10, .gap = 8, .align = CUI_ALIGN_CENTER) {
            kit_text(ui, TR(view_files), .medium = true, .fill = true);
            if (kit_icon_button(ui, CUI_ICON_REFRESH_CW, TR(common_refresh))) ui_files_refresh();
            if (kit_icon_button(ui, CUI_ICON_X, TR(settings_close)))
 M.diff_open = false;
        }
        kit_separator(ui);
        tree_git = model_git_status(root, YC_PRIO_VISIBLE);
        tree_agent = agent_changes(root);
        cui_scroll(ui, .id = "tree", .width = CUI_FILL, .height = CUI_PX(240), .pad = 6) {
            cui_scroll_info si = cui_scroll_get(ui, "tree");
            vt_begin(&si);
            tree(ui, root, "", 0);
            vt_flush(ui);
        }
        kit_separator(ui);
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) { preview(ui, root); }
    }
}
