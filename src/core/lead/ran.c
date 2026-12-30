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

/* What it ran: a command of its agent's own is a row; one that ycode kept for it (start_task; agent/tasks.c) is told in a message when it is over, or, when
 * it was over at once, is the row of the call itself */
typedef struct { char *line[RAN_SHOWN]; int n, all; } rans;   /* a ring: the oldest goes when another comes */

static void add(rans *r, const char *what, bool failed) {
    const char *s = past_cd(what);
    const size_t len = strlen(s), cut = yb_utf8_cut(s, len, RAN_LINE);
    char **at = &r->line[r->all++ % RAN_SHOWN];
    free(*at);
    *at = yb_printf("%s%.*s%s\n", failed ? "  FAILED: " : "  ok: ", (int)cut, s, cut < len ? "\xe2\x80\xa6" : "");
    for (char *c = *at; c[1]; c++) if ((unsigned char)*c < 0x20) *c = ' ';   /* (its own line breaks) */
    if (r->n < RAN_SHOWN) r->n++;
}

static yyjson_doc *cards_of(const yc_item *it) {   /* NULL: no task's end is in it */
    return (it->kind == IT_USER || (it->kind == IT_STEER && it->status != TS_SKIPPED)) && it->input && strstr(it->input, "\"kind\":\"" YC_CARD_ENDED "\"") ? yyjson_read(it->input, strlen(it->input), 0) : NULL;
}

static bool only_ends(const yc_item *it) {   /* a message that tells of its tasks and of nothing else: the same work goes on */
    yyjson_doc *d = cards_of(it);
    const bool ends = d != NULL;
    yyjson_val *c;
    size_t i, n, others = 0;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, c) others += !yyjson_equals_str(yyjson_obj_get(c, "kind"), YC_CARD_ENDED);
    yyjson_doc_free(d);
    return ends && !others;
}

static void of_cards(rans *r, const yc_item *it, int last) {   /* last: the item that changed a file last; one begun before that has not seen it */
    yyjson_doc *d = cards_of(it);
    yyjson_val *c;
    size_t i, n;
    yyjson_arr_foreach(yyjson_doc_get_root(d), i, n, c) {
        const char *cmd = yyjson_get_str(yyjson_obj_get(c, "cmd")), *end = yyjson_get_str(yyjson_obj_get(c, "end"));
        if (!yyjson_equals_str(yyjson_obj_get(c, "kind"), YC_CARD_ENDED) || !cmd || !end || yyjson_get_sint(yyjson_obj_get(c, "since")) < last) continue;
        if (!strcmp(end, "done") || !strcmp(end, "error") || !strcmp(end, "late")) add(r, cmd, strcmp(end, "done") != 0);
    }
    yyjson_doc_free(d);
}

/* start_task's own row, when the task was over before it was answered: its arguments have the command, "own" how it ended (mcp/owncall.c) */
static void of_call(rans *r, const yc_item *it) {
    if (!it->detail || !it->input || !strstr(it->detail, "\"own\":{\"t\":\"start_task\"")) return;
    yyjson_doc *d = yyjson_read(it->detail, strlen(it->detail), 0), *in = yyjson_read(it->input, strlen(it->input), 0);
    const char *end = yyjson_get_str(yyjson_obj_get(yyjson_obj_get(yyjson_doc_get_root(d), "own"), "end"));
    yyjson_val *a = yyjson_doc_get_root(in);
    if (yyjson_is_obj(yyjson_obj_get(a, "arguments"))) a = yyjson_obj_get(a, "arguments");
    const char *cmd = yyjson_get_str(yyjson_obj_get(a, "command"));
    if (end && cmd && (!strcmp(end, "done") || !strcmp(end, "error"))) add(r, cmd, strcmp(end, "done") != 0);
    yyjson_doc_free(d);
    yyjson_doc_free(in);
}

char *yc_work_ran(const yc_item *items, int n) {
    int from = 0, edited = -1, last = -1;
    for (int i = n - 1; i >= 0 && !from; i--) if (items[i].kind == IT_USER && !only_ends(&items[i])) from = i + 1;   /* the last turn's: what went before was judged */
    for (int i = 0; i < n; i++) if (kind(&items[i], "edit") || kind(&items[i], "delete") || kind(&items[i], "move")) { last = items[i].seq; if (i >= from) edited = i; }
    rans r = { .n = 0 };
    if (from && edited < 0) of_cards(&r, &items[from - 1], last);   /* (a task may have ended with the message that began the turn) */
    for (int i = edited >= 0 ? edited + 1 : from; i < n; i++) {
        const yc_item *it = &items[i];
        of_cards(&r, it, last);
        if (it->kind == IT_TOOL) of_call(&r, it);
        if (kind(it, "execute") && (it->status == TS_DONE || it->status == TS_FAILED) && it->title && !looks(past_cd(it->title))) add(&r, it->title, it->status == TS_FAILED);
    }
    yb_buf b = { 0 };
    if (!r.all) { yb_buf_puts(&b, edited >= 0 ? "ycode saw it run nothing after it last changed a file.\n" : "ycode saw it run nothing that could show that it works.\n"); return yb_buf_take(&b); }
    yb_buf_puts(&b, edited >= 0 ? "What it ran after it last changed a file, as ycode saw it, whatever its account says:\n" : "What it ran, as ycode saw it, whatever its account says:\n");
    if (r.all > r.n) { char *s = yb_printf("  (%d before these)\n", r.all - r.n); yb_buf_puts(&b, s); free(s); }
    for (int i = r.all - r.n; i < r.all; i++) { yb_buf_puts(&b, r.line[i % RAN_SHOWN]); free(r.line[i % RAN_SHOWN]); }
    return yb_buf_take(&b);
}
