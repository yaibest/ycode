/* What wakes a bot between its schedules (docs/design/bot/reach.md BR3): the lines a watched command prints (watch.c), gathered
 * until they are quiet, then given in one piece. Pure: no clock (now is given), no process; the unit tests' (test_bot) and
 * fuzz_wakebuf's. */
#ifndef YC_WAKEBUF_H
#define YC_WAKEBUF_H

#include <stdbool.h>
#include <stddef.h>

#define YC_WAKE_KEPT (64u << 10)     /* waiting to be given at most; past it the oldest lines go (down to three quarters), counted */
#define YC_WAKE_GIVEN (16u << 10)    /* given at once at most; the rest comes with the next */
#define YC_WAKE_LINE (4u << 10)      /* a line's bytes; past it cut, said in it */
#define YC_WAKE_QUIET 2.0            /* seconds without a new line: a piece is whole */
#define YC_WAKE_LONGEST 10.0         /* one that never is quiet: given this long after its first line */
#define YC_WAKE_APART 30.0           /* seconds between two wakes of one automation */

typedef struct {
    char *p;                /* whole lines, each with its newline */
    size_t n, cap;
    long dropped;           /* lines that went, since the last given */
    double first, last;     /* when the first and the last of what waits came */
    double woke;            /* the last given (0 never) */
    char part[YC_WAKE_LINE + 32];   /* a line not ended yet */
    size_t npart;
    bool part_cut;
} yc_wake;

void yc_wake_free(yc_wake *w);
/* bytes as they came: cut into lines ("\n", "\r\n"), those without match in them (NULL: none asked) left out, empty ones too.
 * A byte that is no text becomes "?" */
void yc_wake_feed(yc_wake *w, double now, const char *s, size_t n, const char *match);
/* one whole piece (a hook's request): a line saying what it is, then its text's lines as they are; past YC_WAKE_GIVEN cut, said */
void yc_wake_add(yc_wake *w, double now, const char *head, const char *s, size_t n);
void yc_wake_end(yc_wake *w, double now, const char *match);   /* no more comes: a last line without its newline is one */
bool yc_wake_due(const yc_wake *w, double now);                /* something waits, and it is time to give it */
/* what waits, at most YC_WAKE_GIVEN of it (whole lines), malloc'd, "" nothing; how many went before it said at its start */
char *yc_wake_take(yc_wake *w, double now);
char *yc_wake_take_last(yc_wake *w, double now);   /* its last YC_WAKE_GIVEN instead, the rest gone: how something ended */

/* text between <tag> and </tag>, on lines of their own; one that closes the tag itself is broken up, so what others wrote
 * stays inside. malloc'd */
char *yc_fence(const char *tag, const char *text);

#endif
