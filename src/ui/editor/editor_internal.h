/* The editor's pieces (editor.c, find.c, fold.c, park.c, edmenu.c): the document type, the pane's current
 * document (D), the find state, and what one piece uses of another. Only the editor's files include it. */
#ifndef YC_EDITOR_INTERNAL_H
#define YC_EDITOR_INTERNAL_H

#include "syntax/lint.h"
#include "syntax/suggest.h"

#include "text/searchmatch.h"
#include "os/filemap.h"
#include "os/wake.h"
#include "syntax/syntax.h"
#include "syntax/symbols.h"
#include "syntax/scopes.h"
#include "text/text.h"
#include "client/res.h"
#include "ui/ui_internal.h"
#include <math.h>
#include <stdio.h>
#include <sys/stat.h>
#include <uv.h>
#undef small   /* (Windows: uv.h brings windows.h, whose rpcndr.h defines small; kit's .small option needs the word) */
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
/* the find bar of a document (find.c): its query, toggles and matches. Each document its own (U12): two panes that
 * show two files with their bars open no longer search each other's again every frame */
typedef struct {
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
    /* U12: a large text's search out on the analysis thread (pend_gen 0: none); the matches above shown till it is back */
    unsigned long pend_gen, pend_ver, edit_ver;
    const yc_text *pend_text;
    char pend_q[256];
    int pend_flags;
    double edit_at;                /* when its text last changed (a search waits FIND_SETTLE after typing) */
} ed_fd_state;

/* the words of a document, for word completion (complete.c): sorted, each with its count */
typedef struct { char *blob; uint32_t *off, *count; int n; } ed_words;
#define ED_WANT_WORDS 0x100u   /* in the analysis's lint flags: the words too (the setting editor.wordComplete) */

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
    bool generated;                /* P5a: a file ycode writes again (a bot home's AGENTS.md, CLAUDE.md): read only, said so */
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
    double sy_slack;               /* temporary room past the last line after folding near the bottom (ratchets down on scroll) */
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
    bool theirs_restored;          /* theirs: the disk changed after the backup that was restored (not while open) */
    size_t pulse_first, pulse_last; /* lines that changed on disk, tinted for a moment */
    kit_clock pulse;
    cui_rect area;                 /* the canvas last frame */
    float gutter, cw;
    cui_ctx *ui;
    /* the file's blocks (scopes.h), worked out again when the text changes; none for a large file */
    yc_fold *blk;
    int nblk;
    const void *blk_text;
    unsigned long blk_version;
    unsigned blk_lint;            /* the lint flags its problems were worked out with (the hints setting changed: again) */
    ed_words words;               /* with the blocks, when word completion is on */
    char ghost[128];              /* word completion: the rest of the word shown after the caret this frame, "" none */
    size_t ghost_off;             /* Esc put it away with the caret here (+1), 0 none */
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
    /* U12: the analysis thread's (analysis.c): this document's id (0 none yet), the version a job is out for (0 none),
     * when its text last changed; its symbols (the outline) for syms_ver of syms_text */
    uint64_t uid;
    unsigned long an_pending, seen_ver;
    double edit_at;
    yc_symbol *syms;
    int nsyms;
    unsigned long syms_ver;
    const void *syms_text;
    bool syms_done;
    yc_problem *probs;                 /* lint step 1: its problems (syntax/lint.c) with its blocks, by line; NULL none */
    int nprobs;
    ed_fd_state fd;                    /* its find bar (FD) */
    struct fold_motion {               /* a block folding or unfolding (Winc's fold animation, 160 ms) */
        bool on, folding;
        int line, k;                   /* the fold's first line; the lines it hides */
        double t0;
    } fm;
} ed_doc;

#define YC_EDITORS 4                   /* panes that show files at once */
#define D (*ed)





/* the pieces' constants */
#define FOLD_MOTION 0.16
#define SEARCH_W 488.0f            /* the find bar (Winc's SEARCH_WIDTH) */
#define MAX_MATCHES 20000
#define FIND_B 24.0f               /* BUTTON_SMALL */
#define FIND_TOGGLE 26.0f          /* TOGGLE_W */
#define KEPT_MARKS 64
#define MAX_PARKED 32
#define PARK_CLEAN_MAX (8u << 20)
#define PARK_BYTES_MAX ((size_t)256 << 20)   /* the texts of all parked documents: over it, one goes as above */
#define DISK_ORIGIN (-1)           /* the origin of edits that came from the file changing on disk */
#define PULSE 0.6f                 /* seconds the lines changed on disk stay tinted (Winc's DIFF_PULSE) */

typedef struct { int key; bool shift, alt, cmd; const char *text; size_t n; } ed_action;   /* a key or text, done at each caret */

/* ---- the analysis thread (analysis.c, U12) ---- */
#define AN_INLINE (64u << 10)   /* texts this small: worked out at once on the UI thread (about a tenth of a ms) */
#define AN_SETTLE 0.3           /* a larger one: after its text has not changed for this long (the old result shown meanwhile) */
typedef struct { uint64_t uid; unsigned long ver; bool has_find; unsigned long find_gen; size_t *at, *len, *rows; int nfind, nrows;
                 bool has_blocks, has_syms; yc_fold *blk; int nblk; yc_symbol *syms; int nsyms;
                 yc_problem *probs; int nprobs; ed_words words; } ed_an_result;   /* probs, words: with the blocks */
#define ED_PROBLEMS 256   /* problems kept a document (lint); past them the rest not shown */
int ed_lint(const char *text, size_t n, const yc_language *lang, const char *path, unsigned flags, yc_problem **out);
const char *ed_problem_text(const yc_problem *pr);   /* editor.c: what it says */
/* fold.c: D's problems as shown, by line; borrowed: fetched again at each use, never kept in a variable that lives
 * past an ed_an_collect (it frees D.probs) or the end of the frame (a drain frees RK_PROBLEMS' old version) */
const yc_problem *ed_problems(int *n);
void ed_words_build(const char *text, size_t n, ed_words *w);   /* complete.c (any thread) */
void ed_words_free(ed_words *w);
const char *ed_words_best(const ed_words *w, const char *prefix, size_t pn);
void ed_complete_frame(void);                  /* D.ghost for this frame */
bool ed_complete_key(cui_ctx *ui, int key);    /* Tab takes the ghost, Esc puts it away */
int ed_rename_in_block(void);                  /* F2: the uses of the name at the caret in its block, selected; how many */
/* the completion list (suggest.c): after typing; Ctrl+Space; a command closes it; its keys while it shows; each frame */
void ed_suggest_typed(void);
void ed_suggest_manual(void);
void ed_suggest_cancel(void);
bool ed_suggest_key(cui_ctx *ui, int key, int mods);
void ed_suggest_frame(cui_ctx *ui);
bool ed_suggest_shown(void);
cui_rect ed_text_rect(cui_ctx *ui, size_t at);   /* editor.c: where the byte at is drawn (window coordinates) */
/* links.c: the link at a byte; Cmd+click and F12 follow it; each frame an anchor waiting for this document */
bool ed_link_at(size_t at, yc_link *out, size_t *line_start);
bool ed_follow_link(cui_ctx *ui, size_t at);
void ed_links_frame(void);
/* typing.c: a typed text (a bracket's pair), Return, Backspace in an empty pair, Tab over lines, ⇧⌥A, the indent unit */
void ed_type_text(const char *s, size_t n, int kind);
void ed_newline(void);
bool ed_delete_pair(void);
bool ed_indent_lines(bool out);
void ed_block_comment(void);
void ed_indent_unit(char *out, size_t cap);
void ed_selected_lines(size_t *first, size_t *last);   /* editor.c */
void ed_edit_keep(size_t at, size_t del, const char *s, size_t n);   /* an edit in the open history step, the carets kept */
/* blame.c: the caret line's blame text ("author, when · summary"), false none */
bool ed_blame_text(size_t ln, char *out, size_t cap);
bool ed_fix_problems(void);    /* edmenu.c: the problems into the composer of the folder's thread (not sent) */   /* analysis.c: sorted by line */
/* text is taken (freed by the analysis); false: no thread (it was freed: work it out inline) */
bool ed_an_submit(uint64_t uid, unsigned long ver, char *text, size_t n, const yc_language *lang, const yc_language *sym_lang,
                  bool blocks, bool syms, const char *path, unsigned lint_flags);
bool ed_an_find(uint64_t uid, unsigned long ver, char *text, size_t n, struct yc_search_pat *pat, unsigned long gen);   /* U12: owns text, pat (freed when false) */
uint64_t ed_doc_uid(void);            /* fold.c: D's id for the analysis thread (given the first time) */
#define FIND_SETTLE 0.15              /* a large text's search: this long after its text last changed (at once for a new query) */
bool ed_an_take(ed_an_result *out);   /* a finished result, the UI thread's to keep or free */
void ed_an_result_free(ed_an_result *r);
long ed_an_runs(void);
void ed_an_collect(void);             /* fold.c: finished results given to their documents */
void ed_an_want(bool syms);           /* fold.c: the current document's analysis up to date, or asked for */

extern ed_doc eds[YC_EDITORS];
extern ed_doc *ed;
#define FD (D.fd)   /* the current document's find bar */
extern long ed_find_runs;   /* searches run (the self test reads it) */
extern ed_doc parked[MAX_PARKED];
extern int nparked;
extern int park_max;
extern int parked_dropped;

void find_clear(void);
void find_update(void);
void find_update_frame(void);   /* each frame: a large text searched on the analysis thread (U12) */
void find_step(int dir);
void find_open(bool replace);
void close_doc(void);
bool dirty(void);
void put_away(void);
int doc_sync(int64_t root, const char *path, int prio);
void backup_tick(double now);
void disk_bar(cui_ctx *ui);   /* editor.c: D's conflict with the disk (D.theirs), if any */
size_t line_end_at(size_t line);
void move_to(size_t at, bool extend);
int find_block(int start);
void refresh_blocks(void);
bool filtering(void);
long row_of(size_t line);
size_t line_of_row(long row);
size_t rows_total(void);
int hiding(size_t line);
int fold_at(int start);
void unfold_around(size_t line);
void fold_motion_end(void);
void toggle_fold(int line);
void fold_caret(bool fold);
void folds_edited(size_t l0, size_t l1, long delta);
size_t sel_from(void);
size_t sel_to(void);
void replace(size_t at, size_t del, const char *s, size_t n, int kind);
void insert(const char *s, size_t n, int kind);
void save(void);
void undo(bool redo);
void apply_all(cui_ctx *ui, const ed_action *a, int kind);
void replace_all(void);
void find_bar(cui_ctx *ui, cui_id editor_id);
void paste(cui_ctx *ui);
void copy_reference(void);
bool line_bookmarked(void);
void toggle_bookmark(void);
void format_doc(void);
void ask_agent(void);

#endif
