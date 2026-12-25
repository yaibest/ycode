/* An app of the owner's own at Feishu or Lark by scanning a code (docs/design/bot/reach.md BR5): the platform's own way for
 * programs (the device flow of RFC 8628), instead of making one in its developer console and copying its secret here. A
 * yc_ch_signup (channel.h): pure, an input in, actions out. fuzz_feishu, test_feishu.
 *
 *   START -> begin: a code for this device and an address -> SHOW it, with what the app is to have written into it: a page
 *            there shows that to whoever scans it, who agrees -> asked every few seconds how it went -> the app's id and
 *            secret (FIELD each), who agreed (DONE)
 *
 * What the app is to have is JSON, gzip, base64url in the address: gzip's stored blocks, nothing compressed (a few hundred
 * bytes). The least that works: read what is written to it, or names it in a group; write; its messages' files; a card's
 * buttons ("preset" false: none of the platform's own set beside it). */
#include "core/bot/channel.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define SIGN_FEISHU "https://accounts.feishu.cn"
#define SIGN_LARK "https://accounts.larksuite.com"
#define SIGN_PATH "/oauth/v1/app/registration"
#define SIGN_ADDRESS_MAX 1000         /* an address shown, bytes (a code of it still has to be read by a phone) */
#define SIGN_LASTS_MAX 3600           /* seconds, whatever it says */

enum { ID_BEGIN = 1, ID_ASK };

static const char WANTS[] =
    "{\"preset\":false,\"scopes\":{\"tenant\":[\"im:message.p2p_msg:readonly\",\"im:message.group_at_msg:readonly\",\"im:message:send_as_bot\",\"im:resource\"]},"
    "\"events\":{\"items\":{\"tenant\":[\"im.message.receive_v1\"]}},\"callbacks\":{\"items\":[\"card.action.trigger\"]}}";

typedef struct {
    char *device, *name;
    bool lark, asking;
    int every;
    int64_t until;
} sign;

static void *sign_open(void) {
    sign *s = calloc(1, sizeof *s);
    if (!s) abort();
    return s;
}

static void sign_close(void *st) { sign *s = st; free(s->device); free(s->name); free(s); }

static void put_encoded(yb_buf *b, const char *t) {
    for (const unsigned char *p = (const unsigned char *)t; *p; p++) {
        char e[4];
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("-_.~", *p)) yb_buf_append(b, (const char *)p, 1);
        else { yb_snprintf(e, sizeof e, "%%%02X", *p); yb_buf_puts(b, e); }
    }
}

static uint32_t crc32_of(const unsigned char *p, size_t n) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
    }
    return ~c;
}

static char *wants(void) {   /* WANTS (under 64 KB: one stored block) in gzip, base64url without its "=" */
    size_t n = sizeof WANTS - 1;
    unsigned char *z = malloc(n + 23);
    if (!z) abort();
    static const unsigned char HEAD[10] = { 0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 0xff };
    memcpy(z, HEAD, 10);
    z[10] = 1;   /* the last block, stored: its length, and that turned over */
    z[11] = (unsigned char)n; z[12] = (unsigned char)(n >> 8);
    z[13] = (unsigned char)~n; z[14] = (unsigned char)(~n >> 8);
    memcpy(z + 15, WANTS, n);
    uint32_t c = crc32_of((const unsigned char *)WANTS, n);
    for (int i = 0; i < 4; i++) { z[15 + n + (size_t)i] = (unsigned char)(c >> (8 * i)); z[19 + n + (size_t)i] = (unsigned char)(n >> (8 * i)); }
    char *s = yb_base64(z, n + 23);
    free(z);
    for (char *p = s; *p; p++) { if (*p == '+') *p = '-'; else if (*p == '/') *p = '_'; else if (*p == '=') { *p = 0; break; } }
    return s;
}

static void post(const sign *s, yc_ch_out *out, int64_t id, char *body) {   /* taken */
    yc_ch_action *a = yc_ch_add(out, YC_CHA_HTTP);
    if (!a) { free(body); return; }
    a->id = id;
    a->method = yb_strdup("POST");
    a->url = yb_strdup(s->lark ? SIGN_LARK SIGN_PATH : SIGN_FEISHU SIGN_PATH);
    a->body = body;
    a->nbody = strlen(body);
    a->content_type = "application/x-www-form-urlencoded";
    a->total_ms = a->idle_ms = 30000;
}

static void ended(sign *s, yc_ch_out *out, int how, const char *why) {
    free(s->device);
    s->device = NULL;
    yc_ch_action *a = yc_ch_add(out, YC_CHA_SIGN);
    if (!a) return;
    a->sign = how;
    a->why = why && *why ? yb_strndup(why, yb_utf8_cut(why, strlen(why), 300)) : NULL;
}

static void ask(sign *s, yc_ch_out *out) {
    yb_buf b = { 0 };
    yb_buf_puts(&b, "action=poll&device_code=");
    put_encoded(&b, s->device);
    s->asking = true;
    post(s, out, ID_ASK, yb_buf_take(&b));
}

static void ask_later(const sign *s, yc_ch_out *out) {
    yc_ch_action *a = yc_ch_add(out, YC_CHA_TIMER);
    if (a) a->ms = (int64_t)s->every * 1000;
}

static const char *str(yyjson_val *o, const char *key) { return yyjson_get_str(yyjson_obj_get(o, key)); }

static void begun(sign *s, const yc_ch_input *in, yyjson_val *root, yc_ch_out *out) {
    const char *dev = str(root, "device_code"), *at = str(root, "verification_uri_complete"), *why = str(root, "error_description");
    if (!dev || !*dev || strlen(dev) > 1024 || !at || strncmp(at, "https://", 8)) { ended(s, out, YC_CH_SIGN_FAILED, in->failed ? "no answer" : why); return; }
    int64_t lasts = yyjson_get_sint(yyjson_obj_get(root, "expires_in"));   /* (what it says; its own libraries read "expire_in") */
    if (lasts <= 0) lasts = yyjson_get_sint(yyjson_obj_get(root, "expire_in"));
    if (lasts <= 0) lasts = 600;
    s->until = in->now + (lasts > SIGN_LASTS_MAX ? SIGN_LASTS_MAX : lasts);
    int every = yyjson_get_int(yyjson_obj_get(root, "interval"));
    s->every = every >= 1 && every <= 60 ? every : 5;
    char *w = wants();
    yb_buf b = { 0 };
    yb_buf_puts(&b, at);
    yb_buf_puts(&b, strchr(at, '?') ? "&" : "?");
    yb_buf_puts(&b, "from=sdk&tp=sdk&source=ycode");
    if (s->name && *s->name) { yb_buf_puts(&b, "&name="); put_encoded(&b, s->name); }
    yb_buf_puts(&b, "&addons=");
    yb_buf_puts(&b, w);
    free(w);
    char *url = yb_buf_take(&b);
    if (strlen(url) > SIGN_ADDRESS_MAX) { free(url); ended(s, out, YC_CH_SIGN_FAILED, "its address is too long"); return; }
    s->device = yb_strdup(dev);
    yc_ch_action *a = yc_ch_add(out, YC_CHA_SIGN);
    if (a) { a->sign = YC_CH_SIGN_SHOW; a->url = url; }
    else free(url);
    ask_later(s, out);
}

static void field(yc_ch_out *out, const char *key, const char *value) {
    yc_ch_action *a = yc_ch_add(out, YC_CHA_FIELD);
    if (a) { a->key = yb_strdup(key); a->value = yb_strdup(value); }
}

static void asked(sign *s, const yc_ch_input *in, yyjson_val *root, yc_ch_out *out) {
    s->asking = false;
    if (!s->device) return;
    yyjson_val *user = yyjson_obj_get(root, "user_info");
    const char *id = str(root, "client_id"), *secret = str(root, "client_secret"), *brand = str(user, "tenant_brand"), *err = str(root, "error"), *who = str(user, "open_id");
    if (brand && !strcmp(brand, "lark") && !s->lark) { s->lark = true; ask(s, out); return; }   /* (theirs is the other site's: the rest from there) */
    if (id && *id && secret && *secret && yc_ch_value_ok(id) && yc_ch_value_ok(secret)) {
        field(out, "app_id", id);
        field(out, "app_secret", secret);
        field(out, "lark", s->lark ? "1" : "0");
        ended(s, out, YC_CH_SIGN_DONE, NULL);
        if (out->n && out->a[out->n - 1].kind == YC_CHA_SIGN && who && *who && strlen(who) <= YC_CH_NAME_MAX) out->a[out->n - 1].from_id = yb_strdup(who);
        return;
    }
    if (err && !strcmp(err, "access_denied")) { ended(s, out, YC_CH_SIGN_REFUSED, NULL); return; }
    if (err && (!strcmp(err, "expired_token") || !strcmp(err, "invalid_grant"))) { ended(s, out, YC_CH_SIGN_EXPIRED, NULL); return; }
    if (err && !strcmp(err, "slow_down")) { if (s->every < 60) s->every += 5; }
    else if (err && strcmp(err, "authorization_pending")) {
        const char *why = str(root, "error_description");
        ended(s, out, YC_CH_SIGN_FAILED, why && *why ? why : err);
        return;
    }
    if (in->now >= s->until) ended(s, out, YC_CH_SIGN_EXPIRED, NULL);
    else ask_later(s, out);   /* (no answer this once: asked again) */
}

static void sign_input(void *st, const yc_ch_input *in, yc_ch_out *out) {
    sign *s = st;
    if (in->kind == YC_CHI_START) {
        free(s->name);
        s->name = yc_ch_config_get(in->config, "name");
        post(s, out, ID_BEGIN, yb_strdup("action=begin&archetype=PersonalAgent&auth_method=client_secret&request_user_info=open_id"));
    } else if (in->kind == YC_CHI_TIMER) {
        if (s->device && !s->asking) ask(s, out);
    } else if (in->kind == YC_CHI_HTTP_DONE) {
        yyjson_doc *d = in->body && in->nbody ? yyjson_read(in->body, in->nbody, 0) : NULL;   /* (not yet, refused ..: HTTP 400, said in the body) */
        if (in->id == ID_BEGIN && !s->device) begun(s, in, yyjson_doc_get_root(d), out);
        else if (in->id == ID_ASK) asked(s, in, yyjson_doc_get_root(d), out);
        yyjson_doc_free(d);
    }
}

const yc_ch_signup yc_ch_feishu_signup = { .label = YC_T("core-ch-feishu-scan"), .note = YC_T("core-ch-feishu-scan-note"), .open = sign_open, .close = sign_close, .input = sign_input };
