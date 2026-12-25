/* What the Feishu channel (ch_feishu.c) says as a card: Markdown in the platform's own dialect, and a question with a button
 * a choice (docs/design/bot/feishu.md). Pure; fuzz_feishu, test_feishu.
 *
 * Its Markdown is CommonMark with tags of its own: <at id=all> calls a whole group, <link>, <audio> and others are read, and
 * any other tag is not shown at all. Nothing an agent writes is meant as one: outside code each "<" is written as an entity, but
 * an address in angle brackets. A picture there takes a key of the platform's (any other: the whole card is refused): it is
 * written as a link. */
#include "core/bot/ch_feishu.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <yyjson.h>

#define LABEL_MAX 100   /* a button's words, bytes */

static size_t line_end(const char *t, size_t n, size_t i) { while (i < n && t[i] != '\n') i++; return i; }

static size_t fence(const char *t, size_t n, size_t i, char *c) {   /* a fence at the beginning of a line: how long, 0 none */
    size_t p = i;
    while (p < n && p - i < 3 && t[p] == ' ') p++;
    if (p >= n || (t[p] != '`' && t[p] != '~')) return 0;
    size_t q = p;
    while (q < n && t[q] == t[p]) q++;
    *c = t[p];
    return q - p >= 3 ? q - p : 0;
}

/* a mention, in any words: not one any more */
static void put_code(yb_buf *b, const char *t, size_t n) {
    for (size_t i = 0; i < n; i++) {
        yb_buf_append(b, t + i, 1);
        if (t[i] == '<' && i + 2 < n && (t[i + 1] | 32) == 'a' && (t[i + 2] | 32) == 't') yb_buf_puts(b, "\xe2\x80\x8b");
    }
}

char *yc_feishu_plain(const char *t, size_t n) {
    yb_buf b = { 0 };
    put_code(&b, t, n);
    return b.p ? yb_buf_take(&b) : yb_strdup("");
}

char *yc_feishu_markdown(const char *t) {
    size_t n = strlen(t), open = 0;
    char open_c = 0;
    yb_buf b = { 0 };
    for (size_t i = 0; i < n;) {
        size_t e = line_end(t, n, i), next = e < n ? e + 1 : e;
        char c = 0;
        size_t f = fence(t, n, i, &c);
        if (open || f) {
            if (!open) { open = f; open_c = c; }
            else if (f >= open && c == open_c) open = 0;
            put_code(&b, t + i, next - i);
            i = next;
            continue;
        }
        while (i < next) {
            if (t[i] == '`') {   /* a code span: to as many again, in this paragraph's line */
                size_t k = i, q;
                while (k < next && t[k] == '`') k++;
                size_t run = k - i;
                for (q = k; q < next; ) {
                    if (t[q] != '`') { q++; continue; }
                    size_t w = q;
                    while (w < next && t[w] == '`') w++;
                    if (w - q == run) { k = w; break; }
                    q = w;
                }
                put_code(&b, t + i, k - i);
                i = k;
            } else if (t[i] == '\\' && i + 1 < next && t[i + 1] != '\n') {
                if (t[i + 1] == '<') yb_buf_puts(&b, "&#60;");
                else yb_buf_append(&b, t + i, 2);
                i += 2;
            } else if (t[i] == '<') {
                if (!strncmp(t + i, "<http://", 8) || !strncmp(t + i, "<https://", 9)) yb_buf_puts(&b, "<");
                else yb_buf_puts(&b, "&#60;");
                i++;
            } else if (t[i] == '!' && i + 1 < next && t[i + 1] == '[') i++;
            else yb_buf_append(&b, t + i++, 1);
        }
    }
    return b.p ? yb_buf_take(&b) : yb_strdup("");
}

/* whether it says more as Markdown than as plain words: a short answer stays an ordinary message (it can be copied, and shows in
 * a notification) */
bool yc_feishu_is_markdown(const char *t) {
    if (strstr(t, "**") || strchr(t, '`') || strstr(t, "](")) return true;
    for (const char *p = t; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
        while (*p == ' ') p++;
        size_t h = strspn(p, "#"), d = strspn(p, "0123456789");
        if ((h && h <= 6 && p[h] == ' ') || ((*p == '-' || *p == '*' || *p == '+' || *p == '>') && p[1] == ' ') || (d && d < 4 && (p[d] == '.' || p[d] == ')') && p[d + 1] == ' ') || *p == '|') return true;
    }
    return false;
}

static yyjson_mut_doc *card(yyjson_mut_val **elements) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *o = yyjson_mut_obj(d), *body = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_str(d, o, "schema", "2.0");
    *elements = yyjson_mut_arr(d);
    yyjson_mut_obj_add_val(d, body, "elements", *elements);
    yyjson_mut_obj_add_val(d, o, "body", body);
    return d;
}

static char *written(yyjson_mut_doc *d) {
    char *s = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return s;
}

char *yc_feishu_card(const char *text) {
    yyjson_mut_val *els;
    yyjson_mut_doc *d = card(&els);
    char *m = yc_feishu_markdown(text);
    yyjson_mut_val *e = yyjson_mut_arr_add_obj(d, els);
    yyjson_mut_obj_add_str(d, e, "tag", "markdown");
    yyjson_mut_obj_add_strcpy(d, e, "content", m);
    free(m);
    return written(d);
}

/* the question's words as they are (a command to agree to is not to look like another), a button a choice: its value comes back
 * with card.action.trigger */
char *yc_feishu_question(int64_t id, const char *text, const char *const *options, int n) {
    yyjson_mut_val *els;
    yyjson_mut_doc *d = card(&els);
    yyjson_mut_val *e = yyjson_mut_arr_add_obj(d, els), *t = yyjson_mut_obj_add_obj(d, e, "text");
    yyjson_mut_obj_add_str(d, e, "tag", "div");
    yyjson_mut_obj_add_str(d, t, "tag", "plain_text");
    yyjson_mut_obj_add_str(d, t, "content", text);
    char q[24];
    yb_snprintf(q, sizeof q, "%lld", (long long)id);
    for (int i = 0; i < n && i < YC_CH_OPTIONS_MAX; i++) {
        const char *o = options[i] && options[i][0] ? options[i] : "?";
        size_t len = strlen(o), k = yb_utf8_cut(o, len, LABEL_MAX);
        char *label = k < len ? yb_printf("%.*s\xe2\x80\xa6", (int)k, o) : yb_strdup(o);
        yyjson_mut_val *b = yyjson_mut_arr_add_obj(d, els);
        yyjson_mut_obj_add_str(d, b, "tag", "button");
        yyjson_mut_val *bt = yyjson_mut_obj_add_obj(d, b, "text");
        yyjson_mut_obj_add_str(d, bt, "tag", "plain_text");
        yyjson_mut_obj_add_strcpy(d, bt, "content", label);
        free(label);
        yyjson_mut_val *act = yyjson_mut_arr_add_obj(d, yyjson_mut_obj_add_arr(d, b, "behaviors"));
        yyjson_mut_obj_add_str(d, act, "type", "callback");
        yyjson_mut_val *v = yyjson_mut_obj_add_obj(d, act, "value");
        yyjson_mut_obj_add_strcpy(d, v, "q", q);
        yyjson_mut_obj_add_int(d, v, "n", i);
    }
    return written(d);
}
