/* The lists of work (schema 49; docs/design/lead/worklist.md WL1): a list a project, its items, what happened to them. The
 * unfinished are read once, at the start, and are in memory from then on (core/lead/works.c); the finished and the record are read
 * a page at a time, on the pool. The rest is store.c's. */
#include "core/store.h"
#include "core/store_internal.h"
#include "core/lead/lead.h"
#include "proto/msg.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

#define DONE_KEPT 500     /* finished items a list keeps; the oldest go, their conversations and commits stay */
#define LOG_KEPT 5000     /* what happened, a list's; the oldest go */
#define LOG_TRIM 64       /* ... looked at each so many rows */
#define WORK_LOG 200      /* of an item, the last ones */
#define WEEKS 8           /* weeks the numbers are given for */
#define WAITS_MAX 4096    /* a week's waits their median is taken of; past it the later ones are left out */

/* ---- lists ---- */

int64_t yc_store_lead_add(int64_t project) {   /* (it goes by itself: what the person asked for is done without another word of theirs) */
    sqlite3_stmt *st = prep("INSERT INTO leads(project_id, mode) VALUES(?, ?)");
    if (!st) return 0;
    sqlite3_bind_int64(st, 1, project); sqlite3_bind_int(st, 2, YC_LEAD_AUTO);
    const bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok ? sqlite3_last_insert_rowid(yc_db) : 0;
}

void yc_store_lead_put(const yc_lead *l) {
    sqlite3_stmt *st = prep_kept("UPDATE leads SET thread_id = ?, mode = ?, paused = ?, opts = ? WHERE id = ?");
    if (!st) return;
    char *opts = yc_lead_json(l);
    sqlite3_bind_int64(st, 1, l->thread); sqlite3_bind_int(st, 2, l->mode); sqlite3_bind_int(st, 3, l->paused); bind_text(st, 4, opts); sqlite3_bind_int64(st, 5, l->id);
    step_kept(st);
    free(opts);
}

/* an item as its row has it, in this order; NULL: of a state nobody knows */
#define COLS "id, project_id, state, source, place, title, said, done, brief, waits, touches, who, flags, thread_id, fails, backs, result, git, tokens, created, started, ended, asked"
enum { PARTS_AT = 6 };

static yc_work *row(sqlite3_stmt *st) {
    const int state = sqlite3_column_int(st, 2);
    if (state < 0 || state >= YC_WORK_STATES) return NULL;
    yc_work *w = yb_calloc(1, sizeof *w);
    w->id = sqlite3_column_int64(st, 0); w->project = sqlite3_column_int64(st, 1);
    w->state = state; w->source = sqlite3_column_int(st, 3); w->place = sqlite3_column_int(st, 4);
    w->title = yb_strdup(col(st, 5) ? col(st, 5) : "");
    yc_work_from_json(w, YC_WJ_SAID, col(st, PARTS_AT));
    w->done = yb_strdup(col(st, 7)); w->brief = yb_strdup(col(st, 8));
    yc_work_from_json(w, YC_WJ_WAITS, col(st, 9));
    w->touches = yb_strdup(col(st, 10)); w->who = yb_strdup(col(st, 11));
    w->flags = (unsigned)sqlite3_column_int(st, 12); w->thread = sqlite3_column_int64(st, 13);
    w->fails = sqlite3_column_int(st, 14); w->backs = sqlite3_column_int(st, 15);
    yc_work_from_json(w, YC_WJ_RESULT, col(st, 16));
    yc_work_from_json(w, YC_WJ_GIT, col(st, 17));
    w->tokens = sqlite3_column_int64(st, 18);
    w->created = sqlite3_column_int64(st, 19); w->started = sqlite3_column_int64(st, 20); w->ended = sqlite3_column_int64(st, 21);
    w->asked = sqlite3_column_int64(st, 22);
    return w;
}

yc_lead *yc_store_leads(int64_t project) {
    yc_lead *all = NULL, **end = &all;
    sqlite3_stmt *st = prep("SELECT l.id, l.project_id, l.thread_id, l.mode, l.paused, l.opts FROM leads l JOIN projects p ON p.id = l.project_id AND p.deleted = 0"
                            " WHERE ?1 = 0 OR l.project_id = ?1 ORDER BY l.id");
    if (st) sqlite3_bind_int64(st, 1, project);
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        yc_lead *l = yb_calloc(1, sizeof *l);
        l->id = sqlite3_column_int64(st, 0); l->project = sqlite3_column_int64(st, 1); l->thread = sqlite3_column_int64(st, 2);
        l->mode = sqlite3_column_int(st, 3);
        if (l->mode < YC_LEAD_HAND || l->mode > YC_LEAD_FULL) l->mode = YC_LEAD_HAND;
        l->paused = sqlite3_column_int(st, 4) != 0;
        yc_lead_from_json(l, col(st, 5));
        *end = l;
        end = &l->next;
    }
    sqlite3_finalize(st);
    st = prep("SELECT " COLS " FROM works WHERE lead_id = ? AND state < ? ORDER BY place, id LIMIT ?");
    for (yc_lead *l = all; st && l; l = l->next) {
        sqlite3_bind_int64(st, 1, l->id); sqlite3_bind_int(st, 2, YC_WORK_MERGED); sqlite3_bind_int(st, 3, YC_WORKS_MAX);
        while (sqlite3_step(st) == SQLITE_ROW) {
            yc_work *w = row(st);
            if (w) l->works[l->nworks++] = w;
        }
        sqlite3_reset(st);
    }
    sqlite3_finalize(st);
    return all;
}

/* ---- items ---- */

int64_t yc_store_work_last(void) {   /* (AUTOINCREMENT keeps it, the row gone or not) */
    sqlite3_stmt *st = prep("SELECT seq FROM sqlite_sequence WHERE name = 'works'");
    const int64_t n = st && sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int64(st, 0) : 0;
    sqlite3_finalize(st);
    return n;
}

void yc_store_work_put(int64_t lead, const yc_work *w) {
    sqlite3_stmt *st = prep_kept("INSERT INTO works(" COLS ", lead_id) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"
                                 " ON CONFLICT(id) DO UPDATE SET project_id = excluded.project_id, state = excluded.state, source = excluded.source, place = excluded.place,"
                                 " title = excluded.title, said = excluded.said, done = excluded.done, brief = excluded.brief, waits = excluded.waits, touches = excluded.touches,"
                                 " who = excluded.who, flags = excluded.flags, thread_id = excluded.thread_id, fails = excluded.fails, backs = excluded.backs,"
                                 " result = excluded.result, git = excluded.git, tokens = excluded.tokens, created = excluded.created, started = excluded.started,"
                                 " ended = excluded.ended, asked = excluded.asked");
    if (!st) return;
    char *part[YC_WJS];
    for (int i = 0; i < YC_WJS; i++) part[i] = yc_work_json(w, i);
    sqlite3_bind_int64(st, 1, w->id); sqlite3_bind_int64(st, 2, w->project); sqlite3_bind_int(st, 3, w->state); sqlite3_bind_int(st, 4, w->source);
    sqlite3_bind_int(st, 5, w->place); bind_text(st, 6, w->title ? w->title : ""); bind_text(st, 7, part[YC_WJ_SAID]); bind_text(st, 8, w->done);
    bind_text(st, 9, w->brief); bind_text(st, 10, part[YC_WJ_WAITS]); bind_text(st, 11, w->touches); bind_text(st, 12, w->who);
    sqlite3_bind_int(st, 13, (int)w->flags); sqlite3_bind_int64(st, 14, w->thread); sqlite3_bind_int(st, 15, w->fails); sqlite3_bind_int(st, 16, w->backs);
    bind_text(st, 17, part[YC_WJ_RESULT]); bind_text(st, 18, part[YC_WJ_GIT]); sqlite3_bind_int64(st, 19, w->tokens); sqlite3_bind_int64(st, 20, w->created);
    sqlite3_bind_int64(st, 21, w->started); sqlite3_bind_int64(st, 22, w->ended); sqlite3_bind_int64(st, 23, w->asked); sqlite3_bind_int64(st, 24, lead);
    step_kept(st);
    for (int i = 0; i < YC_WJS; i++) free(part[i]);
}

int yc_store_work_state(int64_t lead, int64_t id) {
    sqlite3_stmt *st = prep_kept("SELECT state FROM works WHERE id = ? AND lead_id = ?");
    int s = -1;
    if (!st) return s;
    sqlite3_bind_int64(st, 1, id); sqlite3_bind_int64(st, 2, lead);
    if (sqlite3_step(st) == SQLITE_ROW) s = sqlite3_column_int(st, 0);
    sqlite3_reset(st);
    return s;
}

int yc_store_works_over(int64_t lead, int64_t id, yc_work **out, int max) {
    sqlite3_stmt *st = prep("SELECT " COLS " FROM works WHERE lead_id = ?1 AND state >= ?2 AND (?3 = 0 OR id = ?3) ORDER BY ended DESC, id DESC LIMIT ?4");
    int n = 0;
    if (!st) return 0;
    sqlite3_bind_int64(st, 1, lead); sqlite3_bind_int(st, 2, YC_WORK_MERGED); sqlite3_bind_int64(st, 3, id); sqlite3_bind_int(st, 4, max);
    while (n < max && sqlite3_step(st) == SQLITE_ROW) { yc_work *w = row(st); if (w) out[n++] = w; }
    sqlite3_finalize(st);
    return n;
}

void yc_store_works_trim(int64_t lead) {
    sqlite3_stmt *st = prep("DELETE FROM works WHERE lead_id = ?1 AND state >= ?2 AND id NOT IN"
                            " (SELECT id FROM works WHERE lead_id = ?1 AND state >= ?2 ORDER BY ended DESC, id DESC LIMIT ?3)");
    if (!st) return;
    sqlite3_bind_int64(st, 1, lead); sqlite3_bind_int(st, 2, YC_WORK_MERGED); sqlite3_bind_int(st, 3, DONE_KEPT);
    step_done(st);
}

/* ---- what happened ---- */

void yc_store_lead_note(int64_t lead, const yc_lead_note *r) {
    sqlite3_stmt *st = prep_kept("INSERT INTO work_log(lead_id, work_id, at, kind, whose, n, text) VALUES(?, ?, ?, ?, ?, ?, ?)");
    if (!st) return;
    sqlite3_bind_int64(st, 1, lead); sqlite3_bind_int64(st, 2, r->work); sqlite3_bind_int64(st, 3, r->at); sqlite3_bind_int(st, 4, r->kind);
    sqlite3_bind_int(st, 5, r->whose); sqlite3_bind_int64(st, 6, r->n); bind_text(st, 7, r->text);
    if (!step_kept(st) || sqlite3_last_insert_rowid(yc_db) % LOG_TRIM) return;
    st = prep("DELETE FROM work_log WHERE lead_id = ?1 AND id <= (SELECT id FROM work_log WHERE lead_id = ?1 ORDER BY id DESC LIMIT 1 OFFSET ?2)");
    if (!st) return;
    sqlite3_bind_int64(st, 1, lead); sqlite3_bind_int(st, 2, LOG_KEPT);
    step_done(st);
}

void yc_store_lead_since(int64_t lead, int64_t at, int *done, int64_t *tokens) {
    sqlite3_stmt *st = prep("SELECT kind, COUNT(*), SUM(n) FROM work_log WHERE lead_id = ? AND at >= ? GROUP BY kind");
    *done = 0;
    *tokens = 0;
    if (!st) return;
    sqlite3_bind_int64(st, 1, lead); sqlite3_bind_int64(st, 2, at);
    while (sqlite3_step(st) == SQLITE_ROW) {
        const int kind = sqlite3_column_int(st, 0);
        if (kind == YC_WL_MERGED) *done = sqlite3_column_int(st, 1);
        if (yc_wl_spent(kind)) *tokens += sqlite3_column_int64(st, 2);
    }
    sqlite3_finalize(st);
}

/* ---- the pool's: the pages the clients ask for ---- */

/* sql with its numbers bound, as many as it has marks for */
#define ASK(rd, sql, ...) ask(rd, sql, (const int64_t[]){ __VA_ARGS__ })
static sqlite3_stmt *ask(sqlite3 *rd, const char *sql, const int64_t *v) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(rd, sql, -1, &st, NULL) != SQLITE_OK) return NULL;
    for (int i = 0; i < sqlite3_bind_parameter_count(st); i++) sqlite3_bind_int64(st, i + 1, v[i]);
    return st;
}

static int64_t one(sqlite3_stmt *st) {   /* the number it gives, 0 none */
    const int64_t n = st && sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int64(st, 0) : 0;
    sqlite3_finalize(st);
    return n;
}

static int64_t lead_of(sqlite3 *rd, int64_t project) { return one(ASK(rd, "SELECT id FROM leads WHERE project_id = ?", project)); }
static int64_t from_row(int page) { return (int64_t)(page > 0 ? page : 0) * YC_LEAD_PAGE; }

char *yc_store_lead_done_json(int64_t project, const char *find, int page, size_t *n) {
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    const int64_t lead = lead_of(rd, project);
#define OVER "lead_id = ?1 AND state >= ?2 AND (?3 = '' OR instr(lower(title), lower(?3)) > 0)"
    sqlite3_stmt *st = ASK(rd, "SELECT COUNT(*) FROM works WHERE " OVER, lead, YC_WORK_MERGED, 0);
    sqlite3_bind_text(st, 3, find ? find : "", -1, SQLITE_STATIC);
    yyjson_mut_obj_add_int(d, root, "total", one(st));
    yyjson_mut_val *arr = yyjson_mut_obj_add_arr(d, root, "works");
    yc_work *had[YC_LEAD_PAGE];
    int k = 0;
    st = ASK(rd, "SELECT " COLS " FROM works WHERE " OVER " ORDER BY ended DESC, id DESC LIMIT ?4 OFFSET ?5", lead, YC_WORK_MERGED, 0, YC_LEAD_PAGE, from_row(page));
#undef OVER
    sqlite3_bind_text(st, 3, find ? find : "", -1, SQLITE_STATIC);
    while (st && k < YC_LEAD_PAGE && sqlite3_step(st) == SQLITE_ROW) {
        yc_work *w = row(st);
        if (!w) continue;
        yc_work_show(d, yyjson_mut_arr_add_obj(d, arr), w, false);
        had[k++] = w;
    }
    const bool ok = st != NULL;
    sqlite3_finalize(st);
    sqlite3_close(rd);
    char *json = ok ? yyjson_mut_write(d, 0, n) : NULL;
    yyjson_mut_doc_free(d);
    while (k) yc_work_free(had[--k]);
    return json;
}

static void put_note(yyjson_mut_doc *d, yyjson_mut_val *arr, sqlite3_stmt *st) {   /* id, at, kind, whose, n, text, work_id, title */
    static const char *const keys[] = { "id", "at", "kind", "whose", "n" };
    yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
    for (int i = 0; i < 5; i++) if (i < 3 || sqlite3_column_int64(st, i)) yyjson_mut_obj_add_int(d, o, keys[i], sqlite3_column_int64(st, i));
    const char *text = col(st, 5);
    if (text && sqlite3_column_int64(st, 2) == YC_WL_DECIDED) {   /* {what, why, undo}: as it is, not a text with that in it */
        yyjson_doc *had = yyjson_read(text, strlen(text), 0);
        if (yyjson_is_obj(yyjson_doc_get_root(had))) yyjson_mut_obj_add_val(d, o, "decided", yyjson_val_mut_copy(d, yyjson_doc_get_root(had)));
        yyjson_doc_free(had);
    } else if (text) yyjson_mut_obj_add_strcpy(d, o, "text", text);
    if (sqlite3_column_count(st) < 8) return;
    if (sqlite3_column_int64(st, 6)) yyjson_mut_obj_add_int(d, o, "work", sqlite3_column_int64(st, 6));
    if (col(st, 7)) yyjson_mut_obj_add_strcpy(d, o, "title", col(st, 7));
}

static int by_size(const void *a, const void *b) { const int64_t x = *(const int64_t *)a, y = *(const int64_t *)b; return x < y ? -1 : x > y; }

/* the numbers, a week each from the latest: finished, times the person did or said something, returned to the one who did it, tokens in all and
 * the main conversation's, seconds the person was waited for (the median) */
static void weeks(sqlite3 *rd, yyjson_mut_doc *d, yyjson_mut_val *arr, int64_t lead) {
    int64_t from[WEEKS + 1];   /* [0]: when the next one begins */
    time_t now = time(NULL);
    struct tm tm;
    yb_localtime(now, &tm);
    const int back = (tm.tm_wday + 6) % 7, day = tm.tm_mday;
    for (int i = 0; i <= WEEKS; i++) {   /* Mondays, midnight (mktime puts the days right) */
        struct tm m = tm;
        m.tm_mday = day - back + 7 - 7 * i;
        m.tm_hour = m.tm_min = m.tm_sec = 0;
        m.tm_isdst = -1;
        from[i] = (int64_t)mktime(&m);
    }
    int64_t *waits = yb_malloc(WAITS_MAX * sizeof *waits);
    for (int i = 1; i <= WEEKS; i++) {
        int done = 0, said = 0, returned = 0, nwaits = 0, any = 0;
        int64_t tokens = 0, lead_tokens = 0;
        sqlite3_stmt *st = ASK(rd, "SELECT kind, whose, n FROM work_log WHERE lead_id = ? AND at >= ? AND at < ?", lead, from[i], from[i - 1]);
        while (st && sqlite3_step(st) == SQLITE_ROW) {
            const int kind = sqlite3_column_int(st, 0);
            const int64_t n = sqlite3_column_int64(st, 2);
            any++;
            done += kind == YC_WL_MERGED;
            said += sqlite3_column_int(st, 1) == YC_BY_PERSON && kind != YC_WL_WAITED;
            returned += kind == YC_WL_RETURNED;
            if (kind == YC_WL_TURN) lead_tokens += n;
            if (yc_wl_spent(kind)) tokens += n;
            if (kind == YC_WL_WAITED && nwaits < WAITS_MAX) waits[nwaits++] = n;
        }
        sqlite3_finalize(st);
        if (!any) continue;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, o, "from", from[i]);
        yyjson_mut_obj_add_int(d, o, "done", done);
        yyjson_mut_obj_add_int(d, o, "said", said);
        yyjson_mut_obj_add_int(d, o, "returned", returned);
        yyjson_mut_obj_add_int(d, o, "tokens", tokens);
        yyjson_mut_obj_add_int(d, o, "lead_tokens", lead_tokens);
        if (!nwaits) continue;
        yb_qsort(waits, (size_t)nwaits, sizeof *waits, by_size);
        yyjson_mut_obj_add_int(d, o, "waited", waits[nwaits / 2]);
    }
    free(waits);
}

static char *log_json(int64_t project, int page, bool decided, size_t *n) {   /* decided: of what was decided for the person alone */
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    const int64_t lead = lead_of(rd, project);
    const int64_t mine = one(ASK(rd, "SELECT COUNT(*) FROM work_log WHERE lead_id = ? AND kind = ?", lead, YC_WL_DECIDED));
    yyjson_mut_obj_add_int(d, root, "total", decided ? mine : one(ASK(rd, "SELECT COUNT(*) FROM work_log WHERE lead_id = ? AND kind NOT IN (?, ?)", lead, YC_WL_TURN, YC_WL_WAITED)));
    yyjson_mut_val *arr = yyjson_mut_obj_add_arr(d, root, "rows");
#define ROWS_WHERE(cond) "SELECT g.id, g.at, g.kind, g.whose, g.n, g.text, g.work_id, w.title FROM work_log g LEFT JOIN works w ON w.id = g.work_id" \
                         " WHERE g.lead_id = ? AND g.kind " cond " ORDER BY g.id DESC LIMIT ? OFFSET ?"
    sqlite3_stmt *st = decided ? ASK(rd, ROWS_WHERE("= ?"), lead, YC_WL_DECIDED, YC_LEAD_PAGE, from_row(page))
                               : ASK(rd, ROWS_WHERE("NOT IN (?, ?)"), lead, YC_WL_TURN, YC_WL_WAITED, YC_LEAD_PAGE, from_row(page));
#undef ROWS_WHERE
    while (st && sqlite3_step(st) == SQLITE_ROW) put_note(d, arr, st);
    const bool ok = st != NULL;
    sqlite3_finalize(st);
    yyjson_mut_obj_add_int(d, root, "decided", mine);
    if (page <= 0) weeks(rd, d, yyjson_mut_obj_add_arr(d, root, "weeks"), lead);
    sqlite3_close(rd);
    char *json = ok ? yyjson_mut_write(d, 0, n) : NULL;
    yyjson_mut_doc_free(d);
    return json;
}
char *yc_store_lead_log_json(int64_t project, int page, size_t *n) { return log_json(project, page, false, n); }
char *yc_store_lead_decided_json(int64_t project, int page, size_t *n) { return log_json(project, page, true, n); }

char *yc_store_work_json(int64_t id, const char *now, size_t *n) {
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return NULL;
    yyjson_doc *had = now ? yyjson_read(now, strlen(now), 0) : NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = had ? yyjson_val_mut_copy(d, yyjson_doc_get_root(had)) : yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_doc_free(had);
    yc_work *w = NULL;
    sqlite3_stmt *st = now ? NULL : ASK(rd, "SELECT " COLS " FROM works WHERE id = ?", id);
    if (st && sqlite3_step(st) == SQLITE_ROW) w = row(st);
    sqlite3_finalize(st);
    if (w) {
        yc_work_show(d, root, w, true);
        const int64_t list = one(ASK(rd, "SELECT leads.project_id FROM leads JOIN works ON works.lead_id = leads.id WHERE works.id = ?", id));
        if (list > 0) yyjson_mut_obj_add_int(d, root, "list", list);   /* (whose list it is on: a project group's item is done in a member) */
    }
    if (w || now) {
        yyjson_mut_val *arr = yyjson_mut_obj_add_arr(d, root, "log");
        st = ASK(rd, "SELECT * FROM (SELECT id, at, kind, whose, n, text FROM work_log WHERE work_id = ? AND kind NOT IN (?, ?) ORDER BY id DESC LIMIT ?) ORDER BY id", id,
                 YC_WL_TURN, YC_WL_WAITED, WORK_LOG);
        while (st && sqlite3_step(st) == SQLITE_ROW) put_note(d, arr, st);
        sqlite3_finalize(st);
    }
    sqlite3_close(rd);
    char *json = yyjson_mut_write(d, 0, n);
    yyjson_mut_doc_free(d);
    yc_work_free(w);
    return json;
}

bool yc_store_last_words(int64_t thread, size_t max, char **said, char **error, bool *failed) {
    *said = *error = NULL;
    *failed = false;
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return false;
    const int64_t from = one(ASK(rd, "SELECT MAX(seq) FROM items WHERE thread_id = ? AND kind = ?", thread, IT_USER));
    int64_t at[2] = { 0, 0 };
    bool ok = true;
    for (int i = 0; i < 2; i++) {
        sqlite3_stmt *st = ASK(rd, "SELECT seq, text FROM items WHERE thread_id = ? AND seq > ? AND kind = ? AND COALESCE(text, '') <> '' ORDER BY seq DESC LIMIT 1",
                               thread, from, i ? IT_ERROR : IT_TEXT);
        if (!st) ok = false;
        else if (sqlite3_step(st) == SQLITE_ROW) {
            at[i] = sqlite3_column_int64(st, 0);
            *(i ? error : said) = yc_lead_clean(col(st, 1), (size_t)sqlite3_column_bytes(st, 1), max);
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(rd);
    *failed = at[1] > at[0];
    return ok;
}
