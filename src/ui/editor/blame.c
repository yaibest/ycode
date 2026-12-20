/* The caret line's blame (the setting git.inlineBlame, on; Winc's "Current Line Blame", crates/winc-app/src/app/git/
 * blame.rs): after the caret's line, dim, who changed it last, when, and the commit's summary. The core blames the
 * file on disk (RK_BLAME, on the GIT lane; again on a save or a commit); the UI maps the document's lines to the
 * disk's: one to one while it has no unsaved edits, else by a line diff of the text as last loaded or saved (D.base)
 * against the text now, worked out once its text has rested BLAME_SETTLE (a line changed since: nothing shown). A
 * line not committed yet: nothing. */
#include "ui/editor/editor_internal.h"
#include "text/linediff.h"
#include <time.h>

#define BLAME_SETTLE 0.5        /* seconds after an edit before a changed document's lines are mapped again */
#define BLAME_MAP_LINES 50000   /* a changed document longer than this: its lines not mapped (no blame shown) */
#define BLAME_HUNKS 4096        /* a changed document with more changed blocks than this: not mapped */
#define BLAME_TEXT 160          /* bytes of the line's text */

/* document line -> disk line, for the text (and the document's id: a closed file's text address may be the next one's) */
static struct { const void *text; uint64_t uid; unsigned long ver; int32_t *map; int n; bool ok; } MAP;

/* the disk's line of the document's line ln; -1 changed since, or not known */
static int disk_line(size_t ln) {
    if (!dirty()) return (int)ln;
    size_t lines = yb_text_lines(D.text);
    if (!D.base || lines > BLAME_MAP_LINES) return -1;
    unsigned long v = yb_history_version(D.hist);
    if (MAP.text != (const void *)D.text || MAP.uid != ed_doc_uid() || MAP.ver != v) {
        if (yb_now() - D.edit_at < BLAME_SETTLE) { cui_request_wakeup(D.ui, (float)BLAME_SETTLE); return -1; }   /* (edit_at is yb_now's, fold.c) */
        MAP.text = D.text;
        MAP.uid = ed_doc_uid();
        MAP.ver = v;
        MAP.ok = false;
        size_t n = 0;
        char *now = kit_editor_text(&n);
        yb_hunk *h = malloc(sizeof *h * BLAME_HUNKS);
        int32_t *map = realloc(MAP.map, sizeof *map * (lines + 1));
        if (!h || !map || !now) abort();   /* (a document's lines: small next to its text) */
        MAP.map = map;
        MAP.n = (int)lines;
        int k = yb_line_diff(D.base, strlen(D.base), now, n, true, h, BLAME_HUNKS);
        if (k >= 0 && k <= BLAME_HUNKS) {
            int old = 0, cur = 0;
            for (int i = 0; i <= k; i++) {
                int upto = i < k ? h[i].new_start : (int)lines;
                while (cur < upto && cur < (int)lines) map[cur++] = old++;
                if (i == k) break;
                for (int j = 0; j < h[i].new_count && cur < (int)lines; j++) map[cur++] = -1;
                old += h[i].old_count;
            }
            while (cur < (int)lines) map[cur++] = -1;
            MAP.ok = true;
        }
        free(h);
        free(now);
    }
    return MAP.ok && ln < (size_t)MAP.n ? MAP.map[ln] : -1;
}

/* the commit that last changed the document's line ln, NULL none (not known, not committed) */
static const ui_blame_commit *commit_of(size_t ln) {
    if (!D.path || D.map || !D.root) return NULL;
    const ui_blame *b = model_blame(D.root, D.path, YC_PRIO_VISIBLE);
    if (!b) return NULL;
    int dl = disk_line(ln);
    if (dl < 0 || dl >= b->nlines || b->line[dl] < 0) return NULL;
    const ui_blame_commit *c = &b->c[b->line[dl]];
    return c->uncommitted ? NULL : c;
}

/* "3 days ago" */
static void when(int64_t t, char *out, size_t cap) {
    long d = (long)(time(NULL) - t);
    if (d < 60) yb_snprintf(out, cap, "%s", TR(editor_blame_now));
    else if (d < 3600) TRF(out, cap, editor_blame_minutes, TN("n", d / 60));
    else if (d < 86400) TRF(out, cap, editor_blame_hours, TN("n", d / 3600));
    else if (d < 30 * 86400) TRF(out, cap, editor_blame_days, TN("n", d / 86400));
    else if (d < 365 * 86400) TRF(out, cap, editor_blame_months, TN("n", d / (30 * 86400)));
    else TRF(out, cap, editor_blame_years, TN("n", d / (365 * 86400)));
}

static char shown_summary[256];
static bool shown_now;   /* the last line asked had a blame (self test) */

/* the line's text: "author, when · summary"; false none */
bool yc_ed_blame_text(size_t ln, char *out, size_t cap) {
    out[0] = 0;
    shown_now = false;
    if (!ui_pref(PREF_INLINE_BLAME)) return false;
    const ui_blame_commit *c = commit_of(ln);
    if (!c) return false;
    shown_now = true;
    char w[64];
    when(c->time, w, sizeof w);
    TRF(out, cap < BLAME_TEXT ? cap : BLAME_TEXT, editor_blame_line, TS("author", c->author), TS("when", w), TS("summary", c->summary));
    yb_snprintf(shown_summary, sizeof shown_summary, "%s", c->summary);
    return true;
}

const char *kit_editor_test_blame(void) { return shown_now ? shown_summary : ""; }   /* self test: the summary drawn last frame, "" none */
