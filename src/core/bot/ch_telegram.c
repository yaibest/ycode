/* The Telegram channel (docs/design/bot/channel-interface.md, channels-security.md): the Bot API by long polling
 * (getUpdates, 50 s), no public address and no webhook. Pure: an input in, actions out (channel.h); the token is never
 * seen here, only YC_CH_SECRET("token") in the URLs, which the host fills in. fuzz_telegram, test_telegram.
 *
 *   START -> getMe (its @name, for mentions in groups) -> getUpdates -> events + SAVE(offset) -> getUpdates ...
 *   SEND_REPLY -> sendMessage (a reply to the message it answers); SEND_PROMPT -> sendMessage with buttons
 *   a button pressed (callback_query) -> ANSWER + answerCallbackQuery
 *
 * It judges nothing (who sent it, whether to answer): that is the bot's core's. 401/404 are bad credentials (the host
 * waits for new ones); anything else that fails is ERROR (the host backs off and starts it again). */
#include "core/bot/channel.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define TG_API "https://api.telegram.org/bot" YC_CH_SECRET("token") "/"
#define TG_POLL_SECONDS 50
#define TG_OUT_MAX 4000               /* a message sent, bytes (Telegram's 4096 characters, with room); cut past it, said */
#define TG_BUTTON_MAX 60              /* a button's text, bytes */
#define TG_UPDATES_MAX 100            /* updates a poll gives (Telegram's own most) */

enum { ID_POLL = 1, ID_ME = 2, ID_CALLBACK = 3, ID_SEND = 16 };   /* a send's request: ID_SEND + its id * 2 (+1 a question) */

typedef struct {
    int64_t offset;                   /* the next update wanted (the last one seen + 1) */
    char me[64];                      /* its @username, "" not known yet */
    bool polling, stopped;
} tg;

static void *tg_open(void) {
    tg *s = calloc(1, sizeof *s);
    if (!s) abort();
    return s;
}

static void tg_close(void *st) { free(st); }

static yc_ch_action *http(yc_ch_out *out, int64_t id, const char *method, char *url, char *body, int total_ms) {
    yc_ch_action *a = yc_ch_add(out, YC_CHA_HTTP);
    if (!a) { free(url); free(body); return NULL; }
    a->id = id;
    a->method = yb_strdup(method);
    a->url = url;
    a->body = body;
    a->nbody = body ? strlen(body) : 0;
    a->content_type = body ? "application/json" : NULL;
    a->total_ms = total_ms;
    a->idle_ms = total_ms;
    return a;
}

static void state(yc_ch_out *out, int st, const char *why) {
    yc_ch_action *a = yc_ch_add(out, YC_CHA_STATE);
    if (!a) return;
    a->state = st;
    a->why = why ? yb_strdup(why) : NULL;
}

static void poll(tg *s, yc_ch_out *out) {
    if (s->stopped) return;
    /* allowed_updates: only messages and button presses (["message","callback_query"], encoded) */
    char *url = yb_printf(TG_API "getUpdates?timeout=%d&offset=%lld&allowed_updates=%%5B%%22message%%22%%2C%%22callback_query%%22%%5D",
                          TG_POLL_SECONDS, (long long)s->offset);
    if (http(out, ID_POLL, "GET", url, NULL, (TG_POLL_SECONDS + 20) * 1000)) s->polling = true;
}

/* the API's own words for a failure ("description"), else NULL */
static char *description(yyjson_val *root) {
    const char *d = yyjson_get_str(yyjson_obj_get(root, "description"));
    return d ? yb_strndup(d, yb_utf8_cut(d, strlen(d), 200)) : NULL;
}

static char *num_str(yyjson_val *v) {   /* an id as text (Telegram's are integers, up to 52 bits) */
    if (yyjson_is_int(v)) return yb_printf("%lld", (long long)yyjson_get_sint(v));
    if (yyjson_is_str(v)) return yb_strndup(yyjson_get_str(v), yb_utf8_cut(yyjson_get_str(v), yyjson_get_len(v), YC_CH_NAME_MAX));
    return NULL;
}

static char *name_of(yyjson_val *from) {   /* "First Last", else @username, else its id */
    const char *f = yyjson_get_str(yyjson_obj_get(from, "first_name")), *l = yyjson_get_str(yyjson_obj_get(from, "last_name"));
    const char *u = yyjson_get_str(yyjson_obj_get(from, "username"));
    char *s = f ? yb_printf("%s%s%s", f, l ? " " : "", l ? l : "") : u ? yb_printf("@%s", u) : num_str(yyjson_obj_get(from, "id"));
    if (!s) return yb_strdup("?");
    s[yb_utf8_cut(s, strlen(s), YC_CH_NAME_MAX)] = 0;
    return s;
}

static bool ieq_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x | 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y | 32);
        if (x != y || !x) return false;
    }
    return true;
}

/* the text with "@me" taken out (each, as a word); *named set when it was there */
static char *without_me(const tg *s, const char *text, size_t n, bool *named) {
    yb_buf b = { 0 };
    size_t ml = strlen(s->me);
    for (size_t i = 0; i < n;) {
        bool word_start = i == 0 || text[i - 1] == ' ' || text[i - 1] == '\n';
        if (ml && text[i] == '@' && word_start && i + 1 + ml <= n && ieq_n(text + i + 1, s->me, ml) &&
            (i + 1 + ml == n || !((text[i + 1 + ml] | 32) >= 'a' && (text[i + 1 + ml] | 32) <= 'z') )) {
            *named = true;
            i += 1 + ml;
            while (i < n && text[i] == ' ') i++;
            continue;
        }
        yb_buf_append(&b, text + i, 1);
        i++;
    }
    char *out = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
    size_t k = strlen(out);   /* (a NUL inside: cut there, as text) */
    while (k && (out[k - 1] == ' ' || out[k - 1] == '\n')) out[--k] = 0;
    return out;
}

static void message(tg *s, int64_t update_id, yyjson_val *m, yc_ch_out *out) {
    yyjson_val *from = yyjson_obj_get(m, "from"), *chat = yyjson_obj_get(m, "chat");
    const char *text = yyjson_get_str(yyjson_obj_get(m, "text"));
    if (!text) text = yyjson_get_str(yyjson_obj_get(m, "caption"));   /* (a picture with words: its words) */
    char *place = num_str(yyjson_obj_get(chat, "id")), *mid = num_str(yyjson_obj_get(m, "message_id"));
    if (!place || !mid || !yyjson_is_obj(from)) { free(place); free(mid); return; }
    yc_ch_action *a = yc_ch_add(out, YC_CHA_EVENT);
    if (!a) { free(place); free(mid); return; }
    yc_ch_event *e = &a->ev;
    e->key = yb_printf("tg:%lld", (long long)update_id);
    e->at = yyjson_get_sint(yyjson_obj_get(m, "date"));
    e->from_id = num_str(yyjson_obj_get(from, "id"));
    if (!e->from_id) e->from_id = yb_strdup("");
    e->from_name = name_of(from);
    e->from_bot = yyjson_get_bool(yyjson_obj_get(from, "is_bot"));
    const char *type = yyjson_get_str(yyjson_obj_get(chat, "type"));
    e->place_kind = type && !strcmp(type, "private") ? YC_CH_PRIVATE : YC_CH_GROUP;
    e->place = place;
    bool named = false;
    size_t tn = text ? strlen(text) : 0;
    e->text = without_me(s, text ? text : "", tn, &named);
    size_t cut = yb_utf8_cut(e->text, strlen(e->text), YC_CH_TEXT_MAX);
    if (e->text[cut]) { e->text[cut] = 0; e->cut = true; }
    yyjson_val *rt = yyjson_obj_get(yyjson_obj_get(m, "reply_to_message"), "from");   /* a reply to it is to it */
    const char *ru = yyjson_get_str(yyjson_obj_get(rt, "username"));
    bool to_me = s->me[0] && ru && yyjson_get_bool(yyjson_obj_get(rt, "is_bot")) && strlen(ru) == strlen(s->me) && ieq_n(ru, s->me, strlen(s->me));
    e->mentions_me = named || to_me;
    e->ref = yb_printf("%s:%s", place, mid);
    e->reply_to = *e->from_id ? yb_strdup(e->from_id) : NULL;   /* (a person's private chat has their id) */
    char *quoted = num_str(yyjson_obj_get(yyjson_obj_get(m, "reply_to_message"), "message_id"));
    e->quotes = quoted ? yb_printf("%s:%s", place, quoted) : NULL;
    free(quoted);
    free(mid);
}

static void callback(tg *s, yyjson_val *q, yc_ch_out *out) {
    (void)s;
    const char *data = yyjson_get_str(yyjson_obj_get(q, "data")), *qid = yyjson_get_str(yyjson_obj_get(q, "id"));
    long long pid = 0;
    int choice = -1, used = 0;
    if (data && sscanf(data, "p:%lld:%d%n", &pid, &choice, &used) == 2 && !data[used] && pid > 0 && choice >= 0 && choice < YC_CH_OPTIONS_MAX) {
        yc_ch_action *a = yc_ch_add(out, YC_CHA_ANSWER);
        if (a) {
            a->id = pid;
            a->choice = choice;
            a->from_id = num_str(yyjson_obj_get(yyjson_obj_get(q, "from"), "id"));
            if (!a->from_id) a->from_id = yb_strdup("");
            a->reply_to = *a->from_id ? yb_strdup(a->from_id) : NULL;
        }
    }
    if (qid) {   /* the button stops spinning (what it did is said in the chat by the core) */
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *o = yyjson_mut_obj(d);
        yyjson_mut_doc_set_root(d, o);
        yyjson_mut_obj_add_strcpy(d, o, "callback_query_id", qid);
        http(out, ID_CALLBACK, "POST", yb_strdup(TG_API "answerCallbackQuery"), yyjson_mut_write(d, 0, NULL), 30000);
        yyjson_mut_doc_free(d);
    }
}

static void updates(tg *s, yyjson_val *result, yc_ch_out *out) {
    size_t i, n;
    yyjson_val *u;
    int64_t last = s->offset - 1;
    int seen = 0;
    yyjson_arr_foreach(result, i, n, u) {
        if (seen++ >= TG_UPDATES_MAX) break;
        int64_t id = yyjson_get_sint(yyjson_obj_get(u, "update_id"));
        if (!yyjson_is_int(yyjson_obj_get(u, "update_id")) || id < s->offset) continue;   /* (one seen already) */
        if (id > last) last = id;
        yyjson_val *m = yyjson_obj_get(u, "message"), *q = yyjson_obj_get(u, "callback_query");
        if (yyjson_is_obj(m)) message(s, id, m, out);
        else if (yyjson_is_obj(q)) callback(s, q, out);
    }
    if (last + 1 > s->offset) {
        s->offset = last + 1;
        yc_ch_action *a = yc_ch_add(out, YC_CHA_SAVE);
        if (a) { a->key = yb_strdup("offset"); a->value = yb_printf("%lld", (long long)s->offset); }
    }
}

static void http_done(tg *s, const yc_ch_input *in, yc_ch_out *out) {
    yyjson_doc *d = in->body && in->nbody ? yyjson_read(in->body, in->nbody, 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(d);
    bool ok = !in->failed && in->status == 200 && yyjson_is_true(yyjson_obj_get(root, "ok"));
    char *why = description(root);
    if (in->id == ID_POLL || in->id == ID_ME) {
        if (in->id == ID_POLL) s->polling = false;
        if (in->status == 401 || in->status == 404) state(out, YC_CH_BAD_CREDENTIALS, why);   /* (a token Telegram does not know) */
        else if (!ok) state(out, YC_CH_ERROR, why ? why : in->status ? NULL : "no answer");
        else if (in->id == ID_ME) {
            const char *u = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(root, "result"), "username"));
            yb_snprintf(s->me, sizeof s->me, "%s", u ? u : "");
            state(out, YC_CH_CONNECTED, NULL);
            poll(s, out);
        } else {
            updates(s, yyjson_obj_get(root, "result"), out);
            poll(s, out);
        }
    } else if (in->id >= ID_SEND) {   /* a reply or a question sent: done, again later, or never */
        yc_ch_action *a = yc_ch_add(out, YC_CHA_SENT);
        if (a) {
            a->id = (in->id - ID_SEND) / 2;
            a->sent = ok ? YC_CH_SENT_OK : in->status == 400 || in->status == 403 || in->status == 401 || in->status == 404 ? YC_CH_SENT_NEVER : YC_CH_SENT_AGAIN;
            a->why = ok ? NULL : why ? yb_strdup(why) : NULL;
            yyjson_val *m = yyjson_obj_get(root, "result");
            char *chat = ok ? num_str(yyjson_obj_get(yyjson_obj_get(m, "chat"), "id")) : NULL, *mid = ok ? num_str(yyjson_obj_get(m, "message_id")) : NULL;
            if (chat && mid) a->msg = yb_printf("%s:%s", chat, mid);
            free(chat); free(mid);
        }
    }
    free(why);
    yyjson_doc_free(d);
}

/* "chat:message" (an event's ref) into the request: to that chat, a reply to that message; "chat" alone: to that chat
 * (a private chat's id is its person's: a question goes to the owner that way) */
static bool put_ref(yyjson_mut_doc *d, yyjson_mut_val *o, const char *ref) {
    long long chat = 0, mid = 0;
    int used = 0;
    if (ref && sscanf(ref, "%lld%n", &chat, &used) == 1 && !ref[used]) { yyjson_mut_obj_add_sint(d, o, "chat_id", chat); return true; }
    if (!ref || sscanf(ref, "%lld:%lld%n", &chat, &mid, &used) != 2 || ref[used]) return false;
    yyjson_mut_obj_add_sint(d, o, "chat_id", chat);
    yyjson_mut_val *rp = yyjson_mut_obj(d);
    yyjson_mut_obj_add_sint(d, rp, "message_id", mid);
    yyjson_mut_obj_add_bool(d, rp, "allow_sending_without_reply", true);
    yyjson_mut_obj_add_val(d, o, "reply_parameters", rp);
    return true;
}

static char *cut_text(const char *s, size_t max, const char *more) {
    size_t n = s ? strlen(s) : 0, k = yb_utf8_cut(s ? s : "", n, max);
    return k < n ? yb_printf("%.*s%s", (int)k, s, more) : yb_strdup(s ? s : "");
}

static void send(tg *s, const yc_ch_input *in, bool question, yc_ch_out *out) {
    (void)s;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    if (!put_ref(d, o, in->ref)) {   /* a ref it never gave: never sendable */
        yyjson_mut_doc_free(d);
        yc_ch_action *a = yc_ch_add(out, YC_CHA_SENT);
        if (a) { a->id = in->id; a->sent = YC_CH_SENT_NEVER; a->why = yb_strdup("bad ref"); }
        return;
    }
    char *text = cut_text(in->text, TG_OUT_MAX, "\n\xe2\x80\xa6 (cut)");
    yyjson_mut_obj_add_strcpy(d, o, "text", text[0] ? text : "\xe2\x80\x94");
    free(text);
    if (question && in->noptions > 0) {   /* one button a row, its data "p:<question>:<choice>" (at most 64 bytes) */
        yyjson_mut_val *rows = yyjson_mut_arr(d);
        for (int i = 0; i < in->noptions && i < YC_CH_OPTIONS_MAX; i++) {
            yyjson_mut_val *row = yyjson_mut_arr(d), *b = yyjson_mut_obj(d);
            char *label = cut_text(in->options[i] ? in->options[i] : "?", TG_BUTTON_MAX, "\xe2\x80\xa6");
            char *data = yb_printf("p:%lld:%d", (long long)in->id, i);
            yyjson_mut_obj_add_strcpy(d, b, "text", label[0] ? label : "?");
            yyjson_mut_obj_add_strcpy(d, b, "callback_data", data);
            free(label); free(data);
            yyjson_mut_arr_append(row, b);
            yyjson_mut_arr_append(rows, row);
        }
        yyjson_mut_val *mk = yyjson_mut_obj(d);
        yyjson_mut_obj_add_val(d, mk, "inline_keyboard", rows);
        yyjson_mut_obj_add_val(d, o, "reply_markup", mk);
    }
    http(out, ID_SEND + in->id * 2 + (question ? 1 : 0), "POST", yb_strdup(TG_API "sendMessage"), yyjson_mut_write(d, 0, NULL), 30000);
    yyjson_mut_doc_free(d);
}

static void tg_input(void *st, const yc_ch_input *in, yc_ch_out *out) {
    tg *s = st;
    switch (in->kind) {
    case YC_CHI_START: {
        s->stopped = false;
        s->polling = false;
        long long off = 0;
        const char *o = in->saved ? strstr(in->saved, "offset=") : NULL;
        if (o && (o == in->saved || o[-1] == '\n') && sscanf(o + 7, "%lld", &off) == 1 && off > 0) s->offset = off;
        state(out, YC_CH_CONNECTING, NULL);
        http(out, ID_ME, "GET", yb_strdup(TG_API "getMe"), NULL, 30000);
        break;
    }
    case YC_CHI_STOP: s->stopped = true; break;
    case YC_CHI_WAKE: if (!s->polling && s->me[0]) poll(s, out); break;   /* (the host drops a dead poll and starts it again) */
    case YC_CHI_HTTP_DONE: http_done(s, in, out); break;
    case YC_CHI_SEND_REPLY: send(s, in, false, out); break;
    case YC_CHI_SEND_PROMPT: send(s, in, true, out); break;
    default: break;
    }
}

static const yc_ch_field TG_FIELDS[] = {
    { "token", YC_T("core-ch-telegram-token"), YC_T("core-ch-telegram-token-hint"), YC_CHF_SECRET, true },
};

const yc_channel_kind yc_ch_telegram = {
    .id = "telegram", .name = "Telegram", .note = YC_T("core-ch-telegram-note"), .person = YC_T("core-ch-telegram-person"),
    .fields = TG_FIELDS, .nfields = 1, .open = tg_open, .close = tg_close, .input = tg_input,
};
