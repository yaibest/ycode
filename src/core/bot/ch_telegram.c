/* The Telegram channel (docs/design/bot/channel-interface.md, channels-security.md): the Bot API by long polling
 * (getUpdates, 50 s), no public address and no webhook. Pure: an input in, actions out (channel.h); the token is never
 * seen here, only YC_CH_SECRET("token") in the URLs, which the host fills in. fuzz_telegram, test_telegram.
 *
 *   START -> getMe (its @name, for mentions in groups) -> getUpdates -> events + SAVE(offset) -> getUpdates ...
 *   SEND_REPLY -> sendMessage (a reply to the message it answers); SEND_PROMPT -> sendMessage with buttons
 *   a button pressed (callback_query) -> ANSWER + answerCallbackQuery
 *   FETCH (a file_id) -> getFile (its path there) -> the file itself, into the host's -> FETCHED
 *   SEND_FILE -> sendPhoto (one it refuses: SENT_PLAIN, sent again as a file) or sendDocument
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
#define TG_FILE "https://api.telegram.org/file/bot" YC_CH_SECRET("token") "/"
#define TG_TAKE_MAX (20u << 20)       /* what a bot may download (the Bot API's own limit) */
#define TG_FILE_MAX (50u << 20)       /* what it may send, and as a photo */
#define TG_PHOTO_MAX (10u << 20)
#define TG_POLL_SECONDS 50
#define TG_OUT_MAX 4000               /* a message sent, bytes (Telegram's 4096 characters, with room); cut past it, said */
#define TG_BUTTON_MAX 60              /* a button's text, bytes */
#define TG_UPDATES_MAX 100            /* updates a poll gives (Telegram's own most) */

enum { ID_POLL = 1, ID_ME = 2, ID_CALLBACK = 3, ID_SEND = 16 };   /* a send's request: ID_SEND + its id * 4 + AS_*; a
                                                                                     fetch's: -(its id * 2), the file itself one less */
enum { AS_REPLY, AS_QUESTION, AS_PHOTO, AS_FILE };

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

static void add_file(yc_ch_event *e, yyjson_val *f, const char *made_up, const char *mid) {   /* f: what the API calls a file */
    const char *id = yyjson_get_str(yyjson_obj_get(f, "file_id")), *name = yyjson_get_str(yyjson_obj_get(f, "file_name"));
    if (!id || !*id || strlen(id) > 512) return;
    if (e->nfiles == YC_CH_FILES_MAX) { e->more_files++; return; }
    yc_ch_file *x = &e->file[e->nfiles++];
    x->ref = yb_strdup(id);
    x->name = name && *name ? yb_strndup(name, yb_utf8_cut(name, strlen(name), 512)) : yb_printf(made_up, mid);
    x->size = yyjson_get_sint(yyjson_obj_get(f, "file_size"));
    if (x->size < 0) x->size = 0;
}

static void files_of(yc_ch_event *e, yyjson_val *m, const char *mid) {
    static const struct { const char *key, *name; } KINDS[] = {   /* (an animation has its document beside it: once) */
        { "document", "file-%s" }, { "video", "video-%s.mp4" }, { "audio", "audio-%s.mp3" }, { "voice", "voice-%s.ogg" }, { "video_note", "video-%s.mp4" },
    };
    yyjson_val *sizes = yyjson_obj_get(m, "photo"), *best = NULL, *x;
    size_t i, n;
    int64_t most = -1;
    if (yyjson_is_arr(sizes)) yyjson_arr_foreach(sizes, i, n, x) {   /* one picture in several sizes: the largest */
        int64_t px = yyjson_get_sint(yyjson_obj_get(x, "width"));
        if (yyjson_is_obj(x) && px > most) { most = px; best = x; }
    }
    if (best) add_file(e, best, "photo-%s.jpg", mid);
    for (size_t k = 0; k < sizeof KINDS / sizeof KINDS[0]; k++) {
        yyjson_val *f = yyjson_obj_get(m, KINDS[k].key);
        if (yyjson_is_obj(f)) add_file(e, f, KINDS[k].name, mid);
    }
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
    files_of(e, m, mid);
    const char *album = yyjson_get_str(yyjson_obj_get(m, "media_group_id"));
    if (album && *album) e->album = yb_strndup(album, yb_utf8_cut(album, strlen(album), YC_CH_NAME_MAX));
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

static void fetched(yc_ch_out *out, int64_t id, bool ok, const char *why) {
    yc_ch_action *a = yc_ch_add(out, YC_CHA_FETCHED);
    if (!a) return;
    a->id = id;
    a->ok = ok;
    a->why = ok || !why ? NULL : yb_strdup(why);
}

static void fetch(const yc_ch_input *in, yc_ch_out *out) {   /* where it is, first */
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_strcpy(d, o, "file_id", in->ref ? in->ref : "");
    http(out, -(in->id * 2), "POST", yb_strdup(TG_API "getFile"), yyjson_mut_write(d, 0, NULL), 30000);
    yyjson_mut_doc_free(d);
}

/* a fetch's requests: getFile's answer (its path there), then the file itself, which went to the host's */
static void fetch_done(const yc_ch_input *in, yyjson_val *root, bool ok, const char *why, yc_ch_out *out) {
    int64_t n = -in->id, id = (n + 1) / 2;
    if (n % 2) { fetched(out, id, !in->failed && in->status == 200, in->failed ? "no answer" : "refused"); return; }
    const char *path = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(root, "result"), "file_path"));
    if (!ok || !path || !*path || strlen(path) > 1024) { fetched(out, id, false, why ? why : "no answer"); return; }
    yb_buf b = { 0 };
    yb_buf_puts(&b, TG_FILE);
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {   /* (words from outside in a URL: encoded) */
        char e[4];
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("-_.~/", *p)) yb_buf_append(&b, (const char *)p, 1);
        else { yb_snprintf(e, sizeof e, "%%%02X", *p); yb_buf_puts(&b, e); }
    }
    yc_ch_action *a = http(out, -(id * 2 - 1), "GET", yb_buf_take(&b), NULL, 120000);
    if (a) a->file = id;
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
    } else if (in->id < 0) {
        fetch_done(in, root, ok, why, out);
    } else if (in->id >= ID_SEND) {   /* a reply, a question or a file sent: done, again later, or never */
        yc_ch_action *a = yc_ch_add(out, YC_CHA_SENT);
        if (a) {
            a->id = (in->id - ID_SEND) / 4;
            a->sent = ok ? YC_CH_SENT_OK : in->unsent ? YC_CH_SENT_NEVER
                    : in->status == 400 && (in->id - ID_SEND) % 4 == AS_PHOTO ? YC_CH_SENT_PLAIN   /* (too long and narrow, too many pixels) */
                    : in->status == 413 || in->status == 400 || in->status == 403 || in->status == 401 || in->status == 404 ? YC_CH_SENT_NEVER : YC_CH_SENT_AGAIN;
            a->why = ok ? NULL : in->unsent ? yb_strdup(in->unsent) : why ? yb_strdup(why) : NULL;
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

static void bad_ref(const yc_ch_input *in, yc_ch_out *out) {   /* a ref it never gave: never sendable */
    yc_ch_action *a = yc_ch_add(out, YC_CHA_SENT);
    if (a) { a->id = in->id; a->sent = YC_CH_SENT_NEVER; a->why = yb_strdup("bad ref"); }
}

static void send_file(const yc_ch_input *in, yc_ch_out *out) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    if (!put_ref(d, o, in->ref) || !in->boundary) { yyjson_mut_doc_free(d); bad_ref(in, out); return; }
    bool photo = in->picture && in->size <= TG_PHOTO_MAX;
    yb_buf b = { 0 };
    char chat[24];
    yb_snprintf(chat, sizeof chat, "%lld", (long long)yyjson_mut_get_sint(yyjson_mut_obj_get(o, "chat_id")));
    yc_ch_form_field(&b, in->boundary, "chat_id", chat);
    char *rp = yyjson_mut_val_write(yyjson_mut_obj_get(o, "reply_parameters"), 0, NULL);
    if (rp) yc_ch_form_field(&b, in->boundary, "reply_parameters", rp);
    free(rp);
    yc_ch_form_file(&b, in->boundary, photo ? "photo" : "document", in->name);
    yc_ch_action *a = http(out, ID_SEND + in->id * 4 + (photo ? AS_PHOTO : AS_FILE), "POST", yb_strdup(photo ? TG_API "sendPhoto" : TG_API "sendDocument"), yb_buf_take(&b), 600000);
    if (a) {
        a->file = in->id;
        a->content_type = NULL;
        a->boundary = yb_strdup(in->boundary);
        a->tail = yc_ch_form_end(in->boundary);
    }
    yyjson_mut_doc_free(d);
}

static void send(tg *s, const yc_ch_input *in, bool question, yc_ch_out *out) {
    (void)s;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    if (!put_ref(d, o, in->ref)) { yyjson_mut_doc_free(d); bad_ref(in, out); return; }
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
    http(out, ID_SEND + in->id * 4 + (question ? AS_QUESTION : AS_REPLY), "POST", yb_strdup(TG_API "sendMessage"), yyjson_mut_write(d, 0, NULL), 30000);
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
    case YC_CHI_SEND_FILE: send_file(in, out); break;
    case YC_CHI_FETCH: fetch(in, out); break;
    default: break;
    }
}

static const yc_ch_field TG_FIELDS[] = {
    { "token", YC_T("core-ch-telegram-token"), YC_T("core-ch-telegram-token-hint"), YC_CHF_SECRET, true },
};

const yc_channel_kind yc_ch_telegram = {
    .id = "telegram", .name = "Telegram", .note = YC_T("core-ch-telegram-note"), .person = YC_T("core-ch-telegram-person"),
    .fields = TG_FIELDS, .nfields = 1, .take_max = TG_TAKE_MAX, .file_max = TG_FILE_MAX, .picture_max = TG_PHOTO_MAX, .open = tg_open, .close = tg_close, .input = tg_input,
};
