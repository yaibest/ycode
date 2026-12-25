/* The Feishu channel, and Lark's, its other domain (docs/design/bot/feishu.md): an app of the owner's own, by the open
 * platform's long connection (a WebSocket ycode opens: no public address). Pure: an input in, actions out (channel.h).
 * fuzz_feishu, test_feishu. Getting the app by scanning a code: ch_feishu_sign.c.
 *
 *   START -> a token for its API (kept here only, renewed before it ends) -> who it is (its open_id, for mentions in
 *            groups) -> the connection's address (once only: asked for again each time) -> WS_OPEN
 *   a frame (Protocol Buffers: Frame below) -> its event -> EVENT, and at once a frame back that it was got: Feishu
 *            sends one again that is not answered in 3 s, and what the bot does takes minutes
 *   a ping every PingInterval; nothing at all for two of them and 5 s: the host ends the connection (idle_ms)
 *   SEND_* -> a reply to the message, or a message to a person
 *
 * An answer's outcome is its "code" (0 fine), whatever the HTTP status. What fails while starting is ERROR (the host
 * starts it again after a while), its secret refused BAD_CREDENTIALS. */
#include "core/bot/channel.h"
#include "base/pb.h"
#include "base/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define FS_PING 120                   /* seconds between pings, unless told */
#define FS_HEADERS_MAX 32             /* a frame's headers; past it the rest left out */
#define FS_GROUPS_MAX 8               /* events that come in pieces, put together at once; past it the oldest goes (sent again) */
#define FS_PIECES_MAX 64              /* pieces an event; more: not put together */
#define FS_EVENT_MAX (1u << 20)       /* one put together, bytes; past it dropped */
#define FS_PIECES_WAIT 5              /* seconds for its last piece */
#define FS_TOKEN_MAX 4096
#define FS_OUT_MAX (100u << 10)       /* a text sent, bytes (150 KB there, the request whole) */
#define FS_SLEPT 60                   /* seconds a ping comes late by: the computer slept, the connection is not trusted */

enum { ID_TOKEN = 1, ID_ME, ID_ADDRESS, ID_RENEW, ID_SEND = 16 };   /* a send's request: ID_SEND + its id * 4 + AS_* */
enum { AS_REPLY, AS_QUESTION };
enum { T_PING, T_RENEW };

typedef struct { char id[YC_CH_NAME_MAX + 1]; int sum, got; int64_t at; size_t bytes; struct { char *p; size_t n; } part[FS_PIECES_MAX]; } pieces;

typedef struct {
    const char *site;                 /* https://open.feishu.cn, or Lark's */
    char app[YC_CH_VALUE_MAX + 1];
    char me[YC_CH_NAME_MAX + 1];      /* its own open_id */
    char *token;
    bool renewing, on;
    int ping;
    int64_t pinged;
    uint64_t service;                 /* from the connection's address, given back in pings */
    pieces *group[FS_GROUPS_MAX];
} fs;

static void drop_group(fs *s, int i) {
    if (!s->group[i]) return;
    for (int k = 0; k < FS_PIECES_MAX; k++) free(s->group[i]->part[k].p);
    free(s->group[i]);
    s->group[i] = NULL;
}

static void *fs_open(void) {
    fs *s = calloc(1, sizeof *s);
    if (!s) abort();
    return s;
}

static void fs_close(void *st) {
    fs *s = st;
    for (int i = 0; i < FS_GROUPS_MAX; i++) drop_group(s, i);
    free(s->token);
    free(s);
}

/* ---- actions ---- */
static yc_ch_action *http(const fs *s, yc_ch_out *out, int64_t id, const char *method, const char *path, char *body) {   /* body: taken */
    yc_ch_action *a = yc_ch_add(out, YC_CHA_HTTP);
    if (!a) { free(body); return NULL; }
    a->id = id;
    a->method = yb_strdup(method);
    a->url = yb_printf("%s%s", s->site, path);
    a->body = body;
    a->nbody = body ? strlen(body) : 0;
    a->content_type = body ? "application/json; charset=utf-8" : NULL;
    a->auth = s->token && id != ID_TOKEN && id != ID_RENEW && id != ID_ADDRESS ? yb_printf("Bearer %s", s->token) : NULL;
    a->total_ms = a->idle_ms = 30000;
    return a;
}

static void state(fs *s, yc_ch_out *out, int st, const char *why) {
    yc_ch_action *a = yc_ch_add(out, YC_CHA_STATE);
    s->on = st == YC_CH_CONNECTED;
    if (!a) return;
    a->state = st;
    a->why = why && *why ? yb_strndup(why, yb_utf8_cut(why, strlen(why), 300)) : NULL;
}

static void timer(yc_ch_out *out, int id, int64_t seconds) {
    yc_ch_action *a = yc_ch_add(out, YC_CHA_TIMER);
    if (a) { a->id = id; a->ms = seconds * 1000; }
}

static void ask_token(fs *s, yc_ch_out *out, int64_t id) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "app_id", s->app);
    yyjson_mut_obj_add_str(d, o, "app_secret", YC_CH_SECRET("app_secret"));
    yc_ch_action *a = http(s, out, id, "POST", "/open-apis/auth/v3/tenant_access_token/internal", yyjson_mut_write(d, 0, NULL));
    if (a) a->body_secret = true;
    yyjson_mut_doc_free(d);
}

static void ask_address(fs *s, yc_ch_out *out) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "AppID", s->app);
    yyjson_mut_obj_add_str(d, o, "AppSecret", YC_CH_SECRET("app_secret"));
    yc_ch_action *a = http(s, out, ID_ADDRESS, "POST", "/callback/ws/endpoint", yyjson_mut_write(d, 0, NULL));
    if (a) a->body_secret = true;
    yyjson_mut_doc_free(d);
}

static void renew(fs *s, yc_ch_out *out) {
    if (s->renewing) return;
    s->renewing = true;
    ask_token(s, out, ID_RENEW);
}

/* ---- frames ---- */
typedef struct { const unsigned char *p; size_t n; } slice;
typedef struct {   /* 1 SeqID, 2 LogID, 3 service, 4 method, 5 headers {1 key, 2 value}, 6 payload_encoding, 7 payload_type, 8 payload, 9 LogIDNew */
    uint64_t seq, log, service, method;
    struct { slice k, v; } h[FS_HEADERS_MAX];
    int nh;
    slice enc, type, payload, lognew;
} frame;
enum { M_CONTROL, M_DATA };

static bool frame_read(const void *p, size_t n, frame *f) {   /* (into p) */
    memset(f, 0, sizeof *f);
    yb_pb_reader r = yb_pb_of(p, n);
    yb_pb_field x;
    while (yb_pb_next(&r, &x)) {
        slice b = { x.data, x.len };
        if (x.wire == YB_PB_VARINT) switch (x.number) {
            case 1: f->seq = x.value; break;
            case 2: f->log = x.value; break;
            case 3: f->service = x.value; break;
            case 4: f->method = x.value; break;
            default: break;
        }
        else if (x.wire == YB_PB_BYTES) switch (x.number) {
            case 5:
                if (f->nh == FS_HEADERS_MAX) break;
                if (yb_pb_bytes(b.p, b.n, 1, &f->h[f->nh].k.p, &f->h[f->nh].k.n)) { yb_pb_bytes(b.p, b.n, 2, &f->h[f->nh].v.p, &f->h[f->nh].v.n); f->nh++; }
                break;
            case 6: f->enc = b; break;
            case 7: f->type = b; break;
            case 8: f->payload = b; break;
            case 9: f->lognew = b; break;
            default: break;
        }
    }
    return !r.broken;
}

static void put_header(yb_buf *b, const void *k, size_t kn, const void *v, size_t vn) {
    yb_buf h = { 0 };
    yb_pb_put_bytes(&h, 1, k, kn);
    yb_pb_put_bytes(&h, 2, v, vn);
    yb_pb_put_bytes(b, 5, h.p, h.len);
    yb_buf_free(&h);
}

static void ws_send(yc_ch_out *out, yb_buf *b) {   /* taken */
    yc_ch_action *a = yc_ch_add(out, YC_CHA_WS_SEND);
    if (!a) { yb_buf_free(b); return; }
    a->nbody = b->len;
    a->body = yb_buf_take(b);
}

static void ping(fs *s, int64_t now, yc_ch_out *out) {   /* (the four numbers and the headers are required there: written though 0) */
    yb_buf b = { 0 };
    yb_pb_put_varint(&b, 1, 0);
    yb_pb_put_varint(&b, 2, 0);
    yb_pb_put_varint(&b, 3, s->service);
    yb_pb_put_varint(&b, 4, M_CONTROL);
    put_header(&b, "type", 4, "ping", 4);
    ws_send(out, &b);
    s->pinged = now;
    timer(out, T_PING, s->ping);
}

static void got(const frame *f, yc_ch_out *out) {   /* the frame back: as it came, and that it was got */
    static const char OK[] = "{\"code\":200,\"headers\":null,\"data\":null}";
    yb_buf b = { 0 };
    yb_pb_put_varint(&b, 1, f->seq);
    yb_pb_put_varint(&b, 2, f->log);
    yb_pb_put_varint(&b, 3, f->service);
    yb_pb_put_varint(&b, 4, f->method);
    for (int i = 0; i < f->nh; i++) put_header(&b, f->h[i].k.p, f->h[i].k.n, f->h[i].v.p, f->h[i].v.n);
    put_header(&b, "biz_rt", 6, "1", 1);
    if (f->enc.n) yb_pb_put_bytes(&b, 6, f->enc.p, f->enc.n);
    if (f->type.n) yb_pb_put_bytes(&b, 7, f->type.p, f->type.n);
    yb_pb_put_bytes(&b, 8, OK, sizeof OK - 1);
    if (f->lognew.n) yb_pb_put_bytes(&b, 9, f->lognew.p, f->lognew.n);
    ws_send(out, &b);
}

static bool header(const frame *f, const char *key, char *out, size_t cap) {   /* "" when it is not there */
    out[0] = 0;
    for (int i = 0; i < f->nh; i++)
        if (f->h[i].k.n == strlen(key) && !memcmp(f->h[i].k.p, key, f->h[i].k.n)) {
            size_t n = f->h[i].v.n < cap - 1 ? f->h[i].v.n : cap - 1;
            if (n) memcpy(out, f->h[i].v.p, n);
            out[n] = 0;
            return true;
        }
    return false;
}

/* a piece of an event: the whole of it (malloc'd) with its last one, else NULL */
static char *whole(fs *s, const frame *f, int sum, int64_t now, size_t *n) {
    char id[YC_CH_NAME_MAX + 1], num[16];
    header(f, "message_id", id, sizeof id);
    header(f, "seq", num, sizeof num);
    int seq = atoi(num), at = -1, spare = 0;
    if (sum > FS_PIECES_MAX || seq < 0 || seq >= sum || !id[0]) return NULL;
    for (int i = 0; i < FS_GROUPS_MAX; i++) {
        if (s->group[i] && now - s->group[i]->at > FS_PIECES_WAIT) drop_group(s, i);
        if (s->group[i] && !strcmp(s->group[i]->id, id)) at = i;
    }
    if (at < 0) {
        for (int i = 0; i < FS_GROUPS_MAX; i++) {
            if (!s->group[i]) { spare = i; break; }
            if (s->group[i]->at < s->group[spare]->at) spare = i;
        }
        drop_group(s, spare);
        at = spare;
        s->group[at] = calloc(1, sizeof *s->group[at]);
        if (!s->group[at]) abort();
        yb_snprintf(s->group[at]->id, sizeof s->group[at]->id, "%s", id);
        s->group[at]->sum = sum;
    }
    pieces *g = s->group[at];
    if (g->sum != sum || g->part[seq].p || !f->payload.n) return NULL;
    if (g->bytes + f->payload.n > FS_EVENT_MAX) { drop_group(s, at); return NULL; }
    g->part[seq].p = malloc(f->payload.n);
    if (!g->part[seq].p) abort();
    memcpy(g->part[seq].p, f->payload.p, f->payload.n);
    g->part[seq].n = f->payload.n;
    g->bytes += f->payload.n;
    g->at = now;
    if (++g->got < sum) return NULL;
    char *all = malloc(g->bytes + 1);
    if (!all) abort();
    *n = 0;
    for (int i = 0; i < sum; i++) { memcpy(all + *n, g->part[i].p, g->part[i].n); *n += g->part[i].n; }
    all[*n] = 0;
    drop_group(s, at);
    return all;
}

/* ---- events ---- */
static const char *str(yyjson_val *o, const char *key) { return yyjson_get_str(yyjson_obj_get(o, key)); }
static char *clip(const char *s) { return s && *s ? yb_strndup(s, yb_utf8_cut(s, strlen(s), YC_CH_NAME_MAX)) : NULL; }

static bool id_ok(const char *s) {   /* an id of theirs as one goes into an address */
    size_t n = s ? strlen(s) : 0;
    if (!n || n > YC_CH_NAME_MAX) return false;
    for (size_t i = 0; i < n; i++) if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '_' || s[i] == '-')) return false;
    return true;
}

/* words of a message, each "@_user_N" in it the name it stands for; the bot's own taken out */
static void put_words(const fs *s, yb_buf *b, const char *t, yyjson_val *mentions) {
    for (const char *p = t; p && *p;) {
        size_t run = strcspn(p, "@");
        yb_buf_append(b, p, run);
        p += run;
        if (!*p) break;
        if (!strncmp(p, "@_all", 5)) { yb_buf_puts(b, "@all"); p += 5; continue; }
        size_t kl = !strncmp(p, "@_user_", 7) ? 7 + strspn(p + 7, "0123456789") : 0, i, n;
        yyjson_val *m, *is = NULL;
        if (kl > 7 && yyjson_is_arr(mentions)) yyjson_arr_foreach(mentions, i, n, m) {
            const char *k = str(m, "key");
            if (k && strlen(k) == kl && !strncmp(k, p, kl)) is = m;
        }
        if (!is) { yb_buf_append(b, p, 1); p++; continue; }
        const char *who = str(yyjson_obj_get(is, "id"), "open_id"), *name = str(is, "name");
        p += kl;
        if (who && s->me[0] && !strcmp(who, s->me)) { while (*p == ' ') p++; continue; }
        yb_buf_puts(b, "@");
        yb_buf_puts(b, name ? name : "?");
    }
}

/* rich text: its title, then a line a paragraph; pictures and the like left out */
static void put_post(const fs *s, yb_buf *b, yyjson_val *post, yyjson_val *mentions) {
    const char *title = str(post, "title");
    if (title && *title) { put_words(s, b, title, mentions); yb_buf_puts(b, "\n"); }
    yyjson_val *paras = yyjson_obj_get(post, "content"), *para, *x;
    size_t i, n, j, m;
    if (yyjson_is_arr(paras)) yyjson_arr_foreach(paras, i, n, para) {
        if (i) yb_buf_puts(b, "\n");
        if (b->len > 4 * YC_CH_TEXT_MAX) break;   /* (cut anyway) */
        if (yyjson_is_arr(para)) yyjson_arr_foreach(para, j, m, x) {
            const char *tag = str(x, "tag"), *t = str(x, "text"), *href = str(x, "href");
            if (!tag) continue;
            if (!strcmp(tag, "at")) { const char *key = str(x, "user_id"); put_words(s, b, key && key[0] == '@' ? key : "", mentions); }   /* (its own words: "@_user_1") */
            else if (!strcmp(tag, "code_block")) { yb_buf_puts(b, "```\n"); yb_buf_puts(b, t ? t : ""); yb_buf_puts(b, "\n```"); }
            else if (t) {
                put_words(s, b, t, mentions);
                if (href && strcmp(href, t)) { yb_buf_puts(b, " ("); yb_buf_puts(b, href); yb_buf_puts(b, ")"); }
            }
        }
    }
}

static void message(fs *s, yyjson_val *event, yc_ch_out *out) {
    yyjson_val *m = yyjson_obj_get(event, "message"), *sender = yyjson_obj_get(event, "sender"), *mentions = yyjson_obj_get(m, "mentions"), *x;
    const char *mid = str(m, "message_id"), *chat = str(m, "chat_id"), *kind = str(m, "message_type"), *content = str(m, "content");
    const char *from = str(yyjson_obj_get(sender, "sender_id"), "open_id"), *who = str(sender, "sender_type"), *type = str(m, "chat_type"), *at = str(m, "create_time");
    if (!id_ok(mid) || !chat || !*chat || !id_ok(from) || !kind) return;
    yyjson_doc *cd = content ? yyjson_read(content, strlen(content), 0) : NULL;
    yb_buf b = { 0 };
    if (!strcmp(kind, "text")) put_words(s, &b, str(yyjson_doc_get_root(cd), "text"), mentions);
    else if (!strcmp(kind, "post")) put_post(s, &b, yyjson_doc_get_root(cd), mentions);
    else { yyjson_doc_free(cd); return; }   /* (a sticker, a call, a card ..: nothing it could answer) */
    yyjson_doc_free(cd);
    yc_ch_action *a = yc_ch_add(out, YC_CHA_EVENT);
    if (!a) { yb_buf_free(&b); return; }
    yc_ch_event *e = &a->ev;
    e->key = yb_printf("fs:%s", mid);   /* (its own words: a message sent again is known by this, not by the event's id) */
    e->at = at ? (int64_t)(strtoll(at, NULL, 10) / 1000) : 0;
    e->from_id = yb_strdup(from);
    size_t fl = strlen(from);
    e->from_name = yb_printf("\xe2\x80\xa6%s", from + (fl > 6 ? fl - 6 : 0));   /* (a name takes a permission more) */
    e->reply_to = yb_printf("u:%s", from);
    e->from_bot = !who || strcmp(who, "user");
    e->place = clip(chat);
    e->place_kind = type && !strcmp(type, "p2p") ? YC_CH_PRIVATE : YC_CH_GROUP;
    size_t i, n;
    if (yyjson_is_arr(mentions)) yyjson_arr_foreach(mentions, i, n, x) {
        const char *id = str(yyjson_obj_get(x, "id"), "open_id");
        if (id && s->me[0] && !strcmp(id, s->me)) e->mentions_me = true;
    }
    while (b.len && (b.p[b.len - 1] == ' ' || b.p[b.len - 1] == '\n')) b.len--;
    size_t cut = b.len ? yb_utf8_cut(b.p, b.len, YC_CH_TEXT_MAX) : 0;
    e->cut = cut < b.len;
    e->text = b.len ? yb_strndup(b.p, cut) : yb_strdup("");
    yb_buf_free(&b);
    e->ref = yb_printf("m:%s", mid);
    e->quotes = clip(str(m, "parent_id"));
}

static void event(fs *s, const char *p, size_t n, yc_ch_out *out) {
    yyjson_doc *d = yyjson_read(p, n, 0);
    yyjson_val *root = yyjson_doc_get_root(d);
    const char *type = str(yyjson_obj_get(root, "header"), "event_type");
    if (type && !strcmp(type, "im.message.receive_v1")) message(s, yyjson_obj_get(root, "event"), out);
    yyjson_doc_free(d);
}

static void ws_message(fs *s, const yc_ch_input *in, yc_ch_out *out) {
    frame f;
    char type[16], sum[16];
    if (!s->on || !frame_read(in->body, in->nbody, &f)) return;
    header(&f, "type", type, sizeof type);
    if (f.method == M_CONTROL) {   /* a pong: the time between pings may come with it (longer than it began with: no, the host's idle time is by that) */
        yyjson_doc *d = !strcmp(type, "pong") && f.payload.n ? yyjson_read((const char *)f.payload.p, f.payload.n, 0) : NULL;
        int every = yyjson_get_int(yyjson_obj_get(yyjson_doc_get_root(d), "PingInterval"));
        if (every >= 10 && every < s->ping) { s->ping = every; timer(out, T_PING, every); }
        yyjson_doc_free(d);
        return;
    }
    if (f.method != M_DATA) return;
    header(&f, "sum", sum, sizeof sum);
    int k = atoi(sum);
    size_t n = f.payload.n;
    char *all = k > 1 ? whole(s, &f, k, in->now, &n) : NULL;
    if (k > 1 && !all) return;
    if (!strcmp(type, "event") && n) event(s, all ? all : (const char *)f.payload.p, n, out);
    got(&f, out);
    free(all);
}

/* ---- answers ---- */
static bool token_code(int64_t c) { return c == 99991661 || c == 99991663 || c == 99991664 || c == 99991665 || c == 99991668 || c == 99991671 || c == 99991677; }
static bool busy_code(int64_t c) { return c == 99991400 || c == 230020 || c == 230049 || c == 11232 || c == 11233; }

static void token_put(fs *s, yyjson_val *root, yc_ch_out *out) {
    const char *t = str(root, "tenant_access_token");
    if (!t || strlen(t) > FS_TOKEN_MAX || strpbrk(t, "\r\n")) return;
    free(s->token);
    s->token = yb_strdup(t);
    int64_t lasts = yyjson_get_sint(yyjson_obj_get(root, "expire"));
    timer(out, T_RENEW, lasts > 360 ? (lasts > 86400 ? 86400 : lasts) - 300 : 60);
}

static void address(fs *s, yyjson_val *data, yc_ch_out *out) {
    const char *url = str(data, "URL"), *q = url ? strstr(url, "service_id=") : NULL;
    if (!url || strncmp(url, "wss://", 6) || strlen(url) > 4096) { state(s, out, YC_CH_ERROR, "no address to connect to"); return; }
    s->service = q ? strtoull(q + 11, NULL, 10) : 0;
    int every = yyjson_get_int(yyjson_obj_get(yyjson_obj_get(data, "ClientConfig"), "PingInterval"));
    s->ping = every >= 10 && every <= 600 ? every : FS_PING;
    yc_ch_action *a = yc_ch_add(out, YC_CHA_WS_OPEN);
    if (!a) return;
    a->url = yb_strdup(url);
    a->idle_ms = (2 * s->ping + 5) * 1000;
}

static void http_done(fs *s, const yc_ch_input *in, yc_ch_out *out) {
    yyjson_doc *d = in->body && in->nbody ? yyjson_read(in->body, in->nbody, 0) : NULL;
    yyjson_val *root = yyjson_doc_get_root(d), *data = yyjson_obj_get(root, "data");
    int64_t code = yyjson_is_int(yyjson_obj_get(root, "code")) ? yyjson_get_sint(yyjson_obj_get(root, "code")) : -1;
    bool ok = !in->failed && in->status == 200 && code == 0;
    const char *msg = str(root, "msg");
    char *why = ok ? NULL : code > 0 ? yb_printf("%s (%lld)", msg && *msg ? msg : "refused", (long long)code) : in->status ? yb_printf("HTTP %d", in->status) : yb_strdup("no answer");
    if (in->id >= ID_SEND) {
        yc_ch_action *a = yc_ch_add(out, YC_CHA_SENT);
        if (a) {
            a->id = (in->id - ID_SEND) / 4;
            a->sent = ok ? YC_CH_SENT_OK : in->failed || in->status >= 500 || in->status == 429 || code < 0 || token_code(code) || busy_code(code) ? YC_CH_SENT_AGAIN : YC_CH_SENT_NEVER;
            a->why = why ? yb_strdup(why) : NULL;
            if (ok) a->msg = clip(str(data, "message_id"));
        }
        if (token_code(code)) renew(s, out);
    } else if (in->id == ID_RENEW) {   /* (the old one goes on for some minutes: asked again in one) */
        s->renewing = false;
        if (ok) token_put(s, root, out);
        else timer(out, T_RENEW, 60);
    } else if (!ok) {
        bool refused = in->id == ID_TOKEN && (code == 10003 || code == 10012 || code == 10013 || code == 10014 || code == 10015);
        state(s, out, refused ? YC_CH_BAD_CREDENTIALS : YC_CH_ERROR, why);
    } else if (in->id == ID_TOKEN) {
        token_put(s, root, out);
        if (s->token) http(s, out, ID_ME, "GET", "/open-apis/bot/v3/info", NULL);
        else state(s, out, YC_CH_ERROR, "no token");
    } else if (in->id == ID_ME) {
        const char *me = str(yyjson_obj_get(root, "bot"), "open_id");
        yb_snprintf(s->me, sizeof s->me, "%s", me ? me : "");
        if (s->me[0]) ask_address(s, out);
        else state(s, out, YC_CH_ERROR, "the app has no bot (add that ability to it, and publish it)");
    } else if (in->id == ID_ADDRESS) address(s, data, out);
    free(why);
    yyjson_doc_free(d);
}

/* ---- sending ---- */
static char *plain(const char *t, size_t max) {   /* words for a text message: "<at .." in them is no mention (it could call a whole group) */
    size_t n = strlen(t), k = yb_utf8_cut(t, n, max);
    yb_buf b = { 0 };
    for (size_t i = 0; i < k; i++) {
        yb_buf_append(&b, t + i, 1);
        if (t[i] == '<' && i + 2 < k && (t[i + 1] | 32) == 'a' && (t[i + 2] | 32) == 't') yb_buf_puts(&b, "\xe2\x80\x8b");
    }
    if (k < n) yb_buf_puts(&b, "\n\xe2\x80\xa6 (cut)");
    if (!b.len) yb_buf_puts(&b, "\xe2\x80\x94");
    return yb_buf_take(&b);
}

/* to a ref: "m:<message>" a reply to it, "u:<open_id>" to that person; msg_type and content as the platform has them */
static void deliver(fs *s, const yc_ch_input *in, int as, const char *msg_type, const char *content, yc_ch_out *out) {
    const char *ref = in->ref ? in->ref : "", *id = ref[0] && ref[1] == ':' ? ref + 2 : "";
    if (!id_ok(id) || (ref[0] != 'm' && ref[0] != 'u')) {   /* (one it never gave) */
        yc_ch_action *a = yc_ch_add(out, YC_CHA_SENT);
        if (a) { a->id = in->id; a->sent = YC_CH_SENT_NEVER; a->why = yb_strdup("bad ref"); }
        return;
    }
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    if (ref[0] == 'u') yyjson_mut_obj_add_str(d, o, "receive_id", id);
    yyjson_mut_obj_add_str(d, o, "msg_type", msg_type);
    yyjson_mut_obj_add_str(d, o, "content", content);
    uint64_t h = 1469598103934665603u;   /* (sent again: the same, and not said twice within the hour; another's with this number: not) */
    for (const char *p = ref; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211u;
    for (const char *p = content; *p; p++) h = (h ^ (unsigned char)*p) * 1099511628211u;
    char uuid[48];
    yb_snprintf(uuid, sizeof uuid, "yc-%lld-%016llx", (long long)in->id, (unsigned long long)h);
    yyjson_mut_obj_add_str(d, o, "uuid", uuid);
    char *path = ref[0] == 'm' ? yb_printf("/open-apis/im/v1/messages/%s/reply", id) : yb_strdup("/open-apis/im/v1/messages?receive_id_type=open_id");
    http(s, out, ID_SEND + in->id * 4 + as, "POST", path, yyjson_mut_write(d, 0, NULL));
    free(path);
    yyjson_mut_doc_free(d);
}

static void send(fs *s, const yc_ch_input *in, bool question, yc_ch_out *out) {
    yb_buf b = { 0 };
    yb_buf_puts(&b, in->text ? in->text : "");
    for (int i = 0; question && i < in->noptions && i < YC_CH_OPTIONS_MAX; i++) { yb_buf_puts(&b, i ? "\n- " : "\n\n- "); yb_buf_puts(&b, in->options[i] ? in->options[i] : "?"); }
    char *t = plain(b.p ? b.p : "", FS_OUT_MAX);
    yb_buf_free(&b);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "text", t);
    char *content = yyjson_mut_write(d, 0, NULL);
    deliver(s, in, question ? AS_QUESTION : AS_REPLY, "text", content ? content : "{}", out);
    free(content);
    yyjson_mut_doc_free(d);
    free(t);
}

static void fs_input(void *st, const yc_ch_input *in, yc_ch_out *out) {
    fs *s = st;
    switch (in->kind) {
    case YC_CHI_START: {
        char *app = yc_ch_config_get(in->config, "app_id"), *lark = yc_ch_config_get(in->config, "lark");
        s->site = lark && !strcmp(lark, "1") ? "https://open.larksuite.com" : "https://open.feishu.cn";
        yb_snprintf(s->app, sizeof s->app, "%s", app ? app : "");
        free(app); free(lark);
        free(s->token);
        s->token = NULL;
        s->renewing = false;
        for (int i = 0; i < FS_GROUPS_MAX; i++) drop_group(s, i);
        state(s, out, YC_CH_CONNECTING, NULL);
        ask_token(s, out, ID_TOKEN);
        break;
    }
    case YC_CHI_STOP: s->on = false; break;
    case YC_CHI_TIMER:
        if (in->id == T_RENEW) renew(s, out);
        else if (in->id == T_PING && s->on) {
            if (in->now - s->pinged > s->ping + FS_SLEPT) state(s, out, YC_CH_ERROR, "the computer was asleep");
            else ping(s, in->now, out);
        }
        break;
    case YC_CHI_WS_OPEN: state(s, out, YC_CH_CONNECTED, NULL); ping(s, in->now, out); break;
    case YC_CHI_WS_MESSAGE: ws_message(s, in, out); break;
    case YC_CHI_WS_CLOSED: state(s, out, YC_CH_ERROR, in->why ? in->why : "the connection ended"); break;
    case YC_CHI_HTTP_DONE: http_done(s, in, out); break;
    case YC_CHI_SEND_REPLY: send(s, in, false, out); break;
    case YC_CHI_SEND_PROMPT: send(s, in, true, out); break;
    default: break;
    }
}

static char *fs_person(const char *id) { return id_ok(id) ? yb_printf("u:%s", id) : NULL; }

static const yc_ch_field FS_FIELDS[] = {
    { "app_id", YC_T("core-ch-feishu-app-id"), YC_T("core-ch-feishu-app-id-hint"), YC_CHF_TEXT, true },
    { "app_secret", YC_T("core-ch-feishu-app-secret"), NULL, YC_CHF_SECRET, true },
    { "lark", YC_T("core-ch-feishu-lark"), NULL, YC_CHF_SWITCH, false },
};

const yc_channel_kind yc_ch_feishu = {
    .id = "feishu", .name = "Feishu", .label = YC_T("core-ch-feishu-name"), .note = YC_T("core-ch-feishu-note"), .person = YC_T("core-ch-feishu-person"),
    .fields = FS_FIELDS, .nfields = (int)(sizeof FS_FIELDS / sizeof FS_FIELDS[0]), .ws = true, .signup = &yc_ch_feishu_signup, .person_ref = fs_person,
    .open = fs_open, .close = fs_close, .input = fs_input,
};
