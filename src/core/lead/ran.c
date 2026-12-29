/* What an item's conversation really ran before it said that it is done (core_internal.h; docs/design/lead/outcomes.md OC2): who judges it reads that beside its own
 * account, and need not run anything again. Pure, over its items. */
#include "core/core_internal.h"
#include <stdlib.h>
#include <string.h>

#define RAN_SHOWN 12           /* commands, the last ones; those before them are counted */
#define RAN_LINE 200           /* bytes of one */

static bool kind(const yc_item *it, const char *k) { return it->kind == IT_TOOL && it->text.p && !strcmp(it->text.p, k); }

/* past "cd somewhere &&": what it does there */
static const char *past_cd(const char *s) {
    for (;;) {
        s += strspn(s, " \t\r\n");
        if (strncmp(s, "cd ", 3)) return s;
        const char *line = s + strcspn(s, "\n"), *and = strstr(s, "&&"), *semi = strchr(s, ';');
        const char *next = and && and < line ? and + 2 : semi && semi < line ? semi + 1 : *line ? line + 1 : NULL;
        if (!next) return s;
        s = next;
    }
}

/* it only looked: that proves nothing, and there are many */
static bool looks(const char *s) {
    static const char *const words[] = { "ls", "cat", "head", "tail", "sed -n", "grep", "rg", "find", "pwd", "wc", "echo", "which", "git status", "git diff", "git log", "git show", "git branch", "git rev-parse" };
    if (strpbrk(s, "\n;") || strstr(s, "&&") || strstr(s, "||")) return false;   /* (more than one: said) */
    for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
        const size_t n = strlen(words[i]);
        if (!strncmp(s, words[i], n) && (!s[n] || s[n] == ' ')) return true;
    }
    return false;
}

char *yc_work_ran(const yc_item *items, int n) {
    int from = 0, edited = -1, all = 0;
    for (int i = n - 1; i >= 0 && !from; i--) if (items[i].kind == IT_USER) from = i + 1;   /* the last turn's: what went before was judged */
    for (int i = from; i < n; i++) if (kind(&items[i], "edit") || kind(&items[i], "delete") || kind(&items[i], "move")) edited = i;
    const int first = edited >= 0 ? edited + 1 : from;
#define COUNTS(it) (kind(it, "execute") && ((it)->status == TS_DONE || (it)->status == TS_FAILED) && (it)->title && !looks(past_cd((it)->title)))
    for (int i = first; i < n; i++) all += COUNTS(&items[i]);
    yb_buf b = { 0 };
    if (!all) { yb_buf_puts(&b, edited >= 0 ? "ycode saw it run nothing after it last changed a file.\n" : "ycode saw it run nothing that could show that it works.\n"); return yb_buf_take(&b); }
    yb_buf_puts(&b, edited >= 0 ? "What it ran after it last changed a file, as ycode saw it, whatever its account says:\n" : "What it ran, as ycode saw it, whatever its account says:\n");
    if (all > RAN_SHOWN) { char *s = yb_printf("  (%d before these)\n", all - RAN_SHOWN); yb_buf_puts(&b, s); free(s); }
    for (int i = first, k = 0; i < n; i++) {
        if (!COUNTS(&items[i]) || k++ < all - RAN_SHOWN) continue;
        const char *s = past_cd(items[i].title);
        const size_t len = strlen(s), cut = yb_utf8_cut(s, len, RAN_LINE);
        yb_buf_puts(&b, items[i].status == TS_FAILED ? "  FAILED: " : "  ok: ");
        for (size_t c = 0; c < cut; c++) yb_buf_append(&b, (unsigned char)s[c] < 0x20 ? " " : s + c, 1);
        yb_buf_puts(&b, cut < len ? "\xe2\x80\xa6\n" : "\n");
    }
#undef COUNTS
    return yb_buf_take(&b);
}
