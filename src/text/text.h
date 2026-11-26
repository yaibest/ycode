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
#ifndef YC_TEXT_H
#define YC_TEXT_H

#include <stdbool.h>
#include <stddef.h>

typedef struct yc_text yc_text;

/* borrow: the caller keeps data alive and unchanged as long as the text and
 * its clones live (a mapped file); otherwise it is copied. */
yc_text *yc_text_new(const char *data, size_t len, bool borrow);
yc_text *yc_text_clone(const yc_text *t);
void yc_text_free(yc_text *t);

size_t yc_text_len(const yc_text *t);                          /* bytes */
size_t yc_text_lines(const yc_text *t);                        /* line breaks + 1 */
size_t yc_text_line_start(const yc_text *t, size_t line);      /* byte offset; past the last line: the length */
size_t yc_text_line_end(const yc_text *t, size_t line);        /* where the line's '\n' is, or the length */
size_t yc_text_line_of(const yc_text *t, size_t offset);       /* the line holding byte `offset` */
size_t yc_text_read(const yc_text *t, size_t at, size_t n, char *out);   /* copies up to n bytes from `at`; returns how many */
char *yc_text_dup(const yc_text *t, size_t at, size_t n);      /* malloc'd, NUL-terminated */
int yc_text_byte(const yc_text *t, size_t at);                 /* -1 past the end */

/* Replaces bytes [at, at + del) with ins[0..n); clamps at the end. */
void yc_text_replace(yc_text *t, size_t at, size_t del, const char *ins, size_t n);

/* Told of every replace before it happens (the text still the old one), whatever made it: typing,
 * undo, a sync. One listener a text; clones have none. NULL fn: none. */
typedef void (*yc_text_listener)(void *user, const yc_text *t, size_t at, size_t del, size_t ins_lines);
void yc_text_listen(yc_text *t, yc_text_listener fn, void *user);

/* Each piece in order, as (bytes, length); stop by returning false. */
typedef bool (*yc_text_piece_fn)(void *user, const char *bytes, size_t len);
void yc_text_each(const yc_text *t, size_t at, size_t n, yc_text_piece_fn fn, void *user);

/* ---- undo (history.c) ---- */

/* An edit: `removed` bytes at `at` were replaced by `inserted`. */
typedef struct { size_t at; char *removed; size_t nremoved; char *inserted; size_t ninserted; } yc_edit;

typedef struct yc_history yc_history;
enum { YC_EDIT_OTHER = 0, YC_EDIT_TYPING, YC_EDIT_DELETING };   /* what a transaction is, for merging */

yc_history *yc_history_new(void);
void yc_history_free(yc_history *h);
/* A transaction: begin, any number of replaces, commit. Selections are the
 * editor's, kept to put the caret back on undo (anchor and caret as byte
 * offsets of the main selection). Typing or deleting in a row within a
 * second merges into the transaction before. `origin` names where it came
 * from (0 the user, else e.g. an agent's thread id) and is never merged
 * across. */
void yc_history_begin(yc_history *h, size_t anchor, size_t caret);
void yc_history_replace(yc_history *h, yc_text *t, size_t at, size_t del, const char *ins, size_t n);
void yc_history_commit(yc_history *h, size_t anchor, size_t caret, int kind, long long origin, double now);
/* Undo or redo the last transaction on t; false when there is none. The
 * selection to restore comes back in anchor and caret. */
bool yc_history_undo(yc_history *h, yc_text *t, size_t *anchor, size_t *caret, long long *origin);
bool yc_history_redo(yc_history *h, yc_text *t, size_t *anchor, size_t *caret, long long *origin);
bool yc_history_can_undo(const yc_history *h);
bool yc_history_can_redo(const yc_history *h);
unsigned long yc_history_version(const yc_history *h);         /* bumps on every change, for "saved" marks */

/* ---- bookmarks (bookmarks.c) ---- */

/* A document's bookmarked lines (from 0), sorted, no repeats; they follow edits. */
typedef struct { size_t *lines; int n, cap; } yc_bookmarks;
bool yc_bookmarks_has(const yc_bookmarks *b, size_t line);
bool yc_bookmarks_toggle(yc_bookmarks *b, size_t line);   /* returns whether the line has one now */
void yc_bookmarks_set(yc_bookmarks *b, size_t line, bool on);
/* the first after `line`, else the first; the last before it, else the last; false when there are none */
bool yc_bookmarks_next(const yc_bookmarks *b, size_t line, size_t *out);
bool yc_bookmarks_prev(const yc_bookmarks *b, size_t line, size_t *out);
/* an edit replaced lines start_line..end_line (before it; whole_lines: from a line's start to a later
 * line's start) and changed the line count by delta: bookmarks on removed lines go, later ones move */
void yc_bookmarks_edit(yc_bookmarks *b, size_t start_line, size_t end_line, long long delta, bool whole_lines);
/* the listener for yc_text_listen, user the yc_bookmarks */
void yc_bookmarks_follow(void *user, const yc_text *t, size_t at, size_t del, size_t ins_lines);
void yc_bookmarks_free(yc_bookmarks *b);

/* the indent of the first lines (indent.c): n spaces, -1 tabs, 0 when it cannot tell */
int yc_indent_detect(const yc_text *t);

#endif
