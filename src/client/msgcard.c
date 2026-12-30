/* J60: a message's cards read from its item's input (msgcard.h). */
#include "client/msgcard.h"
#include <string.h>
#include <yyjson.h>

/* s into a field of cap bytes, cut at a whole UTF-8 character; NUL and the other C0 controls made spaces */
static void field(char *out, size_t cap, yyjson_val *v) {
    out[0] = 0;
    if (!yyjson_is_str(v) || cap == 0) return;
    const char *s = yyjson_get_str(v);
    size_t n = yyjson_get_len(v);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;   /* not inside a character */
    }
    for (size_t i = 0; i < n; i++) out[i] = (unsigned char)s[i] < 0x20 ? ' ' : s[i];
    out[n] = 0;
}

static int num(yyjson_val *o, const char *key) {
    yyjson_val *v = yyjson_obj_get(o, key);
    if (!yyjson_is_int(v)) return -1;
    int64_t x = yyjson_get_sint(v);
    return x < 0 ? -1 : x > 0x7fffffff ? 0x7fffffff : (int)x;
}

static size_t size_of(yyjson_val *o, const char *key) {
    yyjson_val *v = yyjson_obj_get(o, key);
    if (!yyjson_is_int(v) || (yyjson_is_sint(v) && yyjson_get_sint(v) < 0)) return 0;
    return (size_t)yyjson_get_uint(v);
}

int yc_cards_read(const char *input, size_t n, size_t text_len, yc_card_view *out, int cap) {
    if (!input || n < 2 || n > YC_CARDS_JSON_MAX || input[0] != '[' || cap <= 0) return 0;
    yyjson_doc *d = yyjson_read(input, n, 0);
    yyjson_val *arr = yyjson_doc_get_root(d);
    int k = 0;
    size_t i, max;
    yyjson_val *o;
    yyjson_arr_foreach(arr, i, max, o) {
        if (k == cap || k == YC_CARDS_MAX) break;
        if (!yyjson_is_obj(o) || !yyjson_is_str(yyjson_obj_get(o, "kind"))) { k = 0; break; }   /* not cards (an attachment list) */
        yc_card_view *c = &out[k];
        memset(c, 0, sizeof *c);
        field(c->kind, sizeof c->kind, yyjson_obj_get(o, "kind"));
        yyjson_val *th = yyjson_obj_get(o, "thread");
        c->thread = yyjson_is_int(th) && yyjson_get_sint(th) > 0 ? yyjson_get_sint(th) : 0;
        yyjson_val *of = yyjson_obj_get(o, "work");
        c->work = yyjson_is_int(of) && yyjson_get_sint(of) > 0 ? yyjson_get_sint(of) : 0;
        field(c->title, sizeof c->title, yyjson_obj_get(o, "title"));
        field(c->role, sizeof c->role, yyjson_obj_get(o, "role"));
        field(c->agent, sizeof c->agent, yyjson_obj_get(o, "agent"));
        field(c->model, sizeof c->model, yyjson_obj_get(o, "model"));
        field(c->effort, sizeof c->effort, yyjson_obj_get(o, "effort"));
        field(c->end, sizeof c->end, yyjson_obj_get(o, "end"));
        field(c->worktree, sizeof c->worktree, yyjson_obj_get(o, "worktree"));
        field(c->branch, sizeof c->branch, yyjson_obj_get(o, "branch"));
        field(c->cmd, sizeof c->cmd, yyjson_obj_get(o, "cmd"));
        c->secs = num(o, "secs");
        c->used = num(o, "used");
        c->size = num(o, "size");
        c->files = num(o, "files");
        c->dirty = num(o, "dirty");   /* J58 */
        c->ahead = num(o, "ahead");
        c->git_late = yyjson_is_true(yyjson_obj_get(o, "git_late"));
        yyjson_val *en = yyjson_obj_get(o, "ended");
        c->ended = yyjson_is_int(en) && yyjson_get_sint(en) > 0 ? yyjson_get_sint(en) : 0;
        c->body_at = size_of(o, "body_at");
        c->body_len = size_of(o, "body_len");
        c->cut = size_of(o, "cut");
        c->turn_tokens = (int64_t)size_of(o, "turn_tokens");   /* J54 */
        c->spent_tokens = (int64_t)size_of(o, "spent_tokens");
        yyjson_val *tu = yyjson_obj_get(o, "turn_usd"), *su = yyjson_obj_get(o, "spent_usd");
        c->turn_usd = yyjson_is_num(tu) && yyjson_get_num(tu) >= 0 && yyjson_get_num(tu) < 1e9 ? yyjson_get_num(tu) : -1;
        c->spent_usd = yyjson_is_num(su) && yyjson_get_num(su) >= 0 && yyjson_get_num(su) < 1e9 ? yyjson_get_num(su) : -1;
        if (c->body_at > text_len || c->body_len > text_len - c->body_at) c->body_at = c->body_len = 0;   /* not in the text: none */
        if (c->cut && c->cut <= c->body_len) c->cut = 0;
        k++;
    }
    yyjson_doc_free(d);
    return k;
}

const char *yc_card_output(const char *body, size_t n, size_t *len) {
    size_t f = 0;
    while (f < n && body[f] == '`') f++;
    *len = n;
    if (f < 3 || n < 2 * f + 2 || body[f] != '\n' || body[n - f - 1] != '\n') return body;
    for (size_t i = n - f; i < n; i++) if (body[i] != '`') return body;
    *len = n - 2 * f - 2;   /* (its two lines and the end of the last one inside) */
    return body + f + 1;
}

int yc_card_tail(const char *s, size_t n, yc_card_line *out, int max) {
    int k = 0;
    for (size_t end = n; k < max;) {   /* from the end: the last one first */
        size_t at = end;
        bool any = false;
        while (at && s[at - 1] != '\n') { at--; any |= s[at] != ' ' && s[at] != '\t' && s[at] != '\r'; }
        if (any) out[k++] = (yc_card_line){ at, end - at };
        if (!at) break;
        end = at - 1;
    }
    for (int i = 0; i < k / 2; i++) { const yc_card_line x = out[i]; out[i] = out[k - 1 - i]; out[k - 1 - i] = x; }
    return k;
}
