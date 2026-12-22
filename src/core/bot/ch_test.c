/* A channel only the self tests have (YCODE_CHAN_TEST; docs/design/bot/assistant.md BT11): what Telegram's happens not to
 * need, so that the interface is known to carry it: two secrets, a session got with them and sent in a header, settings
 * that are no secret, and people whose private chat is not their id. Against tests/mock_channel.py. What it took to add
 * is what any channel takes: this file, its line in channels.c, its section of core.ftl. Pure, as every one (channel.h).
 *
 *   START -> POST /login {id, secret} -> its session -> GET /events?after=N (held a second there) -> events + SAVE(after)
 *   SEND_* -> POST /send {to, text, buttons} -> SENT, with the message it became */
#include "core/bot/channel.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define CT_URL "https://channel.test/"
#define CT_EVENTS_MAX 50              /* events an answer gives; the rest the next one */

enum { ID_LOGIN = 1, ID_POLL = 2, ID_SEND = 16 };   /* a send's request: ID_SEND + its id */

typedef struct {
    int64_t after;                    /* the last event seen */
    char session[64], sign[YC_CH_VALUE_MAX + 1];
    bool groups, stopped;
} ct;

static void *ct_open(void) {
    ct *s = calloc(1, sizeof *s);
    if (!s) abort();
    return s;
}

static void ct_close(void *st) { free(st); }

static yc_ch_action *http(const ct *s, yc_ch_out *out, int64_t id, const char *method, char *url, char *body) {
    yc_ch_action *a = yc_ch_add(out, YC_CHA_HTTP);
    if (!a) { free(url); free(body); return NULL; }
    a->id = id;
    a->method = yb_strdup(method);
    a->url = url;
    a->body = body;
    a->nbody = body ? strlen(body) : 0;
    a->content_type = body ? "application/json" : NULL;
    a->auth = s->session[0] ? yb_printf("Bearer %s", s->session) : NULL;
    a->total_ms = a->idle_ms = 30000;
    return a;
}

static void state(yc_ch_out *out, int st, const char *why) {
    yc_ch_action *a = yc_ch_add(out, YC_CHA_STATE);
    if (!a) return;
    a->state = st;
    a->why = why ? yb_strdup(why) : NULL;
}

static void poll(const ct *s, yc_ch_out *out) {
    if (!s->stopped) http(s, out, ID_POLL, "GET", yb_printf(CT_URL "events?after=%lld", (long long)s->after), NULL);
}

static char *str(yyjson_val *o, const char *key, size_t max) {
    const char *v = yyjson_get_str(yyjson_obj_get(o, key));
    return v ? yb_strndup(v, yb_utf8_cut(v, strlen(v), max)) : NULL;
}

static void event(const ct *s, int64_t n, yyjson_val *o, yc_ch_out *out) {
    char *user = str(o, "user", YC_CH_NAME_MAX), *room = str(o, "room", YC_CH_NAME_MAX), *dm = str(o, "dm", YC_CH_NAME_MAX);
    yyjson_val *press = yyjson_obj_get(o, "press");
    yc_ch_action *a = !user || (room && !s->groups) ? NULL : yc_ch_add(out, press ? YC_CHA_ANSWER : YC_CHA_EVENT);
    if (!a) { free(user); free(room); free(dm); return; }
    if (press) {
        a->id = yyjson_get_sint(yyjson_obj_get(press, "id"));
        a->choice = yyjson_is_int(yyjson_obj_get(press, "choice")) ? yyjson_get_int(yyjson_obj_get(press, "choice")) : -1;
        a->from_id = user;
        a->reply_to = dm;
        free(room);
        return;
    }
    char *msg = str(o, "msg", YC_CH_NAME_MAX), *name = str(o, "name", YC_CH_NAME_MAX), *text = str(o, "text", YC_CH_TEXT_MAX);
    yc_ch_event *e = &a->ev;
    e->key = yb_printf("ct:%lld", (long long)n);
    e->at = yyjson_get_sint(yyjson_obj_get(o, "at"));
    e->from_name = name ? name : yb_strdup(user);
    e->from_id = user;
    e->place_kind = room ? YC_CH_GROUP : YC_CH_PRIVATE;
    e->place = room ? room : yb_strdup(dm ? dm : user);
    e->reply_to = dm;
    e->mentions_me = yyjson_get_bool(yyjson_obj_get(o, "named"));
    e->text = text ? text : yb_strdup("");
    e->cut = text && strlen(text) < yyjson_get_len(yyjson_obj_get(o, "text"));
    e->ref = yb_printf("%s#%s", e->place, msg ? msg : "");
    e->quotes = str(o, "quotes", YC_CH_NAME_MAX);
    free(msg);
}

static void http_done(ct *s, const yc_ch_input *in, yc_ch_out *out) {
    yyjson_doc *d = in->body && in->nbody ? yyjson_read(in->body, in->nbody, 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(d);
    bool ok = !in->failed && in->status == 200 && yyjson_is_obj(root);
    if (in->id >= ID_SEND) {
        yc_ch_action *a = yc_ch_add(out, YC_CHA_SENT);
        if (a) {
            a->id = in->id - ID_SEND;
            a->sent = ok ? YC_CH_SENT_OK : in->status >= 400 && in->status < 500 ? YC_CH_SENT_NEVER : YC_CH_SENT_AGAIN;
            if (ok) a->msg = str(root, "msg", YC_CH_NAME_MAX);
        }
    } else if (in->status == 401) state(out, YC_CH_BAD_CREDENTIALS, NULL);
    else if (!ok) state(out, YC_CH_ERROR, "no answer");
    else if (in->id == ID_LOGIN) {
        char *session = str(root, "session", sizeof s->session - 1);
        yb_snprintf(s->session, sizeof s->session, "%s", session && yc_ch_value_ok(session) ? session : "");
        free(session);
        state(out, YC_CH_CONNECTED, NULL);
        poll(s, out);
    } else if (in->id == ID_POLL) {
        yyjson_val *evs = yyjson_obj_get(root, "events"), *o;
        size_t i, n;
        int64_t before = s->after;
        if (yyjson_is_arr(evs)) yyjson_arr_foreach(evs, i, n, o) {
            int64_t at = yyjson_get_sint(yyjson_obj_get(o, "n"));
            if (i == CT_EVENTS_MAX) break;
            if (at <= s->after) continue;
            s->after = at;
            event(s, at, o, out);
        }
        if (s->after > before) {
            yc_ch_action *a = yc_ch_add(out, YC_CHA_SAVE);
            if (a) { a->key = yb_strdup("after"); a->value = yb_printf("%lld", (long long)s->after); }
        }
        poll(s, out);
    }
    yyjson_doc_free(d);
}

static void send(const ct *s, const yc_ch_input *in, yc_ch_out *out) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *buttons = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, o);
    char *text = yb_printf("%s%s%s", s->sign, s->sign[0] ? " " : "", in->text ? in->text : "");
    yyjson_mut_obj_add_strcpy(d, o, "to", in->ref ? in->ref : "");
    yyjson_mut_obj_add_strcpy(d, o, "text", text);
    for (int i = 0; i < in->noptions && i < YC_CH_OPTIONS_MAX; i++) yyjson_mut_arr_add_strcpy(d, buttons, in->options[i] ? in->options[i] : "?");
    if (in->noptions > 0) { yyjson_mut_obj_add_int(d, o, "ask", in->id); yyjson_mut_obj_add_val(d, o, "buttons", buttons); }
    http(s, out, ID_SEND + in->id, "POST", yb_strdup(CT_URL "send"), yyjson_mut_write(d, 0, NULL));
    yyjson_mut_doc_free(d);
    free(text);
}

static void ct_input(void *st, const yc_ch_input *in, yc_ch_out *out) {
    ct *s = st;
    switch (in->kind) {
    case YC_CHI_START: {
        char *after = yc_ch_config_get(in->saved, "after"), *sign = yc_ch_config_get(in->config, "sign"), *groups = yc_ch_config_get(in->config, "groups");
        long long n = 0;
        if (after && sscanf(after, "%lld", &n) == 1 && n > 0) s->after = n;
        yb_snprintf(s->sign, sizeof s->sign, "%s", sign ? sign : "");
        s->groups = groups && !strcmp(groups, "1");
        s->stopped = false;
        s->session[0] = 0;
        free(after); free(sign); free(groups);
        state(out, YC_CH_CONNECTING, NULL);
        yc_ch_action *a = http(s, out, ID_LOGIN, "POST", yb_strdup(CT_URL "login"),
                               yb_strdup("{\"id\":\"" YC_CH_SECRET("app_id") "\",\"secret\":\"" YC_CH_SECRET("app_secret") "\"}"));
        if (a) a->body_secret = true;
        break;
    }
    case YC_CHI_STOP: s->stopped = true; break;
    case YC_CHI_HTTP_DONE: http_done(s, in, out); break;
    case YC_CHI_SEND_REPLY: case YC_CHI_SEND_PROMPT: send(s, in, out); break;
    default: break;
    }
}

static const yc_ch_field CT_FIELDS[] = {
    { "app_id", YC_T("core-ch-test-app-id"), YC_T("core-ch-test-app-id-hint"), YC_CHF_SECRET, true },
    { "app_secret", YC_T("core-ch-test-app-secret"), NULL, YC_CHF_SECRET, true },
    { "sign", YC_T("core-ch-test-sign"), YC_T("core-ch-test-sign-hint"), YC_CHF_TEXT, false },
    { "groups", YC_T("core-ch-test-groups"), NULL, YC_CHF_SWITCH, false },
};

const yc_channel_kind yc_ch_test = {
    .id = "test", .name = "Test channel", .note = YC_T("core-ch-test-note"), .person = YC_T("core-ch-test-person"),
    .fields = CT_FIELDS, .nfields = (int)(sizeof CT_FIELDS / sizeof CT_FIELDS[0]), .test = true,
    .open = ct_open, .close = ct_close, .input = ct_input,
};
