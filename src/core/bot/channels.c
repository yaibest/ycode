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
    &yc_ch_feishu,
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

/* ---- files ---- */
static unsigned next_char(const char *s, size_t *i) {   /* s: well formed */
    const unsigned char *p = (const unsigned char *)s + *i;
    int len = p[0] < 0x80 ? 1 : p[0] < 0xE0 ? 2 : p[0] < 0xF0 ? 3 : 4;
    unsigned c = len == 1 ? p[0] : len == 2 ? p[0] & 0x1Fu : len == 3 ? p[0] & 0x0Fu : p[0] & 0x07u;
    for (int k = 1; k < len; k++) c = c << 6 | (p[k] & 0x3Fu);
    *i += (size_t)len;
    return c;
}

static bool device_name(const char *s) {   /* CON, COM1.txt: Windows' own, whatever follows the first dot */
    static const char *const NAMES[] = { "con", "prn", "aux", "nul", "com", "lpt" };
    size_t n = strcspn(s, ".");
    char low[5] = { 0 };
    if (n < 3 || n > 4) return false;
    for (size_t i = 0; i < n; i++) low[i] = (char)(s[i] >= 'A' && s[i] <= 'Z' ? s[i] | 32 : s[i]);
    for (int i = 0; i < 6; i++) if (!strncmp(low, NAMES[i], 3) && (i < 4 ? n == 3 : n == 4 && low[3] >= '1' && low[3] <= '9')) return true;
    return false;
}

char *yc_ch_file_name(const char *name) {
    yb_buf b = { 0 };
    const char *s = name ? name : "";
    if (!yb_utf8_valid(s, strlen(s))) s = "";
    for (const char *p = s; *p; p++) if (*p == '/' || *p == '\\') s = p + 1;
    for (size_t i = 0, n = strlen(s); i < n;) {
        size_t at = i;
        unsigned c = next_char(s, &i);
        if (c < 0x20 || (c >= 0x7F && c < 0xA0) || c == 0xFEFF || (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F)) continue;
        if (c < 0x80 && strchr("<>:\"|?*`", (int)c)) yb_buf_append(&b, "_", 1);
        else if (!b.len && (c == '.' || c == ' ')) yb_buf_append(&b, c == '.' ? "_" : "", c == '.' ? 1 : 0);
        else yb_buf_append(&b, s + at, i - at);
    }
    while (b.len && (b.p[b.len - 1] == ' ' || b.p[b.len - 1] == '.')) b.len--;
    char *out = b.len ? yb_strndup(b.p, b.len) : yb_strdup("file");
    yb_buf_free(&b);
    size_t n = strlen(out);
    if (n > YC_CH_FILENAME_MAX) {   /* (its ending kept: what it is) */
        const char *dot = strrchr(out, '.');
        size_t end = dot && strlen(dot) <= 16 ? strlen(dot) : 0;
        char *cut = yb_printf("%.*s%s", (int)yb_utf8_cut(out, n - end, YC_CH_FILENAME_MAX - end), out, end ? dot : "");
        free(out);
        out = cut;
    }
    if (device_name(out)) { char *u = yb_printf("_%s", out); free(out); out = u; }
    return out;
}

void yc_ch_form_field(yb_buf *b, const char *boundary, const char *name, const char *value) {
    char *s = yb_printf("--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n%s\r\n", boundary, name, value);
    yb_buf_puts(b, s);
    free(s);
}

void yc_ch_form_file(yb_buf *b, const char *boundary, const char *name, const char *filename) {
    char *safe = yc_ch_file_name(filename);   /* (no quote, no line break in it) */
    char *s = yb_printf("--%s\r\nContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\nContent-Type: application/octet-stream\r\n\r\n", boundary, name, safe);
    yb_buf_puts(b, s);
    free(s);
    free(safe);
}

char *yc_ch_form_end(const char *boundary) { return yb_printf("\r\n--%s--\r\n", boundary); }

/* ---- the actions' buffer ---- */
yc_ch_action *yc_ch_add(yc_ch_out *out, int kind) {
    if (out->n >= YC_CH_ACTIONS_MAX) { out->overflow = true; return NULL; }
    yc_ch_action *a = &out->a[out->n++];
    memset(a, 0, sizeof *a);
    a->kind = kind;
    return a;
}

void yc_ch_event_free(yc_ch_event *e) {
    free(e->key); free(e->from_id); free(e->from_name); free(e->reply_to); free(e->place); free(e->text); free(e->ref); free(e->quotes); free(e->album);
    for (int i = 0; i < e->nfiles; i++) { free(e->file[i].name); free(e->file[i].ref); }
    memset(e, 0, sizeof *e);
}

void yc_ch_event_copy(yc_ch_event *to, const yc_ch_event *e) {
    *to = *e;
    to->key = yb_strdup(e->key); to->from_id = yb_strdup(e->from_id); to->from_name = yb_strdup(e->from_name); to->reply_to = yb_strdup(e->reply_to);
    to->place = yb_strdup(e->place); to->text = yb_strdup(e->text); to->ref = yb_strdup(e->ref); to->quotes = yb_strdup(e->quotes); to->album = yb_strdup(e->album);
    for (int i = 0; i < e->nfiles; i++) { to->file[i].name = yb_strdup(e->file[i].name); to->file[i].ref = yb_strdup(e->file[i].ref); }
}

void yc_ch_action_free(yc_ch_action *a) {
    free(a->method); free(a->url); free(a->body); free(a->auth); free(a->from_id); free(a->reply_to); free(a->msg); free(a->why);
    free(a->key); free(a->value); free(a->boundary); free(a->tail);
    yc_ch_event_free(&a->ev);
    memset(a, 0, sizeof *a);
}

void yc_ch_out_free(yc_ch_out *out) {
    for (int i = 0; i < out->n; i++) yc_ch_action_free(&out->a[i]);
    out->n = 0;
    out->overflow = false;
}
