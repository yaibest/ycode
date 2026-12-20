/* The text of a document being edited: a piece table in a balanced tree.
 *
 * The pieces point into the original text (which may be a mapped file the
 * caller keeps alive) or into append-only blocks of inserted text; each tree
 * node sums the bytes and line breaks below it, so an edit, offset to line
 * and line to offset are O(log n). The original is cut into pieces of at most
 * 64 KB when it is loaded, so finding the n-th line break reads at most that
 * much, and a 1 GB file needs no full line index. A clone shares the bytes
 * (they never move) and copies only the tree: hand it to another thread to
 * save while editing goes on.
 *
 * Positions are byte offsets (UTF-8). Only '\n' breaks lines here; CRLF
 * files keep their '\r' at the line's end and the editor hides it.
 *
 * The idea of a piece table with summed line breaks for big files is Winc's
 * (https://github.com/DEEIX-AI/Winc, crates/winc-editor/src/document/large.rs,
 * Apache-2.0); this tree is ycode's own. */
#ifndef YB_TEXT_H
#define YB_TEXT_H

#include <stdbool.h>
#include <stddef.h>

typedef struct yb_text yb_text;

/* borrow: the caller keeps data alive and unchanged as long as the text and
 * its clones live (a mapped file); otherwise it is copied. */
yb_text *yb_text_new(const char *data, size_t len, bool borrow);
yb_text *yb_text_clone(const yb_text *t);
void yb_text_free(yb_text *t);

size_t yb_text_len(const yb_text *t);                          /* bytes */
size_t yb_text_lines(const yb_text *t);                        /* line breaks + 1 */
size_t yb_text_line_start(const yb_text *t, size_t line);      /* byte offset; past the last line: the length */
size_t yb_text_line_end(const yb_text *t, size_t line);        /* where the line's '\n' is, or the length */
size_t yb_text_line_of(const yb_text *t, size_t offset);       /* the line holding byte `offset` */
size_t yb_text_read(const yb_text *t, size_t at, size_t n, char *out);   /* copies up to n bytes from `at`; returns how many */
char *yb_text_dup(const yb_text *t, size_t at, size_t n);      /* malloc'd, NUL-terminated */
int yb_text_byte(const yb_text *t, size_t at);                 /* -1 past the end */

/* Replaces bytes [at, at + del) with ins[0..n); clamps at the end. */
void yb_text_replace(yb_text *t, size_t at, size_t del, const char *ins, size_t n);

/* Told of every replace before it happens (the text still the old one), whatever made it: typing,
 * undo, a sync. One listener a text; clones have none. NULL fn: none. */
typedef void (*yb_text_listener)(void *user, const yb_text *t, size_t at, size_t del, size_t ins_lines);
void yb_text_listen(yb_text *t, yb_text_listener fn, void *user);

/* Each piece in order, as (bytes, length); stop by returning false. */
typedef bool (*yb_text_piece_fn)(void *user, const char *bytes, size_t len);
void yb_text_each(const yb_text *t, size_t at, size_t n, yb_text_piece_fn fn, void *user);

/* ---- undo (history.c) ---- */

/* An edit: `removed` bytes at `at` were replaced by `inserted`. */
typedef struct { size_t at; char *removed; size_t nremoved; char *inserted; size_t ninserted; } yb_edit;

typedef struct yb_history yb_history;
enum { YB_EDIT_OTHER = 0, YB_EDIT_TYPING, YB_EDIT_DELETING };   /* what a transaction is, for merging */

yb_history *yb_history_new(void);
void yb_history_free(yb_history *h);
/* A transaction: begin, any number of replaces, commit. Selections are the
 * editor's, kept to put the caret back on undo (anchor and caret as byte
 * offsets of the main selection). Typing or deleting in a row within a
 * second merges into the transaction before. `origin` names where it came
 * from (0 the user, else e.g. an agent's thread id) and is never merged
 * across. */
void yb_history_begin(yb_history *h, size_t anchor, size_t caret);
void yb_history_replace(yb_history *h, yb_text *t, size_t at, size_t del, const char *ins, size_t n);
void yb_history_commit(yb_history *h, size_t anchor, size_t caret, int kind, long long origin, double now);
/* Undo or redo the last transaction on t; false when there is none. The
 * selection to restore comes back in anchor and caret. */
bool yb_history_undo(yb_history *h, yb_text *t, size_t *anchor, size_t *caret, long long *origin);
bool yb_history_redo(yb_history *h, yb_text *t, size_t *anchor, size_t *caret, long long *origin);
bool yb_history_can_undo(const yb_history *h);
bool yb_history_can_redo(const yb_history *h);
unsigned long yb_history_version(const yb_history *h);         /* bumps on every change, for "saved" marks */

/* ---- bookmarks (bookmarks.c) ---- */

/* A document's bookmarked lines (from 0), sorted, no repeats; they follow edits. */
typedef struct { size_t *lines; int n, cap; } yb_bookmarks;
bool yb_bookmarks_has(const yb_bookmarks *b, size_t line);
bool yb_bookmarks_toggle(yb_bookmarks *b, size_t line);   /* returns whether the line has one now */
void yb_bookmarks_set(yb_bookmarks *b, size_t line, bool on);
/* the first after `line`, else the first; the last before it, else the last; false when there are none */
bool yb_bookmarks_next(const yb_bookmarks *b, size_t line, size_t *out);
bool yb_bookmarks_prev(const yb_bookmarks *b, size_t line, size_t *out);
/* an edit replaced lines start_line..end_line (before it; whole_lines: from a line's start to a later
 * line's start) and changed the line count by delta: bookmarks on removed lines go, later ones move */
void yb_bookmarks_edit(yb_bookmarks *b, size_t start_line, size_t end_line, long long delta, bool whole_lines);
/* the listener for yb_text_listen, user the yb_bookmarks */
void yb_bookmarks_follow(void *user, const yb_text *t, size_t at, size_t del, size_t ins_lines);
void yb_bookmarks_free(yb_bookmarks *b);

/* the indent of the first lines (indent.c): n spaces, -1 tabs, 0 when it cannot tell */
int yb_indent_detect(const yb_text *t);

#endif
