/* Inside the codecs (llm_codec.c, llm_chat.c, llm_messages.c): the helpers they share. Not for other files. */
#ifndef YC_LLM_CODEC_H
#define YC_LLM_CODEC_H

#include "core/llm/llm.h"
#include <yyjson.h>

void yc_llm_say(yc_llm_dec *d, yc_llm_fn fn, void *u, yc_llm_event *e);   /* nothing after DONE or ERROR */
void yc_llm_say_text(yc_llm_dec *d, yc_llm_fn fn, void *u, int kind, const char *s, size_t n);
void yc_llm_fail(yc_llm_dec *d, yc_llm_fn fn, void *u, int err, const char *why);
int yc_llm_tool_slot(yc_llm_dec *d, int index, bool make);   /* -1: none (or no room) */
bool yc_llm_tool_args(yc_llm_dec *d, yc_llm_fn fn, void *u, int slot, const char *s, size_t n);   /* false: too long (failed) */
void yc_llm_tool_end(yc_llm_dec *d, yc_llm_fn fn, void *u, int slot);
void yc_llm_tools_end(yc_llm_dec *d, yc_llm_fn fn, void *u);
void yc_llm_finish(yc_llm_dec *d, yc_llm_fn fn, void *u);   /* the open tool calls ended, then DONE */
int64_t yc_llm_jint(yyjson_val *o, const char *key);
int yc_llm_jindex(yyjson_val *o, const char *key, int dflt);   /* a place 0..10^6, else -1 (dflt when absent) */
const char *yc_llm_jstr(yyjson_val *o, const char *key, size_t *n);

void yc_llm_chat_event(yc_llm_dec *d, yyjson_val *root, yc_llm_fn fn, void *u);
void yc_llm_chat_whole(yc_llm_dec *d, yyjson_val *root, yc_llm_fn fn, void *u);
void yc_llm_messages_event(yc_llm_dec *d, const char *ev, size_t nev, yyjson_val *root, yc_llm_fn fn, void *u);
void yc_llm_messages_whole(yc_llm_dec *d, yyjson_val *root, yc_llm_fn fn, void *u);

#endif
