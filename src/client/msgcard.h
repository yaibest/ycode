/* J60 (docs/design/roles/chain.md): the cards of a message one thread sent another, as the core keeps them in the user
 * item's input ({"kind", "thread", "work", "title", "role", "agent", "model", "effort", "end", "secs", "used", "size", "files",
 * "worktree", "branch", "cmd", "since", "ended", "body_at", "body_len", "cut", "dirty", "ahead", "git_late"}). Pure: no CUI, no files; tests/fuzz/fuzz_msgcard.c. The
 * input is read back from the database, so it is taken as outside input: every string cut to its field (at a whole UTF-8
 * character), a body outside the text read as none. */
#ifndef YC_CLIENT_MSGCARD_H
#define YC_CLIENT_MSGCARD_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_CARDS_MAX 8          /* cards in one message (the core merges at most REPORT_MERGE): more are not read */
#define YC_CARDS_JSON_MAX (64u << 10)   /* a longer input is not read (no cards: drawn as text) */

typedef struct yc_card_view {
    char kind[12];               /* "report", "task", "more", "taken"; another is kept as it is (drawn as a report) */
    int64_t thread;              /* the thread it comes from, 0 not said */
    int64_t work;                /* the item of the list of work it is the account of (plan 30), 0 none */
    char title[128], role[48], agent[64], model[64], effort[24];
    char end[12];                /* a report's: "done", "error", "stopped", "waiting", "late" (out of time); "" none */
    int secs, used, size, files; /* -1 not said */
    char worktree[256], branch[128];
    char cmd[244];               /* a background task's end ("ended"): the start of its command; "" not one */
    int64_t ended;               /* Unix seconds, 0 not said */
    size_t body_at, body_len, cut;   /* the body's place in the item's text (len 0: none); cut its whole length, 0 not cut */
    int64_t turn_tokens, spent_tokens;   /* J54: a report's turn, and its thread in all; 0 not said */
    double turn_usd, spent_usd;          /* their money (USD), < 0 not said */
    int dirty, ahead;            /* J58: a report's files changed and not committed, commits on its branch; -1 not said */
    bool git_late;               /* J58: they were not counted in time */
} yc_card_view;

/* the cards in input (n bytes, not NUL-ended necessarily) of an item whose text is text_len bytes; how many (0: none, or
 * not cards: an attachment list, an object without "kind") */
int yc_cards_read(const char *input, size_t n, size_t text_len, yc_card_view *out, int cap);

/* a background task's body (n bytes) is what it printed in a code fence of its own (core/agent/tasktext.c): what is inside, *len
 * its bytes; a body in none: itself */
const char *yc_card_output(const char *body, size_t n, size_t *len);
/* the last lines of s with anything in them, at most max, in their order: where each begins in s and its bytes; how many */
typedef struct yc_card_line { size_t at, len; } yc_card_line;
int yc_card_tail(const char *s, size_t n, yc_card_line *out, int max);

#endif
