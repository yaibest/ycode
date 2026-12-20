/* An HTTP response's head (httphead.h). */
#include "base/httphead.h"
#include <string.h>

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* "HTTP/1.1 200 OK", "HTTP/2 404", "HTTP/1.0 301 Moved": the code, -1 not a status line */
static int status_of(const char *p, size_t n) {
    if (n < 10 || memcmp(p, "HTTP/", 5)) return -1;   /* ("HTTP/2 200": 10) */
    size_t i = 5;
    while (i < n && ((p[i] >= '0' && p[i] <= '9') || p[i] == '.')) i++;
    if (i == 5 || i >= n || p[i] != ' ') return -1;
    i++;
    if (i + 3 > n) return -1;
    int code = 0;
    for (int k = 0; k < 3; k++, i++) {
        if (p[i] < '0' || p[i] > '9') return -1;
        code = code * 10 + (p[i] - '0');
    }
    if (i < n && p[i] != ' ' && p[i] != '\r' && p[i] != '\n') return -1;
    return code >= 100 ? code : -1;
}

int yb_http_head_parse(const char *p, size_t n, int *status, size_t *head_len) {
    size_t lim = n < YB_HTTP_HEAD_LIMIT ? n : YB_HTTP_HEAD_LIMIT;
    size_t line = 0;   /* where the current line starts */
    int code = -2;     /* -2: the status line not whole yet */
    for (size_t i = 0; i < lim; i++) {
        if (p[i] != '\n') continue;
        size_t e = i;
        if (e > line && p[e - 1] == '\r') e--;
        if (line == 0) {
            code = status_of(p, e);
            if (code < 0) return -1;
        } else if (e == line) {
            *status = code;
            *head_len = i + 1;
            return 1;
        } else {
            const char *c = memchr(p + line, ':', e - line);
            if (!c || c == p + line) {
                if (p[line] != ' ' && p[line] != '\t') return -1;   /* (a folded line: an old form, taken) */
            }
            for (const char *q = p + line; q < (c ? c : p + line); q++)
                if (*q == ' ' || *q == '\t' || (unsigned char)*q < 0x20) return -1;
        }
        line = i + 1;
    }
    if (n >= YB_HTTP_HEAD_LIMIT) return -1;
    if (code == -2 && memcmp(p, "HTTP/", n < 5 ? n : 5)) return -1;   /* cannot become a status line */
    return 0;
}

const char *yb_http_head_get(const char *head, size_t n, const char *name, size_t *len) {
    size_t nl = strlen(name);
    size_t i = 0;
    while (i < n) {
        const char *nlp = memchr(head + i, '\n', n - i);
        size_t e = nlp ? (size_t)(nlp - head) : n;
        size_t le = e;
        if (le > i && head[le - 1] == '\r') le--;
        if (le - i > nl && head[i + nl] == ':') {
            bool same = true;
            for (size_t k = 0; k < nl && same; k++) same = lower(head[i + k]) == lower(name[k]);
            if (same) {
                size_t s = i + nl + 1;
                while (s < le && (head[s] == ' ' || head[s] == '\t')) s++;
                size_t t = le;
                while (t > s && (head[t - 1] == ' ' || head[t - 1] == '\t')) t--;
                *len = t - s;
                return head + s;
            }
        }
        i = e + 1;
    }
    *len = 0;
    return NULL;
}
