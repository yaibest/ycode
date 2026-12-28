/* A turn the list woke the one that keeps it for (leads.h; docs/design/lead/lead.md LD8): what came with its message, what its agent decided of it, and
 * whether it wrote something for the person, as a number on that message (proto/items.h yc_woke). The window folds such turns into a line by it, with none
 * of their items read; what is for the person stays in sight. */
#include "core/lead/leads.h"
#include "core/core_internal.h"
#include "proto/items.h"
#include <string.h>

int yc_lead_woke(const yc_thread *t, const char *cards) {
    if (!cards || !yc_lead_kept_by(t)) return 0;
    yc_woke w = { .woke = true };
    yyjson_doc *d = yyjson_read(cards, strlen(cards), 0);
    yyjson_val *arr = yyjson_doc_get_root(d), *c;
    size_t i, n;
    if (!yyjson_arr_size(arr)) w.woke = false;
    yyjson_arr_foreach(arr, i, n, c) {
        const bool account = yyjson_get_sint(yyjson_obj_get(c, "work")) > 0;
        w.came += account;
        if (!account && !yyjson_equals_str(yyjson_obj_get(c, "kind"), YC_CARD_LEFT)) w.woke = false;   /* (a question of its own to another agent, say: what came of that is theirs to read) */
    }
    yyjson_doc_free(d);
    return yc_woke_put(&w);
}

static yc_item *message(yc_thread *t, int *at) {   /* the one that began its last turn; NULL that is not here */
    for (int i = t->nitems - 1; i >= 0; i--) if (t->items[i].kind == IT_USER) { *at = i; return &t->items[i]; }
    return NULL;
}

static void put(yc_thread *t, yc_item *it, const yc_woke *w) {
    const int n = yc_woke_put(w);
    if (n == it->resolved) return;
    it->resolved = n;
    yc_item_emit(t, it);
}

void yc_lead_woke_did(yc_thread *t, int passed, int back, int off) {
    int at;
    yc_item *it = message(t, &at);
    yc_woke w = yc_woke_get(it ? it->resolved : 0);
    if (!w.woke) return;
    w.passed += passed;
    w.back += back;
    w.off += off;
    put(t, it, &w);
}

/* it asks something: a question mark, of either kind. (One in a line of code is there too: then the line is seen, which does no harm) */
static bool asks(const yc_item *it) {
    for (size_t i = 0; i < it->text.len; i++)
        if (it->text.p[i] == '?' || (i + 3 <= it->text.len && !memcmp(it->text.p + i, "\xef\xbc\x9f", 3))) return true;
    return false;
}

void yc_lead_woke_over(yc_thread *t) {
    int at;
    yc_item *it = message(t, &at);
    yc_woke w = yc_woke_get(it ? it->resolved : 0);
    if (!w.woke) return;
    const int decided = w.passed + w.back + w.off;
    w.says = t->last_end != YC_END_DONE || !decided || decided < w.came;
    for (int i = t->nitems - 1; i > at && !w.says; i--) if (t->items[i].kind == IT_TEXT) { w.says = asks(&t->items[i]); break; }   /* (what it says last) */
    put(t, it, &w);
}
