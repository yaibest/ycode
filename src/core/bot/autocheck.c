/* What an automation's check says and when an automation is due (docs/design/bot/assistant.md, BT5, BT6). Pure: the unit
 * tests' (test_bot); auto.c runs the command and keeps the records.
 *
 * check_when YC_CHECK_SUCCESS: it wakes its bot when the command ends with 0, else skipped. YC_CHECK_CHANGED: 0 with the
 * same words as last time wakes nobody, other words do; not 0 is an error of the check's own. */
#include "core/core_internal.h"
#include "base/util.h"
#include "text/cron.h"
#include <stdlib.h>
#include <string.h>

int yc_check_decide(int when, bool ran, int rc, const char *seen, const char *now) {
    bool ok = ran && rc == 0;
    if (when != YC_CHECK_CHANGED) return ok ? YC_CHECKED_RUN : YC_CHECKED_SKIP;
    if (!ok) return YC_CHECKED_ERROR;
    if (!seen) return YC_CHECKED_FIRST;
    return strcmp(seen, now ? now : "") ? YC_CHECKED_RUN : YC_CHECKED_SAME;
}

char *yc_check_clip(const char *s) {   /* what of its output is kept and compared: the start, the cut said, a byte that is no text as "?"; malloc'd */
    if (!s) s = "";
    static const char CUT[] = "\n[the rest is cut: YCode keeps the first 32 KB]";
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ')) n--;
    bool cut = n > YC_CHECK_MAX;
    if (cut) n = yb_utf8_cut(s, n, YC_CHECK_MAX - sizeof CUT);
    char *out = malloc(n + sizeof CUT);
    if (!out) abort();
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        size_t l = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (l > 1 && (i + l > n || !yb_utf8_valid(s + i, l))) { out[i++] = '?'; continue; }
        memcpy(out + i, s + i, l);
        i += l;
    }
    memcpy(out + n, CUT, cut ? sizeof CUT : 0);
    if (!cut) out[n] = 0;
    return out;
}

/* the lines of now that seen has not (each of seen's stands for one: a line twice where it was once is new), at most
 * `most` bytes, malloc'd; "" none (lines only went) */
typedef struct { const char *s; size_t n; } line_ref;
static int line_cmp(const void *a, const void *b) {
    const line_ref *x = a, *y = b;
    size_t n = x->n < y->n ? x->n : y->n;
    int c = memcmp(x->s, y->s, n);
    return c ? c : x->n < y->n ? -1 : x->n > y->n;
}
static size_t lines_of(const char *s, line_ref **out) {
    size_t n = 0, k = 0;
    for (const char *p = s; *p; p++) n += *p == '\n';
    line_ref *v = malloc((n + 1) * sizeof *v);
    if (!v) abort();
    for (const char *p = s; *p;) {
        const char *e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        v[k++] = (line_ref){ p, l && p[l - 1] == '\r' ? l - 1 : l };
        p += l + (e ? 1 : 0);
    }
    *out = v;
    return k;
}

char *yc_check_added(const char *seen, const char *now, size_t most) {
    line_ref *was, *is;
    size_t nw = lines_of(seen ? seen : "", &was), ni = lines_of(now ? now : "", &is), len = 0;
    size_t *used = calloc(nw + 1, sizeof *used);   /* at the first of a line's group: how many of it were matched */
    char *out = malloc(most + 1);
    if (!used || !out) abort();
    yb_qsort(was, nw, sizeof *was, line_cmp);
    for (size_t i = 0; i < ni; i++) {
        if (!is[i].n) continue;
        size_t lo = 0, hi = nw;   /* the first like it, then the first of those not matched yet */
        while (lo < hi) { size_t m = (lo + hi) / 2; if (line_cmp(&was[m], &is[i]) < 0) lo = m + 1; else hi = m; }
        size_t k = lo < nw ? lo + used[lo] : nw;
        if (k < nw && !line_cmp(&was[k], &is[i])) { used[lo]++; continue; }
        if (len + is[i].n + 1 > most) break;
        memcpy(out + len, is[i].s, is[i].n);
        len += is[i].n;
        out[len++] = '\n';
    }
    if (len) len--;
    out[len] = 0;
    free(used); free(was); free(is);
    return out;
}

/* Whether it is due: at (one time, no schedule) or its schedule (yc_auto_decide), and until: past it a wait that has not
 * come ends (YC_AUTO_GIVEN_UP: told once), anything else just ends (YC_AUTO_OVER). *next 0: never again */
int yc_auto_due(const yb_cron *c, const yb_cron_clock *clock, int64_t at, int64_t until, bool waits, int64_t next_at, int64_t now, int grace_min,
                int64_t *due, int64_t *next) {
    *due = 0;
    *next = 0;
    if (at) {
        if (now < at) { *next = at; return YC_AUTO_WAIT; }
        *due = at;
        return now - at <= (int64_t)grace_min * 60 ? YC_AUTO_RUN : YC_AUTO_MISSED;
    }
    if (until && now >= until) { *due = until; return waits ? YC_AUTO_GIVEN_UP : YC_AUTO_OVER; }
    return yc_auto_decide(c, clock, next_at, now, grace_min, due, next);
}
