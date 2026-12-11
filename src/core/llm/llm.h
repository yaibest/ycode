/* A model API asked directly (docs/design/agent/api-client.md AP1–AP7): OpenAI's Chat Completions or Anthropic's
 * Messages, streamed, over core/net. One request in, a run of events out; no thread, no tools run, nothing kept.
 *
 * The codecs (llm_chat.c, llm_messages.c) are pure: a request's body made, one server-sent event read into the events
 * below; the unit tests and tests/fuzz/fuzz_llm.c run them. The runner (llm.c) is on the loop: the URL and headers, the
 * stream through core/net and sse.c, the retries before a first byte, the limits. */
#ifndef YC_LLM_H
#define YC_LLM_H

#include "os/http.h"
#include "base/util.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { YC_LLM_CHAT = 1, YC_LLM_MESSAGES = 2 };   /* the protocol */

/* events */
enum { YC_LLM_TEXT, YC_LLM_REASONING, YC_LLM_TOOL_START, YC_LLM_TOOL_ARGS, YC_LLM_TOOL_END, YC_LLM_USAGE, YC_LLM_DONE, YC_LLM_ERROR };
/* why it finished (DONE) */
enum { YC_LLM_STOP, YC_LLM_LENGTH, YC_LLM_TOOL, YC_LLM_FILTER, YC_LLM_OTHER };
/* what went wrong (ERROR) */
enum { YC_LLM_E_NET = 1, YC_LLM_E_AUTH, YC_LLM_E_MODEL, YC_LLM_E_RATE, YC_LLM_E_SERVER, YC_LLM_E_REJECTED, YC_LLM_E_PROTOCOL, YC_LLM_E_EMPTY };

#define YC_LLM_TOOLS_MAX 64            /* tool calls open at once in a reply; more: a protocol error */
#define YC_LLM_TOOL_ARGS_MAX (1u << 20) /* one tool call's arguments; more: a protocol error */
#define YC_LLM_BAD_EVENTS 16           /* data lines in a row that are not JSON: then a protocol error */

typedef struct {
    int kind;
    const char *text;                  /* TEXT, REASONING, TOOL_ARGS: a piece; TOOL_START: the name; ERROR: why (outside words or a YC_T id) */
    size_t n;
    int index;                         /* a tool call's place */
    const char *id;                    /* TOOL_START: its id */
    size_t nid;
    int64_t in, out, cache_read, cache_write, reasoning;   /* USAGE: tokens (what this event says; 0 not said) */
    int finish;                        /* DONE: YC_LLM_STOP ... */
    bool cut;                          /* DONE: max_text reached, the rest not taken */
    int err;                           /* ERROR: YC_LLM_E_* */
    int status;                        /* ERROR: the HTTP status, 0 none */
    int net;                           /* ERROR (E_NET): the YC_NET_* class */
} yc_llm_event;
typedef void (*yc_llm_fn)(void *u, const yc_llm_event *e);

typedef struct { const char *role, *content; } yc_llm_msg;   /* "user", "assistant" (tool roles: later, AP11) */

enum { YC_LLM_THINK_DEFAULT, YC_LLM_THINK_OFF };   /* reasoning: as the model does, or off (or its lowest when it cannot be off) */

/* what one provider does its own way (llm_quirks.c, by its host; AP5) */
typedef struct {
    bool max_completion_tokens;        /* OpenAI's newer models: not max_tokens */
    bool no_stream_options;            /* refuses stream_options (learned from a 400, kept by the runner) */
    int think_off;                     /* how reasoning is turned off: 0 not at all (dropped when it comes), 1 reasoning_effort, 2 thinking:{type:disabled}, 3 enable_thinking:false */
    char effort[16];                   /* think_off 1: the value ("minimal", "low", "none") */
    bool x_api_key;                    /* Messages: x-api-key, not a Bearer token (Anthropic's own API) */
} yc_llm_quirks;

typedef struct {
    int api;                           /* YC_LLM_CHAT, YC_LLM_MESSAGES */
    const char *base_url;              /* the profile's (".../v1", ".../anthropic") */
    const char *key;                   /* NULL / "": none (a local server) */
    const yc_http_header *headers;     /* the profile's own, not secret ones */
    int nheaders;
    const char *model;
    const char *system;                /* NULL: none */
    const yc_llm_msg *msgs;
    int nmsgs;
    int max_tokens;                    /* required */
    int think;                         /* YC_LLM_THINK_* */
    float temperature;                 /* < 0: not sent */
    int total_ms, idle_ms;             /* 0: 120 s, 60 s */
    size_t max_text;                   /* the text's bytes at most (0: 1 MB): past it, ended (DONE, cut) */
    bool allow_lan;                    /* http to a private network (the profile's switch) */
    uint64_t owner;
} yc_llm_req;

/* ---- the codecs (pure) ---- */

typedef struct {
    int api;
    bool started, done;
    int bad;                           /* data lines in a row that were not JSON */
    int ntools;
    struct { bool open; int index; } tools[YC_LLM_TOOLS_MAX];   /* Chat: index; Messages: a content block's index */
    size_t tool_bytes[YC_LLM_TOOLS_MAX];
    int finish;
    bool have_finish;
} yc_llm_dec;

/* the body of a request (malloc'd JSON, *n its bytes) */
char *yc_llm_chat_body(const yc_llm_req *r, const yc_llm_quirks *q, size_t *n);
char *yc_llm_messages_body(const yc_llm_req *r, const yc_llm_quirks *q, size_t *n);
/* one server-sent event (event name and data, as sse.c gives them): fn for each event it holds. A stream's last word
 * (Chat's [DONE], Messages' message_stop) gives DONE; after DONE or ERROR nothing more is said */
void yc_llm_dec_event(yc_llm_dec *d, const char *ev, size_t nev, const char *data, size_t nd, yc_llm_fn fn, void *u);
/* a whole JSON answer (a server that did not stream): the same events, then DONE */
void yc_llm_dec_whole(yc_llm_dec *d, const char *json, size_t n, yc_llm_fn fn, void *u);
/* the stream ended: DONE when the reply finished without its last word, else ERROR (cut off) */
void yc_llm_dec_end(yc_llm_dec *d, yc_llm_fn fn, void *u);
void yc_llm_dec_free(yc_llm_dec *d);
/* an error body's message ({"error":{"message"}} / {"type":"error","error":{...}} / {"message"}), cut to 500 bytes at a
 * character; NULL none (malloc'd) */
char *yc_llm_error_text(const char *body, size_t n);

/* llm_quirks.c: a provider's ways, by the base URL's host and the model */
void yc_llm_quirks_for(const char *base_url, const char *model, yc_llm_quirks *q);

/* ---- the runner (llm.c), on the loop ---- */

uint64_t yc_llm_start(const yc_llm_req *r, yc_llm_fn fn, void *u);   /* its id (never 0); every end comes as DONE or ERROR */
void yc_llm_cancel(uint64_t id);                                      /* ended; nothing more said */
char *yc_llm_url(int api, const char *base_url);                     /* where the request goes (malloc'd) */

typedef struct {
    unsigned long started, done, failed, retries, cancelled;
    unsigned long long text_bytes;
    int running;
} yc_llm_stats;
void yc_llm_get_stats(yc_llm_stats *out);

#endif
