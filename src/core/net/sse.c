/* Server-sent events (sse.h). */
#include "core/net/sse.h"
#include <string.h>

static void line_end(yc_sse *s, yc_sse_fn fn, void *u) {
    const char *p = s->line.p ? s->line.p : "";
    size_t n = s->line.len;
    if (!n) {   /* a blank line: the event */
        if (s->has_data) {
            size_t nd = s->data.len;
            if (nd && s->data.p[nd - 1] == '\n') nd--;
            s->events++;
            fn(u, s->event.p ? s->event.p : "", s->event.len, s->data.p ? s->data.p : "", nd);
        }
        s->data.len = 0;
        s->event.len = 0;
        s->has_data = false;
        return;
    }
    if (p[0] == ':') { s->line.len = 0; return; }
    const char *c = memchr(p, ':', n);
    size_t nf = c ? (size_t)(c - p) : n;
    const char *v = c ? c + 1 : p + n;
    size_t nv = c ? n - nf - 1 : 0;
    if (nv && *v == ' ') { v++; nv--; }
    if (nf == 4 && !memcmp(p, "data", 4)) {
        yb_buf_append(&s->data, v, nv);
        yb_buf_append(&s->data, "\n", 1);
        s->has_data = true;
    } else if (nf == 5 && !memcmp(p, "event", 5)) {
        s->event.len = 0;
        yb_buf_append(&s->event, v, nv);
    }
    s->line.len = 0;
}

int yc_sse_feed(yc_sse *s, const char *p, size_t n, yc_sse_fn fn, void *u) {
    if (s->broken) return -1;
    size_t max = s->max ? s->max : YC_SSE_EVENT_MAX;
    size_t i = 0;
    if (!s->started && n) {
        /* a BOM: dropped (it may come split; three bytes at most, judged once there are enough) */
        static const unsigned char bom[3] = { 0xef, 0xbb, 0xbf };
        size_t have = s->line.len;
        size_t k = 0;
        while (have + k < 3 && k < n && (unsigned char)p[k] == bom[have + k]) k++;
        if (have + k == 3) { s->line.len = 0; i = k; s->started = true; }
        else if (k == n && have + k < 3) { yb_buf_append(&s->line, p, n); return 0; }
        else s->started = true;   /* not a BOM: whatever was kept is the line's start */
    }
    size_t run = i;
    for (; i < n; i++) {
        char c = p[i];
        if (c != '\n' && c != '\r') { s->cr = false; continue; }
        if (c == '\n' && s->cr && i == run) { s->cr = false; run = i + 1; continue; }   /* CRLF split across pieces, or right after a CR */
        yb_buf_append(&s->line, p + run, i - run);
        if (s->line.len > max) { s->broken = true; return -1; }
        line_end(s, fn, u);
        if (s->data.len > max) { s->broken = true; return -1; }
        s->cr = c == '\r';
        if (s->cr && i + 1 < n && p[i + 1] == '\n') { i++; s->cr = false; }
        run = i + 1;
    }
    yb_buf_append(&s->line, p + run, n - run);
    if (s->line.len > max) { s->broken = true; return -1; }
    return 0;
}

void yc_sse_free(yc_sse *s) {
    yb_buf_free(&s->line);
    yb_buf_free(&s->data);
    yb_buf_free(&s->event);
    memset(s, 0, sizeof *s);
}
