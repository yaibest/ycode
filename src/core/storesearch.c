/* What was said in the conversations, looked for (F3; plan 29 BR1): the window's search and a bot's search_threads. On a read-only
 * connection of its own, on the pool. The words are in items_fts, FTS5's trigrams: a word of three characters or more is
 * looked up there. A shorter one is in no trigram (two characters is a usual Chinese word): it is compared with the texts
 * themselves, those the longer words found, or, when there is none longer, the YC_SEARCH_RECENT messages written last. */
#include "core/store.h"
#include "core/store_internal.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>

#define STEPS_A_LOOK 20000   /* SQLite's steps between two looks at the clock (well under a millisecond) */

static size_t chars_of(const char *s) {
    size_t n = 0;
    for (; *s; s++) n += ((unsigned char)*s & 0xC0) != 0x80;
    return n;
}

static int out_of_time(void *u) { return yb_now() > *(const double *)u; }

static void like(sqlite3_stmt *st, int at, const char *term) {   /* %term%, its own signs as they are */
    yb_buf b = { 0 };
    yb_buf_puts(&b, "%");
    for (const char *p = term; *p; p++) { if (*p == '%' || *p == '_' || *p == '\\') yb_buf_puts(&b, "\\"); yb_buf_append(&b, p, 1); }
    yb_buf_puts(&b, "%");
    sqlite3_bind_text(st, at, b.p, (int)b.len, SQLITE_TRANSIENT);
    yb_buf_free(&b);
}

/* the threads looked in, as a list SQL reads */
static char *id_list(const int64_t *ids, int n) {
    yb_buf b = { 0 };
    yb_buf_puts(&b, "[");
    for (int i = 0; i < n; i++) {
        char one[24];
        yb_snprintf(one, sizeof one, "%s%lld", i ? "," : "", (long long)ids[i]);
        yb_buf_puts(&b, one);
    }
    yb_buf_append(&b, "]", 2);
    return yb_buf_take(&b);
}

/* its SQL's parameters: 1 the longer words, 2 the thread, 3 the threads, 4 and 5 the part left out, 6 the limit, 7 the
 * recent ones' number, 10 and on the shorter words */
bool yc_store_search(yc_search *q, void (*hit)(void *u, int64_t thread, int seq, int kind, const char *text), void *u) {
    q->recent = q->late = false;
    yb_buf match = { 0 };   /* "a phrase" AND "another", their quotes doubled */
    const char *shorter[YC_SEARCH_TERMS];
    int nshort = 0, nlong = 0;
    for (int i = 0; i < q->nterms && i < YC_SEARCH_TERMS; i++) {
        const char *t = q->terms[i];
        if (!t || !*t) continue;
        if (chars_of(t) < 3) { shorter[nshort++] = t; continue; }
        yb_buf_puts(&match, nlong++ ? " AND \"" : "\"");
        for (const char *p = t; *p; p++) { if (*p == '"') yb_buf_puts(&match, "\""); yb_buf_append(&match, p, 1); }
        yb_buf_puts(&match, "\"");
    }
    if (!nshort && !nlong) return true;
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) { yb_buf_free(&match); return false; }
    sqlite3_busy_timeout(rd, 2000);
    double until = yb_now() + (q->secs > 0 ? q->secs : YC_SEARCH_SECS);
    sqlite3_progress_handler(rd, STEPS_A_LOOK, out_of_time, &until);

    /* where: a thread; threads named; or all but the sub-agents' and those of what was deleted or set aside. (+: an index on
     * the threads would read every message of each before the newest are known) */
    const char *in = q->thread ? " AND i.thread_id = ?2" : q->threads ? " AND i.thread_id IN (SELECT value FROM json_each(?3))"
        : " AND +i.thread_id IN (SELECT t.id FROM threads t JOIN projects pj ON pj.id = t.project_id AND pj.deleted = 0"
          " WHERE t.deleted = 0 AND COALESCE(t.parent, 0) = 0)";
    yb_buf sql = { 0 };
    yb_buf_puts(&sql, "SELECT i.thread_id, i.seq, i.kind, i.text FROM ");
    if (nlong) {
        yb_buf_puts(&sql, "items_fts f JOIN items i ON i.rowid = f.rowid WHERE items_fts MATCH ?1");
        yb_buf_puts(&sql, in);
    } else {   /* (their row numbers first: the texts of the newest only are read; written again is newer) */
        yb_buf_puts(&sql, "(SELECT i.rowid AS r FROM items i WHERE i.kind IN (1, 2, 10)");
        yb_buf_puts(&sql, in);
        yb_buf_puts(&sql, " ORDER BY i.rowid DESC LIMIT ?7) n CROSS JOIN items i ON i.rowid = n.r WHERE 1");
    }
    if (q->but) yb_buf_puts(&sql, " AND NOT (i.thread_id = ?4 AND i.seq >= ?5)");
    for (int i = 0; i < nshort; i++) {
        char one[48];
        yb_snprintf(one, sizeof one, " AND i.text LIKE ?%d ESCAPE '\\'", 10 + i);
        yb_buf_puts(&sql, one);
    }
    yb_buf_puts(&sql, q->thread ? " ORDER BY i.seq LIMIT ?6" : nlong ? " ORDER BY f.rank LIMIT ?6" : " ORDER BY n.r DESC LIMIT ?6");

    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(rd, sql.p, (int)sql.len, &st, NULL);
    if (rc == SQLITE_OK) {
        char *ids = q->threads && !q->thread ? id_list(q->threads, q->nthreads) : NULL;
        if (nlong) sqlite3_bind_text(st, 1, match.p, (int)match.len, SQLITE_TRANSIENT);
        if (q->thread) sqlite3_bind_int64(st, 2, q->thread);
        if (ids) sqlite3_bind_text(st, 3, ids, -1, SQLITE_TRANSIENT);
        if (q->but) { sqlite3_bind_int64(st, 4, q->but); sqlite3_bind_int(st, 5, q->but_from); }
        sqlite3_bind_int(st, 6, q->limit);
        if (!nlong) sqlite3_bind_int(st, 7, YC_SEARCH_RECENT);
        for (int i = 0; i < nshort; i++) like(st, 10 + i, shorter[i]);
        free(ids);
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            const char *text = (const char *)sqlite3_column_text(st, 3);
            hit(u, sqlite3_column_int64(st, 0), sqlite3_column_int(st, 1), sqlite3_column_int(st, 2), text ? text : "");
        }
        q->recent = !nlong;
        q->late = rc == SQLITE_INTERRUPT;
    }
    sqlite3_finalize(st);
    yb_buf_free(&sql);
    yb_buf_free(&match);
    sqlite3_close(rd);
    return rc == SQLITE_DONE || rc == SQLITE_INTERRUPT;
}

char *yc_search_around(const char *text, const char *term, size_t before, size_t after) {
    size_t qn = strlen(term), tn = strlen(text), at = 0;
    for (size_t i = 0; i + qn <= tn; i++) {   /* the first place, ASCII's case aside (as trigram matches) */
        size_t k = 0;
        while (k < qn && (text[i + k] == term[k] || ((text[i + k] | 32) == (term[k] | 32) && (term[k] | 32) >= 'a' && (term[k] | 32) <= 'z'))) k++;
        if (k == qn) { at = i; break; }
    }
    size_t from = at > before ? at - before : 0, to = at + qn + after < tn ? at + qn + after : tn;
    while (from > 0 && ((unsigned char)text[from] & 0xC0) == 0x80) from--;
    while (to < tn && ((unsigned char)text[to] & 0xC0) == 0x80) to++;
    char *s = yb_printf("%s%.*s%s", from ? "\xe2\x80\xa6" : "", (int)(to - from), text + from, to < tn ? "\xe2\x80\xa6" : "");
    for (char *p = s; *p; p++) if (*p == '\n' || *p == '\t' || *p == '\r') *p = ' ';   /* one line, no tab */
    return s;
}
