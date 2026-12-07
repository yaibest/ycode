#include "core/agent/jsonl.h"
#include <stdio.h>
#include <string.h>

static void line(yc_jsonl *j, const char *s, size_t n) {
    while (n && (s[n - 1] == '\r' || s[n - 1] == ' ')) n--;
    if (!n) return;
    yyjson_read_err e;
    yyjson_doc *doc = yyjson_read_opts((char *)s, n, 0, NULL, &e);
    if (!doc) {
        /* s is not NUL terminated: print at most n bytes (found by tests/fuzz/fuzz_jsonl) */
        fprintf(stderr, "ycode: agent sent a line that is not JSON (%s): %.*s\n", e.msg, (int)yc_utf8_cut(s, n, 120), s);
        return;
    }
    yyjson_val *root = yyjson_doc_get_root(doc);
    if (yyjson_is_obj(root) && j->on_object) j->on_object(j->u, root);
    yyjson_doc_free(doc);
}

bool yc_jsonl_feed(yc_jsonl *j, const char *data, size_t n) {
    const char *p = data, *end = data + n;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        if (!nl) { yc_buf_append(&j->partial, p, (size_t)(end - p)); break; }
        if (j->partial.len) {
            yc_buf_append(&j->partial, p, (size_t)(nl - p));
            line(j, j->partial.p, j->partial.len);
            j->partial.len = 0;
        } else {
            line(j, p, (size_t)(nl - p));
        }
        p = nl + 1;
    }
    if (j->partial.len > YC_JSONL_MAX_LINE) { j->partial.len = 0; return false; }
    return true;
}

void yc_jsonl_free(yc_jsonl *j) { yc_buf_free(&j->partial); }
