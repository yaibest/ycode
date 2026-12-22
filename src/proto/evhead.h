/* The line ycode puts at the head of a message it brings to a bot ("[ycode event: schedule · Morning · 2026-12-24T09:00+0800]",
 * a channel's, an answer to what the bot asked): written for the agent (core/bot/auto.c, botchan.c, asks.c), read here so a
 * window and the phone show it as a small line over the words instead. Pure; the slices point into the text. */
#ifndef YC_PROTO_EVHEAD_H
#define YC_PROTO_EVHEAD_H
#include <stdbool.h>
#include <stddef.h>

enum { YC_HEAD_NONE = 0, YC_HEAD_SCHEDULE, YC_HEAD_CHANNEL, YC_HEAD_ANSWER, YC_HEAD_NOTE,
       YC_HEAD_FIRST };   /* a bot just made is told to speak first (BT9): no words after it */   /* NOTE: another of ycode's own, no words after it */

#define YC_HEAD_FIRST_TEXT "[ycode: your owner has just made you"

typedef struct {
    int kind;
    const char *what; size_t nwhat;   /* the automation's name; the channel's ("Telegram"); what was asked; the note's words */
    const char *who; size_t nwho;     /* a channel's: from whom */
    const char *when; size_t nwhen;   /* "2026-12-24T09:00+0800" */
    size_t body;                      /* where the words after it begin (the text's end: none) */
} yc_evhead;

int yc_evhead_read(const char *text, size_t n, yc_evhead *out);   /* YC_HEAD_*; NONE: an ordinary message */
#endif
