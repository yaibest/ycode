/* A bot having a look by itself (docs/design/bot/reach.md BR7; lookrule.c: pure, no I/O, test_look, fuzz_look): when it is time for
 * one, what the agent sent to look is told, and the few suggestions read out of what it says. */
#ifndef YC_LOOKRULE_H
#define YC_LOOKRULE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_LOOK_MAX 5               /* suggestions a look brings; more are left out */
#define YC_LOOK_DO 400              /* bytes of what to do, of why; past them cut */
#define YC_LOOK_WHY 600
#define YC_LOOK_EVERY (4 * 3600)    /* seconds from one to the next */
#define YC_LOOK_FROM 9              /* only on work days, from this hour .. */
#define YC_LOOK_TILL 19             /* .. to before this one */

typedef struct { char what[YC_LOOK_DO + 1], why[YC_LOOK_WHY + 1]; } yc_suggestion;

/* what the agent said: the JSON array in it, [{"do", "why"}]; how many (0: nothing to suggest), -1: no such array in it.
 * They are shown to the owner and, agreed to, sent on as the owner's own words, so nothing stays in them that is not seen:
 * control characters, the ones without a width, those that turn the text around are taken out */
int yc_look_parse(const char *text, size_t n, yc_suggestion out[YC_LOOK_MAX]);

/* the same thing suggested again: letters and digits compared, case, spaces and punctuation not */
bool yc_look_same(const char *a, const char *b);

/* wday 0 Sunday, hour: now's, local; last: the last look's time, 0 none */
bool yc_look_due(int64_t last, int64_t now, int wday, int hour);

/* the prompt (malloc'd). open, taken, refused: what was suggested before, a line each, "" none */
char *yc_look_words(const char *name, const char *material, const char *open, const char *taken, const char *refused);

#endif
