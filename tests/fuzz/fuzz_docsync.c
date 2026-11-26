/* A file changing on disk under an open document (ui/editor/docsync.c), for any
 * three texts split from the input at 0xFF bytes: base (as last loaded),
 * theirs (on disk now), mine (being edited). Taking theirs into a clean
 * document gives exactly theirs, and undoing it gives base back. A merge
 * into mine that does not apply leaves mine as it was, and the selection
 * stays inside the text either way. */
#include "ui/ui_internal.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static char *part(const uint8_t *d, size_t n, size_t *at, size_t *len) {
    size_t s = *at, e = s;
    while (e < n && d[e] != 0xFF) e++;
    char *p = malloc(e - s + 1);
    memcpy(p, d + s, e - s);
    p[e - s] = 0;
    *len = strlen(p);   /* up to a NUL: the texts are C strings */
    *at = e < n ? e + 1 : n;
    return p;
}

static bool equals(const yc_text *t, const char *s) {
    char *d = yc_text_dup(t, 0, yc_text_len(t));
    bool ok = strlen(d) == strlen(s) && !strcmp(d, s);
    free(d);
    return ok;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    size_t at = 0, nb, nt, nm;
    char *base = part(data, size, &at, &nb), *theirs = part(data, size, &at, &nt), *mine = part(data, size, &at, &nm);
    yc_text *t = yc_text_new(base, nb, false);
    yc_history *h = yc_history_new();
    size_t anchor = nb / 2, caret = nb, a, b;
    yc_sync_apply(t, h, theirs, nt, -1, 1, &anchor, &caret, &a, &b);
    if (!equals(t, theirs) || anchor > nt || caret > nt) abort();
    size_t ua, uc;
    long long o;
    if (yc_history_can_undo(h)) { yc_history_undo(h, t, &ua, &uc, &o); if (!equals(t, base)) abort(); }
    yc_history_free(h);
    yc_text_free(t);

    t = yc_text_new(mine, nm, false);
    h = yc_history_new();
    anchor = caret = nm;
    int r = yc_sync_merge(t, h, base, nb, theirs, nt, -1, 2, &anchor, &caret);
    if (r <= 0 && !equals(t, mine)) abort();
    if (anchor > yc_text_len(t) || caret > yc_text_len(t)) abort();
    yc_history_free(h);
    yc_text_free(t);
    free(base);
    free(theirs);
    free(mine);
    return 0;
}
