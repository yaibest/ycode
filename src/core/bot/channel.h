/* A bot's channels (docs/design/bot/channel-interface.md): an adapter per channel (ch_<name>.c) is a state machine
 * that does no I/O: it is given one input (the host's: a start, a timer, an HTTP request's end, an answer to send) and
 * returns actions (an HTTP request, a timer, an event for the bot, a send's outcome, its state, a small value to keep).
 * The host (chanhost.c) does the network, the timers and the storage; the bot's core decides who may ask, what is a
 * repeat, which thread an event goes to. So an adapter can be tested and fuzzed without a network, and has no way to
 * open a thread, approve a request or read a file: there is no such action.
 *
 * Inputs' strings are borrowed for the call. Actions own theirs (malloc'd): yc_ch_out_free lets them go. Everything in
 * them is plain data (no handle, no callback), so an adapter could later run in another process (the design's last
 * section). Pure: no clock (each input has now), no file, no thread. */
#ifndef YC_CHANNEL_H
#define YC_CHANNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "proto/msg.h"   /* (YC_CH_* states: the window shows them too) */

#define YC_CH_ACTIONS_MAX 64          /* actions one input may give; past it the host takes the adapter as failed */
#define YC_CH_TEXT_MAX 4096           /* an event's text, bytes (cut on a character, said) */
#define YC_CH_NAME_MAX 128            /* a sender's name, a place's id, bytes */
#define YC_CH_OPTIONS_MAX 8           /* a question's choices sent */
#define YC_CH_FIELDS_MAX 8            /* a channel's settings (yc_ch_field) */
#define YC_CH_VALUE_MAX 512           /* one's value, bytes; a longer one, or one of several lines, is refused */
#define YC_CH_SECRET(name) "{secret:" name "}"   /* in an HTTP action's URL or auth (its body: body_secret): the host puts that
                                         secret there (never seen by the adapter, never in a log). Words from outside go
                                         into a URL only percent-encoded, and never into a body_secret one: else a message
                                         that says "{secret:token}" would be answered with it */

enum { YC_CHI_START, YC_CHI_STOP, YC_CHI_TIMER, YC_CHI_HTTP_DONE, YC_CHI_SEND_REPLY, YC_CHI_SEND_PROMPT, YC_CHI_WAKE };

typedef struct {
    int kind;                         /* YC_CHI_* */
    int64_t now;                      /* seconds, the core's clock */
    int64_t id;                       /* TIMER: its id; HTTP_DONE: the request's; SEND_*: the reply's or question's */
    /* HTTP_DONE */
    int status;                       /* 0: no answer (refused, timed out, cancelled: failed says) */
    bool failed;
    const char *body;                 /* at most the host's cap; not NUL-ended */
    size_t nbody;
    /* SEND_REPLY, SEND_PROMPT */
    const char *ref;                  /* the event's ref, as the adapter gave it */
    const char *text;                 /* the answer; a question's title and detail */
    const char *const *options;       /* a question's choices */
    int noptions;
    /* START: what it kept last time (SAVE), "key=value" lines; NULL none */
    const char *saved;
    const char *config;               /* its settings that are no secret, "key=value" lines (a switch: 1 or 0) */
} yc_ch_input;

enum { YC_CHA_HTTP, YC_CHA_TIMER, YC_CHA_EVENT, YC_CHA_ANSWER, YC_CHA_SENT, YC_CHA_STATE, YC_CHA_SAVE };
enum { YC_CH_SENT_OK, YC_CH_SENT_AGAIN, YC_CH_SENT_NEVER };                         /* SENT: done, try later, give up */
enum { YC_CH_PRIVATE, YC_CH_GROUP };

typedef struct yc_ch_event {          /* a message to the bot, as every channel says it */
    char *key;                        /* the source's own id: the one thing a repeat is known by */
    int64_t at;                       /* when it was sent (the source's) */
    char *from_id, *from_name;
    char *reply_to;                   /* where to write to this person privately (a ref); NULL not known: not taken for their id */
    bool from_bot;                    /* a bot's (another's, or its own): the core ignores it */
    char *place;                      /* the chat's id */
    int place_kind;                   /* YC_CH_PRIVATE, YC_CH_GROUP */
    bool mentions_me;                 /* in a group: named (@it) or a reply to it */
    char *text;                       /* plain, its @mention taken out; cut at YC_CH_TEXT_MAX */
    bool cut;
    char *ref;                        /* opaque: given back with the answer */
    char *quotes;                     /* the message this one replies to, as SENT's msg names it; NULL none */
} yc_ch_event;

typedef struct {
    int kind;                         /* YC_CHA_* */
    int64_t id;                       /* HTTP: the request's (the adapter's own numbering); TIMER: its id; SENT, ANSWER:
                                         the reply's or question's */
    /* HTTP */
    char *method, *url, *body;        /* url may hold YC_CH_SECRET(..) */
    size_t nbody;
    char *auth;                       /* the Authorization header, NULL none; may hold them too */
    bool body_secret;                 /* its body holds them: set only for one with no words from outside in it */
    const char *content_type;         /* static */
    int total_ms, idle_ms;
    /* TIMER: ms after now, 0 cancels */
    int64_t ms;
    /* EVENT */
    yc_ch_event ev;
    /* ANSWER: the choice (0-based), from_id who pressed it */
    int choice;
    char *from_id, *reply_to;         /* (as an event's) */
    /* SENT */
    int sent;                         /* YC_CH_SENT_* */
    char *msg;                        /* the message it became, as a later event's quotes names it; NULL not known */
    /* STATE */
    int state;                        /* YC_CH_* */
    char *why;                        /* the outside words, NULL none */
    /* SAVE */
    char *key, *value;
} yc_ch_action;

typedef struct {
    yc_ch_action a[YC_CH_ACTIONS_MAX];
    int n;
    bool overflow;                    /* more were asked for: the host takes it as a failure */
} yc_ch_out;

yc_ch_action *yc_ch_add(yc_ch_out *out, int kind);   /* NULL (overflow set) past YC_CH_ACTIONS_MAX */
void yc_ch_out_free(yc_ch_out *out);                 /* each action's strings; n back to 0 */

/* One of a channel's settings: the window draws its form from these, an adapter has no form of its own. */
enum { YC_CHF_TEXT, YC_CHF_SECRET, YC_CHF_SWITCH };
typedef struct {
    const char *key;                  /* a-z and _: its name in bots.json, in config, in YC_CH_SECRET(..) */
    const char *label, *hint;         /* YC_T("core-ch-<id>-..."); hint NULL none */
    int kind;                         /* YC_CHF_*: a secret is kept in <data>/bots.json only, and never sent to a window */
    bool required;                    /* not started without it */
} yc_ch_field;

typedef struct yc_channel_kind {
    const char *id;                   /* "telegram": in the database, kept for good */
    const char *name;                 /* "Telegram": to people and to the agent */
    const char *note, *person;        /* YC_T(..): how to get what it asks for; what a person's id there is */
    const yc_ch_field *fields;
    int nfields;
    bool test;                        /* only in self tests (YCODE_CHAN_TEST) */
    void *(*open)(void);
    void (*close)(void *st);
    void (*input)(void *st, const yc_ch_input *in, yc_ch_out *out);
} yc_channel_kind;

/* ---- channels.c: every channel there is. A new one: its ch_<name>.c, a line in the table there, its section of core.ftl ---- */
extern const yc_channel_kind yc_ch_telegram, yc_ch_test;
extern const yc_channel_kind *const yc_channel_kinds[];
extern const int yc_nchannel_kinds;
const yc_channel_kind *yc_ch_kind(const char *id);   /* NULL unknown (or a test one, not in a self test) */
const char *yc_ch_name(const char *id);              /* its name; an unknown one's id */
int yc_ch_field_at(const yc_channel_kind *k, const char *key);   /* -1 none */
bool yc_ch_complete(const yc_channel_kind *k, char *const *values);   /* every required one there (values: as its fields) */
bool yc_ch_value_ok(const char *v);                  /* one line, YC_CH_VALUE_MAX at most, no control characters */
char *yc_ch_config(const yc_channel_kind *k, char *const *values);   /* the START input's: "key=value" lines, no secret in them */
char *yc_ch_config_get(const char *lines, const char *key);          /* malloc'd, NULL not there (config, saved) */
/* s with each YC_CH_SECRET(..) replaced by that secret, written as what it is put into wants it; one it has no value for: nothing */
enum { YC_CH_IN_URL, YC_CH_IN_JSON, YC_CH_IN_HEADER };
char *yc_ch_fill(const yc_channel_kind *k, char *const *values, const char *s, int in);
/* bots.json's value of a channel (an object {key: secret}; before batch 21 the one token, a string) into values not there yet */
struct yyjson_val;
void yc_ch_secrets_read(const yc_channel_kind *k, struct yyjson_val *v, char **values);

#endif
