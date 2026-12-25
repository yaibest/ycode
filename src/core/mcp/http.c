/* HTTP/1.1 requests from bytes (http.h). */
#include "core/mcp/http.h"
#include "base/util.h"   /* yb_snprintf */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool name_is(const char *s, size_t n, const char *name) {
    size_t k = strlen(name);
    if (n != k) return false;
    for (size_t i = 0; i < n; i++) if (tolower((unsigned char)s[i]) != name[i]) return false;
    return true;
}

static void copy_trim(char *out, size_t cap, const char *s, size_t n) {
    while (n && (*s == ' ' || *s == '\t')) { s++; n--; }
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) n--;
    if (n >= cap) n = cap - 1;
    memcpy(out, s, n);
    out[n] = 0;
}

static const char *find(const char *s, size_t n, const char *pat) {
    size_t k = strlen(pat);
    for (size_t i = 0; i + k <= n; i++) if (!memcmp(s + i, pat, k)) return s + i;
    return NULL;
}

int yc_http_feed(yc_http_conn *c, const char *data, size_t n, yc_http_req *req) {
    if (c->used) {   /* the last request's bytes go */
        memmove(c->in.p, c->in.p + c->used, c->in.len - c->used);
        c->in.len -= c->used;
        c->used = 0;
    }
    if (n) {
        if (c->in.len + n > YC_HTTP_HEAD_MAX + YC_HTTP_BODY_MAX) return -1;
        yb_buf_append(&c->in, data, n);
    }
    const char *p = c->in.p;
    size_t len = c->in.len;
    if (!len) return 0;
    const char *end = find(p, len < YC_HTTP_HEAD_MAX ? len : YC_HTTP_HEAD_MAX, "\r\n\r\n");
    if (!end) return len >= YC_HTTP_HEAD_MAX ? -1 : 0;
    size_t head = (size_t)(end - p) + 4;
    memset(req, 0, sizeof *req);
    /* the request line: METHOD SP path SP HTTP/1.x */
    const char *eol = find(p, head, "\r\n");
    const char *sp1 = memchr(p, ' ', (size_t)(eol - p));
    const char *sp2 = sp1 ? memchr(sp1 + 1, ' ', (size_t)(eol - sp1 - 1)) : NULL;
    if (!sp1 || !sp2 || sp1 == p || sp2 == sp1 + 1) return -1;
    if ((size_t)(sp1 - p) >= sizeof req->method || (size_t)(sp2 - sp1 - 1) >= sizeof req->path) return -1;
    if ((size_t)(eol - sp2 - 1) < 8 || memcmp(sp2 + 1, "HTTP/1.", 7)) return -1;
    for (const char *c2 = p; c2 < sp1; c2++) if (*c2 < 'A' || *c2 > 'Z') return -1;   /* the bytes, NULs included */
    for (const char *c2 = sp1 + 1; c2 < sp2; c2++) if ((unsigned char)*c2 <= ' ' || *c2 == 0x7f) return -1;
    memcpy(req->method, p, (size_t)(sp1 - p));
    memcpy(req->path, sp1 + 1, (size_t)(sp2 - sp1 - 1));
    size_t clen = 0;
    bool have_len = false;
    for (const char *line = eol + 2; line < end;) {
        const char *le = find(line, (size_t)(end + 2 - line), "\r\n");
        if (!le) return -1;
        const char *colon = memchr(line, ':', (size_t)(le - line));
        if (!colon) return -1;
        size_t nl = (size_t)(colon - line);
        const char *v = colon + 1;
        size_t vn = (size_t)(le - v);
        if (name_is(line, nl, "content-length")) {
            char num[24];
            copy_trim(num, sizeof num, v, vn);
            if (!num[0] || have_len) return -1;   /* two lengths: a smuggling try */
            for (const char *d = num; *d; d++) if (!isdigit((unsigned char)*d)) return -1;
            if (strlen(num) > 9) return -1;
            clen = (size_t)strtoul(num, NULL, 10);
            have_len = true;
        } else if (name_is(line, nl, "transfer-encoding")) {
            return -1;   /* chunked: not taken (the MCP clients send a length) */
        } else if (name_is(line, nl, "authorization")) {
            copy_trim(req->auth, sizeof req->auth, v, vn);
        } else if (name_is(line, nl, "origin")) {
            req->origin = true;
        }
        line = le + 2;
    }
    if (clen > (c->body_max ? c->body_max : YC_HTTP_BODY_MAX)) return -2;
    if (len < head + clen) return 0;
    req->body = p + head;
    req->nbody = clen;
    c->used = head + clen;
    return 1;
}

void yc_http_free(yc_http_conn *c) { yb_buf_free(&c->in); c->used = 0; }

static const char *reason(int status) {
    switch (status) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Content Too Large";
    case 429: return "Too Many Requests";
    default: return "Error";
    }
}

char *yc_http_response(int status, const char *content_type, const char *body, size_t nbody, size_t *len) {
    char head[256];
    int h = yb_snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\n%s%s%sContent-Length: %zu\r\n%s\r\n", status, reason(status),
                     content_type ? "Content-Type: " : "", content_type ? content_type : "", content_type ? "\r\n" : "", nbody,
                     status == 405 ? "Allow: POST\r\n" : "");
    char *out = malloc((size_t)h + nbody + 1);
    if (!out) abort();
    memcpy(out, head, (size_t)h);
    if (nbody) memcpy(out + h, body, nbody);
    out[(size_t)h + nbody] = 0;
    *len = (size_t)h + nbody;
    return out;
}
