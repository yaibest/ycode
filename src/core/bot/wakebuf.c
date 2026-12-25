/* The lines that wake a bot, gathered (wakebuf.h). */
#include "core/bot/wakebuf.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

void yc_wake_free(yc_wake *w) {
    free(w->p);
    w->p = NULL;
    w->n = w->cap = w->npart = 0;
    w->dropped = 0;
    w->part_cut = false;
}

static void keep_last(yc_wake *w, size_t keep) {   /* at most so many bytes, whole lines; the older go, counted */
    size_t at = w->n > keep ? w->n - keep : 0;
    while (at < w->n && at && w->p[at - 1] != '\n') at++;
    for (size_t i = 0; i < at; i++) w->dropped += w->p[i] == '\n';
    if (at) memmove(w->p, w->p + at, w->n - at);
    w->n -= at;
}

static size_t clean(char *s, size_t n) {   /* a byte that is no text: "?" (in place). How many bytes are more than blanks */
    size_t some = 0;
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        size_t l = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (!c || (l > 1 && (i + l > n || !yb_utf8_valid(s + i, l)))) { s[i++] = '?'; some++; continue; }
        if (c != ' ' && c != '\t') some++;
        i += l;
    }
    return some;
}

static void put(yc_wake *w, double now, const char *s, size_t n) {   /* a line, without its end; at most YC_WAKE_GIVEN - 1 */
    if (w->n + n + 1 > YC_WAKE_KEPT) keep_last(w, YC_WAKE_KEPT / 4 * 3 - n - 1);   /* a quarter at once: not a move of everything at each line */
    if (w->n + n + 1 > w->cap) {
        size_t cap = w->cap ? w->cap * 2 : 1024;
        while (cap < w->n + n + 1) cap *= 2;
        if (cap > YC_WAKE_KEPT) cap = YC_WAKE_KEPT;
        w->p = realloc(w->p, cap);
        if (!w->p) abort();
        w->cap = cap;
    }
    if (!w->n) w->first = now;
    memcpy(w->p + w->n, s, n);
    w->n += n;
    w->p[w->n++] = '\n';
    w->last = now;
}

static void line_in(yc_wake *w, double now, const char *match) {   /* w->part is one whole */
    static const char CUT[] = " [cut]";
    size_t n = w->npart;
    if (n && w->part[n - 1] == '\r') n--;
    if (w->part_cut) n = yb_utf8_cut(w->part, n, YC_WAKE_LINE);
    char *s = w->part;
    bool blank = !clean(s, n);
    if (w->part_cut) { memcpy(s + n, CUT, sizeof CUT - 1); n += sizeof CUT - 1; }
    s[n] = 0;
    w->npart = 0;
    w->part_cut = false;
    if (!blank && (!match || !*match || strstr(s, match))) put(w, now, s, n);
}

void yc_wake_add(yc_wake *w, double now, const char *head, const char *s, size_t n) {
    size_t nh = yb_utf8_cut(head, strlen(head), 200), most = YC_WAKE_GIVEN - 256, k = n > most ? yb_utf8_cut(s, n, most) : n;
    char *copy = yb_strndup(s ? s : "", s ? k : 0);
    clean(copy, k);
    put(w, now, head, nh);
    for (size_t i = 0; i < k;) {
        char *e = memchr(copy + i, '\n', k - i);
        size_t l = e ? (size_t)(e - copy) - i : k - i, t = l;
        if (t && copy[i + t - 1] == '\r') t--;
        put(w, now, copy + i, t);
        i += l + 1;
    }
    free(copy);
    if (k < n) put(w, now, "[cut here: it is longer]", 24);
}

void yc_wake_feed(yc_wake *w, double now, const char *s, size_t n, const char *match) {
    while (n) {
        const char *e = memchr(s, '\n', n);
        size_t l = e ? (size_t)(e - s) : n, room = YC_WAKE_LINE + 1 - w->npart, k = l < room ? l : room;   /* (one more than kept: its "\r") */
        memcpy(w->part + w->npart, s, k);
        w->npart += k;
        if (k < l) w->part_cut = true;
        if (!e) return;
        if (w->npart > YC_WAKE_LINE && !w->part_cut && w->part[w->npart - 1] != '\r') w->part_cut = true;
        line_in(w, now, match);
        s += l + 1;
        n -= l + 1;
    }
}

void yc_wake_end(yc_wake *w, double now, const char *match) {
    if (w->npart > YC_WAKE_LINE) w->part_cut = true;
    if (w->npart) line_in(w, now, match);
}

bool yc_wake_due(const yc_wake *w, double now) {
    return w->n && (now - w->last >= YC_WAKE_QUIET || now - w->first >= YC_WAKE_LONGEST) && (!w->woke || now - w->woke >= YC_WAKE_APART);
}

char *yc_wake_take(yc_wake *w, double now) {
    size_t n = w->n;
    if (n > YC_WAKE_GIVEN) { n = YC_WAKE_GIVEN; while (n && w->p[n - 1] != '\n') n--; }
    char *s = w->dropped ? yb_printf("[%ld earlier lines left out]\n%.*s", w->dropped, (int)n, w->p)
                         : yb_printf("%.*s", (int)n, w->p ? w->p : "");
    size_t len = strlen(s);
    if (len && s[len - 1] == '\n') s[len - 1] = 0;
    w->n -= n;
    if (w->n) memmove(w->p, w->p + n, w->n);
    else { free(w->p); w->p = NULL; w->cap = 0; }
    w->dropped = 0;
    w->first = w->last = w->woke = now;
    return s;
}

char *yc_wake_take_last(yc_wake *w, double now) { keep_last(w, YC_WAKE_GIVEN); return yc_wake_take(w, now); }

char *yc_fence(const char *tag, const char *text) {
    yb_buf b = { 0 };
    size_t nt = strlen(tag);
    yb_buf_puts(&b, "<"); yb_buf_puts(&b, tag); yb_buf_puts(&b, ">\n");
    for (const char *p = text; *p;) {
        const char *e = strstr(p, "</");
        if (!e) { yb_buf_puts(&b, p); break; }
        yb_buf_append(&b, p, (size_t)(e - p));
        bool own = true;   /* (in any case: a model reads </TAG> as one too) */
        for (size_t i = 0; i < nt && own; i++) { char c = e[2 + i]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); own = c == tag[i]; }
        yb_buf_puts(&b, own ? "< /" : "</");
        p = e + 2;
    }
    yb_buf_puts(&b, "\n</"); yb_buf_puts(&b, tag); yb_buf_puts(&b, ">");
    char *s = yb_buf_take(&b);
    yb_buf_free(&b);
    return s;
}
