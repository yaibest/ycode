/* A thread's items as the core sends them to a client (research/ycode-异步资源设计.html 4, step 5):
 *
 * - RK_ITEMS' data is the index: a fixed size entry per item (yc_index_entry), enough to lay the
 *   conversation out with estimated heights and to know which items a page holds, without their text.
 * - RK_PAGE's data is YC_PAGE_ITEMS items' content, read when the client shows them.
 * - A tool's output longer than YC_OUT_KEEP goes as its head, a line saying how much is left out, and
 *   its tail (yc_out_cut); the whole of it is RK_TOOLOUT, asked for when the card is opened.
 *
 * Both sides use these, so they are below them (proto); the readers are bounded and never trust
 * the lengths they read (fuzz_wire). */
#ifndef YC_PROTO_ITEMS_H
#define YC_PROTO_ITEMS_H

#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_PAGE_ITEMS 64        /* items per page: page n holds the items at index n*64 .. n*64+63 */
#define YC_OUT_HEAD 2048        /* bytes of a long output's start kept */
#define YC_OUT_TAIL 2048        /* and of its end */
#define YC_OUT_KEEP (YC_OUT_HEAD + YC_OUT_TAIL + 1024)   /* outputs up to this long go whole */
#define YC_INDEX_ENTRY 32       /* bytes of an index entry */

typedef struct {
    int seq, kind, status, resolved;
    uint64_t ver;               /* the items' version when it last changed (0: as read from the database) */
    uint32_t text_len, lines;   /* its text's bytes and newlines: for a height before it is measured */
    uint32_t out_full;          /* its output's length when what goes is cut (yc_out_cut), else 0 */
} yc_index_entry;

/* An IT_USER's resolved, when the list of work woke its turn and nothing else did (plan 30: accounts of its items, or what still waits for the one that
 * keeps it): how many came, and what became of them in that turn. 0: a person's message, another conversation's. The window folds such turns into a line */
typedef struct {
    bool woke;
    bool says;                      /* what was written in it is for the person: it asks, left one undecided, or did not end well */
    int came, passed, back, off;    /* back: returned, begun anew; off: dropped. 127 of each at most */
} yc_woke;
int yc_woke_put(const yc_woke *w);
yc_woke yc_woke_get(int resolved);  /* whatever the number is */

/* a page's item: the entry, then its strings (NULL: none), pointing into the page's data */
typedef struct {
    yc_index_entry e;
    const char *text, *title, *input, *output, *detail;   /* detail: a tool's (core/agent/tooldetail.h), JSON */
    uint32_t text_n;
} yc_page_item;

/* s (n bytes) cut to its head, a line with how much is left out, and its tail, on UTF-8 and line
 * boundaries where they are near: malloc'd. NULL when it is not longer than YC_OUT_KEEP. */
char *yc_out_cut(const char *s, size_t n);

void yc_index_put(yb_buf *b, const yc_index_entry *e);
/* entry i of an index of n bytes; false past its end */
bool yc_index_get(const char *data, size_t n, int i, yc_index_entry *e);
static inline int yc_index_count(size_t n) { return (int)(n / YC_INDEX_ENTRY); }

/* an item into a page; the strings may be NULL, and text has text_n bytes */
void yc_page_put(yb_buf *b, const yc_index_entry *e, const char *text, size_t text_n, const char *title, const char *input, const char *output,
                 const char *detail);
/* the next item of a page from *at (an offset into its n bytes); false at its end or where it is
 * not well formed */
bool yc_page_next(const char *data, size_t n, size_t *at, yc_page_item *it);

/* A turn waiting for review (research/ycode-界面形态.html 4.6): what it changed, between its two
 * checkpoints. The core keeps it in the thread's row and sends it in EV_SUMMARY's s4, as text:
 * "turn files added removed". Cleared when its changes are opened (CMD_REVIEWED) or a turn starts. */
typedef struct { int turn, files, added, removed, problems; } yc_review;   /* problems: new in the turn (lint step 3) */
#define YC_REVIEW_TEXT 64
void yc_review_put(char *out, size_t cap, const yc_review *r);   /* "" when r is none (turn 0) */
bool yc_review_get(const char *s, yc_review *r);   /* false (r zeroed): NULL, empty, or not four counts with a turn above 0 (a fifth,
                                                   * the problems, may follow); after a newline the problems' list (yc_review_list) */
const char *yc_review_list(const char *s);         /* the list after the counts' line ("" none): "path \t line \t rule \t level \t arg \t code" a line */
#define YC_REVIEW_LIST_MAX 20                      /* new problems listed; past them only counted */

/* lines and bytes of a text, for its entry */
uint32_t yc_count_lines(const char *s, size_t n);

#endif
