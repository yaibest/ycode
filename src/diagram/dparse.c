#include "diagram/dparse.h"
#include <string.h>

void yb_dl_init(yb_dlines *L, const char *code, size_t n) { L->p = code; L->end = code ? code + n : NULL; L->front = false; L->first = true; }

const char *yb_dp_skip(const char *s, const char *e) { while (s < e && (*s == ' ' || *s == '\t' || *s == '\r')) s++; return s; }
const char *yb_dp_rtrim(const char *s, const char *e) { while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) e--; return e; }
bool yb_dp_starts(const char *s, const char *e, const char *w) { size_t n = strlen(w); return (size_t)(e - s) >= n && !memcmp(s, w, n); }
bool yb_dp_word(const char *s, const char *e, const char *w) {
    size_t n = strlen(w);
    if (!yb_dp_starts(s, e, w)) return false;
    return s + n == e || s[n] == ' ' || s[n] == '\t' || s[n] == ':' || s[n] == '{' || s[n] == ';';
}
const char *yb_dp_find(const char *s, const char *e, const char *w) {
    size_t n = strlen(w);
    for (const char *p = s; p + n <= e; p++) if (!memcmp(p, w, n)) return p;
    return NULL;
}
bool yb_dp_ident(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || (unsigned char)c >= 0x80; }

bool yb_dl_next(yb_dlines *L, yb_dline *out) {
    while (L->p && L->p < L->end) {
        const char *nl = memchr(L->p, '\n', (size_t)(L->end - L->p)), *e = nl ? nl : L->end, *s = L->p;
        L->p = nl ? nl + 1 : L->end;
        int ind = 0;
        while (s < e && (*s == ' ' || *s == '\t')) { ind += *s == '\t' ? 4 : 1; s++; }
        e = yb_dp_rtrim(s, e);
        if (s >= e) continue;
        bool rule = e - s == 3 && !memcmp(s, "---", 3);
        if (L->first && rule) { L->front = true; L->first = false; continue; }
        L->first = false;
        if (L->front) { if (rule) L->front = false; continue; }
        if (e - s >= 2 && s[0] == '%' && s[1] == '%') continue;   /* a comment, or an %%{init}%% directive */
        out->s = s; out->e = e; out->indent = ind;
        return true;
    }
    return false;
}

static const struct { const char *name; char c; } ENT[] = {
    { "#quot;", '"' }, { "#amp;", '&' }, { "#lt;", '<' }, { "#gt;", '>' }, { "#35;", '#' }, { "#59;", ';' }, { "#124;", '|' }, { "#91;", '[' }, { "#93;", ']' } };

int yb_dt_add(yb_dtext *t, const char *s, const char *e, int *len) {
    *len = 0;
    s = yb_dp_skip(s, e);
    e = yb_dp_rtrim(s, e);
    if (e - s >= 2 && *s == '"' && e[-1] == '"') { s++; e--; }
    if (e - s >= 2 && *s == '`' && e[-1] == '`') { s++; e--; }
    if (s >= e) return -1;
    int at = t->used, k = 0, room = (int)YB_DT_POOL - t->used;
    for (const char *p = s; p < e && k < room; p++) {
        if (*p == '<' && (yb_dp_starts(p, e, "<br>") || yb_dp_starts(p, e, "<br/>") || yb_dp_starts(p, e, "<br />"))) {
            t->buf[at + k++] = '\n';
            p += yb_dp_starts(p, e, "<br>") ? 3 : yb_dp_starts(p, e, "<br/>") ? 4 : 5;
            continue;
        }
        if (*p == '#') {
            bool hit = false;
            for (size_t q = 0; q < sizeof ENT / sizeof ENT[0]; q++)
                if (yb_dp_starts(p, e, ENT[q].name)) { t->buf[at + k++] = ENT[q].c; p += strlen(ENT[q].name) - 1; hit = true; break; }
            if (hit) continue;
        }
        if (*p == '\\' && p + 1 < e && p[1] == 'n') { t->buf[at + k++] = '\n'; p++; continue; }   /* "\n" in a text: a break */
        t->buf[at + k++] = *p == '\t' ? ' ' : *p == 0 ? ' ' : *p;
    }
    if (k == room && room < e - s) t->cut = true;
    if (!k) return -1;
    t->used += k;
    *len = k;
    return at;
}

int yb_dt_raw(yb_dtext *t, const char *s, int n) {
    if (n <= 0 || t->used + n > (int)YB_DT_POOL) { if (n > 0) t->cut = true; return -1; }
    memcpy(t->buf + t->used, s, (size_t)n);
    int at = t->used;
    t->used += n;
    return at;
}
