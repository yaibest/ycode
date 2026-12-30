/* The turns a project's list of work woke its main conversation for (docs/design/lead/lead.md LD8), folded in it: those one after another are a
 * row -- "Looked at 3 items: all passed" --, opened to what came, what it did and what it said, a level in. What is left of the conversation is
 * what the person and it said to each other.
 *
 * Which turns they are, how many items came and what became of them is the number on the message that began each (proto/items.h yc_woke, the
 * core's): the index has it, so nothing of them need be here. Closed, what is for the person stays in sight under the row: what it said last (not
 * while it works, nor when the list goes on under another row, unless it asks or left something undecided); an error; a request that waits. */
#include "ui/views/chat_internal.h"
#include <string.h>

#define WOKE_RUN 20      /* turns in a row; more begin another (a hundred opened at once would be a conversation of their own) */
#define TITLE_SHOWN 72   /* bytes of the one item's title: what became of it stands after it */

/* past the last of the turns from there on that the list woke it for, head: there is none. last: where the last one begins; says: it is for the person */
static int past(const ui_thread *t, int head, int *last, bool *says) {
    int end = head;
    *says = false;
    for (int turns = 0; end < t->nitems && turns < WOKE_RUN && !*says; turns++) {
        const yc_woke w = t->items[end].kind == IT_USER ? yc_woke_get(t->items[end].resolved) : (yc_woke){ 0 };
        if (!w.woke) break;
        int next = end + 1;
        bool spoken = false;   /* somebody wrote into it: it is a talk */
        for (; next < t->nitems && t->items[next].kind != IT_USER; next++) spoken |= t->items[next].kind == IT_STEER && !t->items[next].resolved;   /* (else a report of ycode's own) */
        if (spoken) break;
        *last = end;
        *says = w.says;
        end = next;
    }
    return end;
}

static int64_t row_key(const ui_thread *t, int head) { return -ui_chat_item_key(t, &t->items[head]) - 1; }   /* (as a run of tool calls': none begins with a message) */

static int64_t toggled;   /* self test: this thread's last row opens or closes as a click would */
static struct { int rows; char said[400]; } T;
void ui_woke_test_toggle(int64_t thread) { toggled = thread; }
const char *ui_woke_test_last(int *rows) { *rows = T.rows; T.rows = 0; return T.said; }

int ui_woke_fold(ui_thread *t, int head, double now, bool *open) {
    int last = head;
    bool says;
    const int end = past(t, head, &last, &says);
    if (end == head) return 0;
    const int64_t key = row_key(t, head);
    *open = ui_chat_item_open(key, false);
    if (toggled == t->id && end == t->nitems) { toggled = 0; ui_chat_item_toggle(key, *open, now); *open = !*open; }
    ui_item *h = &t->items[head];
    const int fold = *open ? FOLD_WOKE_OPEN : FOLD_WOKE;
    if (h->fold != fold) h->height = 0;   /* (it was measured the other way) */
    h->fold = (unsigned char)fold;
    for (int i = head; i < end; i++) { t->items[i].woken = *open; t->items[i].away = false; }
    if (*open) return end - head;
    int words = -1;
    const bool goes_on = end == t->nitems ? ui_thread_busy(t) : yc_woke_get(t->items[end].resolved).woke;
    if (says || !goes_on)
        for (int i = end - 1; i > last && words < 0; i--) if (t->items[i].kind == IT_TEXT) words = i;
    for (int i = head + 1; i < end; i++) {
        ui_item *it = &t->items[i];
        const bool seen = i == words || it->kind == IT_ERROR || (it->kind == IT_PERMISSION && !it->resolved);
        if (seen && it->fold == FOLD_HIDDEN) it->shown_at = now;   /* (it comes into sight: fading in) */
        it->fold = seen ? FOLD_SEEN : FOLD_HIDDEN;
        it->away = !seen;
    }
    return end - head;
}

int ui_woke_row_of(const ui_thread *t, int i) {
    for (; i >= 0; i--) {
        if (t->items[i].fold == FOLD_WOKE) return i;
        if (t->items[i].kind == IT_USER && t->items[i].fold != FOLD_HIDDEN) return -1;
    }
    return -1;
}

bool ui_woke_open(ui_thread *t, int i, double now) {
    const int head = t->items[i].fold == FOLD_SEEN ? -1 : ui_woke_row_of(t, i);
    if (head < 0) return false;
    ui_chat_item_toggle(row_key(t, head), false, now);
    return true;
}

/* ---- its words ---- */

static void part(char *out, size_t cap, int id, int n, int all) {   /* "2 passed"; all there were: "all passed"; the one: "passed" */
    if (n <= 0) return;
    const size_t at = strlen(out);
    char s[80];
    yc_tr_fmt(s, sizeof s, id, 2, (const yc_targ[]){ TS("how", n < all ? "some" : all > 1 ? "all" : "one"), TN("n", n) });
    yb_snprintf(out + at, cap - at, "%s%s", at ? TR(chat_tools_sep) : "", s);
}

typedef struct { int came, passed, back, off, one; } sum;   /* one: the message that brought the first of them, -1 */
static void add(sum *s, const yc_woke *w, int i) {
    if (w->came && s->one < 0) s->one = i;
    s->came += w->came;
    s->passed += w->passed;
    s->back += w->back;
    s->off += w->off;
}
static int all_of(const sum *s) {   /* how many it is about: what came; more when one that came before was decided then */
    const int decided = s->passed + s->back + s->off;
    return s->came > decided ? s->came : decided;
}

static void title_of(const ui_thread *t, int i, char *out, size_t cap) {   /* the item its message is about, "" several, or not here */
    const char *s = i >= 0 && yc_woke_get(t->items[i].resolved).came == 1 ? ui_msgcard_title(t, &t->items[i]) : "";
    const size_t n = strlen(s), k = n > TITLE_SHOWN ? yb_utf8_cut(s, n, TITLE_SHOWN) : n;
    yb_snprintf(out, cap, "%.*s%s", (int)k, s, k < n ? "\xe2\x80\xa6" : "");
}

void ui_woke_row(cui_ctx *ui, ui_thread *t, int head) {
    int last = head;
    bool says;
    const int end = past(t, head, &last, &says);
    const bool runs = end == t->nitems && ui_thread_busy(t);
    sum s = { .one = -1 };
    for (int i = head; i < (runs ? last : end); i++) {
        if (t->items[i].kind != IT_USER) continue;
        const yc_woke w = yc_woke_get(t->items[i].resolved);
        add(&s, &w, i);
    }
    const int n = all_of(&s);
    char title[TITLE_SHOWN + 8], what[200] = "";
    kit_tool_row rp;
    memset(&rp, 0, sizeof rp);
    title_of(t, runs ? last : s.one, title, sizeof title);
    if (runs) {
        const int came = yc_woke_get(t->items[last].resolved).came;
        if (title[0]) TRF(rp.verb, sizeof rp.verb, chat_woke_now_one, TS("title", title));
        else TRF(rp.verb, sizeof rp.verb, chat_woke_now, TN("n", came));
        if (n) TRF(rp.meta, sizeof rp.meta, chat_woke_before, TN("n", n));
    } else {
        part(what, sizeof what, TR_chat_woke_passed, s.passed, n);
        part(what, sizeof what, TR_chat_woke_back, s.back, n);
        part(what, sizeof what, TR_chat_woke_off, s.off, n);
        part(what, sizeof what, TR_chat_woke_undecided, n - s.passed - s.back - s.off, n);
        if (!n) yb_snprintf(rp.verb, sizeof rp.verb, "%s", TR(chat_woke_left));
        else if (n == 1 && title[0]) TRF(rp.verb, sizeof rp.verb, chat_woke_one, TS("title", title), TS("what", what));
        else TRF(rp.verb, sizeof rp.verb, chat_woke_n, TN("n", n), TS("what", what));
    }
    const int64_t key = row_key(t, head);
    const bool open = t->items[head].fold == FOLD_WOKE_OPEN;
    rp.glyph = CUI_ICON_LIST_CHECKS;
    rp.mark = runs ? 1 : 2;
    rp.shimmer = runs;
    rp.now = kit_anim_time(ui);
    rp.chevron = true;
    rp.angle = ui_chat_chevron(ui, key, open);
    rp.hovered = kit_hovering(ui, "woke");
    if (runs) kit_wake_anim(ui, 0);
    if (kit_painted(ui, "woke", CUI_FILL, CUI_PX(KIT_TREE_ROW), kit_tool_row_paint, &rp, sizeof rp).clicked) ui_chat_item_toggle(key, open, cui_time(ui));
    if (rp.hovered) cui_set_cursor(ui, CUI_CURSOR_HAND);
    T.rows++;
    yb_snprintf(T.said, sizeof T.said, "%s|%s|%s", rp.verb, rp.meta, open ? "open" : "shut");
}
