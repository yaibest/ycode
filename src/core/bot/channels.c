/* Every channel a bot can have (channel.h): the table the host, the bot's side and the window's form all read, and what
 * does not differ between them: a channel's settings checked and written down, its secrets put into a request, the
 * actions' buffer. Pure (test_channels, fuzz_channel). */
#include "core/bot/channel.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

const yc_channel_kind *const yc_channel_kinds[] = {
    &yc_ch_telegram,
    &yc_ch_test,
};
const int yc_nchannel_kinds = (int)(sizeof yc_channel_kinds / sizeof yc_channel_kinds[0]);

const yc_channel_kind *yc_ch_kind(const char *id) {
    for (int i = 0; id && i < yc_nchannel_kinds; i++)
        if (!strcmp(yc_channel_kinds[i]->id, id)) return yc_channel_kinds[i]->test && !getenv("YCODE_CHAN_TEST") ? NULL : yc_channel_kinds[i];
    return NULL;
}

const char *yc_ch_name(const char *id) {
    const yc_channel_kind *k = yc_ch_kind(id);
    return k ? k->name : id ? id : "?";
}

int yc_ch_field_at(const yc_channel_kind *k, const char *key) {
    for (int i = 0; key && i < k->nfields; i++) if (!strcmp(k->fields[i].key, key)) return i;
    return -1;
}

bool yc_ch_complete(const yc_channel_kind *k, char *const *values) {
    for (int i = 0; i < k->nfields; i++) if (k->fields[i].required && !(values[i] && *values[i])) return false;
    return true;
}

bool yc_ch_value_ok(const char *v) {
    size_t n = strlen(v);
    if (n > YC_CH_VALUE_MAX) return false;
    for (size_t i = 0; i < n; i++) if ((unsigned char)v[i] < 0x20 || v[i] == 0x7f) return false;
    return true;
}

char *yc_ch_config(const yc_channel_kind *k, char *const *values) {
    yb_buf b = { 0 };
    for (int i = 0; i < k->nfields; i++) {
        if (k->fields[i].kind == YC_CHF_SECRET || !values[i]) continue;
        yb_buf_puts(&b, k->fields[i].key);
        yb_buf_puts(&b, "=");
        yb_buf_puts(&b, values[i]);
        yb_buf_puts(&b, "\n");
    }
    char *out = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
    return out;
}

char *yc_ch_config_get(const char *lines, const char *key) {
    size_t kl = strlen(key);
    for (const char *p = lines; p && *p;) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if (n > kl && !strncmp(p, key, kl) && p[kl] == '=') return yb_strndup(p + kl + 1, n - kl - 1);
        p += n + (nl ? 1 : 0);
    }
    return NULL;
}

/* ---- a request's secrets ---- */
static void put(yb_buf *b, const char *v, int in) {
    static const char HEX[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)v; *p; p++) {
        bool plain = (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("-_.~:", *p);
        if (in == YC_CH_IN_URL && !plain) { char e[3] = { '%', HEX[*p >> 4], HEX[*p & 15] }; yb_buf_append(b, e, 3); }
        else if (in == YC_CH_IN_JSON && (*p == '"' || *p == '\\')) { char e[2] = { '\\', (char)*p }; yb_buf_append(b, e, 2); }
        else if (*p >= 0x20) yb_buf_append(b, (const char *)p, 1);   /* (no value has one below: yc_ch_value_ok) */
    }
}

char *yc_ch_fill(const yc_channel_kind *k, char *const *values, const char *s, int in) {
    static const char OPEN[] = "{secret:";
    const size_t ol = sizeof OPEN - 1;
    if (!s) return NULL;
    yb_buf b = { 0 };
    for (const char *p = s;;) {
        const char *q = strstr(p, OPEN), *end = q ? strchr(q, '}') : NULL;
        if (!end) { yb_buf_puts(&b, p); break; }
        yb_buf_append(&b, p, (size_t)(q - p));
        for (int i = 0; i < k->nfields; i++) {
            const yc_ch_field *f = &k->fields[i];
            size_t n = strlen(f->key);
            if (f->kind == YC_CHF_SECRET && values[i] && n == (size_t)(end - q) - ol && !strncmp(q + ol, f->key, n)) put(&b, values[i], in);
        }
        p = end + 1;
    }
    char *out = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
    return out;
}

void yc_ch_secrets_read(const yc_channel_kind *k, yyjson_val *v, char **values) {
    for (int i = 0; i < k->nfields; i++) {
        if (k->fields[i].kind != YC_CHF_SECRET || values[i]) continue;
        yyjson_val *x = yyjson_is_str(v) && !strcmp(k->fields[i].key, "token") ? v : yyjson_obj_get(v, k->fields[i].key);
        const char *s = yyjson_get_str(x);
        if (s && *s && strlen(s) == yyjson_get_len(x) && yc_ch_value_ok(s)) values[i] = yb_strdup(s);
    }
}

/* ---- the actions' buffer ---- */
yc_ch_action *yc_ch_add(yc_ch_out *out, int kind) {
    if (out->n >= YC_CH_ACTIONS_MAX) { out->overflow = true; return NULL; }
    yc_ch_action *a = &out->a[out->n++];
    memset(a, 0, sizeof *a);
    a->kind = kind;
    return a;
}

void yc_ch_out_free(yc_ch_out *out) {
    for (int i = 0; i < out->n; i++) {
        yc_ch_action *a = &out->a[i];
        free(a->method); free(a->url); free(a->body); free(a->auth); free(a->from_id); free(a->reply_to); free(a->msg); free(a->why);
        free(a->key); free(a->value);
        free(a->ev.key); free(a->ev.from_id); free(a->ev.from_name); free(a->ev.reply_to); free(a->ev.place); free(a->ev.text); free(a->ev.ref);
        free(a->ev.quotes);
    }
    out->n = 0;
    out->overflow = false;
}
