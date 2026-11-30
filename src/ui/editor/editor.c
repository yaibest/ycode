/* The editor: a file's text (text/, a piece table; a file over 1 MB is mapped,
 * not read) drawn line by line in view only, colored by the syntax lexer
 * from per-line start states (syntax/highlighter.c) worked out at most 4000
 * lines a frame. One caret with a selection; typing, deleting, the arrows,
 * words, lines, pages, the clipboard, undo by transactions (text/history.c)
 * and saving (CMD_SAVE_FILE). The document text lives here, on the UI thread
 * (CLAUDE.md: the one exception to "the core owns state").
 *
 * Geometry and colors are Winc's (https://github.com/DEEIX-AI/Winc,
 * crates/winc-app/src/app/editor/editing.rs gutter_width, view/editor/area.rs,
 * theme.rs, Apache-2.0): code 12 on 18 high lines starting at the card's top
 * bar; the gutter is max(2, digits) cells plus 18 on each side, numbers right
 * aligned 18 in from its edge, the caret's line number brighter; the text 8
 * after the gutter; a 6 wide scrollbar 1 in from the right; the caret line
 * tinted, the selection in the theme's selection color (paler without the
 * keyboard). */
#include "text/searchmatch.h"
#include "os/filemap.h"
#include "os/wake.h"
#include "syntax/syntax.h"
#include "syntax/symbols.h"
#include "syntax/scopes.h"
#include "text/text.h"
#include "ui/res.h"
#include "ui/ui_internal.h"
#include <math.h>
#include <stdio.h>
#include <sys/stat.h>
#include <uv.h>
#include <stdlib.h>
#include <string.h>

#define HIGHLIGHT_BUDGET 4000      /* line states worked out per frame (Winc's) */
#define LOOKBACK 2000              /* huge files: states from this many lines back */
#define HUGE_LINES 2000000         /* past this many lines, look back instead of keeping every state */
#define MAX_DRAWN 2048             /* bytes of a line drawn; longer lines are cut (and scroll sideways no further) */
#define MAX_RUNS 128               /* color runs of a drawn line; past them the rest is plain */
#define EDIT_MAX (64u << 20)       /* larger files open read only */
#define TAB_COLS 4
#define BLINK 0.53                 /* the caret's half period, seconds (Winc: 530 ms) */

#define MAX_CURSORS 256
#define MAX_FOLDS 1024

static char sticky_seen[64];   /* the lines pinned last frame, for the self test */
struct sticky_hit { int line; float y; };
struct chip_hit { cui_rect r; int line; };
struct caret_motion {          /* the caret's slide (below) */
    size_t pos;
    const void *doc;
    float fx, fy, tx, ty;
    double start, dur, run_start;
    float urgency;
    bool moving, have, run;
};

/* one editor: a pane's (every pane that shows a file has its own) */
typedef struct ed_doc {
    int64_t root;
    char *path;
    yc_text *text;
    yc_history *hist;
    yc_highlighter *hl;
    const yc_language *lang;
    const void *map;               /* a large file, mapped (read only, over EDIT_MAX) */
    size_t map_size;
    char *owned;                   /* or read into memory (up to EDIT_MAX): what the text's original pieces point into */
    bool read_only;
    unsigned long saved;           /* history version on disk */
    unsigned long same_for;        /* the version `same` was worked out for */
    uint64_t disk_ver;             /* its file's RK_FILE version taken in (0: not yet): a new one is a change on disk */
    bool backup_pending;           /* opened from the disk: its backup (RK_BACKUP) not looked at yet */
    bool large;                    /* opened as FILE_LARGE (read by the editor itself): a change on disk opens it again */
    bool same;                     /* at that version the text is the base again (edits undone back to it) */
    unsigned long saving;          /* version being saved, 0 none */
    size_t caret, anchor;          /* byte offsets */
    float want_x;                  /* up and down keep this x; < 0 none */
    struct ed_cursor { size_t anchor, caret; float want_x; } ex[MAX_CURSORS];   /* more carets, beside the primary one */
    int nex;
    struct ed_cursor *batch;       /* while an action runs on every caret: all of them, shifted by each edit */
    int nbatch, batch_self;
    struct ed_fold { int start, end; } fold[MAX_FOLDS];   /* folded blocks, by start; a block inside a folded one stays listed */
    int nfold;
    double sy;
    double sx;                     /* scrolled sideways, from the text's left edge */
    float wide;                    /* the widest line seen drawn in this document: how far it scrolls sideways */
    bool locked;                   /* the status bar's lock: the user made it read only */
    double sb_seen_sy, sb_seen_sx, sb_since;   /* the scrollbars: the scroll they last saw, when it last moved */
    float sb_opacity;              /* it shows while held or just after a scroll, then fades */
    bool bar_drag, hbar_drag, selecting, reveal;
    float bar_grab, hbar_grab;
    double blink_t, last_click;
    int clicks;
    bool focused;
    bool was_focused;
    bool press_held;               /* the canvas was pressed last frame: a press acts only when it starts */              /* focused at the end of last frame: what this frame paints (focused is cleared each frame) */
    char *base;                    /* the text as last loaded or saved: the base of merges */
    char *saving_text;             /* what is being saved, the base once it is */
    char *theirs;                  /* the disk version that conflicts with unsaved edits, NULL none */
    size_t pulse_first, pulse_last; /* lines that changed on disk, tinted for a moment */
    ui_clock pulse;
    cui_rect area;                 /* the canvas last frame */
    float gutter, cw;
    cui_ctx *ui;
    /* the file's blocks (scopes.h), worked out again when the text changes; none for a large file */
    yc_fold *blk;
    int nblk;
    const void *blk_text;
    unsigned long blk_version;
    struct sticky_hit sticky_hit[5];   /* the pinned rows last frame, outermost first; y from the canvas top */
    int nsticky_hit;
    struct chip_hit chip_hit[64];      /* the folded chips drawn last frame */
    int nchip_hit;
    struct caret_motion cm;
    double last_sy;                    /* the scroll last frame: a caret sliding follows a scroll */
    unsigned long caret_hist;          /* the history version the caret was last placed at: an edit since, no slide */
    char *flat;                        /* the text in one piece for the Markdown preview (ui_editor_live_text), NULL none yet */
    size_t flat_len;
    unsigned long flat_ver;            /* the history version it is of */
    uint64_t flat_key;                 /* given to the preview: new with every flattening */
    unsigned long backed;              /* the history version last backed up (backup.c), 0 none: its backup exists */
    yc_bookmarks *bm;                  /* its bookmarked lines (on the heap: the text's listener keeps the pointer) */
    int format_seq;                    /* a CMD_FORMAT waiting for its answer, 0 none */
    unsigned long format_ver;          /* the history version it was asked at: edits since, and the answer is dropped */
    struct fold_motion {               /* a block folding or unfolding (Winc's fold animation, 160 ms) */
        bool on, folding;
        int line, k;                   /* the fold's first line; the lines it hides */
        double t0;
    } fm;
} ed_doc;

#define YC_EDITORS 4                   /* panes that show files at once */
static ed_doc eds[YC_EDITORS];
static ed_doc *ed = &eds[0];           /* the one the code below works on */
static int caret_paints;   /* frames that painted a caret: the self test's check that it shows */
#define D (*ed)


/* ---- find and replace ---- */

#define SEARCH_W 488.0f            /* the find bar (Winc's SEARCH_WIDTH) */
#define MAX_MATCHES 20000

static struct {
    bool open, replace, focus_query, focus_repl;
    int flags;                     /* YC_SEARCH_CASE, _WORD, _REGEX: the bar's toggles */
    bool only;                     /* show only the lines with a match (the filter toggle) */
    size_t *rows;                  /* the lines with a match, in order, once each: the rows while filtering */
    int nrows, rows_cap;
    char query[256], repl[256];
    size_t *at, *len;              /* the matches' starts, in order, and lengths */
    int n, cur;                    /* -1: none current */
    bool bad;                      /* a regular expression that does not parse */
    char last[256];                /* the query the matches are for */
    int last_flags;
    unsigned long last_version;
    const yc_text *last_text;
} FD;

static void find_clear(void) {
    free(FD.at);
    free(FD.len);
    free(FD.rows);
    FD.rows = NULL;
    FD.nrows = FD.rows_cap = 0;
    FD.at = FD.len = NULL;
    FD.n = 0;
    FD.cur = -1;
    FD.last[0] = 0;
    FD.last_text = NULL;
}

static void close_doc(void);
static void move_to(size_t at, bool extend);

/* every match of the query in the text, worked out again when either changes: the search view's
 * matching (text/searchmatch.c), so case, whole words and regular expressions work alike */
typedef struct { const char *base; int cap; } find_collect;

static bool find_hit(void *user, int line, const char *text, size_t n, size_t col, size_t len) {
    (void)n;
    find_collect *c = user;
    if (FD.n == MAX_MATCHES) return false;
    if (line >= 0 && (!FD.nrows || FD.rows[FD.nrows - 1] != (size_t)line)) {   /* its line, once */
        if (FD.nrows == FD.rows_cap) {
            FD.rows_cap = FD.rows_cap ? FD.rows_cap * 2 : 64;
            FD.rows = realloc(FD.rows, sizeof *FD.rows * (size_t)FD.rows_cap);
        }
        FD.rows[FD.nrows++] = (size_t)line;
    }
    if (FD.n == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 64;
        FD.at = realloc(FD.at, sizeof *FD.at * (size_t)c->cap);
        FD.len = realloc(FD.len, sizeof *FD.len * (size_t)c->cap);
    }
    FD.at[FD.n] = (size_t)(text - c->base) + col;
    FD.len[FD.n++] = len;
    return true;
}

static void find_update(void) {
    unsigned long v = D.hist ? yc_history_version(D.hist) : 0;
    if (FD.last_text == D.text && FD.last_version == v && FD.last_flags == FD.flags && !strcmp(FD.last, FD.query)) return;
    free(FD.at);
    free(FD.len);
    FD.at = FD.len = NULL;
    FD.n = 0;
    FD.nrows = 0;
    FD.bad = false;
    snprintf(FD.last, sizeof FD.last, "%s", FD.query);
    FD.last_flags = FD.flags;
    FD.last_version = v;
    FD.last_text = D.text;
    if (!FD.query[0] || !D.text || yc_text_len(D.text) > EDIT_MAX) { FD.cur = -1; return; }
    yc_search_pat *pat = yc_search_pat_new(FD.query, FD.flags);
    if (!pat) { FD.bad = true; FD.cur = -1; return; }
    size_t len = yc_text_len(D.text);
    char *all = yc_text_dup(D.text, 0, len);
    find_collect c = { all, 0 };
    yc_search_buffer(pat, all, len, find_hit, &c);
    yc_search_pat_free(pat);
    free(all);
    /* the current one: the first at or after the caret */
    FD.cur = FD.n ? 0 : -1;
    for (int k = 0; k < FD.n; k++) if (FD.at[k] >= (D.caret < D.anchor ? D.caret : D.anchor)) { FD.cur = k; break; }
}

static void find_step(int dir) {
    find_update();
    if (!FD.n) return;
    FD.cur = FD.cur < 0 ? 0 : (FD.cur + dir + FD.n) % FD.n;
    D.anchor = FD.at[FD.cur];
    move_to(FD.at[FD.cur] + FD.len[FD.cur], true);
}

static void find_open(bool replace) {
    FD.open = true;
    FD.replace = FD.replace || replace;
    FD.focus_query = true;
    /* the selection, when it is one short line, becomes the query */
    if (D.text && D.caret != D.anchor) {
        size_t a = D.caret < D.anchor ? D.caret : D.anchor, b = D.caret < D.anchor ? D.anchor : D.caret;
        if (b - a < sizeof FD.query) {
            char *s = yc_text_dup(D.text, a, b - a);
            if (!strchr(s, '\n')) snprintf(FD.query, sizeof FD.query, "%s", s);
            free(s);
        }
    }
}

/* the bookmarks of files closed, back when they open again (while ycode runs) */
#define KEPT_MARKS 64
static struct { int64_t root; char *path; yc_bookmarks *bm; } kept_marks[KEPT_MARKS];
static int nkept_marks;

static yc_bookmarks *marks_take(int64_t root, const char *path) {
    for (int i = 0; i < nkept_marks; i++)
        if (kept_marks[i].root == root && !strcmp(kept_marks[i].path, path)) {
            yc_bookmarks *b = kept_marks[i].bm;
            free(kept_marks[i].path);
            kept_marks[i] = kept_marks[--nkept_marks];
            return b;
        }
    return calloc(1, sizeof(yc_bookmarks));
}

static void marks_keep(void) {
    if (!D.bm) return;
    if (!D.bm->n || !D.path) { yc_bookmarks_free(D.bm); free(D.bm); D.bm = NULL; return; }
    if (nkept_marks == KEPT_MARKS) {   /* the oldest goes */
        free(kept_marks[0].path);
        yc_bookmarks_free(kept_marks[0].bm);
        free(kept_marks[0].bm);
        memmove(&kept_marks[0], &kept_marks[1], sizeof kept_marks[0] * (KEPT_MARKS - 1));
        nkept_marks--;
    }
    kept_marks[nkept_marks].root = D.root;
    kept_marks[nkept_marks].path = yc_strdup(D.path);
    kept_marks[nkept_marks++].bm = D.bm;
    D.bm = NULL;
}

static void close_doc(void) {
    marks_keep();
    if (D.backed && D.path) ui_cmd(CMD_BACKUP_SAVE, 0, D.root, D.path, NULL, 0, 0);   /* closed with no edits: its backup goes */
    free(D.blk);
    yc_text_free(D.text);
    yc_history_free(D.hist);
    yc_highlighter_free(D.hl);
    if (D.map) yc_file_unmap(D.map, D.map_size);
    free(D.owned);
    free(D.path);
    free(D.base);
    free(D.saving_text);
    free(D.theirs);
    free(D.flat);
    cui_ctx *ui = D.ui;
    find_clear();
    memset(&D, 0, sizeof D);
    D.ui = ui;
    D.want_x = -1;
}

static const char *root_dir(int64_t root) { return model_root_path(root); }

/* Unsaved edits: the history moved on since the save, and the text is not what was loaded or saved
 * (undoing back to it, or typing it back, is clean again). The comparison runs once a version, and
 * only when the lengths match. */
static bool dirty(void) {
    if (!D.hist) return false;
    unsigned long v = yc_history_version(D.hist);
    if (v == D.saved) return false;
    if (v != D.same_for) {
        D.same_for = v;
        D.same = false;
        size_t n = yc_text_len(D.text);
        if (D.base && n == strlen(D.base)) {
            char *now = yc_text_dup(D.text, 0, n);
            D.same = now && !memcmp(now, D.base, n);
            free(now);
        }
    }
    return !D.same;
}

/* ---- documents put away, parked ----
 * A pane that shows another file, or closes, does not drop its document: it waits here, whole
 * (text, undo, caret, scroll), and comes back at once when its file is opened again, so switching
 * tabs draws the file on the same frame instead of an empty editor until it is read. The core still
 * reads the file then, and what it reads is merged in (it may have changed on disk meanwhile).
 * Clean ones are kept up to PARK_CLEAN_MAX bytes each. When the list is full (MAX_PARKED) or holds more
 * than PARK_BYTES_MAX, the oldest clean one goes; when all have unsaved edits, the oldest of those goes
 * with its edits written to its backup first (A3), so opening the file again brings them back
 * (backup_check). In the order they were put away. */
#define MAX_PARKED 32
#define PARK_CLEAN_MAX (8u << 20)
#define PARK_BYTES_MAX ((size_t)256 << 20)   /* the texts of all parked documents: over it, one goes as above */
static ed_doc parked[MAX_PARKED];
static int nparked;
static int park_max = MAX_PARKED;   /* self test: fewer (ui_editor_test_park_max), to fill it with a few files */
static size_t park_bytes_max = PARK_BYTES_MAX;

static void fold_motion_end(void);

/* D goes for good. Unsaved edits are written to its backup first (and the backup kept, not removed as
 * close_doc does for a clean one): the file opened again restores them (A3) */
static void evict_doc(void) {
    if (D.text && D.path && dirty()) {
        char *all = yc_text_dup(D.text, 0, yc_text_len(D.text));
        if (all) ui_cmd(CMD_BACKUP_SAVE, 0, D.root, D.path, all, 0, 0);
        free(all);
        D.backed = 0;
    }
    close_doc();
}

static int parked_dropped;   /* self test: how many went (ui_editor_test_park_max) */

static void drop_parked(int i) {   /* a parked document, closed (its edits to its backup) */
    parked_dropped++;
    ed_doc keep = D;
    D = parked[i];
    evict_doc();
    D = keep;
    memmove(&parked[i], &parked[i + 1], sizeof parked[0] * (size_t)(nparked - i - 1));
    nparked--;
}

/* the parked one to make room: the oldest clean one, else the oldest */
static int park_victim(void) {
    for (int i = 0; i < nparked; i++) {
        ed_doc was = D;
        D = parked[i];
        bool clean = !dirty();
        D = was;
        if (clean) return i;
    }
    return nparked ? 0 : -1;
}

static size_t parked_bytes(void) {
    size_t n = 0;
    for (int i = 0; i < nparked; i++) n += parked[i].text ? yc_text_len(parked[i].text) : 0;
    return n;
}

/* D goes: parked (unsaved edits always; a clean one when small enough), else closed */
static void put_away(void) {
    if (!D.text) return;
    fold_motion_end();
    bool keep = dirty() || (!D.map && yc_text_len(D.text) <= PARK_CLEAN_MAX);
    if (!keep) { close_doc(); return; }
    size_t mine = yc_text_len(D.text);
    while (nparked && (nparked >= park_max || parked_bytes() + mine > park_bytes_max)) drop_parked(park_victim());
    if (nparked >= park_max) { evict_doc(); return; }   /* park_max 0 */
    cui_ctx *ui = D.ui;
    find_clear();
    free(D.flat);   /* parked: made again if a preview asks */
    D.flat = NULL;
    parked[nparked++] = D;
    memset(&D, 0, sizeof D);
    D.ui = ui;
    D.want_x = -1;
}

/* the parked document of this file, back in D (what D had is put away); false none */
static bool take_parked(int64_t root, const char *path) {
    for (int i = 0; i < nparked; i++) {
        if (parked[i].root != root || !parked[i].path || !path || strcmp(parked[i].path, path)) continue;
        ed_doc back = parked[i];
        memmove(&parked[i], &parked[i + 1], sizeof parked[0] * (size_t)(nparked - i - 1));
        nparked--;
        put_away();
        cui_ctx *ui = D.ui;
        D = back;
        D.ui = ui;
        D.focused = D.was_focused = false;   /* disk_ver kept: a version of the file since is merged in */
        return true;
    }
    return false;
}

#define DISK_ORIGIN (-1)           /* the origin of edits that came from the file changing on disk */
#define PULSE 0.6f                 /* seconds the lines changed on disk stay tinted (Winc's DIFF_PULSE) */

/* the file was read again (it changed on disk, or after a save): taken into the open text */
static void reloaded(const char *content) {
    size_t n = strlen(content);
    if (!dirty()) {
        size_t a, b;
        if (yc_sync_apply(D.text, D.hist, content, n, DISK_ORIGIN, cui_time(D.ui), &D.anchor, &D.caret, &a, &b)) {
            yc_highlighter_invalidate_from(D.hl, a);
            D.pulse_first = a;
            D.pulse_last = b;
            D.pulse = ui_clock_start(D.ui, PULSE);
        }
        D.saved = yc_history_version(D.hist);   /* the text is what is on disk */
        yc_replace(&D.base, content);
        free(D.theirs);
        D.theirs = NULL;
        return;
    }
    int r = D.base ? yc_sync_merge(D.text, D.hist, D.base, strlen(D.base), content, n, DISK_ORIGIN, cui_time(D.ui), &D.anchor, &D.caret) : -1;
    if (r >= 0) {
        if (r == 1) yc_highlighter_invalidate_from(D.hl, 0);
        yc_replace(&D.base, content);
        free(D.theirs);
        D.theirs = NULL;
    } else yc_replace(&D.theirs, content);   /* a conflict: mine stays, the bar offers the disk version */
}

/* ---- the caret's slide ----
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-app/src/app/animation/caret.rs
 * (CaretMotion, ease), Apache-2.0. Modified: positions in the canvas, x from the text's left and y
 * from the canvas top. A move starts a slide of 120 ms from where the caret is drawn; moves close
 * together (a held arrow key) slide faster, down to a fifth of that, so it never lags behind. */
int ui_smooth_caret;                       /* 0 off (Winc's default), 1 snappy, 2 gliding */
static float caret_drawn_y, caret_target_y;  /* last frame, for the self test */
#define CARET_MOVE 0.12

static float caret_ease(int style, float t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float e = 1;
    if (style == 1) { float r = cbrtf(t); e = 3 * r - 3 * r * r + t; }
    else if (style == 2) e = t * ((((-5.4f * t + 17.6f) * t - 20.6f) * t + 9.0f) * t + 0.4f);
    return e < 0 ? 0 : e > 1 ? 1 : e;
}

static void caret_painted(double now, float *x, float *y) {
    float t = D.cm.dur > 0 ? caret_ease(ui_smooth_caret, (float)((now - D.cm.start) / D.cm.dur)) : 1;
    *x = D.cm.fx + (D.cm.tx - D.cm.fx) * t;
    *y = D.cm.fy + (D.cm.ty - D.cm.fy) * t;
}

/* where to draw the caret this frame, the target being (x, y); true while it slides. edited: the
 * text changed since the last frame, so the caret goes there at once (VS Code's "explicit" smooth
 * caret: a slide for moves, none for typing) */
static bool caret_advance(double now, size_t pos, float x, float y, bool scrolled, bool edited, float *ox, float *oy) {
    if (!ui_smooth_caret) { D.cm.have = false; *ox = x; *oy = y; return false; }
    if (D.cm.moving && now - D.cm.start >= D.cm.dur) { D.cm.moving = false; D.cm.fx = D.cm.tx; D.cm.fy = D.cm.ty; }   /* settled */
    bool same_spot = fabsf(D.cm.tx - x) <= 0.1f && fabsf(D.cm.ty - y) <= 0.1f;
    if (!D.cm.have || D.cm.doc != (const void *)D.text || edited || (D.cm.pos == pos && !same_spot && !(D.cm.moving && scrolled))) {
        /* first, another document, an edit, or the same place drawn elsewhere (an edit above it): no slide */
        D.cm.have = true;
        D.cm.doc = D.text;
        D.cm.pos = pos;
        D.cm.fx = D.cm.tx = x;
        D.cm.fy = D.cm.ty = y;
        D.cm.moving = false;
        D.cm.dur = 0;
        *ox = x; *oy = y;
        return false;
    }
    if (D.cm.pos == pos) {   /* still going there; a scroll moves the target along */
        D.cm.tx = x;
        D.cm.ty = y;
        if (!D.cm.moving) { *ox = x; *oy = y; return false; }
        caret_painted(now, ox, oy);
        return true;
    }
    float px, py;
    if (D.cm.moving) caret_painted(now, &px, &py); else { px = D.cm.tx; py = D.cm.ty; }
    D.cm.urgency = D.cm.run && now - D.cm.run_start < CARET_MOVE ? fmaxf(D.cm.urgency * 0.8f, 0.2f) : 1;
    D.cm.run = true;
    D.cm.run_start = now;
    D.cm.pos = pos;
    D.cm.tx = x;
    D.cm.ty = y;
    if (fabsf(px - x) <= 0.1f && fabsf(py - y) <= 0.1f) { D.cm.moving = false; D.cm.fx = x; D.cm.fy = y; *ox = x; *oy = y; return false; }
    D.cm.fx = px;
    D.cm.fy = py;
    D.cm.start = now;
    D.cm.dur = CARET_MOVE * D.cm.urgency;
    D.cm.moving = true;
    *ox = px;
    *oy = py;
    return true;
}

/* ---- a large file, opened on a thread of its own ----
 * Reading and counting the lines of a 1 GB file takes seconds when it is not cached, so it is
 * not done on the UI thread. A file up to EDIT_MAX is read into memory, so a change on disk
 * (an agent writing it in place, a truncation) cannot reach the open text; a larger one is
 * mapped, read only, and opened again when it changes. */
static struct {
    uv_thread_t th;
    uv_mutex_t lock;
    bool lock_made, running, done;
    int64_t root;
    int slot;                      /* the editor that asked: only it takes the result */
    char *rel, *full;              /* what is being opened */
    yc_text *text;                 /* the result: text over owned or map; NULL when the file could not be read */
    char *owned;
    const void *map;
    size_t map_size;
} LD;

static void load_main(void *arg) {
    (void)arg;
    yc_text *text = NULL;
    char *owned = NULL;
    const void *map = NULL;
    size_t map_size = 0;
    struct stat st;
    if (stat(LD.full, &st) == 0) {
        if ((unsigned long long)st.st_size <= EDIT_MAX) {
            FILE *f = fopen(LD.full, "rb");
            if (f) {
                owned = malloc((size_t)st.st_size + 1);
                size_t n = owned ? fread(owned, 1, (size_t)st.st_size, f) : 0;
                fclose(f);
                if (owned) text = yc_text_new(owned, n, true);
            }
        } else if ((map = yc_file_map(LD.full, &map_size)) != NULL) text = yc_text_new(map, map_size, true);
    }
    uv_mutex_lock(&LD.lock);
    LD.text = text;
    LD.owned = owned;
    LD.map = map;
    LD.map_size = map_size;
    LD.done = true;
    uv_mutex_unlock(&LD.lock);
    yc_wake_ui();
}

static void load_drop(void) {   /* a result nobody wants */
    yc_text_free(LD.text);
    free(LD.owned);
    if (LD.map) yc_file_unmap(LD.map, LD.map_size);
    LD.text = NULL;
    LD.owned = NULL;
    LD.map = NULL;
}

/* 1: D has the file; 0: still opening; -1: it could not be read */
static int load_large(int64_t root, const char *rel) {
    if (!LD.lock_made) { uv_mutex_init(&LD.lock); LD.lock_made = true; }
    if (LD.running) {
        uv_mutex_lock(&LD.lock);
        bool done = LD.done;
        uv_mutex_unlock(&LD.lock);
        if (!done || LD.slot != (int)(ed - eds)) return 0;   /* another pane's file: wait for it to be taken */
        uv_thread_join(&LD.th);
        LD.running = false;
        bool mine = LD.root == root && !strcmp(LD.rel, rel);
        free(LD.rel);
        free(LD.full);
        LD.rel = LD.full = NULL;
        if (!mine) load_drop();   /* another file was asked for since: open that one */
        else {
            if (!LD.text) return -1;
            D.text = LD.text;
            D.owned = LD.owned;
            D.map = LD.map;
            D.map_size = LD.map_size;
            D.read_only = D.map != NULL;
            LD.text = NULL;
            LD.owned = NULL;
            LD.map = NULL;
            return 1;
        }
    }
    const char *dir = root_dir(root);
    if (!dir) return -1;
    LD.root = root;
    LD.slot = (int)(ed - eds);
    LD.rel = yc_strdup(rel);
    LD.full = yc_printf("%s/%s", dir, rel);
    LD.done = false;
    LD.running = uv_thread_create(&LD.th, load_main, NULL) == 0;
    if (!LD.running) { free(LD.rel); free(LD.full); LD.rel = LD.full = NULL; return -1; }
    return 0;
}

bool ui_editor_opening(void) { return LD.running; }

static void doc_opened(int64_t root, const char *path);

static void backup_check(void);

/* a new version of D's file on disk: merged in (docsync.c), or a large file opened again when it has
 * no edits (with edits: kept, and saving them wins) */
static void disk_changed(const ui_file_state *fs) {
    if (D.large || D.map || fs->kind == FILE_LARGE) {
        if (!dirty()) close_doc();
        else D.disk_ver = fs->ver;
        return;
    }
    if (fs->kind != FILE_TEXT) { D.disk_ver = fs->ver; return; }   /* not text any more: left as it is */
    size_t n;
    char *text = model_file_take(D.root, D.path, &n);
    if (!text) {   /* another pane showing the file took it: sent again */
        if (fs->taken) model_file_refetch(D.root, D.path);
        return;
    }
    D.disk_ver = fs->ver;
    reloaded(text);
    free(text);
}

/* The pane's document of (thread, path), its file used this frame (RK_FILE): the one it has, the
 * parked one, or opened from the text taken from the file's copy (a large file: read on a thread of
 * the editor's own). A new version on disk is merged in. 1: D has it; 0: not yet; -1: not a text the
 * editor opens (binary, an image, not there) */
static int doc_sync(int64_t root, const char *path, int prio) {
    if (!path) return -1;
    ui_file_state fs = model_file(root, path, prio);
    bool same = D.text && D.root == root && D.path && !strcmp(D.path, path);
    if (!same) {
        put_away();
        same = take_parked(root, path);
    }
    if (same) {
        if (fs.ver && fs.ver != D.disk_ver) disk_changed(&fs);
        if (!D.text) return 0;   /* closed to be opened again */
        backup_check();
        return 1;
    }
    if (fs.loading) return 0;
    if (!fs.ver) return -1;   /* it could not be read */
    if (fs.kind == FILE_TEXT) {
        size_t n;
        char *text = model_file_take(root, path, &n);
        if (!text) {   /* taken by another pane, or before: sent again */
            if (fs.taken) model_file_refetch(root, path);
            return 0;
        }
        D.owned = text;   /* the text's pieces point into it */
        D.text = yc_text_new(text, n, true);
        D.base = yc_strndup(text, n);
        D.backup_pending = true;
    } else if (fs.kind == FILE_LARGE) {
        int got = load_large(root, path);
        if (got <= 0) return got;
        D.large = true;
    } else return -1;
    D.disk_ver = fs.ver;
    doc_opened(root, path);
    if (D.backup_pending) backup_check();
    return 1;
}

static void restore_backup(const char *text);

/* D.text is in: the rest of the document */
static void doc_opened(int64_t root, const char *path) {
    D.root = root;
    D.path = yc_strdup(path);
    D.hist = yc_history_new();
    D.bm = marks_take(root, path);   /* bookmarks follow every edit, undo included */
    if (D.bm) {
        size_t lines = yc_text_lines(D.text);
        while (D.bm->n && D.bm->lines[D.bm->n - 1] >= lines) D.bm->n--;
        yc_text_listen(D.text, yc_bookmarks_follow, D.bm);
    }
    char first[256];
    size_t n = yc_text_read(D.text, 0, sizeof first - 1, first);
    first[n] = 0;
    D.lang = ui_syntax_for_path(path, first);
    D.hl = yc_highlighter_new(D.lang);
}

/* a backup's text becomes the document's, as one edit over the disk's: it shows unsaved, and undo goes back */
static void restore_backup(const char *text) {
    size_t a, b;
    if (yc_sync_apply(D.text, D.hist, text, strlen(text), 0, D.ui ? cui_time(D.ui) : 0, &D.anchor, &D.caret, &a, &b)) {
        D.backed = 1;
        yc_replace(&M.toast_text, TR(editor_restored));
        M.toast_tone = 0;
    }
}

/* edits from before a crash or quit (RK_BACKUP), asked for once the document opened from the disk:
 * one the same as the disk is removed, another opened as an edit when there are none yet. The copy
 * is forgotten once looked at (it may be megabytes) */
static void backup_check(void) {
    if (!D.backup_pending || !D.path) return;
    yc_rkey k = { RK_BACKUP, D.root, 0, D.path };
    const ui_res *r = ui_res_use(k, YC_PRIO_VISIBLE);
    if (r->state == RS_LOADING || r->state == RS_IDLE || r->refreshing) return;
    D.backup_pending = false;
    if (r->state == RS_READY && r->blob && *r->blob) {
        if (D.base && !strcmp(r->blob, D.base)) ui_cmd(CMD_BACKUP_SAVE, 0, D.root, D.path, NULL, 0, 0);   /* nothing in it */
        else if (!dirty()) restore_backup(r->blob);
    }
    ui_res_forget(k);
}

/* every 2 s: each document with unsaved edits backed up when they changed; one saved or undone loses its backup */
static void backup_tick(double now) {
    static double last;
    if (now >= 0 && now - last < 2.0) return;   /* now < 0: at once (on quit) */
    last = now;
    ed_doc *was = ed;
    for (int i = 0; i < YC_EDITORS + nparked; i++) {
        ed = i < YC_EDITORS ? &eds[i] : &parked[i - YC_EDITORS];
        if (!D.text || !D.path || D.map) continue;
        unsigned long v = yc_history_version(D.hist);
        if (dirty() && v != D.backed && yc_text_len(D.text) <= (16u << 20)) {
            char *all = yc_text_dup(D.text, 0, yc_text_len(D.text));
            bool as_disk = D.base && !strcmp(all, D.base);   /* undone back to the disk's: nothing to keep */
            if (as_disk && D.backed) ui_cmd(CMD_BACKUP_SAVE, 0, D.root, D.path, NULL, 0, 0);
            else if (!as_disk) ui_cmd(CMD_BACKUP_SAVE, 0, D.root, D.path, all, 0, 0);
            free(all);
            D.backed = as_disk ? 0 : v ? v : 1;
        } else if (!dirty() && D.backed) {
            ui_cmd(CMD_BACKUP_SAVE, 0, D.root, D.path, NULL, 0, 0);
            D.backed = 0;
        }
    }
    ed = was;
}

/* ---- lines ---- */

static char line_buf[YC_SYN_MAX_LINE_CHARS * 4 + 8];

/* the line read last: the next one starts after it, with no walk down the piece tree (finding a
 * line's start counts the breaks in its piece, so reading a file line by line that way costs the
 * square of a piece's lines). Forgotten at each frame's start, as the text may have changed. */
static struct { const yc_text *t; size_t line, end; bool have; } read_at;

static void read_line_forget(void) { read_at.have = false; }

static bool read_line(void *user, size_t i, const char **bytes, size_t *len) {
    const yc_text *t = user;
    if (i >= yc_text_lines(t)) return false;
    size_t total = yc_text_len(t), s;
    if (read_at.have && read_at.t == t && i == read_at.line + 1 && read_at.end < total) s = read_at.end + 1;
    else s = yc_text_line_start(t, i);
    /* a short read first: most lines end well within it, and copying the whole buffer (40 KB) for
     * each line was most of the cost of catching the highlighter up after an edit */
    size_t room = total - s < sizeof line_buf ? total - s : sizeof line_buf;
    size_t n = yc_text_read(t, s, room < 512 ? room : 512, line_buf);
    const char *nl = memchr(line_buf, '\n', n);
    if (!nl && n < room) {   /* a longer line: the rest of what the buffer holds */
        n += yc_text_read(t, s + n, room - n, line_buf + n);
        nl = memchr(line_buf, '\n', n);
    }
    size_t e;
    if (nl) { e = s + (size_t)(nl - line_buf); n = (size_t)(nl - line_buf); }
    else if (s + n >= total) e = total;
    else e = yc_text_line_end(t, i);   /* longer than any line the lexer looks at: it keeps the state */
    read_at.t = t;
    read_at.line = i;
    read_at.end = e;
    read_at.have = true;
    *len = n;
    *bytes = line_buf;
    return true;
}

/* where the caret may stand at the end of a line: before a CRLF's '\r' */
static size_t line_end_at(size_t line) {
    size_t e = yc_text_line_end(D.text, line);
    if (e > yc_text_line_start(D.text, line) && yc_text_byte(D.text, e - 1) == '\r') e--;
    return e;
}

static size_t cp_len(int b) { return b < 0x80 ? 1 : (b & 0xE0) == 0xC0 ? 2 : (b & 0xF0) == 0xE0 ? 3 : (b & 0xF8) == 0xF0 ? 4 : 1; }

/* x of byte `at` in its line, from the text's left edge: tabs to the next stop of 4 cells */
static float x_in_line(cui_ctx *ui, size_t line, size_t at) {
    size_t s = yc_text_line_start(D.text, line);
    char buf[MAX_DRAWN * 4];
    size_t n = at - s < sizeof buf ? at - s : sizeof buf;
    n = yc_text_read(D.text, s, n, buf);
    float x = 0, stop = TAB_COLS * D.cw;
    size_t run = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || buf[i] == '\t') {
            if (i > run) x += cui_measure_text(ui, CUI_FONT_MONO, UI_CODE_FONT, buf + run, (int)(i - run)).width;
            if (i < n) x = (floorf(x / stop + 0.001f) + 1) * stop;
            run = i + 1;
        }
    }
    return x;
}

/* the byte in `line` nearest to x */
static size_t at_x(cui_ctx *ui, size_t line, float x) {
    size_t s = yc_text_line_start(D.text, line), e = line_end_at(line), best = s;
    float px = 0, stop = TAB_COLS * D.cw;
    for (size_t i = s; i < e;) {
        int b = yc_text_byte(D.text, i);
        size_t len = cp_len(b);
        float w;
        if (b == '\t') w = (floorf(px / stop + 0.001f) + 1) * stop - px;
        else {
            char cp[4];
            size_t got = yc_text_read(D.text, i, len, cp);
            w = cui_measure_text(ui, CUI_FONT_MONO, UI_CODE_FONT, cp, (int)got).width;
        }
        if (x < px + w / 2) return i;
        px += w;
        i += len;
        best = i;
        if (px > x + 4000) break;
    }
    return best > e ? e : best;
}

/* ---- moving ---- */

static size_t prev_cp(size_t at) {
    if (!at) return 0;
    at--;
    while (at && (yc_text_byte(D.text, at) & 0xC0) == 0x80) at--;
    return at;
}

static size_t next_cp(size_t at) {
    size_t len = yc_text_len(D.text);
    if (at >= len) return len;
    return at + cp_len(yc_text_byte(D.text, at));
}

static int word_class(int b) {
    if (b < 0) return -1;
    if (b == ' ' || b == '\t') return 0;
    if (b == '\n' || b == '\r') return 3;
    if ((b >= '0' && b <= '9') || (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || b == '_' || b >= 0x80) return 1;
    return 2;
}

static size_t word_left(size_t at) {
    while (at && word_class(yc_text_byte(D.text, at - 1)) == 0) at--;
    if (!at) return 0;
    int k = word_class(yc_text_byte(D.text, at - 1));
    if (k == 3) return at - 1;
    while (at && word_class(yc_text_byte(D.text, at - 1)) == k) at--;
    return at;
}

static size_t word_right(size_t at) {
    size_t len = yc_text_len(D.text);
    while (at < len && word_class(yc_text_byte(D.text, at)) == 0) at++;
    if (at >= len) return len;
    int k = word_class(yc_text_byte(D.text, at));
    if (k == 3) return at + 1;
    while (at < len && word_class(yc_text_byte(D.text, at)) == k) at++;
    return at;
}

static void move_to(size_t at, bool extend) {
    D.caret = at;
    if (!extend) D.anchor = at;
    D.reveal = true;
    D.blink_t = cui_time(D.ui);
}

static bool has_selection(void) { return D.caret != D.anchor; }

/* ---- folding ----
 * Translated in part from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-app/src/app/editor/folding.rs
 * and view/editor/area/gutter.rs, line.rs (the arrow, the folded chip), Apache-2.0.
 * Rows are the lines on screen: a folded block shows its first line only. */

static int find_block(int start) {
    int lo = 0, hi = D.nblk - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (D.blk[mid].start == start) return mid;
        if (D.blk[mid].start < start) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}

static void refresh_blocks(void) {
    unsigned long v = D.hist ? yc_history_version(D.hist) : 0;
    if (D.blk_text == (const void *)D.text && D.blk_version == v) return;
    free(D.blk);
    D.blk = NULL;
    D.nblk = 0;
    if (D.text && yc_text_len(D.text) <= (2u << 20)) {   /* the scan runs again after each edit */
        size_t n = yc_text_len(D.text);
        char *all = yc_text_dup(D.text, 0, n);
        D.nblk = yc_fold_ranges(all, n, D.lang, 4, &D.blk);
        free(all);
    }
    D.blk_text = D.text;
    D.blk_version = v;
    int w = 0;   /* folds follow their blocks: a fold whose first line no longer starts one opens */
    for (int i = 0; i < D.nfold; i++) {
        int b = find_block(D.fold[i].start);
        if (b >= 0) { D.fold[w] = D.fold[i]; D.fold[w++].end = D.blk[b].end; }
    }
    D.nfold = w;
}

/* the row of a line; a hidden line gives its fold's row */
/* the find bar's filter: only the lines with a match are rows (folds aside meanwhile) */
static bool filtering(void) { return FD.open && FD.only && FD.nrows > 0 && !FD.bad && FD.query[0] && FD.last_text == D.text; }

static long filter_row(size_t line) {   /* the first row at or after the line */
    int lo = 0, hi = FD.nrows;
    while (lo < hi) { int mid = (lo + hi) / 2; if (FD.rows[mid] < line) lo = mid + 1; else hi = mid; }
    return lo < FD.nrows ? lo : FD.nrows - 1;
}

static long row_of(size_t line) {
    if (filtering()) return filter_row(line);
    long r = (long)line;
    int cover = -1;
    for (int i = 0; i < D.nfold; i++) {
        const struct ed_fold *f = &D.fold[i];
        if (f->start <= cover) continue;   /* inside a folded block */
        if ((size_t)f->start >= line) break;
        if ((size_t)f->end < line) r -= f->end - f->start;
        else { r -= (long)line - f->start; break; }
        cover = f->end;
    }
    return r;
}

static size_t line_of_row(long row) {
    if (filtering()) return FD.rows[row < 0 ? 0 : row >= FD.nrows ? FD.nrows - 1 : row];
    long line = row < 0 ? 0 : row;
    int cover = -1;
    for (int i = 0; i < D.nfold; i++) {
        const struct ed_fold *f = &D.fold[i];
        if (f->start <= cover) continue;
        if (f->start >= line) break;
        line += f->end - f->start;
        cover = f->end;
    }
    return (size_t)line;
}

static size_t rows_total(void) { return filtering() ? (size_t)FD.nrows : (size_t)row_of(yc_text_lines(D.text) - 1) + 1; }

/* the fold that hides a line, -1 none */
static int hiding(size_t line) {
    if (filtering()) return -1;
    for (int i = 0; i < D.nfold && (size_t)D.fold[i].start < line; i++)
        if ((size_t)D.fold[i].end >= line) return i;
    return -1;
}

static int fold_at(int start) {
    for (int i = 0; i < D.nfold; i++) if (D.fold[i].start == start) return i;
    return -1;
}

static void unfold_index(int i) {
    memmove(&D.fold[i], &D.fold[i + 1], sizeof D.fold[0] * (size_t)(D.nfold - i - 1));
    D.nfold--;
}

/* every fold that hides the line opens */
static void unfold_around(size_t line) {
    for (int i = D.nfold - 1; i >= 0; i--)
        if ((size_t)D.fold[i].start < line && (size_t)D.fold[i].end >= line) unfold_index(i);
}

/* the block starting on line folds; carets inside it go to its first line's end */
static bool fold_block(int start) {
    int b = find_block(start);
    if (b < 0 || fold_at(start) >= 0 || D.nfold >= MAX_FOLDS) return false;
    int at = 0;
    while (at < D.nfold && D.fold[at].start < start) at++;
    memmove(&D.fold[at + 1], &D.fold[at], sizeof D.fold[0] * (size_t)(D.nfold - at));
    D.fold[at] = (struct ed_fold){ start, D.blk[b].end };
    D.nfold++;
    size_t cl = yc_text_line_of(D.text, D.caret);
    if (cl > (size_t)start && cl <= (size_t)D.blk[b].end) D.anchor = D.caret = line_end_at((size_t)start);
    for (int k = D.nex - 1; k >= 0; k--) {
        size_t l = yc_text_line_of(D.text, D.ex[k].caret);
        if (l > (size_t)start && l <= (size_t)D.blk[b].end) { D.ex[k] = D.ex[--D.nex]; }
    }
    return true;
}

/* Folding and unfolding move: what is under the fold's first line slides up behind it (the block
 * folds when it has) or down from behind it (the block was unfolded first), over 160 ms. */
#define FOLD_MOTION 0.16

static void fold_motion_end(void) {
    if (!D.fm.on) return;
    D.fm.on = false;
    if (D.fm.folding) fold_block(D.fm.line);
}

static void fold_animated(int line, bool fold) {
    fold_motion_end();   /* one at a time: the one moving lands first */
    if (fold) {
        int b = find_block(line);
        if (b < 0 || fold_at(line) >= 0 || D.nfold >= MAX_FOLDS) return;
        D.fm = (struct fold_motion){ true, true, line, D.blk[b].end - line, D.ui ? cui_time(D.ui) : 0 };
    } else {
        int f = fold_at(line);
        if (f < 0) return;
        int k = D.fold[f].end - line;
        unfold_index(f);
        D.fm = (struct fold_motion){ true, false, line, k, D.ui ? cui_time(D.ui) : 0 };
    }
    if (!D.ui) fold_motion_end();
}

static void toggle_fold(int line) { fold_animated(line, fold_at(line) < 0); }

/* ⌥⌘[: the innermost open block around the caret folds; ⌥⌘]: the fold on the caret's line, or around it, opens */
static void fold_caret(bool fold) {
    int line = (int)yc_text_line_of(D.text, D.caret);
    if (!fold) {
        int f = fold_at(line);
        if (f < 0)
            for (int i = 0; i < D.nfold; i++) if (D.fold[i].start <= line && D.fold[i].end >= line) f = i;
        if (f >= 0) fold_animated(D.fold[f].start, false);
        return;
    }
    int best = -1;
    for (int i = 0; i < D.nblk && D.blk[i].start <= line; i++)
        if (D.blk[i].end >= line && fold_at(D.blk[i].start) < 0) best = i;
    if (best >= 0) fold_animated(D.blk[best].start, true);
}

/* an edit from line l0 to l1 (both before the edit) that adds delta lines: the folds after it move */
static void folds_edited(size_t l0, size_t l1, long delta) {
    for (int i = D.nfold - 1; i >= 0; i--) {
        struct ed_fold *f = &D.fold[i];
        if ((size_t)f->end < l0) continue;
        if ((size_t)f->start > l1) { f->start += (int)delta; f->end += (int)delta; continue; }
        if ((size_t)f->start <= l0 && (size_t)f->end >= l1) { f->end += (int)delta; continue; }   /* within the block */
        unfold_index(i);   /* across its edge */
    }
}
static size_t sel_from(void) { return D.caret < D.anchor ? D.caret : D.anchor; }
static size_t sel_to(void) { return D.caret < D.anchor ? D.anchor : D.caret; }

/* ---- editing ---- */

static size_t shifted(size_t pos, size_t at, size_t del, size_t ins);
static void folds_edited(size_t l0, size_t l1, long delta);

static void replace(size_t at, size_t del, const char *s, size_t n, int kind) {
    if (D.read_only || D.locked) return;
    if (D.nfold) {
        size_t l0 = yc_text_line_of(D.text, at), l1 = yc_text_line_of(D.text, at + del);
        long added = 0;
        for (size_t k = 0; k < n; k++) added += s[k] == '\n';
        folds_edited(l0, l1, added - (long)(l1 - l0));
    }
    if (D.batch) {   /* one caret of many: the edit goes into the open step, the other carets move with it */
        yc_history_replace(D.hist, D.text, at, del, s, n);
        for (int k = 0; k < D.nbatch; k++) {
            if (k == D.batch_self) continue;
            D.batch[k].anchor = shifted(D.batch[k].anchor, at, del, n);
            D.batch[k].caret = shifted(D.batch[k].caret, at, del, n);
        }
        D.caret = D.anchor = at + n;
        yc_highlighter_invalidate_from(D.hl, yc_text_line_of(D.text, at));
        D.want_x = -1;
        return;
    }
    yc_history_begin(D.hist, D.anchor, D.caret);
    yc_history_replace(D.hist, D.text, at, del, s, n);
    D.caret = D.anchor = at + n;
    yc_history_commit(D.hist, D.anchor, D.caret, kind, 0, cui_time(D.ui));
    yc_highlighter_invalidate_from(D.hl, yc_text_line_of(D.text, at));
    D.want_x = -1;
    D.reveal = true;
    D.blink_t = cui_time(D.ui);
}

static void insert(const char *s, size_t n, int kind) { replace(sel_from(), sel_to() - sel_from(), s, n, kind); }

/* ---- the bracket next to the caret and its partner (Winc's matching_bracket, crates/winc-core/src/editing/movement.rs,
 * and matching_brace in view/editor/caret.rs, Apache-2.0): the one left of the caret first, then right; (), [] and {}
 * only, strings and comments not told apart; at most 20 000 bytes scanned, each line break counting one ---- */

#define BRACE_SCAN_LIMIT 20000

static long scan_bracket(size_t at, char open, char close, bool forward) {
    long depth = 0, budget = BRACE_SCAN_LIMIT;
    size_t len = yc_text_len(D.text);
    for (size_t i = at;; ) {
        if (--budget < 0) return -1;
        int c = yc_text_byte(D.text, i);
        depth += (c == open) - (c == close);
        if (depth == 0) return (long)i;
        if (forward) { if (++i >= len) return -1; }
        else { if (i == 0) return -1; i--; }
    }
}

/* the pair at the caret, smaller first; false none; cached until the caret or the text moves */
static bool matching_bracket(size_t *a, size_t *b) {
    static const yc_text *seen;
    static unsigned long version;
    static size_t at = (size_t)-1, ra, rb;
    static bool found;
    unsigned long v = yc_history_version(D.hist);
    if (seen == D.text && version == v && at == D.caret) { *a = ra; *b = rb; return found; }
    seen = D.text;
    version = v;
    at = D.caret;
    found = false;
    size_t line = yc_text_line_of(D.text, D.caret), ls = yc_text_line_start(D.text, line), le = yc_text_line_end(D.text, line);
    size_t cand[2];
    int nc = 0;
    if (D.caret > ls) cand[nc++] = D.caret - 1;
    if (D.caret < le) cand[nc++] = D.caret;
    for (int k = 0; k < nc && !found; k++) {
        int c = yc_text_byte(D.text, cand[k]);
        char open, close;
        bool forward;
        switch (c) {
        case '(': open = '('; close = ')'; forward = true; break;
        case '[': open = '['; close = ']'; forward = true; break;
        case '{': open = '{'; close = '}'; forward = true; break;
        case ')': open = '('; close = ')'; forward = false; break;
        case ']': open = '['; close = ']'; forward = false; break;
        case '}': open = '{'; close = '}'; forward = false; break;
        default: continue;
        }
        long other = forward ? scan_bracket(cand[k], open, close, true) : scan_bracket(cand[k], close, open, false);
        if (other >= 0) {
            ra = cand[k] < (size_t)other ? cand[k] : (size_t)other;
            rb = cand[k] < (size_t)other ? (size_t)other : cand[k];
            found = true;
        }
    }
    *a = ra;
    *b = rb;
    return found;
}

/* ---- toggling comments (Winc's toggle_comment and toggle_block_comment, crates/winc-core/src/editing/edit.rs,
 * and Language::comment_prefix, Apache-2.0) ---- */

static const char *comment_prefix(const yc_language *l) {
    const char *c = l && l->line_comments ? l->line_comments[0] : NULL;
    if (!c) return NULL;
    static const char *const spaced[][2] = { { "#", "# " }, { "//", "// " }, { "--", "-- " }, { ";", "; " }, { "%", "% " }, { "::", ":: " } };
    for (size_t i = 0; i < sizeof spaced / sizeof spaced[0]; i++) if (!strcmp(c, spaced[i][0])) return spaced[i][1];
    return c;
}

static size_t leading_blank(size_t ls, size_t le) {
    size_t i = ls;
    while (i < le) { int c = yc_text_byte(D.text, i); if (c != ' ' && c != '\t') break; i++; }
    return i - ls;
}

static bool text_at(size_t at, size_t end, const char *s) {
    size_t n = strlen(s);
    if (at + n > end) return false;
    for (size_t i = 0; i < n; i++) if (yc_text_byte(D.text, at + i) != (unsigned char)s[i]) return false;
    return true;
}

/* positions after an edit at `at` that took del bytes and put in ins */
static size_t shifted(size_t pos, size_t at, size_t del, size_t ins) {
    if (pos <= at) return pos;
    if (pos >= at + del) return pos - del + ins;
    return at + ins;
}

static void edit_keep(size_t at, size_t del, const char *s, size_t n) {
    yc_history_replace(D.hist, D.text, at, del, s, n);
    D.caret = shifted(D.caret, at, del, n);
    D.anchor = shifted(D.anchor, at, del, n);
}

/* the lines the selection covers; one that it reaches only at its start is left out */
static void selected_lines(size_t *first, size_t *last) {
    *first = yc_text_line_of(D.text, sel_from());
    *last = yc_text_line_of(D.text, sel_to());
    if (*last > *first && sel_to() == yc_text_line_start(D.text, *last)) (*last)--;
}

static void toggle_comment(void) {
    if (D.read_only || D.locked) return;
    const yc_language *l = D.path ? yc_syn_detect(D.path) : NULL;
    const char *prefix = comment_prefix(l);
    size_t first, last;
    selected_lines(&first, &last);
    yc_history_begin(D.hist, D.anchor, D.caret);
    bool changed = false;
    if (prefix) {
        char trimmed[16];
        snprintf(trimmed, sizeof trimmed, "%s", prefix);
        for (size_t k = strlen(trimmed); k && trimmed[k - 1] == ' ';) trimmed[--k] = 0;
        bool all = true, any = false;
        size_t column = (size_t)-1;
        for (size_t ln = first; ln <= last; ln++) {
            size_t ls = yc_text_line_start(D.text, ln), le = yc_text_line_end(D.text, ln), ind = leading_blank(ls, le);
            if (ls + ind >= le) continue;   /* blank */
            any = true;
            if (!text_at(ls + ind, le, trimmed)) all = false;
            if (ind < column) column = ind;
        }
        if (!any) { yc_history_commit(D.hist, D.anchor, D.caret, YC_EDIT_OTHER, 0, cui_time(D.ui)); return; }
        for (size_t ln = last + 1; ln-- > first;) {   /* the last line first: the earlier offsets stay */
            size_t ls = yc_text_line_start(D.text, ln), le = yc_text_line_end(D.text, ln), ind = leading_blank(ls, le);
            if (ls + ind >= le) continue;
            if (all) {
                const char *rm = text_at(ls + ind, le, prefix) ? prefix : trimmed;
                edit_keep(ls + ind, strlen(rm), "", 0);
            } else edit_keep(ls + column, 0, prefix, strlen(prefix));
            changed = true;
        }
    } else if (l && l->block_comments && l->block_comments[0].open) {   /* CSS, HTML: the lines wrapped whole */
        const char *open = l->block_comments[0].open, *close = l->block_comments[0].close;
        long top = -1, bottom = -1;
        for (size_t ln = first; ln <= last; ln++) {
            size_t ls = yc_text_line_start(D.text, ln), le = yc_text_line_end(D.text, ln);
            if (ls + leading_blank(ls, le) < le) { if (top < 0) top = (long)ln; bottom = (long)ln; }
        }
        if (top >= 0) {
            size_t ts = yc_text_line_start(D.text, (size_t)top), start = ts + leading_blank(ts, yc_text_line_end(D.text, (size_t)top));
            size_t end = yc_text_line_end(D.text, (size_t)bottom);
            while (end > start) { int c = yc_text_byte(D.text, end - 1); if (c != ' ' && c != '\t' && c != '\r') break; end--; }
            size_t on = strlen(open), cn = strlen(close);
            if (end - start >= on + cn && text_at(start, end, open) && text_at(end - cn, end, close)) {
                bool spaced = end - start >= on + cn + 2 && yc_text_byte(D.text, start + on) == ' ' && yc_text_byte(D.text, end - cn - 1) == ' ';
                size_t hn = on + spaced, fn = cn + spaced;
                edit_keep(end - fn, fn, "", 0);
                edit_keep(start, hn, "", 0);
            } else {
                char head[16], foot[16];
                snprintf(head, sizeof head, "%s ", open);
                snprintf(foot, sizeof foot, " %s", close);
                edit_keep(end, 0, foot, strlen(foot));
                edit_keep(start, 0, head, strlen(head));
            }
            changed = true;
        }
    }
    yc_history_commit(D.hist, D.anchor, D.caret, YC_EDIT_OTHER, 0, cui_time(D.ui));
    if (changed) yc_highlighter_invalidate_from(D.hl, first);
    D.reveal = true;
}

/* a line break that keeps the line's indent */
static void newline(void) {
    size_t line = yc_text_line_of(D.text, sel_from()), s = yc_text_line_start(D.text, line);
    char buf[256] = "\n";
    size_t n = 1;
    for (size_t i = s; i < sel_from() && n < sizeof buf - 1; i++) {
        int b = yc_text_byte(D.text, i);
        if (b != ' ' && b != '\t') break;
        buf[n++] = (char)b;
    }
    insert(buf, n, YC_EDIT_OTHER);
}

static void delete_back(bool word) {
    if (has_selection()) { insert("", 0, YC_EDIT_DELETING); return; }
    size_t to = D.caret, from = word ? word_left(to) : prev_cp(to);
    if (from < to) { D.anchor = from; insert("", 0, YC_EDIT_DELETING); }
}

static void delete_forward(bool word) {
    if (has_selection()) { insert("", 0, YC_EDIT_DELETING); return; }
    size_t from = D.caret, to = word ? word_right(from) : next_cp(from);
    if (to > from) { D.anchor = to; insert("", 0, YC_EDIT_DELETING); }
}

/* what a key or typed text does at one caret: key 0 with text inserts it */
typedef struct { int key; bool shift, alt, cmd; const char *text; size_t n; } ed_action;
static void apply_all(cui_ctx *ui, const ed_action *a, int kind);

static void copy_selection(bool cut) {
    if (D.nex) {   /* several: each selection on its own line, in the file's order */
        struct ed_cursor all[MAX_CURSORS + 1];
        int n = 0;
        all[n++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
        for (int i = 0; i < D.nex; i++) all[n++] = D.ex[i];
        yc_buf b = { 0 };
        /* in the file's order */
        for (int i = 1; i < n; i++) {
            struct ed_cursor v = all[i];
            int j = i;
            size_t pv = v.caret < v.anchor ? v.caret : v.anchor;
            while (j > 0 && (all[j - 1].caret < all[j - 1].anchor ? all[j - 1].caret : all[j - 1].anchor) > pv) { all[j] = all[j - 1]; j--; }
            all[j] = v;
        }
        bool any = false;
        for (int i = 0; i < n; i++) {
            size_t lo = all[i].caret < all[i].anchor ? all[i].caret : all[i].anchor, hi = all[i].caret < all[i].anchor ? all[i].anchor : all[i].caret;
            if (hi == lo) continue;
            char *s = yc_text_dup(D.text, lo, hi - lo);
            if (any) yc_buf_append(&b, "\n", 1);
            yc_buf_append(&b, s, hi - lo);
            free(s);
            any = true;
        }
        if (any) { char *s = yc_buf_take(&b); cui_set_clipboard_text(D.ui, s); free(s); }
        yc_buf_free(&b);
        if (cut && any) { ed_action del = { 0, false, false, false, "", 0 }; apply_all(D.ui, &del, YC_EDIT_OTHER); }
        return;
    }
    if (!has_selection()) {   /* nothing selected: the caret's whole line, its break included */
        size_t ln = yc_text_line_of(D.text, D.caret), a = yc_text_line_start(D.text, ln), b = yc_text_line_start(D.text, ln + 1);
        if (b <= a) return;
        char *s = yc_text_dup(D.text, a, b - a);
        cui_set_clipboard_text(D.ui, s);
        free(s);
        if (cut && !D.read_only) { size_t c = D.caret; D.anchor = a; D.caret = b; insert("", 0, YC_EDIT_OTHER); D.anchor = D.caret = a < c ? a : c; }
        return;
    }
    char *s = yc_text_dup(D.text, sel_from(), sel_to() - sel_from());
    cui_set_clipboard_text(D.ui, s);
    free(s);
    if (cut) insert("", 0, YC_EDIT_OTHER);
}

static void save(void) {
    if (!D.text || D.read_only || !dirty() || D.saving) return;
    size_t n = yc_text_len(D.text);
    char *s = yc_text_dup(D.text, 0, n);
    D.saving = yc_history_version(D.hist);
    ui_cmd(CMD_SAVE_FILE, 0, D.root, D.path, s, (int)n, 0);
    free(D.saving_text);
    D.saving_text = s;
}

void ui_editor_saved(int64_t root, const char *path, bool ok) {
    if (!D.text || D.root != root || !D.path || strcmp(D.path, path)) return;
    if (ok && D.saving) {
        D.saved = D.saving;
        free(D.base);
        D.base = D.saving_text;   /* what is on disk now */
        D.saving_text = NULL;
    }
    free(D.saving_text);
    D.saving_text = NULL;
    D.saving = 0;
}



bool ui_editor_dirty(int64_t root, const char *path) {   /* in any pane */
    ed_doc *was = ed;
    bool any = false;
    for (int i = 0; i < YC_EDITORS + nparked && !any; i++) {   /* the panes', then the parked ones */
        ed = i < YC_EDITORS ? &eds[i] : &parked[i - YC_EDITORS];
        any = D.text && D.root == root && D.path && path && !strcmp(D.path, path) && dirty();
    }
    ed = was;
    return any;
}

void ui_editor_use(int slot) { if (slot >= 0 && slot < YC_EDITORS) ed = &eds[slot]; }

/* on quit: every backup as the documents are now (edits undone back to the disk's leave none) */
void ui_editor_flush_backups(void) { backup_tick(-1); }

/* each frame, before anything is drawn: an editor has the keyboard only if it is drawn again (a
 * pane showing a thread keeps its editor's document, and that editor must not take the keys) */
void ui_editor_frame_begin(void) {
    for (int i = 0; i < YC_EDITORS; i++) { eds[i].was_focused = eds[i].focused; eds[i].focused = false; }
}

void ui_editor_move(int from, int to, int64_t root, const char *path) {
    if (from < 0 || from >= YC_EDITORS || to < 0 || to >= YC_EDITORS || from == to) return;
    ed_doc *f = &eds[from];
    if (!f->text || f->root != root || !f->path || !path || strcmp(f->path, path)) return;
    ed_doc tmp = eds[to];   /* the documents trade places; no pointer leads into an ed_doc */
    eds[to] = *f;
    *f = tmp;
}
int ui_editor_slot(void) { return (int)(ed - eds); }
void ui_editor_release(int slot) {   /* a pane closed: its editor gives the document back */
    if (slot < 0 || slot >= YC_EDITORS) return;
    ed_doc *was = ed;
    ed = &eds[slot];
    put_away();
    ed = was;
}

static void undo(bool redo) {
    size_t a, c;
    long long origin;
    bool ok = redo ? yc_history_redo(D.hist, D.text, &a, &c, &origin) : yc_history_undo(D.hist, D.text, &a, &c, &origin);
    if (!ok) return;
    D.anchor = a;
    D.caret = c;
    /* a step's edits are around its selection, but one can reach further (an agent's): in files
     * of ordinary size the states are worked out again from the top */
    size_t line = yc_text_line_of(D.text, a < c ? a : c);
    yc_highlighter_invalidate_from(D.hl, yc_text_lines(D.text) < 200000 ? 0 : line);
    D.reveal = true;
}

/* ---- keys and text (from term.c's input hook, which sees them first) ---- */

static void vertical(cui_ctx *ui, int lines, bool extend) {
    size_t line = yc_text_line_of(D.text, D.caret), total = yc_text_lines(D.text);
    if (D.want_x < 0) D.want_x = x_in_line(ui, line, D.caret);
    long target = row_of(line) + lines;   /* rows: a folded block is stepped over */
    if (target < 0) { move_to(0, extend); return; }
    if ((size_t)target >= rows_total()) { move_to(yc_text_len(D.text), extend); return; }
    (void)total;
    float keep = D.want_x;
    move_to(at_x(ui, line_of_row(target), keep), extend);
    D.want_x = keep;
}

/* ---- many carets ---- */


/* the action at the primary caret (D.caret, D.anchor, D.want_x) */
static void apply_one(cui_ctx *ui, const ed_action *a) {
    size_t line = yc_text_line_of(D.text, D.caret);
    float page = D.area.h > 0 ? D.area.h : 600;
    int page_lines = (int)(page / UI_CODE_LINE) - 1;
    bool shift = a->shift, alt = a->alt, cmd = a->cmd;
    if (!a->key) { insert(a->text, a->n, YC_EDIT_TYPING); return; }
    switch (a->key) {
    case CUI_KEY_LEFT:
        if (has_selection() && !shift && !cmd && !alt) { move_to(sel_from(), false); break; }
        move_to(cmd ? yc_text_line_start(D.text, line) : alt ? word_left(D.caret) : prev_cp(D.caret), shift);
        { int f = hiding(yc_text_line_of(D.text, D.caret)); if (f >= 0) move_to(line_end_at((size_t)D.fold[f].start), shift); }   /* over the fold */
        D.want_x = -1;
        break;
    case CUI_KEY_RIGHT:
        if (has_selection() && !shift && !cmd && !alt) { move_to(sel_to(), false); break; }
        move_to(cmd ? line_end_at(line) : alt ? word_right(D.caret) : next_cp(D.caret), shift);
        {
            int f = hiding(yc_text_line_of(D.text, D.caret));
            if (f >= 0) {
                size_t after = (size_t)D.fold[f].end + 1;
                move_to(after < yc_text_lines(D.text) ? yc_text_line_start(D.text, after) : yc_text_len(D.text), shift);
            }
        }
        D.want_x = -1;
        break;
    case CUI_KEY_UP: if (cmd) move_to(0, shift); else vertical(ui, -1, shift); break;
    case CUI_KEY_DOWN: if (cmd) move_to(yc_text_len(D.text), shift); else vertical(ui, 1, shift); break;
    case CUI_KEY_HOME: move_to(cmd ? 0 : yc_text_line_start(D.text, line), shift); D.want_x = -1; break;
    case CUI_KEY_END: move_to(cmd ? yc_text_len(D.text) : line_end_at(line), shift); D.want_x = -1; break;
    case CUI_KEY_PAGE_UP: vertical(ui, -page_lines, shift); break;
    case CUI_KEY_PAGE_DOWN: vertical(ui, page_lines, shift); break;
    case CUI_KEY_BACKSPACE: delete_back(alt); break;
    case CUI_KEY_DELETE: delete_forward(alt); break;
    case CUI_KEY_ENTER: newline(); break;
    default: break;
    }
}

static int cmp_cursor_desc(const void *x, const void *y) {
    const struct ed_cursor *a = x, *b = y;
    size_t pa = a->caret > a->anchor ? a->caret : a->anchor, pb = b->caret > b->anchor ? b->caret : b->anchor;
    return pa < pb ? 1 : pa > pb ? -1 : 0;
}

/* carets on the same place, or selections that overlap, become one */
static void merge_cursors(void) {
    if (!D.nex) return;
    struct ed_cursor all[MAX_CURSORS + 1];
    int n = 0;
    all[n++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
    for (int i = 0; i < D.nex; i++) all[n++] = D.ex[i];
    qsort(all, (size_t)n, sizeof *all, cmp_cursor_desc);
    int w = 0;
    for (int i = 0; i < n; i++) {
        size_t lo = all[i].caret < all[i].anchor ? all[i].caret : all[i].anchor, hi = all[i].caret < all[i].anchor ? all[i].anchor : all[i].caret;
        if (w) {
            struct ed_cursor *p = &all[w - 1];
            size_t plo = p->caret < p->anchor ? p->caret : p->anchor;
            if (hi > plo || (hi == plo && lo == hi)) {   /* overlaps the one after it (they run down the file backwards) */
                size_t phi = p->caret < p->anchor ? p->anchor : p->caret;
                bool fwd = p->caret >= p->anchor;
                size_t nlo = lo < plo ? lo : plo;
                p->anchor = fwd ? nlo : phi;
                p->caret = fwd ? phi : nlo;
                continue;
            }
        }
        all[w++] = all[i];
    }
    /* the primary: the last one in the file (the one added last stays visible) */
    D.anchor = all[0].anchor;
    D.caret = all[0].caret;
    D.want_x = all[0].want_x;
    D.nex = w - 1;
    for (int i = 1; i < w; i++) D.ex[i - 1] = all[i];
}

/* the action at every caret, the furthest first so earlier offsets stay right; edits as one undo step
 * (kind; -1: no edit, a movement) */
static void apply_all(cui_ctx *ui, const ed_action *a, int kind) {
    if (!D.nex) {
        if (kind >= 0 && !a->key) { insert(a->text, a->n, kind); return; }
        apply_one(ui, a);
        return;
    }
    struct ed_cursor all[MAX_CURSORS + 1];
    int n = 0;
    all[n++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
    for (int i = 0; i < D.nex; i++) all[n++] = D.ex[i];
    qsort(all, (size_t)n, sizeof *all, cmp_cursor_desc);
    bool edits = kind >= 0 && !D.read_only && !D.locked;
    if (edits) yc_history_begin(D.hist, D.anchor, D.caret);
    D.batch = all;
    D.nbatch = n;
    for (int i = 0; i < n; i++) {
        D.batch_self = i;
        D.anchor = all[i].anchor;
        D.caret = all[i].caret;
        D.want_x = all[i].want_x;
        apply_one(ui, a);
        all[i] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
    }
    D.batch = NULL;
    D.anchor = all[0].anchor;
    D.caret = all[0].caret;
    D.want_x = all[0].want_x;
    D.nex = n - 1;
    for (int i = 1; i < n; i++) D.ex[i - 1] = all[i];
    if (edits) yc_history_commit(D.hist, D.anchor, D.caret, kind == YC_EDIT_TYPING && D.nex ? YC_EDIT_OTHER : kind, 0, cui_time(ui));
    merge_cursors();
    D.reveal = true;
    D.blink_t = cui_time(ui);
}

/* a caret on the line above or below the topmost or bottommost one, at the same x */
static void add_cursor_vertical(cui_ctx *ui, int dir) {
    if (D.nex >= MAX_CURSORS) return;
    size_t edge = D.caret;
    for (int i = 0; i < D.nex; i++) edge = dir < 0 ? (D.ex[i].caret < edge ? D.ex[i].caret : edge) : (D.ex[i].caret > edge ? D.ex[i].caret : edge);
    size_t line = yc_text_line_of(D.text, edge);
    if ((dir < 0 && line == 0) || (dir > 0 && line + 1 >= yc_text_lines(D.text))) return;
    float x = x_in_line(ui, line, edge);
    size_t at = at_x(ui, dir < 0 ? line - 1 : line + 1, x);
    D.ex[D.nex++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };   /* the old primary becomes an extra; the new one leads */
    D.anchor = D.caret = at;
    D.want_x = x;
    merge_cursors();
    D.reveal = true;
}

/* ⌘D: the word at the caret selected; again, the next place with the same text gets a selection too */
static void add_next_occurrence(void) {
    if (!has_selection()) {
        size_t a = word_left(next_cp(D.caret)), b = word_right(a);
        if (b <= a) return;
        D.anchor = a;
        D.caret = b;
        return;
    }
    if (D.nex >= MAX_CURSORS) return;
    size_t lo = sel_from(), hi = sel_to(), len = hi - lo, total = yc_text_len(D.text);
    char *want = yc_text_dup(D.text, lo, len);
    size_t furthest = hi;   /* after the furthest selection, wrapping round */
    for (int i = 0; i < D.nex; i++) { size_t e = D.ex[i].caret > D.ex[i].anchor ? D.ex[i].caret : D.ex[i].anchor; if (e > furthest) furthest = e; }
    for (size_t step = 0; step < total; step++) {
        size_t at = (furthest + step) % total;
        if (at + len > total) continue;
        bool same = true;
        for (size_t k = 0; k < len && same; k++) same = yc_text_byte(D.text, at + k) == (unsigned char)want[k];
        if (!same) continue;
        bool taken = at == lo;
        for (int i = 0; i < D.nex && !taken; i++) taken = (D.ex[i].caret < D.ex[i].anchor ? D.ex[i].caret : D.ex[i].anchor) == at;
        if (taken) continue;
        D.ex[D.nex++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
        D.anchor = at;
        D.caret = at + len;
        D.reveal = true;
        break;
    }
    free(want);
}

static bool editor_input(cui_ctx *ui, const cui_input_event *e);
static unsigned long long menu_frame;   /* the frame the context menu was last built in */
static void paste(cui_ctx *ui);
static void copy_reference(void);
static void toggle_bookmark(void);
static void format_doc(void);

bool ui_editor_input(cui_ctx *ui, const cui_input_event *e) {   /* to the editor that has the keyboard */
    ed_doc *was = ed;
    for (int i = 0; i < YC_EDITORS; i++)
        if (eds[i].focused && eds[i].text) {
            ed = &eds[i];
            bool used = editor_input(ui, e);
            ed = was;
            return used;
        }
    return false;
}

static bool editor_input(cui_ctx *ui, const cui_input_event *e) {
    if (!D.focused || !D.text) return false;
    if (ui_nav_shown() && e->kind == CUI_INPUT_KEY &&
        (e->key == CUI_KEY_ENTER || e->key == CUI_KEY_ESCAPE || e->key == CUI_KEY_UP || e->key == CUI_KEY_DOWN))
        return false;   /* the results card's, while it shows */
    if (e->kind == CUI_INPUT_TEXT && e->text) {
        if (D.read_only) return true;
        const char *s = e->text;
        if ((unsigned char)s[0] < 0x20 || s[0] == 0x7F) return true;   /* controls come as keys */
        ed_action act = { 0, false, false, false, s, strlen(s) };
        apply_all(ui, &act, YC_EDIT_TYPING);
        return true;
    }
    if (e->kind != CUI_INPUT_KEY || !e->down) return false;
    bool cmd = e->mods & (CUI_MOD_SUPER | CUI_MOD_CTRL), shift = e->mods & CUI_MOD_SHIFT, alt = e->mods & CUI_MOD_ALT;
    ed_action act = { e->key, shift, alt, cmd, NULL, 0 };
    switch (e->key) {
    case CUI_KEY_UP: case CUI_KEY_DOWN:
        if (cmd && alt) { add_cursor_vertical(ui, e->key == CUI_KEY_UP ? -1 : 1); break; }   /* a caret above or below */
        /* fall through */
    case CUI_KEY_LEFT: case CUI_KEY_RIGHT: case CUI_KEY_HOME: case CUI_KEY_END:
        apply_all(ui, &act, -1);
        break;
    case CUI_KEY_PAGE_UP: case CUI_KEY_PAGE_DOWN: {
        float page = D.area.h > 0 ? D.area.h : 600;
        int page_lines = (int)(page / UI_CODE_LINE) - 1;
        apply_all(ui, &act, -1);
        D.sy += (e->key == CUI_KEY_PAGE_UP ? -1 : 1) * page_lines * UI_CODE_LINE;
        break;
    }
    case CUI_KEY_BACKSPACE: case CUI_KEY_DELETE: apply_all(ui, &act, YC_EDIT_DELETING); break;
    case CUI_KEY_ENTER: if (cmd) return false; apply_all(ui, &act, YC_EDIT_OTHER); break;
    case CUI_KEY_TAB: if (cmd) return false; act.text = "    "; act.n = 4; act.key = 0; apply_all(ui, &act, YC_EDIT_TYPING); break;
    case CUI_KEY_ESCAPE:
        if (D.nex) { D.nex = 0; break; }   /* one caret again */
        if (has_selection()) move_to(D.caret, false); else return false;
        break;
    case CUI_KEY_D: if (!cmd) return false; add_next_occurrence(); break;
    case CUI_KEY_LEFT_BRACKET: case CUI_KEY_RIGHT_BRACKET:
        if (!(cmd && alt)) return false;
        fold_caret(e->key == CUI_KEY_LEFT_BRACKET);
        break;
    case CUI_KEY_A: if (!cmd) return false; D.anchor = 0; D.caret = yc_text_len(D.text); break;
    case CUI_KEY_C: if (!cmd) return false; if (shift && alt) copy_reference(); else copy_selection(false); break;
    case CUI_KEY_X: if (!cmd) return false; if (!D.read_only) copy_selection(true); break;
    case CUI_KEY_V: if (!cmd) return false; paste(ui); break;
    case CUI_KEY_F3: if (cmd) ui_picker_open_query(ui, "*"); else toggle_bookmark(); break;   /* bookmarks: toggle; ⌘: the list */
    case CUI_KEY_Z: if (!cmd) return false; undo(shift); break;
    case CUI_KEY_Y: if (!cmd) return false; undo(true); break;
    case CUI_KEY_S: if (!cmd) return false; save(); break;
    case CUI_KEY_F:
        if (shift && alt && !cmd) { format_doc(); break; }   /* ⇧⌥F: format the document */
        if (!cmd || shift) return false;
        find_open(alt);
        break;   /* ⇧⌘F: the search view */
    case CUI_KEY_F12: ui_nav_find(D.ui, shift); break;   /* go to definition; shift: usages */
    case CUI_KEY_SLASH: if (!cmd) return false; toggle_comment(); break;
    case CUI_KEY_G: if (!cmd) return false; find_step(shift ? -1 : 1); break;
    default: return cmd ? false : (e->key != CUI_KEY_NONE);
    }
    return true;
}

/* ---- one frame's lines, built before painting ---- */

typedef struct { int start, len; cui_color color; } run;

typedef struct {
    char text[MAX_DRAWN + 1];
    int len;
    run runs[MAX_RUNS];
    int nruns;
    int mark;                      /* git mark: 1 modified, 2 added, 0 none */
    float sel_x0, sel_x1;          /* the selection on this line, text x; sel_x1 < 0 none */
    int line;                      /* its line in the file (rows skip folded blocks) */
    bool bookmark;                 /* bookmarked: a mark in the gutter */
    bool foldable, folded;         /* it starts a block; the block is folded */
    float xs0[8], xs1[8];          /* the extra carets' selections on this line, text x */
    int nxs;
    float xc[8];                   /* the extra carets on this line, text x */
    int nxc;
    float bx[2], bw[2];            /* the matching brackets on this line, text x and width; nb of them */
    int nb;
    float mx0[16], mx1[16];        /* find matches on this line, text x */
    bool mcur[16];
    int nm;
} drawn_line;

typedef struct {
    drawn_line *lines;
    int first, count, total;
    float lh, cw, gutter, size;
    double sy;
    float sx, text_w, max_sx;      /* sideways: the scroll, the text's width in view, how far it goes */
    bool scroll_hover, hscroll_hover, focused, show_caret, has_selection;
    float bar_opacity;
    int pulse_first, pulse_last;   /* lines tinted, -1 none */
    int fm_line;                   /* a fold moving: rows of lines after this one shift by fm_dy, under fm_clip_y; -1 none */
    float fm_dy, fm_clip_y;
    float pulse;                   /* their tint, 1 to 0 */
    int caret_line;
    float caret_x;
    float caret_px, caret_py;      /* where the primary caret is drawn, from the canvas's corner (it may be sliding) */
    char preedit[256];
    bool gutter_hover;             /* the pointer over the gutter: the fold arrows show */
    drawn_line *sticky;            /* the blocks' first lines pinned at the top (Winc's sticky scroll), outermost first */
    int sticky_line[5];
    float sticky_y[5];
    int nsticky;
} editor_paint;

static cui_color token_color(const yc_palette *p, int kind) {
    switch (kind) {
    case YC_TOK_KEYWORD: case YC_TOK_TAG: case YC_TOK_STRONG: return ui_c(p->syntax[YC_SC_KEYWORD]);
    case YC_TOK_BUILTIN: case YC_TOK_TYPE: case YC_TOK_EMPHASIS: return ui_c(p->syntax[YC_SC_BUILTIN]);
    case YC_TOK_STRING: case YC_TOK_INSERTED: return ui_c(p->syntax[YC_SC_STRING]);
    case YC_TOK_NUMBER: case YC_TOK_ESCAPE: return ui_c(p->syntax[YC_SC_NUMBER]);
    case YC_TOK_COMMENT: return ui_c(p->syntax[YC_SC_COMMENT]);
    case YC_TOK_FUNCTION: case YC_TOK_LINK: return ui_c(p->syntax[YC_SC_FUNCTION]);
    case YC_TOK_DECORATOR: case YC_TOK_HEADING: return ui_c(p->syntax[YC_SC_DECORATOR]);
    case YC_TOK_PROPERTY: case YC_TOK_VARIABLE: case YC_TOK_ATTRIBUTE: return ui_c(p->syntax[YC_SC_PROPERTY]);
    case YC_TOK_DELETED: return ui_c(p->error);
    case YC_TOK_WARNING: return ui_c(p->warning);
    default: return ui_c(p->syntax[YC_SC_TEXT]);
    }
}

/* expands tabs to the next stop of 4 columns and keeps the color runs over the expanded text */
static void build_line(drawn_line *dl, const char *bytes, size_t n, const yc_token *toks, size_t ntok, const uint32_t *offsets,
                       const yc_palette *p) {
    int map[MAX_DRAWN + 1];
    int out = 0, col = 0;
    size_t lim = n < MAX_DRAWN ? n : MAX_DRAWN;
    for (size_t i = 0; i < lim && out < MAX_DRAWN; i++) {
        map[i] = out;
        if (bytes[i] == '\t') {
            int to = (col / TAB_COLS + 1) * TAB_COLS;
            while (col < to && out < MAX_DRAWN) { dl->text[out++] = ' '; col++; }
        } else {
            dl->text[out++] = bytes[i];
            if (((unsigned char)bytes[i] & 0xC0) != 0x80) col++;
        }
    }
    for (size_t i = 0; i <= lim; i++) if (i == lim || i >= MAX_DRAWN) { map[i] = out; break; }
    dl->text[out] = 0;
    dl->len = out;
    dl->nruns = 0;
    int at = 0;
    cui_color plain = token_color(p, YC_TOK_TEXT);
    for (size_t k = 0; k < ntok && dl->nruns < MAX_RUNS - 2; k++) {
        size_t sb = offsets[toks[k].start], eb = offsets[toks[k].end];
        if (sb >= lim) break;
        if (eb > lim) eb = lim;
        int s = map[sb], e = map[eb];
        if (s < at) s = at;
        if (e <= s) continue;
        if (s > at) dl->runs[dl->nruns++] = (run){ at, s - at, plain };
        dl->runs[dl->nruns++] = (run){ s, e - s, token_color(p, toks[k].kind) };
        at = e;
    }
    if (at < out) dl->runs[dl->nruns++] = (run){ at, out - at, plain };
}

/* sideways: the text's width in view (right of the gutter, short of the vertical scrollbar), and the
 * horizontal scrollbar along the bottom (the same overlay bar on its side; its track stops short of
 * the vertical one's column) */
#define RIGHT_ROOM (UI_SCROLLBAR_INSET + UI_SCROLLBAR_THUMB + UI_TEXT_PAD)
static float text_view_w(cui_rect area, float gutter) {
    float w = area.w - gutter - UI_TEXT_PAD - RIGHT_ROOM;
    return w > 1 ? w : 1;
}
static void hbar_geom(cui_rect area, float gutter, float text_w, float max_sx, double sx, float *track, float *th, float *thx) {
    float x0 = area.x + gutter;
    *track = fmaxf(1, area.w - gutter - 2 * UI_SCROLLBAR_INSET - UI_SCROLLBAR_THUMB);
    *th = fmaxf(24, *track * text_w / (text_w + max_sx));
    if (*th > *track) *th = *track;
    *thx = x0 + (*track - *th) * (float)(max_sx > 0 ? sx / max_sx : 0);
}

static void paint_editor(cui_ctx *ui, cui_rect r, void *user) {
    const editor_paint *e = user;
    const yc_palette *p = ui_pal();
    cui_text_metrics m = cui_measure_text(ui, CUI_FONT_MONO, e->size, "M", 1);
    (void)m;
    float tx = r.x + e->gutter + UI_TEXT_PAD - e->sx;
    cui_rect text_clip = { r.x + e->gutter, r.y, r.w - e->gutter, r.h };   /* text scrolled sideways goes under the gutter */
    cui_push_clip(ui, r);
    D.nchip_hit = 0;
    bool fm_clipped = false;
    for (int i = 0; i < e->count; i++) {
        const drawn_line *dl = &e->lines[i];
        int line = dl->line;
        float y = r.y + (float)((double)(e->first + i) * e->lh - e->sy);
        if (e->fm_line >= 0 && line > e->fm_line) {   /* under a fold that moves: shifted, and only below its first line */
            y += e->fm_dy;
            if (!fm_clipped) {
                float top = r.y + e->fm_clip_y;
                if (top < r.y) top = r.y;
                cui_push_clip(ui, (cui_rect){ r.x, top, r.w, r.y + r.h - top });
                fm_clipped = true;
            }
            if (y + e->lh < r.y + e->fm_clip_y) continue;   /* behind the fold line */
        }
        bool caret_line = line == e->caret_line;
        /* Winc's current line: inset 6 at both ends, the row's radius; not under a selection */
        if (caret_line && !e->has_selection) cui_draw_rect(ui, (cui_rect){ r.x + 6, y, r.w - 12, e->lh }, CUI_CORNERS(UI_RADIUS_ROW), ui_c(p->current_line));
        if (line >= e->pulse_first && line <= e->pulse_last && e->pulse > 0)
            cui_draw_rect(ui, (cui_rect){ r.x, y, r.w, e->lh }, CUI_CORNERS(0), ui_c(yc_alpha(p->diff_added.line, e->pulse)));
        cui_push_clip(ui, text_clip);
        for (int k = 0; k < dl->nb; k++)   /* Winc's match_brace, radius 3 */
            cui_draw_rect(ui, (cui_rect){ tx + dl->bx[k], y, dl->bw[k], e->lh }, CUI_CORNERS(3), ui_c(p->match_brace));
        for (int k = 0; k < dl->nm; k++)
            cui_draw_rect(ui, (cui_rect){ tx + dl->mx0[k], y, dl->mx1[k] - dl->mx0[k], e->lh }, CUI_CORNERS(UI_RADIUS_SELECTION),
                          ui_c(dl->mcur[k] ? p->search_current : p->search_match));
        for (int k = 0; k < dl->nxs; k++)
            cui_draw_rect(ui, (cui_rect){ tx + dl->xs0[k], y, fmaxf(dl->xs1[k] - dl->xs0[k], 4), e->lh }, CUI_CORNERS(UI_RADIUS_SELECTION),
                          ui_c(e->focused ? p->selection : p->selection_inactive));
        if (dl->sel_x1 >= 0) {   /* a block a line, joined to the next (Winc's draw_selection): only corners no neighbour covers are round */
            const drawn_line *up = i > 0 ? &e->lines[i - 1] : NULL, *down = i + 1 < e->count ? &e->lines[i + 1] : NULL;
            float x0 = dl->sel_x0, x1 = dl->sel_x1 - dl->sel_x0 < 4 ? dl->sel_x0 + 4 : dl->sel_x1, R = UI_RADIUS_SELECTION;
#define SEL_COVERS(l, x) ((l) && (l)->sel_x1 >= 0 && (l)->sel_x0 <= (x) + 0.5f && fmaxf((l)->sel_x1, (l)->sel_x0 + 4) >= (x) - 0.5f)
            cui_corners c = { SEL_COVERS(up, x0 + 1) ? 0 : R, SEL_COVERS(up, x1 - 1) ? 0 : R, SEL_COVERS(down, x1 - 1) ? 0 : R, SEL_COVERS(down, x0 + 1) ? 0 : R };
#undef SEL_COVERS
            cui_draw_rect(ui, (cui_rect){ tx + x0, y, x1 - x0, e->lh }, c, ui_c(e->focused ? p->selection : p->selection_inactive));
            /* the spaces inside it as dots, so what is selected shows even where there is no text */
            float cy = roundf(y + e->lh / 2) - 1;
            for (int k = 0; k < dl->len && ui_pref(PREF_SELECTION_SPACES); k++) {
                if (dl->text[k] != ' ') continue;
                float sx = cui_measure_text(ui, CUI_FONT_MONO, e->size, dl->text, k).width;
                if (sx + 0.5f < x0 || sx + e->cw / 2 > x1) continue;
                cui_draw_rect(ui, (cui_rect){ tx + roundf(sx + e->cw / 2) - 1, cy, 2, 2 }, CUI_CORNERS(1), ui_c(yc_alpha(p->text_dim, p->text_dim.a * 0.8f)));
            }
        }
        cui_pop_clip(ui);
        char num[16];
        snprintf(num, sizeof num, "%d", line + 1);
        float nw = cui_measure_text(ui, CUI_FONT_MONO, e->size, num, -1).width;
        cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ r.x + e->gutter - UI_GUTTER_PADDING - nw, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) },
                      ui_c(caret_line ? p->gutter_text_current : p->gutter_text), num, -1);
        if (dl->bookmark) {   /* a ribbon at the gutter's left */
            float bx = r.x + 6, by = y + 3, bh = e->lh - 6;
            cui_draw_rect(ui, (cui_rect){ bx, by, 7, bh }, CUI_CORNERS(1.5f), ui_c(p->accent));
        }
        if (dl->mark) {   /* by the numbers, left of the fold arrows' column (it touched the arrows when it was by the text) */
            const yc_diff_shade *s = dl->mark == 1 ? &p->diff_modified : &p->diff_added;
            cui_draw_rect(ui, (cui_rect){ r.x + e->gutter - UI_GUTTER_PADDING + 1, y, 3, e->lh }, CUI_CORNERS(1), ui_c(s->mark));
        }
        if (dl->folded || (dl->foldable && e->gutter_hover)) {   /* Winc's fold arrow: down open, right folded, in the gutter's padding by the text */
            float cx = r.x + e->gutter - UI_GUTTER_PADDING + UI_GUTTER_PADDING / 2 + 1;
            ui_icon_chevron(ui, cx, y + e->lh / 2, 6, dl->folded ? 0 : 1.5707963f, ui_c(p->text_dim));
        }
        cui_push_clip(ui, text_clip);
        float x = tx;
        for (int k = 0; k < dl->nruns; k++) {
            const run *u = &dl->runs[k];
            cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ x, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) }, u->color, dl->text + u->start, u->len);
            x += cui_measure_text(ui, CUI_FONT_MONO, e->size, dl->text + u->start, u->len).width;
        }
        if (dl->folded) {   /* a chip with three dots after the line: click to open */
            float cx = (float)round(x + D.cw);
            cui_rect chip = { cx, y + 3, 22, e->lh - 6 };
            cui_vec2 mp = cui_mouse_pos(ui);
            cui_draw_rect(ui, chip, CUI_CORNERS(4), ui_c(p->selected_inactive));
            if (mp.x >= chip.x && mp.x < chip.x + chip.w && mp.y >= chip.y && mp.y < chip.y + chip.h) cui_draw_rect(ui, chip, CUI_CORNERS(4), ui_c(p->hover));
            float dy = (float)round(chip.y + chip.h / 2 - 1);
            for (int k = 0; k < 3; k++) cui_draw_rect(ui, (cui_rect){ chip.x + 6 + (float)k * 4, dy, 2, 2 }, CUI_CORNERS(1), ui_c(p->text_muted));
            if (D.nchip_hit < 64) D.chip_hit[D.nchip_hit++] = (struct chip_hit){ chip, line };
        }
        if (e->focused && e->show_caret)
            for (int k = 0; k < dl->nxc; k++) cui_draw_rect(ui, (cui_rect){ tx + dl->xc[k], y + 1, 2, e->lh - 2 }, CUI_CORNERS(1), ui_c(p->caret));
        if (caret_line && e->focused) {
            float cx = tx + e->caret_x;
            if (e->preedit[0]) {   /* the input method's composition, underlined at the caret */
                float pw = cui_measure_text(ui, CUI_FONT_MONO, e->size, e->preedit, -1).width;
                cui_draw_rect(ui, (cui_rect){ cx, y, pw, e->lh }, CUI_CORNERS(0), ui_c(p->editor_bg));
                cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ cx, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) }, ui_c(p->text), e->preedit, -1);
                cui_draw_rect(ui, (cui_rect){ cx, y + e->lh - 2, pw, 1 }, CUI_CORNERS(0), ui_c(p->text_muted));
                cx += pw;
            }
            if (e->show_caret && e->preedit[0]) cui_draw_rect(ui, (cui_rect){ cx, y + 1, 2, e->lh - 2 }, CUI_CORNERS(0), ui_c(p->caret));
        }
        cui_pop_clip(ui);
    }
    if (fm_clipped) cui_pop_clip(ui);
    if (e->focused && e->show_caret && !e->preedit[0]) {   /* the primary caret, where its slide has got to */
        caret_paints++;
        float cdy = e->fm_line >= 0 && e->caret_line > e->fm_line ? e->fm_dy : 0;
        cui_push_clip(ui, text_clip);
        if (!(cdy != 0 && e->caret_py + cdy + e->lh < e->fm_clip_y))
            cui_draw_rect(ui, (cui_rect){ r.x + e->caret_px, r.y + e->caret_py + cdy + 1, 2, e->lh - 2 }, CUI_CORNERS(0), ui_c(p->caret));
        cui_pop_clip(ui);
    }
    if (e->nsticky) {   /* pinned rows: the inner ones first, so an outer one pushed up covers them; a shadow under them */
        float bottom = 0;
        for (int i = 0; i < e->nsticky; i++) if (e->sticky_y[i] + e->lh > bottom) bottom = e->sticky_y[i] + e->lh;
        for (int k = 0; k < 6; k++)
            cui_draw_rect(ui, (cui_rect){ r.x, r.y + bottom + (float)k, r.w, 1 }, CUI_CORNERS(0), ui_c(yc_alpha(p->shadow, p->shadow.a * (1 - (float)k / 6) * 0.5f)));
        for (int i = e->nsticky - 1; i >= 0; i--) {
            const drawn_line *dl = &e->sticky[i];
            float y = r.y + e->sticky_y[i];
            cui_draw_rect(ui, (cui_rect){ r.x, y, r.w, e->lh }, CUI_CORNERS(0), ui_c(p->editor_bg));
            char num[16];
            snprintf(num, sizeof num, "%d", e->sticky_line[i] + 1);
            float nw = cui_measure_text(ui, CUI_FONT_MONO, e->size, num, -1).width;
            cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ r.x + e->gutter - UI_GUTTER_PADDING - nw, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) },
                          ui_c(p->gutter_text), num, -1);
            float x = tx;
            cui_push_clip(ui, text_clip);
            for (int k = 0; k < dl->nruns; k++) {
                const run *u = &dl->runs[k];
                cui_draw_text(ui, CUI_FONT_MONO, e->size, (cui_vec2){ x, ui_line_top(ui, CUI_FONT_MONO, e->size, y, e->lh) }, u->color, dl->text + u->start, u->len);
                x += cui_measure_text(ui, CUI_FONT_MONO, e->size, dl->text + u->start, u->len).width;
            }
            cui_pop_clip(ui);
        }
    }
    double content = (double)e->total * e->lh;   /* the last line ends at the bottom: no scrolling past it */
    if (content > r.h && e->bar_opacity > 0) {
        float th = fmaxf(24, (float)(r.h * r.h / content));
        float ty = r.y + (float)((r.h - th) * (e->sy / (content - r.h)));
        cui_draw_rect(ui, (cui_rect){ r.x + r.w - UI_SCROLLBAR_INSET - UI_SCROLLBAR_THUMB, ty, UI_SCROLLBAR_THUMB, th }, CUI_CORNERS(3),
                      ui_c(yc_alpha(e->scroll_hover ? p->scrollbar_active : p->scrollbar,
                                    (e->scroll_hover ? p->scrollbar_active : p->scrollbar).a * e->bar_opacity)));
    }
    if (e->max_sx > 0 && e->bar_opacity > 0) {   /* sideways */
        float track, th, thx;
        hbar_geom(r, e->gutter, e->text_w, e->max_sx, e->sx, &track, &th, &thx);
        yc_color c = e->hscroll_hover ? p->scrollbar_active : p->scrollbar;
        cui_draw_rect(ui, (cui_rect){ thx, r.y + r.h - UI_SCROLLBAR_INSET - UI_SCROLLBAR_THUMB, th, UI_SCROLLBAR_THUMB }, CUI_CORNERS(3),
                      ui_c(yc_alpha(c, c.a * e->bar_opacity)));
    }
    cui_pop_clip(ui);
}

/* ---- the pointer ---- */

static size_t at_point(cui_ctx *ui, cui_vec2 m) {
    double y = m.y - D.area.y + D.sy;
    size_t total = yc_text_lines(D.text);
    long row = (long)floor(y / UI_CODE_LINE);
    if (row < 0) return 0;
    if ((size_t)row >= rows_total()) return yc_text_len(D.text);
    (void)total;
    return at_x(ui, line_of_row(row), (float)(m.x - (D.area.x + D.gutter + UI_TEXT_PAD) + D.sx));
}

/* the pointer over a part that is clicked, not typed in: the gutter (numbers, fold arrows) and a
 * folded block's chip take the arrow; the text takes the I-beam */
static bool over_control(cui_ctx *ui, cui_rect area) {
    cui_vec2 m = cui_mouse_pos(ui);
    if (m.x < area.x + D.gutter) return true;
    for (int i = 0; i < D.nchip_hit; i++) {
        cui_rect c = D.chip_hit[i].r;
        if (m.x >= c.x && m.x < c.x + c.w && m.y >= c.y && m.y < c.y + c.h) return true;
    }
    return false;
}

static void pointer(cui_ctx *ui, cui_canvas_result r, bool over_bar) {
    cui_vec2 m = cui_mouse_pos(ui);
    bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    /* r.pressed holds while the button is down: a click acts once, on the frame it starts
     * (a fold arrow toggled every frame it was held, so it flickered and landed either way) */
    bool press_start = r.pressed && !D.press_held;
    D.press_held = r.pressed;
    if (press_start && !D.selecting && !D.bar_drag && !over_bar) {
        double now = cui_time(ui);
        D.clicks = now - D.last_click < 0.35 ? D.clicks + 1 : 1;
        D.last_click = now;
        for (int i = 0; i < D.nchip_hit; i++) {   /* a folded chip: the block opens */
            cui_rect c = D.chip_hit[i].r;
            if (m.x >= c.x && m.x < c.x + c.w && m.y >= c.y && m.y < c.y + c.h) { toggle_fold(D.chip_hit[i].line); return; }
        }
        if (m.x >= D.area.x + D.gutter - UI_GUTTER_PADDING && m.x < D.area.x + D.gutter && m.y >= D.area.y) {   /* the fold arrows' column */
            bool pinned = false;
            for (int i = 0; i < D.nsticky_hit; i++) pinned |= m.y >= D.area.y + D.sticky_hit[i].y && m.y < D.area.y + D.sticky_hit[i].y + UI_CODE_LINE;
            long row = (long)floor((m.y - D.area.y + D.sy) / UI_CODE_LINE);
            if (!pinned && row >= 0 && (size_t)row < rows_total()) {
                int line = (int)line_of_row(row);
                if (fold_at(line) >= 0 || find_block(line) >= 0) { toggle_fold(line); return; }
            }
        }
        for (int i = 0; i < D.nsticky_hit; i++) {   /* a pinned row: to its line, with the rows above it still pinned (outer ones win) */
            float top = D.area.y + D.sticky_hit[i].y;
            if (m.y >= (top > D.area.y ? top : D.area.y) && m.y < top + UI_CODE_LINE) {
                size_t line = (size_t)D.sticky_hit[i].line;
                D.nex = 0;
                move_to(yc_text_line_start(D.text, line), false);
                D.sy = ((double)row_of(line) - i) * UI_CODE_LINE;
                if (D.sy < 0) D.sy = 0;
                D.want_x = -1;
                D.blink_t = now;
                return;
            }
        }
        size_t at = at_point(ui, m);
        bool extend = (cui_key_mods(ui) & CUI_MOD_SHIFT) != 0;
        if ((cui_key_mods(ui) & CUI_MOD_ALT) && D.clicks == 1 && D.nex < MAX_CURSORS) {   /* ⌥-click: one more caret */
            D.ex[D.nex++] = (struct ed_cursor){ D.anchor, D.caret, D.want_x };
            D.anchor = D.caret = at;
            merge_cursors();
            D.blink_t = now;
            return;
        }
        if (!extend) D.nex = 0;   /* a plain click: one caret again */
        if (D.clicks == 2) { D.anchor = word_left(next_cp(at)); D.caret = word_right(at); }
        else if (D.clicks >= 3) {
            size_t line = yc_text_line_of(D.text, at);
            D.anchor = yc_text_line_start(D.text, line);
            D.caret = line + 1 < yc_text_lines(D.text) ? yc_text_line_start(D.text, line + 1) : yc_text_len(D.text);
        } else move_to(at, extend);
        D.selecting = true;
        D.want_x = -1;
        D.blink_t = now;
    } else if (D.selecting && down && D.clicks == 1) {
        D.caret = at_point(ui, m);
        if (m.y < D.area.y) D.sy -= UI_CODE_LINE;   /* drag past the edge: scroll */
        if (m.y > D.area.y + D.area.h) D.sy += UI_CODE_LINE;
        if (m.x > D.area.x + D.area.w) D.sx += 2 * D.cw;   /* and sideways */
        if (m.x < D.area.x + D.gutter && D.sx > 0) D.sx -= 2 * D.cw;
    }
    if (!down) D.selecting = false;
}

/* ---- the find bar: over the editor's top right (Winc: 488 wide, 8 down, rows of 36, radius 10) ---- */

/* the replacement for match k: the text as typed, or with a regular expression's $0..$9 filled in
 * from that match (malloc'd, *n its length) */
static char *replacement(int k, size_t *n) {
    if (!(FD.flags & YC_SEARCH_REGEX)) { *n = strlen(FD.repl); return yc_strdup(FD.repl); }
    char *m = yc_text_dup(D.text, FD.at[k], FD.at[k] + FD.len[k]);
    yc_search_pat *pat = yc_search_pat_new(FD.query, FD.flags);
    int count = 0;
    char *out = pat ? yc_search_replace_buffer(pat, m, FD.len[k], FD.repl, n, &count) : NULL;
    yc_search_pat_free(pat);
    if (!out) { out = m; *n = FD.len[k]; } else free(m);   /* matched alone it no longer does (a look at its context): kept */
    return out;
}

static void replace_one(void) {
    find_update();
    if (FD.cur < 0 || D.read_only) return;
    size_t at = FD.at[FD.cur], rn = 0;
    char *r = replacement(FD.cur, &rn);
    D.anchor = at;
    D.caret = at + FD.len[FD.cur];
    insert(r, rn, YC_EDIT_OTHER);
    free(r);
    find_update();
    find_step(0);
}

static void replace_all(void) {
    find_update();
    if (!FD.n || D.read_only) return;
    yc_history_begin(D.hist, D.anchor, D.caret);
    size_t first = FD.at[0], first_n = 0;
    for (int k = FD.n - 1; k >= 0; k--) {   /* last first: the offsets before it stay */
        size_t rn = 0;
        char *r = replacement(k, &rn);
        yc_history_replace(D.hist, D.text, FD.at[k], FD.len[k], r, rn);
        if (!k) first_n = rn;
        free(r);
    }
    D.caret = D.anchor = first + first_n;
    yc_history_commit(D.hist, D.anchor, D.caret, YC_EDIT_OTHER, 0, cui_time(D.ui));
    yc_highlighter_invalidate_from(D.hl, yc_text_line_of(D.text, first));
    find_update();
}

/* Winc's draw_search_bar (view/overlays.rs, layout/overlays.rs SearchParts): a card 488 wide, rows of
 * 36. The first: the arrow that opens the replacement, the query with the count at its right, the
 * toggles for case, whole words and regular expressions, a line, Previous, Next and Close. Opened,
 * the second under a line: the replacement, and Replace and Replace all under Next and Close. */
#define FIND_B 24.0f               /* BUTTON_SMALL */
#define FIND_TOGGLE 26.0f          /* TOGGLE_W */

typedef struct { bool lit; } find_line_paint;
static void paint_find_line(cui_ctx *ui, cui_rect r, void *user) {
    (void)user;
    cui_draw_rect(ui, r, CUI_CORNERS(0), ui_over(ui_pal()->popup_bg, ui_pal()->popup_border));
}

static int find_field(cui_ctx *ui, const char *id, char *buf, size_t cap, const char *placeholder, bool autofocus) {
    return kit_input(ui, id, buf, cap, .placeholder = placeholder, .autofocus = autofocus, .height = FIND_B);
}

static void find_bar(cui_ctx *ui, cui_id editor_id) {
    const yc_palette *p = ui_pal();
    float w = D.area.w - 48 < SEARCH_W ? D.area.w - 48 : SEARCH_W;
    find_update();
    bool can_step = FD.n > 0, can_replace = !D.read_only;
    cui_row(ui, .width = CUI_FILL, .justify = CUI_JUSTIFY_END, .pad_top = 8, .pad_right = UI_SCROLLBAR_HIT + 8) {
        cui_column(ui, .width = CUI_PX(w), .bg = ui_c(p->popup_bg), .border = 1, .border_color = ui_over(p->popup_bg, p->popup_border),
                   .radius = UI_RADIUS_BAR, .elevation = CUI_ELEVATION_FLOATING) {
            cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_BAR_HEIGHT), .align = CUI_ALIGN_CENTER, .pad_x = 6, .gap = 2) {
                float turn = cui_animate(ui, cui_make_id(ui, "find-turn"), FD.replace ? 1.0f : 0.0f);
                if (kit_tool(ui, "find-expand", KIT_TOOL_CHEVRON, false, can_replace, turn, FD.replace ? TR(search_hide_replace) : TR(search_replace), FIND_B, FIND_B)) {
                    FD.replace = !FD.replace;
                    FD.focus_repl = FD.replace;
                }
                cui_gap(ui, 4);
                int r = find_field(ui, "find-query", FD.query, sizeof FD.query, TR(editor_find), FD.focus_query);
                FD.focus_query = false;
                if (r & CUI_SUBMITTED) find_step((cui_key_mods(ui) & CUI_MOD_SHIFT) ? -1 : 1);
                char count[48] = "";
                if (FD.bad) snprintf(count, sizeof count, "%s", TR(editor_not_regex));
                else if (FD.query[0] && !FD.n) snprintf(count, sizeof count, "%s", TR(search_none));
                else if (FD.n) snprintf(count, sizeof count, FD.cur >= 0 ? "%d/%d" : "%d", FD.cur >= 0 ? FD.cur + 1 : FD.n, FD.n);
                if (count[0]) kit_text(ui, count, .small = true, .tone = FD.bad || (FD.query[0] && !FD.n) ? KIT_TONE_ERROR : KIT_TONE_DIM, .nowrap = true);
                cui_gap(ui, 8);
                static const struct { int kind, flag, tip; } toggles[3] = {
                    { KIT_TOOL_CASE, YC_SEARCH_CASE, TR_search_case }, { KIT_TOOL_WORD, YC_SEARCH_WORD, TR_search_word }, { KIT_TOOL_REGEX, YC_SEARCH_REGEX, TR_search_regex } };
                for (int k = 0; k < 3; k++) {
                    char id[16];
                    snprintf(id, sizeof id, "find-opt-%d", k);
                    if (kit_tool(ui, id, toggles[k].kind, (FD.flags & toggles[k].flag) != 0, true, 0, yc_tr(toggles[k].tip), FIND_TOGGLE, FIND_B)) FD.flags ^= toggles[k].flag;
                }
                if (kit_tool(ui, "find-only", KIT_TOOL_FILTER, FD.only, true, 0, TR(editor_only_matches), FIND_TOGGLE, FIND_B)) {
                    FD.only = !FD.only;
                    D.reveal = true;   /* the caret's line stays in view */
                }
                cui_gap(ui, 3);
                cui_canvas(ui, "find-line", CUI_PX(1), CUI_PX(UI_BAR_HEIGHT - 20), paint_find_line, NULL, 0);
                cui_gap(ui, 4);
                if (kit_tool(ui, "find-prev", KIT_TOOL_UP, false, can_step, 0, TRS(editor_previous, TS("keys", "\xe2\x87\xa7\xe2\x86\xa9")), FIND_B, FIND_B)) find_step(-1);
                if (kit_tool(ui, "find-next", KIT_TOOL_DOWN, false, can_step, 0, TRS(editor_next, TS("keys", "\xe2\x86\xa9")), FIND_B, FIND_B)) find_step(1);
                if (kit_tool(ui, "find-close", KIT_TOOL_CLOSE, false, true, 0, TR(editor_close), FIND_B, FIND_B) || cui_key_pressed(ui, CUI_KEY_ESCAPE)) {
                    FD.open = false;
                    cui_request_component_focus(ui, editor_id);
                }
            }
            if (FD.replace && can_replace) {
                cui_row(ui, .width = CUI_FILL, .pad_left = 6 + FIND_B + 6, .pad_right = 6) {
                    cui_canvas(ui, "find-rule", CUI_FILL, CUI_PX(1), paint_find_line, NULL, 0);
                }
                cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_BAR_HEIGHT - 1), .align = CUI_ALIGN_CENTER, .pad_left = 6 + FIND_B + 6, .pad_right = 6, .gap = 2) {
                    int r = find_field(ui, "find-repl", FD.repl, sizeof FD.repl, TR(search_replace), FD.focus_repl);
                    FD.focus_repl = false;
                    if (r & CUI_SUBMITTED) replace_one();
                    cui_gap(ui, 8);
                    if (kit_tool(ui, "find-replace", KIT_TOOL_REPLACE, false, can_step, 0, FD.flags & YC_SEARCH_REGEX ? TR(editor_replace_regex) : TR(search_replace), FIND_B, FIND_B))
                        replace_one();
                    if (kit_tool(ui, "find-replace-all", KIT_TOOL_REPLACE_ALL, false, can_step, 0, TR(search_replace_all), FIND_B, FIND_B)) replace_all();
                }
            }
        }
    }
}

/* ---- the frame ---- */

/* a file tab was just activated: the editor takes the keyboard (Winc). Not in D,
 * which is cleared when the tab's document opens. */
static bool want_focus;

static void toggle_comment(void);
static void copy_selection(bool cut);
static bool frame_idle;   /* drawing a pane without the focus: no jumps, no keyboard */

/* the selection, with its file and lines, into a thread's composer (design 6): the selected thread
 * when it is on the file's folder, else the folder's newest; then that thread's tab (C: its page) */
static void paste(cui_ctx *ui) {
    if (D.read_only) return;
    const char *clip = cui_get_clipboard_text(ui);
    if (clip && *clip) { ed_action act = { 0, false, false, false, clip, strlen(clip) }; apply_all(ui, &act, YC_EDIT_OTHER); }
}

/* "path:line", or "path:first-last" over a selection's lines (Winc's copy reference) */
static void copy_reference(void) {
    if (!D.text || !D.path) return;
    size_t a = sel_from(), b = sel_to();
    size_t l0 = yc_text_line_of(D.text, a) + 1, l1 = yc_text_line_of(D.text, b > a ? b - 1 : b) + 1;
    char ref[1100];
    if (l0 == l1) snprintf(ref, sizeof ref, "%s:%zu", D.path, l0);
    else snprintf(ref, sizeof ref, "%s:%zu-%zu", D.path, l0, l1);
    cui_set_clipboard_text(D.ui, ref);
}

static bool line_bookmarked(void) { return D.text && D.bm && yc_bookmarks_has(D.bm, yc_text_line_of(D.text, D.caret)); }
static void toggle_bookmark(void) { if (D.text && D.bm) yc_bookmarks_toggle(D.bm, yc_text_line_of(D.text, D.caret)); }

/* the document through its language's formatter (core/fs/format.c): one edit when the answer comes,
 * dropped when the text was edited meanwhile */
static void format_doc(void) {
    static int counter;
    if (!D.text || !D.path || D.format_seq) return;
    if (D.read_only) { yc_replace(&M.toast_text, TR(editor_read_only)); M.toast_tone = 0; return; }
    size_t n = yc_text_len(D.text);
    char *s = yc_text_dup(D.text, 0, n);
    D.format_seq = ++counter;
    D.format_ver = yc_history_version(D.hist);
    ui_cmd(CMD_FORMAT, 0, D.root, D.path, s, 0, D.format_seq);
    free(s);
}

static void ask_agent(void) {
    ui_thread *t = M.selected > 0 ? model_thread(M.selected) : NULL;
    if (t && t->root != D.root) t = NULL;
    for (int i = 0; i < M.nthreads && !t; i++) if (M.threads[i]->root == D.root) t = M.threads[i];   /* newest first */
    ui_project *pr = model_root_project(D.root);
    bool draft = !t && pr && pr->root == D.root;   /* no thread on the project's folder: its draft, which becomes one */
    if (draft) t = model_draft(pr->id, true);
    if (!t) {
        yc_replace(&M.toast_text, TRS(editor_ask_no_thread, TS("keys", ui_keys(UI_K_NEW_THREAD))));
        M.toast_tone = 0;
        return;
    }
    size_t a = sel_from(), b = sel_to();
    size_t l0 = yc_text_line_of(D.text, a) + 1, l1 = yc_text_line_of(D.text, b > a ? b - 1 : b) + 1;
    char *code = yc_text_dup(D.text, a, b - a);
    char head[512];
    if (l0 == l1) snprintf(head, sizeof head, "%s```%s:%zu\n", ui_draft(t)[0] ? "\n\n" : "", D.path ? D.path : "", l0);
    else snprintf(head, sizeof head, "%s```%s:%zu-%zu\n", ui_draft(t)[0] ? "\n\n" : "", D.path ? D.path : "", l0, l1);
    size_t used = strlen(ui_draft(t)), cap = UI_DRAFT_CAP;
    int w = snprintf(ui_draft(t) + used, cap - used, "%s%s%s```\n", head, code, code[0] && code[strlen(code) - 1] == '\n' ? "" : "\n");
    if (w < 0 || (size_t)w >= cap - used) {   /* too long for the composer: nothing half added */
        ui_draft(t)[used] = 0;
        yc_replace(&M.toast_text, TR(editor_ask_too_long));
        M.toast_tone = 2;
    } else if (draft) ui_new_thread(pr->id, false);
    else ui_tab_open_thread(t->id);
    free(code);
}
static void editor_frame(cui_ctx *ui);

/* self test: the document an editor drew last, the frame, and its first line in view then */
/* the last few documents drawn (every pane draws its own), each with its frame and first line */
static struct { uint64_t frame; char path[512], first[256]; } drew[YC_EDITORS];
static int ndrew;

bool ui_editor_test_drew(cui_ctx *ui, const char *path, char *first, size_t cap) {
    for (int i = 0; i < ndrew; i++)
        if (!strcmp(drew[i].path, path)) {
            snprintf(first, cap, "%s", drew[i].first);
            return drew[i].frame + 1 >= cui_frame_count(ui);
        }
    if (cap) first[0] = 0;
    return false;
}

/* each editor's wait for its document (a large file read, the text sent again): code placeholders from
 * 150 ms on, as the file tab shows while the file is on its way */
static double wait_since[YC_EDITORS];

static void editor_wait(cui_ctx *ui) {
    double *since = &wait_since[ed - eds];
    if (!*since) *since = KIT_AT_ONCE(cui_time(ui));   /* the pane has nothing else to show: at once */
    kit_skeleton_box(ui, "editor-wait", CUI_FILL, CUI_FILL, KIT_SKELETON_CODE, UI_CODE_LINE, *since);
}

void ui_editor_view(cui_ctx *ui, int64_t root) {
    D.ui = ui;
    int got = doc_sync(root, M.files.path, YC_PRIO_VISIBLE);
    if (got <= 0) {
        if (got == 0) editor_wait(ui);
        return;
    }
    wait_since[ed - eds] = 0;
    frame_idle = false;
    editor_frame(ui);
}

/* the pane's document as it is, drawn without input, while the next file is on its way (held for a
 * moment, so switching files shows no empty frame); false when it has none */
bool ui_editor_view_held(cui_ctx *ui) {
    if (!D.text) return false;
    D.ui = ui;
    frame_idle = true;
    D.focused = D.was_focused = false;
    editor_frame(ui);
    frame_idle = false;
    return true;
}

void ui_editor_view_idle(cui_ctx *ui, const ui_tab *tab) {
    D.ui = ui;
    int got = doc_sync(tab->root, tab->path, YC_PRIO_VISIBLE);   /* every pane reads and follows its own file */
    if (got <= 0) {
        const char *slash = tab->path ? strrchr(tab->path, '/') : NULL;
        if (got == 0) { editor_wait(ui); return; }
        cui_box(ui, .width = CUI_FILL, .height = CUI_FILL, .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            kit_text(ui, slash ? slash + 1 : tab->path ? tab->path : "", .tone = KIT_TONE_DIM);
        }
        return;
    }
    wait_since[ed - eds] = 0;
    frame_idle = true;
    D.focused = D.was_focused = false;
    editor_frame(ui);
    frame_idle = false;
}

static void editor_frame(cui_ctx *ui) {
    read_line_forget();   /* edits since the last frame moved the lines */
    if (!D.text) return;
    if (getenv("YCODE_SELFTEST")) {
        const char *path = D.path ? D.path : "";
        int at = 0;
        while (at < ndrew && strcmp(drew[at].path, path)) at++;
        if (at == ndrew) { if (ndrew < YC_EDITORS) ndrew++; else at = 0; }   /* one per pane, at most */
        drew[at].frame = cui_frame_count(ui);
        snprintf(drew[at].path, sizeof drew[at].path, "%s", path);
        ui_editor_first_line(drew[at].first, sizeof drew[at].first);
    }
    backup_tick(cui_time(ui));
    const yc_palette *p = ui_pal();
    float size = UI_CODE_FONT, lh = UI_CODE_LINE;
    D.cw = cui_measure_text(ui, CUI_FONT_MONO, size, "M", 1).width;
    size_t total = yc_text_lines(D.text);
    int digits = 1;
    for (size_t v = total; v >= 10; v /= 10) digits++;
    float gutter = (float)(digits < 2 ? 2 : digits) * D.cw + 2 * UI_GUTTER_PADDING;
    D.gutter = gutter;

    cui_id id = cui_make_id(ui, "editor");
    cui_id wid = cui_make_id(ui, "editor-wheel");
    cui_wheel_region(ui, wid, D.area);
    cui_vec2 wheel;
    if (cui_wheel_take(ui, wid, &wheel)) {
        float dx = wheel.x, dy = wheel.y;
        if ((cui_key_mods(ui) & CUI_MOD_SHIFT) && dx == 0) { dx = dy; dy = 0; }   /* ⇧ with a plain wheel: sideways */
        D.sy -= dy * lh * 2;
        D.sx -= dx * lh * 2;
    }
    refresh_blocks();
    if (M.files.goto_line > 0 && !frame_idle) {
        unfold_around((size_t)(M.files.goto_line - 1));
        D.sy = (double)row_of((size_t)(M.files.goto_line - 1)) * lh - D.area.h / 3;
        size_t ls = yc_text_line_start(D.text, (size_t)(M.files.goto_line - 1)), le = yc_text_line_end(D.text, (size_t)(M.files.goto_line - 1));
        size_t a = ls + (size_t)M.files.goto_at < le ? ls + (size_t)M.files.goto_at : le;
        size_t b = a + (size_t)M.files.goto_len < le ? a + (size_t)M.files.goto_len : le;
        move_to(a, false);
        if (b > a) move_to(b, true);
        D.reveal = false;
        M.files.goto_line = M.files.goto_at = M.files.goto_len = 0;
    }
    float view_h = D.area.h > 0 ? D.area.h : 600;
    size_t caret_line = yc_text_line_of(D.text, D.caret);
    if (hiding(caret_line) >= 0) unfold_around(caret_line);   /* a caret moved into a folded block (find, undo): it opens */
    for (int k = 0; k < D.nex; k++) {
        size_t l = yc_text_line_of(D.text, D.ex[k].caret);
        if (hiding(l) >= 0) unfold_around(l);
    }
    size_t rows = rows_total();
    float caret_x = x_in_line(ui, caret_line, D.caret);
    float text_w = text_view_w(D.area, gutter);
    if (caret_x + D.cw > D.wide) D.wide = caret_x + D.cw;   /* the caret's place is always in reach */
    if (D.reveal) {   /* keep the caret in view, both ways */
        double cy = (double)row_of(caret_line) * lh;
        if (cy < D.sy) D.sy = cy;
        if (cy + lh > D.sy + view_h) D.sy = cy + lh - view_h;
        if (D.area.w > 0) {
            double margin = 4 * D.cw < text_w / 4 ? 4 * D.cw : text_w / 4;   /* a few cells of what comes next */
            if (caret_x < D.sx + margin) D.sx = caret_x - margin;
            if (caret_x + D.cw > D.sx + text_w - margin) D.sx = caret_x + D.cw - text_w + margin;
        }
        D.reveal = false;
    }
    double max_sy = (double)rows * lh - view_h;   /* the last line at the bottom, not scrolled up past it */
    if (max_sy < 0) max_sy = 0;
    if (D.sy > max_sy) D.sy = max_sy;
    if (D.sy < 0) D.sy = 0;
    float max_sx = D.wide - text_w > 0 ? D.wide - text_w : 0;
    if (D.sx > max_sx) D.sx = max_sx;
    if (D.sx < 0) D.sx = 0;

    cui_vec2 mouse = cui_mouse_pos(ui);
    bool over_bar = mouse.x >= D.area.x + D.area.w - UI_SCROLLBAR_HIT && mouse.x < D.area.x + D.area.w && mouse.y >= D.area.y &&
                    mouse.y < D.area.y + D.area.h;
    bool over_hbar = max_sx > 0 && !over_bar && mouse.y >= D.area.y + D.area.h - UI_SCROLLBAR_HIT && mouse.y < D.area.y + D.area.h &&
                     mouse.x >= D.area.x + gutter && mouse.x < D.area.x + D.area.w;
    double content = (double)rows * lh;
    if (cui_mouse_down(ui, CUI_MOUSE_LEFT)) {
        if (!D.hbar_drag && !D.bar_drag && !D.selecting && over_hbar) { D.hbar_drag = true; D.hbar_grab = mouse.x; }
        if (D.hbar_drag) {
            float track, th, thx;
            hbar_geom(D.area, gutter, text_w, max_sx, D.sx, &track, &th, &thx);
            D.sx += (mouse.x - D.hbar_grab) * max_sx / fmaxf(1, track - th);
            D.hbar_grab = mouse.x;
            if (D.sx > max_sx) D.sx = max_sx;
            if (D.sx < 0) D.sx = 0;
        }
        if (!D.bar_drag && !D.hbar_drag && !D.selecting && over_bar && content > D.area.h) { D.bar_drag = true; D.bar_grab = mouse.y; }
        if (D.bar_drag && D.area.h > 0) {
            float th = fmaxf(24, (float)(D.area.h * D.area.h / content));
            D.sy += (mouse.y - D.bar_grab) * (content - D.area.h) / fmax(1, D.area.h - th);
            D.bar_grab = mouse.y;
            if (D.sy > max_sy) D.sy = max_sy;
            if (D.sy < 0) D.sy = 0;
        }
    } else D.bar_drag = D.hbar_drag = false;

    /* a fold moving: how far (eased), and while folding the rows that come up from below */
    float fm_e = 0;
    if (D.fm.on) {
        double g = (cui_time(ui) - D.fm.t0) / FOLD_MOTION;
        if (g >= 1) { fold_motion_end(); rows = rows_total(); }
        else { fm_e = 1 - (float)((1 - g) * (1 - g) * (1 - g)); cui_request_wakeup(ui, 0); }
    }
    int first = (int)(D.sy / lh);
    int count = (int)(view_h / lh) + 2 + (D.fm.on && D.fm.folding ? (D.fm.k < 400 ? D.fm.k : 400) : 0);
    if ((size_t)first + (size_t)count > rows) count = (int)(rows - (size_t)first);
    if (count < 0) count = 0;

    editor_paint e;
    memset(&e, 0, sizeof e);
    e.lines = cui_frame_alloc(ui, sizeof *e.lines * (size_t)(count ? count : 1));
    e.first = first;
    e.count = count;
    e.fm_line = -1;
    if (D.fm.on) {   /* folding: up by its lines as it goes; unfolding: from up there down */
        e.fm_line = D.fm.line;
        e.fm_dy = -(float)D.fm.k * lh * (D.fm.folding ? fm_e : 1 - fm_e);
        e.fm_clip_y = (float)((double)(row_of((size_t)D.fm.line) + 1) * lh - D.sy);
    }
    e.total = (int)rows;
    e.lh = lh;
    e.gutter_hover = mouse.x >= D.area.x && mouse.x < D.area.x + gutter && mouse.y >= D.area.y && mouse.y < D.area.y + D.area.h;
    e.cw = D.cw;
    e.gutter = gutter;
    e.size = size;
    e.sy = D.sy;
    e.sx = (float)D.sx;
    e.text_w = text_w;
    e.max_sx = max_sx;
    e.scroll_hover = over_bar || D.bar_drag;
    e.hscroll_hover = over_hbar || D.hbar_drag;
    {   /* Winc's overlay scrollbar (crates/winc-app/src/app/editor/scrollbar.rs, Apache-2.0):
         * shown while held, and 800 ms after a scroll; in over 150 ms, out over 300 ms */
        double now = cui_time(ui);
        static double last;
        float dt = last > 0 ? (float)(now - last) : 0;
        last = now;
        if (D.sy != D.sb_seen_sy || D.sx != D.sb_seen_sx) { D.sb_since = now; D.sb_seen_sy = D.sy; D.sb_seen_sx = D.sx; }
        bool show = e.scroll_hover || e.hscroll_hover || (D.sb_since > 0 && now < D.sb_since + 0.8);
        D.sb_opacity += show ? dt / 0.15f : -dt / 0.3f;
        if (D.sb_opacity < 0) D.sb_opacity = 0;
        if (D.sb_opacity > 1) D.sb_opacity = 1;
        if (show || D.sb_opacity > 0) cui_request_wakeup(ui, 1.0f / 60);
        e.bar_opacity = D.sb_opacity;
    }
    e.focused = D.was_focused;   /* D.focused is set again below, once the canvas is built */
    e.has_selection = D.caret != D.anchor;
    e.caret_line = (int)caret_line;
    e.pulse_first = e.pulse_last = -1;
    if (D.pulse.duration > 0 && !ui_clock_done(ui, D.pulse)) {
        e.pulse_first = (int)D.pulse_first;
        e.pulse_last = (int)D.pulse_last;
        e.pulse = 1 - ui_clock_linear(ui, D.pulse);
    }
    e.caret_x = caret_x;
    double now = cui_time(ui);
    {
        bool scrolled = D.sy != D.last_sy;
        D.last_sy = D.sy;
        /* the caret slides only where it is moved (keys, a click, a jump); moved by an edit (typing,
         * deleting, paste, undo) it is where the text is at once: sliding after the text, it sat on the
         * letter just typed or in the space just deleted, back and forth while typing */
        unsigned long hv = D.hist ? yc_history_version(D.hist) : 0;
        bool edited = hv != D.caret_hist;
        D.caret_hist = hv;
        float tx = gutter + UI_TEXT_PAD + e.caret_x - (float)D.sx, ty = (float)((double)row_of(caret_line) * lh - D.sy);
        caret_target_y = ty;
        bool sliding = caret_advance(now, D.caret, tx, ty, scrolled, edited, &e.caret_px, &e.caret_py);
        caret_drawn_y = e.caret_py;
        if (sliding) {
            cui_request_wakeup(ui, 0);
            D.blink_t = now;   /* solid while it moves */
        }
    }
    e.show_caret = fmod(now - D.blink_t, 2 * BLINK) < BLINK || getenv("YCODE_SELFTEST_PIXEL");   /* pixel shots: no blink phase */
    if (D.was_focused) {
        cui_request_wakeup(ui, (float)(BLINK - fmod(now - D.blink_t, BLINK)));
        int pc = 0;
        snprintf(e.preedit, sizeof e.preedit, "%s", cui_preedit_text(ui, &pc));
        float cy = D.area.y + (float)((double)row_of(caret_line) * lh - D.sy);
        cui_set_text_input_rect(ui, (cui_rect){ D.area.x + gutter + UI_TEXT_PAD + e.caret_x - (float)D.sx, cy, 2, lh });
    }

    yc_line_state st = { 0, 0, 0 };
    size_t first_line = line_of_row(first);
    if (total > HUGE_LINES) st = yc_highlighter_state_near(D.hl, read_line, D.text, first_line, LOOKBACK);
    else if (!yc_highlighter_state_at(D.hl, read_line, D.text, total, first_line, HIGHLIGHT_BUDGET, &st)) cui_request_wakeup(ui, 0);

    static uint32_t chars[YC_SYN_MAX_LINE_CHARS + 2], offsets[YC_SYN_MAX_LINE_CHARS + 3];
    static yc_token toks[1024];
    size_t sf = sel_from(), stt = sel_to();
    size_t brace_a = 0, brace_b = 0;
    bool have_brace = !has_selection() && matching_bracket(&brace_a, &brace_b);
    size_t prev_ln = first_line;
    const ui_marks *marks = D.map ? NULL : model_marks(D.root, D.path, frame_idle ? YC_PRIO_BACKGROUND : YC_PRIO_VISIBLE);
    static const ui_marks no_marks = { NULL, 0 };
    if (!marks) marks = &no_marks;   /* a mapped file (over EDIT_MAX): too large to be marked */
    for (int i = 0; i < count; i++) {
        size_t ln = line_of_row(first + i);
        if (ln != prev_ln + (i ? 1 : 0) && total <= HUGE_LINES)   /* after a folded block: the state where this line starts */
            yc_highlighter_state_at(D.hl, read_line, D.text, total, ln, HIGHLIGHT_BUDGET, &st);
        prev_ln = ln;
        const char *bytes;
        size_t len;
        read_line(D.text, ln, &bytes, &len);
        if (len && bytes[len - 1] == '\r') len--;
        size_t nc = yc_syn_decode(bytes, len, chars, offsets, YC_SYN_MAX_LINE_CHARS + 1);
        size_t ntok = 0;
        yc_line_state next = st;
        if (nc <= YC_SYN_MAX_LINE_CHARS) {
            yc_syn_line(D.lang, chars, nc, st, toks, 1024, &ntok);
            next = yc_syn_scan(D.lang, chars, nc, st);
        }
        drawn_line *dl = &e.lines[i];
        build_line(dl, bytes, len, toks, ntok, offsets, p);
        if (dl->len * D.cw > D.wide - D.cw) {   /* maybe wider than any seen yet (CJK is wider than a cell, so measured) */
            float w = cui_measure_text(ui, CUI_FONT_MONO, size, dl->text, dl->len).width + D.cw;
            if (w > D.wide) D.wide = w;
        }
        dl->line = (int)ln;
        dl->bookmark = D.bm && yc_bookmarks_has(D.bm, ln);
        dl->folded = fold_at((int)ln) >= 0;
        dl->foldable = dl->folded || find_block((int)ln) >= 0;
        st = next;
        for (int k = 0; k < marks->n; k++)   /* this pane's file's changed lines */
            if ((int)ln >= marks->m[k].first && (int)ln <= marks->m[k].last) dl->mark = marks->m[k].color == 3 ? 2 : 1;
        dl->sel_x1 = -1;
        dl->nm = 0;
        dl->nb = 0;
        if (have_brace)
            for (int k = 0; k < 2; k++) {
                size_t at = k ? brace_b : brace_a;
                if (yc_text_line_of(D.text, at) != ln) continue;
                dl->bx[dl->nb] = x_in_line(ui, ln, at);
                dl->bw[dl->nb] = x_in_line(ui, ln, at + 1) - dl->bx[dl->nb];
                dl->nb++;
            }
        if (FD.open && FD.n) {   /* the matches that start on this line */
            size_t ls = yc_text_line_start(D.text, ln), le = yc_text_line_end(D.text, ln);
            int lo = 0, hi = FD.n;
            while (lo < hi) { int mid = (lo + hi) / 2; if (FD.at[mid] < ls) lo = mid + 1; else hi = mid; }
            for (int k = lo; k < FD.n && FD.at[k] < le && dl->nm < 16; k++) {
                size_t end = FD.at[k] + FD.len[k] < le ? FD.at[k] + FD.len[k] : le;
                dl->mx0[dl->nm] = x_in_line(ui, ln, FD.at[k]);
                dl->mx1[dl->nm] = x_in_line(ui, ln, end);
                dl->mcur[dl->nm] = k == FD.cur;
                dl->nm++;
            }
        }
        if (stt > sf) {
            size_t ls = yc_text_line_start(D.text, ln), le = yc_text_line_end(D.text, ln);
            if (sf <= le && stt >= ls && !(stt == ls && sf < ls)) {
                size_t a = sf > ls ? sf : ls, b = stt < le ? stt : le;
                dl->sel_x0 = x_in_line(ui, ln, a);
                dl->sel_x1 = x_in_line(ui, ln, b) + (stt > le ? D.cw / 2 : 0);   /* the line break, when selected */
            }
        }
        dl->nxs = dl->nxc = 0;
        for (int k = 0; k < D.nex; k++) {   /* the other carets and their selections */
            const struct ed_cursor *c = &D.ex[k];
            size_t lo = c->caret < c->anchor ? c->caret : c->anchor, hi = c->caret < c->anchor ? c->anchor : c->caret;
            size_t ls = yc_text_line_start(D.text, ln), le = yc_text_line_end(D.text, ln);
            if (hi > lo && lo <= le && hi >= ls && !(hi == ls && lo < ls) && dl->nxs < 8) {
                size_t a = lo > ls ? lo : ls, b = hi < le ? hi : le;
                dl->xs0[dl->nxs] = x_in_line(ui, ln, a);
                dl->xs1[dl->nxs++] = x_in_line(ui, ln, b) + (hi > le ? D.cw / 2 : 0);
            }
            if (yc_text_line_of(D.text, c->caret) == ln && dl->nxc < 8) dl->xc[dl->nxc++] = x_in_line(ui, ln, c->caret);
        }
    }
    /* ---- sticky lines: the first lines of the blocks the top of the view is in ---- */
    {
        const yc_fold *folds = D.blk;
        int nfolds = D.nblk;
        bool has_blocks = D.nblk > 0 && ui_pref(PREF_STICKY);   /* Editor > Sticky Scroll */
        int max = (int)(view_h / lh) * 2 / 5;
        if (max > 5) max = 5;
        double scroll = D.sy / lh;
        drawn_line *sticky = cui_frame_alloc(ui, sizeof *sticky * 5);   /* painted at the frame's end, maybe after another pane's */
        e.sticky = sticky;
        for (int n = 0; has_blocks && n < max && D.sy > 0; n++) {
            int line = (int)line_of_row(first + n), k = 0, pick = -1;
            for (int i = 0; i < nfolds && folds[i].start < line; i++)   /* the enclosing blocks, outermost first */
                if (folds[i].end >= line) { if (k == n) { pick = i; break; } k++; }
            if (pick < 0) break;
            float natural = (float)n * lh, y = (float)((row_of((size_t)folds[pick].end) - scroll) * lh);   /* its last row on screen */
            if (y > natural) y = natural;
            if (y + lh <= 0) break;
            /* the line, colored from its state */
            size_t ln = (size_t)folds[pick].start;
            yc_line_state lst = { 0, 0, 0 };
            if (total <= HUGE_LINES) yc_highlighter_state_at(D.hl, read_line, D.text, total, ln, HIGHLIGHT_BUDGET, &lst);
            const char *bytes;
            size_t len;
            read_line(D.text, ln, &bytes, &len);
            if (len && bytes[len - 1] == '\r') len--;
            size_t nc = yc_syn_decode(bytes, len, chars, offsets, YC_SYN_MAX_LINE_CHARS + 1), ntok = 0;
            if (nc <= YC_SYN_MAX_LINE_CHARS) yc_syn_line(D.lang, chars, nc, lst, toks, 1024, &ntok);
            build_line(&sticky[e.nsticky], bytes, len, toks, ntok, offsets, p);
            e.sticky_line[e.nsticky] = (int)ln;
            e.sticky_y[e.nsticky] = y;
            e.nsticky++;
            if (y < natural) break;   /* pushed up by its block's end: nothing pinned under it */
        }
        D.nsticky_hit = e.nsticky;
        for (int i = 0; i < e.nsticky; i++) { D.sticky_hit[i].line = e.sticky_line[i]; D.sticky_hit[i].y = e.sticky_y[i]; }
        sticky_seen[0] = 0;
        for (int i = 0; i < e.nsticky; i++) {
            size_t l = strlen(sticky_seen);
            snprintf(sticky_seen + l, sizeof sticky_seen - l, "%s%d", i ? "," : "", e.sticky_line[i]);
        }
    }
    if (D.theirs) {
        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(UI_BAR_HEIGHT), .pad_x = 12, .gap = 8, .align = CUI_ALIGN_CENTER, .bg = ui_c(p->group_bg)) {
            kit_text(ui, TR(editor_conflict), .tone = KIT_TONE_WARNING, .fill = true, .nowrap = true);
            if (kit_button(ui, "Use the disk version", TR(editor_use_disk), KIT_BUTTON_NEUTRAL, true)) {
                char *theirs = D.theirs;
                D.theirs = NULL;
                size_t a, b;
                yc_sync_apply(D.text, D.hist, theirs, strlen(theirs), DISK_ORIGIN, cui_time(ui), &D.anchor, &D.caret, &a, &b);
                yc_highlighter_invalidate_from(D.hl, 0);
                D.saved = yc_history_version(D.hist);
                free(D.base);
                D.base = theirs;
            }
            if (kit_button(ui, "Keep mine", TR(editor_keep_mine), KIT_BUTTON_GHOST, true)) { yc_replace(&D.base, D.theirs); free(D.theirs); D.theirs = NULL; }
        }
    }
    if (FD.open) find_update();
    cui_canvas_result r;
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_FILL) {
        id = cui_make_id(ui, "editor");   /* the canvas's own id: the stack box may scope ids */
        r = cui_canvas_ex(ui, "editor", CUI_FILL, CUI_FILL, paint_editor, &e, sizeof e, &(cui_canvas_opts){ .focusable = true, .component_input = true });
        if (!frame_idle) kit_context_menu(ui, "editor-menu") {   /* Winc's editor_menu, then the agent and the comment */
            menu_frame = cui_frame_count(ui);
            bool editable = !D.read_only, marked = line_bookmarked();
            if (kit_menu_item(ui, TR(cmd_definition), .keys = UI_K_DEFINITION)) ui_nav_find(ui, false);
            if (kit_menu_item(ui, TR(cmd_usages), .keys = UI_K_USAGES)) ui_nav_find(ui, true);
            kit_menu_separator(ui);
            if (kit_menu_item(ui, TR(editor_add_bookmark), .keys = UI_K_BOOKMARK, .disabled = marked)) toggle_bookmark();
            if (kit_menu_item(ui, TR(editor_remove_bookmark), .keys = UI_K_BOOKMARK, .disabled = !marked)) toggle_bookmark();
            if (kit_menu_item(ui, TR(editor_bookmarks), .keys = UI_K_BOOKMARKS)) ui_picker_open_query(ui, "*");
            kit_menu_separator(ui);
            if (kit_menu_item(ui, TR(cmd_format), .keys = UI_K_FORMAT, .disabled = !editable)) format_doc();
            kit_menu_item(ui, TR(editor_fix), .disabled = true);   /* no diagnostics yet */
            kit_menu_separator(ui);
            if (kit_menu_item(ui, TR(cmd_cut), .keys = UI_K_CUT, .disabled = !editable)) copy_selection(true);
            if (kit_menu_item(ui, TR(cmd_copy), .keys = UI_K_COPY)) copy_selection(false);
            if (kit_menu_item(ui, TR(cmd_paste), .keys = UI_K_PASTE, .disabled = !editable)) paste(ui);
            if (kit_menu_item(ui, TR(cmd_copy_reference), .keys = UI_K_COPY_REFERENCE)) copy_reference();
            kit_menu_separator(ui);
            if (kit_menu_item(ui, TR(editor_ask), .disabled = !has_selection())) ask_agent();
            if (kit_menu_item(ui, TR(cmd_comment), .keys = UI_K_COMMENT, .disabled = !editable)) toggle_comment();
        }
        if (FD.open) find_bar(ui, id);
    }
    if (!frame_idle && (r.pressed || want_focus)) { cui_request_component_focus(ui, id); want_focus = false; D.blink_t = cui_time(ui); }
    D.focused = cui_focused_id(ui) == id && (cui_window_focused(ui) || getenv("YCODE_SELFTEST_PIXEL") || getenv("YCODE_SELFTEST_FOCUS"));   /* hidden test windows have no focus */
    if (r.hovered) cui_set_cursor(ui, over_bar || over_hbar || over_control(ui, r.rect) ? CUI_CURSOR_ARROW : CUI_CURSOR_TEXT);
    D.area = r.rect;
    pointer(ui, r, over_bar || over_hbar || D.hbar_drag);
}

bool ui_editor_shows(void) { return D.text != NULL; }
/* the editor can show this file now: it is open, or parked (put away when another tab came to the front) */
/* the file's text as last read or saved, of the document open or parked for it: NULL none (a mapped one) */
const char *ui_editor_base(int64_t root, const char *path) {
    if (!path) return NULL;
    if (D.text && D.root == root && D.path && !strcmp(D.path, path)) return D.base;
    for (int i = 0; i < nparked; i++)
        if (parked[i].root == root && parked[i].path && !strcmp(parked[i].path, path)) return parked[i].base;
    return NULL;
}

#define FLAT_MAX (4u << 20)   /* larger: no live text for a preview (it shows the disk's) */
static uint64_t flat_serial;

static const char *doc_flat(ed_doc *d, size_t *len, uint64_t *key) {
    if (!d->text || d->map) return NULL;
    size_t n = yc_text_len(d->text);
    if (n > FLAT_MAX) return NULL;
    unsigned long v = d->hist ? yc_history_version(d->hist) : 0;
    if (!d->flat || d->flat_ver != v || d->flat_len != n) {
        free(d->flat);
        d->flat = yc_text_dup(d->text, 0, n);
        d->flat_len = n;
        d->flat_ver = v;
        d->flat_key = ++flat_serial | (1ull << 62);   /* apart from the file copies' versions */
    }
    *len = d->flat_len;
    *key = d->flat_key;
    return d->flat;
}

const char *ui_editor_live_text(int64_t root, const char *path, size_t *len, uint64_t *key) {
    if (!path) return NULL;
    for (int i = -1; i < YC_EDITORS; i++) {   /* this pane's editor first, then the others */
        ed_doc *d = i < 0 ? ed : &eds[i];
        if (d->text && d->root == root && d->path && !strcmp(d->path, path)) return doc_flat(d, len, key);
    }
    for (int i = 0; i < nparked; i++)
        if (parked[i].root == root && parked[i].path && !strcmp(parked[i].path, path)) return doc_flat(&parked[i], len, key);
    return NULL;
}

bool ui_editor_has(int64_t root, const char *path) {
    if (!path) return false;
    if (D.text && D.root == root && D.path && !strcmp(D.path, path)) return true;
    for (int i = 0; i < nparked; i++)
        if (parked[i].root == root && parked[i].path && !strcmp(parked[i].path, path)) return true;
    return false;
}
void ui_editor_focus_next(void) { want_focus = true; }

/* the caret's line and column (characters, from 1), what is selected, the line ending and the indent */
bool ui_editor_status(ui_doc_status *s) {
    memset(s, 0, sizeof *s);
    if (!D.text) return false;
    size_t line = yc_text_line_of(D.text, D.caret), ls = yc_text_line_start(D.text, line);
    char *head = yc_text_dup(D.text, ls, D.caret - ls);
    int col = 0;
    for (const unsigned char *p = (const unsigned char *)head; *p; p++) col += (*p & 0xC0) != 0x80;
    free(head);
    s->line = (int)line + 1;
    s->col = col + 1;
    s->selected = D.caret > D.anchor ? D.caret - D.anchor : D.anchor - D.caret;
    s->read_only = D.read_only || D.locked;
    s->can_lock = !D.read_only;   /* read only by its own state (too large): no switch */
    /* the line ending and the indent: worked out when the file opens (as Winc does), not on each key */
    static const yc_text *seen_text;
    static bool crlf;
    static int found;
    const yc_language *lang0 = D.path ? yc_syn_detect(D.path) : NULL;
    if (seen_text != D.text) {
        seen_text = D.text;
        size_t n = yc_text_lines(D.text), lines = n < 2000 ? n : 2000;
        crlf = false;
        for (size_t i = 0; i < lines && !crlf; i++) {
            size_t a = yc_text_line_start(D.text, i), b = yc_text_line_end(D.text, i);
            if (b > a && yc_text_byte(D.text, b - 1) == '\r') crlf = true;
        }
        found = yc_indent_detect(D.text);   /* else the language's unit (Winc's Document::indent) */
        if (!found) {
            const char *unit = lang0 && lang0->indent_unit ? lang0->indent_unit : "    ";
            size_t un = strlen(unit);
            found = unit[0] == '\t' ? -1 : (int)(un < 1 ? 1 : un > 8 ? 8 : un);
        }
    }
    s->crlf = crlf;
    s->tabs = found < 0;
    s->indent = found < 0 ? 4 : found;
    const yc_language *lang = D.path ? yc_syn_detect(D.path) : NULL;
    s->language = lang ? lang->name : TR(editor_plain_text);
    return true;
}

/* the open document's symbols, worked out again when its text changes; NULL with *n 0 when none */
const yc_symbol *ui_editor_symbols(int *n) {
    static yc_symbol *syms;
    static int count;
    static const yc_text *seen;
    static unsigned long version;
    static bool computed;   /* U3: worked out for (seen, version), even when it found none (syms NULL) */
    *n = 0;
    if (!D.text || yc_text_len(D.text) > (4u << 20)) return NULL;
    unsigned long v = D.hist ? yc_history_version(D.hist) : 0;
    if (seen != D.text || version != v || !computed) {
        computed = true;
        yc_symbols_free(syms, count);
        size_t len = yc_text_len(D.text);
        char *all = yc_text_dup(D.text, 0, len);
        count = yc_symbols(all, len, D.path ? yc_syn_detect(D.path) : NULL, &syms);
        free(all);
        seen = D.text;
        version = v;
    }
    *n = count;
    return syms;
}

/* the name at or just before the caret (the document's language's rule), its language and the path */
bool ui_editor_name_at_caret(char *out, size_t cap, const yc_language **lang, const char **path) {
    if (!D.text || !D.path) return false;
    const yc_language *l = yc_syn_detect(D.path);
    size_t line = yc_text_line_of(D.text, D.caret), ls = yc_text_line_start(D.text, line), le = yc_text_line_end(D.text, line);
    char *s = yc_text_dup(D.text, ls, le - ls);
    size_t a, b;
    bool ok = yc_syn_name_range(l, s, le - ls, D.caret - ls, &a, &b) && b - a < cap;
    if (ok) { memcpy(out, s + a, b - a); out[b - a] = 0; }
    free(s);
    if (lang) *lang = l;
    if (path) *path = D.path;
    return ok;
}

/* self test: the caret at a line and byte */
void ui_editor_test_caret(int line, int col) {
    if (!D.text || line < 0 || (size_t)line >= yc_text_lines(D.text)) return;
    D.caret = D.anchor = yc_text_line_start(D.text, (size_t)line) + (size_t)col;
}

/* self test: the view scrolled so line (from 0) is at the top; the lines pinned last frame, "a,b" */
void ui_editor_test_scroll(int line) { D.sy = (double)line * UI_CODE_LINE; }
/* self test: the caret brought into view on the next frame (as a key would) */
void ui_editor_test_reveal(void) { D.reveal = true; }
/* self test: the view, as last built: scrolled down and sideways, the text's width and height in
 * view, the primary caret's x (from the text's left edge); false no document */
bool ui_editor_test_view(double *sy, double *sx, float *text_w, float *view_h, float *caret_x) {
    if (!D.text || !D.ui) return false;
    *sy = D.sy;
    *sx = D.sx;
    *text_w = text_view_w(D.area, D.gutter);
    *view_h = D.area.h;
    *caret_x = x_in_line(D.ui, yc_text_line_of(D.text, D.caret), D.caret);
    return true;
}

/* split view's scroll sync (mdpreview.c), on this pane's editor: the line at the view's top, with
 * the part of it scrolled past (from 0; -1 no document); and the view moved to put a line there
 * (clamped when it is next built) */
double ui_editor_top_line(void) {
    if (!D.text || D.map) return -1;
    double r = D.sy / UI_CODE_LINE;
    long row = (long)floor(r);
    return (double)line_of_row(row) + (r - (double)row);
}

void ui_editor_scroll_line(double line) {
    if (!D.text || D.map || line < 0) return;
    size_t last = yc_text_lines(D.text) - 1, l = (size_t)line;
    if (l > last) l = last;
    D.sy = ((double)row_of(l) + (line - (double)(size_t)line)) * UI_CODE_LINE;
    D.last_sy = D.sy;   /* not a scroll the caret's slide follows */
}
const char *ui_editor_sticky(void) { return sticky_seen; }

void ui_editor_test_ask(void) { ask_agent(); }

/* a command from the palette, on the focused pane's document; false when there is none */
bool ui_editor_run(int what) {
    if (!D.text) return false;
    switch (what) {
    case ED_SAVE: save(); break;
    case ED_FIND: find_open(false); break;
    case ED_REPLACE: find_open(true); break;
    case ED_COMMENT: toggle_comment(); break;
    case ED_FOLD: fold_caret(true); break;
    case ED_UNFOLD: fold_caret(false); break;
    case ED_DEFINITION: ui_nav_find(D.ui, false); break;
    case ED_USAGES: ui_nav_find(D.ui, true); break;
    case ED_SELECT_NEXT: add_next_occurrence(); break;
    case ED_BOOKMARK: toggle_bookmark(); break;
    case ED_FORMAT: format_doc(); break;
    case ED_COPY_REFERENCE: copy_reference(); break;
    default: return false;
    }
    D.reveal = true;
    ui_editor_focus_next();
    return true;
}

/* self test: where the caret was drawn last frame and where it is going, y from the canvas top */
void ui_editor_caret_drawn(float *drawn, float *target) { *drawn = caret_drawn_y; *target = caret_target_y; }

/* self test: ⌥⌘[ or ⌥⌘] at the caret; rows on screen; the down arrow */
void ui_editor_test_fold(bool fold) { fold_caret(fold); fold_motion_end(); }   /* at once, as the tests expect */
/* self test: a fold as ⌥⌘[ makes it, moving; whether one is moving */
void ui_editor_test_fold_moving(bool fold) { fold_caret(fold); }
bool ui_editor_test_fold_motion(void) { return D.fm.on; }
int ui_editor_rows(void) { return D.text ? (int)rows_total() : 0; }
void ui_editor_test_down(cui_ctx *ui) { ed_action a = { CUI_KEY_DOWN, false, false, false, NULL, 0 }; apply_all(ui, &a, -1); }

/* self test: carets added below (n), text typed at all; ⌘D times, then text; undo */
void ui_editor_test_carets_below(cui_ctx *ui, int n) { for (int i = 0; i < n; i++) add_cursor_vertical(ui, 1); }
void ui_editor_test_select_next(int times) { for (int i = 0; i < times; i++) add_next_occurrence(); }
void ui_editor_test_type(cui_ctx *ui, const char *s) { ed_action a = { 0, false, false, false, s, strlen(s) }; apply_all(ui, &a, YC_EDIT_TYPING); }
void ui_editor_test_undo_one(void) { D.nex = 0; undo(false); }
int ui_editor_carets(void) { return D.text ? 1 + D.nex : 0; }

/* self test: ⌘/ on the caret's line; the bracket pair at the caret (-1 none) */
void ui_editor_test_comment(void) { if (D.text) toggle_comment(); }
bool ui_editor_test_bracket(long *a, long *b) {
    size_t x, y;
    if (!D.text || !matching_bracket(&x, &y)) return false;
    *a = (long)x;
    *b = (long)y;
    return true;
}

/* the whole text, malloc'd; NULL with no document */
char *ui_editor_text(size_t *n) {
    if (!D.text) return NULL;
    *n = yc_text_len(D.text);
    return yc_text_dup(D.text, 0, *n);
}

int ui_editor_caret_line(void) { return D.text ? (int)yc_text_line_of(D.text, D.caret) : -1; }

void ui_editor_toggle_lock(void) { if (D.text && !D.read_only) D.locked = !D.locked; }
bool ui_editor_focused(void) { return D.text && D.focused; }
int ui_editor_caret_paints(void) { return caret_paints; }
/* self test: a selection from (line, column) to (line, column), from 0 */
void ui_editor_test_select(int l0, int c0, int l1, int c1) {
    if (!D.text) return;
    D.anchor = yc_text_line_start(D.text, (size_t)l0) + (size_t)c0;
    D.caret = yc_text_line_start(D.text, (size_t)l1) + (size_t)c1;
}
/* self test: the middle of a line's fold arrow, in the window; false when the line is not on screen */
bool ui_editor_test_fold_point(int line, float *x, float *y) {
    if (!D.text || line < 0 || (size_t)line >= yc_text_lines(D.text) || hiding((size_t)line) >= 0) return false;
    *x = D.area.x + D.gutter - UI_GUTTER_PADDING / 2;
    *y = (float)(D.area.y + (double)row_of((size_t)line) * UI_CODE_LINE - D.sy + UI_CODE_LINE / 2);
    return *y > D.area.y && *y < D.area.y + D.area.h;
}
int ui_editor_lines(void) { return D.text ? (int)yc_text_lines(D.text) : 0; }

/* the first line in view, for the self test */
void ui_editor_first_line(char *out, size_t cap) {
    out[0] = 0;
    if (!D.text || !cap) return;
    size_t line = line_of_row((long)(D.sy / UI_CODE_LINE)), s = yc_text_line_start(D.text, line), e = yc_text_line_end(D.text, line);
    size_t n = e - s < cap - 1 ? e - s : cap - 1;
    out[yc_text_read(D.text, s, n, out)] = 0;
}

/* for the self test: the open text holds s, and undoing the last step takes it out again (then redone) */
bool ui_editor_has_text(const char *s) {
    if (!D.text) return false;
    char *all = yc_text_dup(D.text, 0, yc_text_len(D.text));
    bool in = strstr(all, s) != NULL;
    free(all);
    if (!in) return false;
    size_t a, c;
    long long origin = 0;
    if (!yc_history_undo(D.hist, D.text, &a, &c, &origin) || origin != DISK_ORIGIN) return false;
    all = yc_text_dup(D.text, 0, yc_text_len(D.text));
    bool gone = strstr(all, s) == NULL;
    free(all);
    yc_history_redo(D.hist, D.text, &a, &c, &origin);
    return gone;
}

/* for the self test: find, replace every match, report how many were found and remain */
/* self test: the find bar open on a query, its filter on or off */
void ui_editor_test_filter(const char *q, bool only) {
    find_open(false);
    snprintf(FD.query, sizeof FD.query, "%s", q);
    FD.only = only;
    find_update();
}

void ui_editor_test_find(const char *q, const char *repl, int *found, int *left) {
    find_open(true);
    snprintf(FD.query, sizeof FD.query, "%s", q);
    snprintf(FD.repl, sizeof FD.repl, "%s", repl);
    FD.flags = getenv("YCODE_SELFTEST_FIND_REGEX") ? YC_SEARCH_REGEX : 0;   /* the toggles a test sets */
    find_update();
    *found = FD.n;
    replace_all();
    *left = FD.n;
}

void ui_editor_test_undo(void) { if (D.text) undo(false); }

/* self test: the selection is exactly s */
bool ui_editor_selection_is(const char *s) {
    if (!D.text || D.caret == D.anchor) return false;
    size_t a = D.caret < D.anchor ? D.caret : D.anchor, b = D.caret < D.anchor ? D.anchor : D.caret;
    char *sel = yc_text_dup(D.text, a, b - a);
    bool same = !strcmp(sel, s);
    free(sel);
    return same;
}

bool ui_editor_contains(const char *s) {
    if (!D.text) return false;
    char *all = yc_text_dup(D.text, 0, yc_text_len(D.text));
    bool in = strstr(all, s) != NULL;
    free(all);
    return in;
}

/* for the self test: type text at the end of line `line` and save */
/* self test (A3): the park area this small; an edit typed at a line's end, not saved */
int ui_editor_test_park_max(int n) {
    park_max = n < 0 ? 0 : n > MAX_PARKED ? MAX_PARKED : n;
    int d = parked_dropped;
    parked_dropped = 0;
    return d;
}
void ui_editor_test_insert(int line, const char *text) {
    if (!D.text) return;
    move_to(line_end_at((size_t)line), false);
    insert(text, strlen(text), YC_EDIT_TYPING);
}

void ui_editor_test_edit(int line, const char *text) {
    if (!D.text) return;
    move_to(line_end_at((size_t)line), false);
    insert(text, strlen(text), YC_EDIT_TYPING);
    save();
}

/* EV_FORMATTED: the formatter's text becomes the document's, as one edit (undo goes back) */
void ui_editor_formatted(int64_t root, int seq, const char *path, const char *text, const char *err) {
    ed_doc *was = ed;
    for (int i = 0; i < YC_EDITORS; i++) {
        ed = &eds[i];
        if (!D.text || !seq || D.format_seq != seq || D.root != root || !D.path || !path || strcmp(D.path, path)) continue;
        D.format_seq = 0;
        if (!text) { yc_replace(&M.toast_text, err ? err : TR(editor_format_failed)); M.toast_tone = err && !strncmp(err, YC_T("core-no-formatter"), strlen(YC_T("core-no-formatter"))) ? 0 : 2;
 }
        else if (yc_history_version(D.hist) != D.format_ver) { yc_replace(&M.toast_text, TR(editor_format_stale)); M.toast_tone = 0; }
        else {
            size_t a, b;
            if (!yc_sync_apply(D.text, D.hist, text, strlen(text), 0, D.ui ? cui_time(D.ui) : 0, &D.anchor, &D.caret, &a, &b)) {
                yc_replace(&M.toast_text, TR(editor_formatted_already));

                M.toast_tone = 0;
            }
        }
    }
    ed = was;
}

/* the open document's bookmarks (lines from 0, in order), for the bookmarks list */
int ui_editor_bookmarks(const size_t **lines) {
    *lines = D.bm ? D.bm->lines : NULL;
    return D.text && D.bm ? D.bm->n : 0;
}

/* a line's text, its indent left out, for a list (cut to fit) */
void ui_editor_line_text(size_t line, char *out, size_t cap) {
    out[0] = 0;
    if (!D.text || !cap) return;
    size_t a = yc_text_line_start(D.text, line), b = yc_text_line_end(D.text, line);
    while (a < b && (yc_text_byte(D.text, a) == ' ' || yc_text_byte(D.text, a) == '\t')) a++;
    size_t n = yc_text_read(D.text, a, b - a < cap - 1 ? b - a : cap - 1, out);
    while (n && (out[n - 1] == '\r' || out[n - 1] == ' ')) n--;
    out[n] = 0;
}

/* self test: the context menu was built this frame or the last */
bool ui_editor_test_menu_open(cui_ctx *ui) { return menu_frame && menu_frame + 1 >= cui_frame_count(ui); }

/* self test: the caret to a line (from 0) and a bookmark toggled there */
bool ui_editor_test_bookmark(size_t line) { if (!D.text) return false; D.anchor = D.caret = yc_text_line_start(D.text, line); toggle_bookmark(); return line_bookmarked(); }
void ui_editor_test_format(void) { format_doc(); }
