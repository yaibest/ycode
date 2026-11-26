/* A document whose file changes on disk (ui/editor/docsync.c): reloaded as one
 * undoable step with the caret moving along; merged with unsaved edits when
 * they do not overlap; a conflict when they do. */
#include "ui/ui_internal.h"
#include "unit.h"
#include <stdlib.h>
#include <string.h>

static bool is(const yc_text *t, const char *s) {
    char *d = yc_text_dup(t, 0, yc_text_len(t));
    bool ok = !strcmp(d, s);
    if (!ok) printf("  docsync: got [%s]\n", d);
    free(d);
    return ok;
}

void test_docsync(void) {
    const char *v1 = "alpha\nbeta\ngamma\ndelta\n";
    yc_text *t = yc_text_new(v1, strlen(v1), false);
    yc_history *h = yc_history_new();
    size_t anchor = 17, caret = 17, a, b;   /* in "delta" */
    /* an agent changes line 2 and adds a line before gamma */
    const char *v2 = "alpha\nBETA!\nnew line\ngamma\ndelta\n";
    CHECK(yc_sync_apply(t, h, v2, strlen(v2), -1, 1.0, &anchor, &caret, &a, &b));
    CHECK(is(t, v2));
    CHECK(caret == 17 + 1 + 9 && anchor == caret);   /* moved by "!" and "new line\n" */
    CHECK(a == 1 && b >= 2);
    CHECK(!yc_sync_apply(t, h, v2, strlen(v2), -1, 2.0, &anchor, &caret, &a, &b));   /* the same again: nothing */
    size_t ua, uc;
    long long origin = 0;
    CHECK(yc_history_undo(h, t, &ua, &uc, &origin) && origin == -1 && is(t, v1));   /* undone in one step */

    /* unsaved edits on line 1, the agent changes line 4: merged */
    yc_text_free(t);
    yc_history_free(h);
    t = yc_text_new(v1, strlen(v1), false);
    h = yc_history_new();
    yc_history_begin(h, 0, 0);
    yc_history_replace(h, t, 5, 0, " one", 4);   /* "alpha one" */
    yc_history_commit(h, 9, 9, YC_EDIT_TYPING, 0, 0.5);
    const char *theirs = "alpha\nbeta\ngamma\nDELTA\nepsilon\n";
    anchor = caret = 9;
    CHECK(yc_sync_merge(t, h, v1, strlen(v1), theirs, strlen(theirs), -1, 3.0, &anchor, &caret) == 1);
    CHECK(is(t, "alpha one\nbeta\ngamma\nDELTA\nepsilon\n"));
    CHECK(caret == 9);
    /* both change line 4: a conflict, mine kept */
    const char *base2 = "alpha one\nbeta\ngamma\nDELTA\nepsilon\n";
    yc_history_begin(h, 0, 0);
    yc_history_replace(h, t, 21, 5, "Delta", 5);
    yc_history_commit(h, 26, 26, YC_EDIT_OTHER, 0, 4.0);
    const char *theirs2 = "alpha one\nbeta\ngamma\ndelta!\nepsilon\n";
    CHECK(yc_sync_merge(t, h, base2, strlen(base2), theirs2, strlen(theirs2), -1, 5.0, &anchor, &caret) == -1);
    CHECK(is(t, "alpha one\nbeta\ngamma\nDelta\nepsilon\n"));
    CHECK(yc_sync_merge(t, h, base2, strlen(base2), base2, strlen(base2), -1, 6.0, &anchor, &caret) == 0);
    yc_history_free(h);
    yc_text_free(t);
}
