/* The Feishu channel's own: what it says as a card (ch_feishu_card.c). Pure; each malloc'd. */
#ifndef YC_CH_FEISHU_H
#define YC_CH_FEISHU_H

#include "core/bot/channel.h"

char *yc_feishu_plain(const char *t, size_t n);        /* words for a text message: "<at .." in them calls nobody */
char *yc_feishu_markdown(const char *t);               /* an agent's Markdown as a card shows it */
bool yc_feishu_is_markdown(const char *t);             /* it says more as Markdown */
char *yc_feishu_card(const char *text);                /* the card's JSON: that Markdown */
char *yc_feishu_question(int64_t id, const char *text, const char *const *options, int n);   /* the words as they are, a button a choice (its value: {q: id, n}) */

#endif
