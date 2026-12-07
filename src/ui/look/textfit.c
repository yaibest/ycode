/* Text that must fit a width: cut in the middle with an ellipsis (tab names),
 * or at the end; and the part of a path that tells two same-named files apart.
 *
 * Translated from Winc (https://github.com/DEEIX-AI/Winc), crates/winc-app/src/view.rs
 * (fit, ellipsize) and crates/winc-app/src/app/workspace/tab_names.rs
 * (distinct_folder), Apache-2.0. Modified: C; code points stand for graphemes. */
#include "ui/ui_internal.h"
#include <stdio.h>
#include <string.h>

#define FIT_MAX 512   /* characters considered */

static int utf8_len(unsigned char c) { return c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1; }

/* text in out (cap bytes) cut to max wide: the start and the end kept, "…" between (middle), or the start and "…" */
void ui_fit_text(cui_ctx *ui, cui_font font, float size, const char *text, float max, bool middle, char *out, size_t cap) {
    if (!cap) return;
    if (!*text || cui_measure_text(ui, font, size, text, -1).width <= max) { yc_snprintf(out, cap, "%s", text); return; }
    int at[FIT_MAX + 1];
    float w[FIT_MAX];
    int n = 0, len = (int)strlen(text);
    for (int i = 0; i < len && n < FIT_MAX;) {
        int k = utf8_len((unsigned char)text[i]);
        if (i + k > len) k = len - i;
        at[n] = i;
        w[n] = cui_measure_text(ui, font, size, text + i, k).width;
        n++;
        i += k;
    }
    at[n] = n < FIT_MAX ? len : at[n - 1] + utf8_len((unsigned char)text[at[n - 1]]);
    /* keeping `keep` characters: keep - keep/2 at the start, keep/2 at the end, one more at a time */
    int limit = middle ? n - 1 : n, keep = 0;
    float width = cui_measure_text(ui, font, size, "\xe2\x80\xa6", -1).width;
    while (keep < limit) {
        float add = middle ? (keep % 2 ? w[n - 1 - keep / 2] : w[keep / 2]) : w[keep];
        if (width + add > max) break;
        width += add;
        keep++;
    }
    int head = middle ? keep - keep / 2 : keep, tail = middle ? keep / 2 : 0;
    int hb = at[head], tb = at[n - tail];
    while (hb > 0 && text[hb - 1] == ' ') hb--;   /* no blank before the "…" */
    yc_snprintf(out, cap, "%.*s\xe2\x80\xa6%s", hb, text, tail ? text + tb : "");
}

/* the folders of path, without its name */
static int folders(const char *path, const char **start, int *len, int cap) {
    int n = 0;
    const char *p = path, *last = strrchr(path, '/');
    while (last && p < last && n < cap) {
        const char *s = strchr(p, '/');
        start[n] = p;
        len[n] = (int)(s - p);
        n++;
        p = s + 1;
    }
    return n;
}

/* the last k folders joined with "/" */
static void suffix(const char **start, const int *len, int n, int k, char *out, size_t cap) {
    out[0] = 0;
    size_t used = 0;
    for (int i = n - k < 0 ? 0 : n - k; i < n; i++) {
        int w = yc_snprintf(out + used, cap - used, "%s%.*s", used ? "/" : "", len[i], start[i]);
        if (w < 0 || (size_t)w >= cap - used) break;
        used += (size_t)w;
    }
}

/* the folders after path's name on a tab, telling it from others with the same name:
 * from the parent up, one level more until it differs from each; "" when it has none */
void ui_distinct_folder(const char *path, const char *const *others, int nothers, char *out, size_t cap) {
    enum { DEPTH = 64 };
    const char *ms[DEPTH];
    int ml[DEPTH], mn = folders(path, ms, ml, DEPTH);
    out[0] = 0;
    if (!mn) return;
    char mine[1024], theirs[1024];
    int k = 1;
    for (; k <= mn; k++) {
        suffix(ms, ml, mn, k, mine, sizeof mine);
        bool apart = true;
        for (int o = 0; o < nothers && apart; o++) {
            const char *os[DEPTH];
            int ol[DEPTH], on = folders(others[o], os, ol, DEPTH);
            suffix(os, ol, on, k, theirs, sizeof theirs);
            apart = strcmp(mine, theirs) != 0;
        }
        if (apart) break;
    }
    if (k > mn) k = mn;
    suffix(ms, ml, mn, k, out, cap);
}
