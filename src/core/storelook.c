/* A bot's looks and what they suggested (schema 47; docs/design/bot/reach.md BR7): its last look (one row a bot) and the suggestions,
 * and on the pool what a look is given to look at. The rest is store.c's. */
#include "core/store.h"
#include "core/store_internal.h"
#include "proto/msg.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

bool yc_store_look_get(int64_t bot, yc_look_row *r) {
    memset(r, 0, sizeof *r);
    sqlite3_stmt *st = prep_kept("SELECT at, state, note, sig, tokens, thread_id FROM bot_looks WHERE bot_id = ?");
    if (!st) return false;
    sqlite3_bind_int64(st, 1, bot);
    bool is = sqlite3_step(st) == SQLITE_ROW;
    if (is) {
        r->at = sqlite3_column_int64(st, 0);
        r->state = sqlite3_column_int(st, 1);
        r->note = yb_strdup(col(st, 2));
        r->sig = sqlite3_column_int64(st, 3);
        r->tokens = sqlite3_column_int64(st, 4);
        r->thread = sqlite3_column_int64(st, 5);
    }
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    return is;
}

void yc_store_look_set(int64_t bot, const yc_look_row *r) {
    sqlite3_stmt *st = prep_kept("INSERT OR REPLACE INTO bot_looks(bot_id, at, state, note, sig, tokens, thread_id) VALUES(?, ?, ?, ?, ?, ?, ?)");
    if (!st) return;
    sqlite3_bind_int64(st, 1, bot); sqlite3_bind_int64(st, 2, r->at); sqlite3_bind_int(st, 3, r->state); bind_text(st, 4, r->note);
    sqlite3_bind_int64(st, 5, r->sig); sqlite3_bind_int64(st, 6, r->tokens); sqlite3_bind_int64(st, 7, r->thread);
    step_kept(st);
}

int64_t yc_store_suggest_add(int64_t bot, int64_t at, const char *what, const char *why) {
    sqlite3_stmt *st = prep_kept("INSERT INTO bot_suggestions(bot_id, at, what, why, state) VALUES(?, ?, ?, ?, 0)");
    if (!st) return 0;
    sqlite3_bind_int64(st, 1, bot); sqlite3_bind_int64(st, 2, at); bind_text(st, 3, what); bind_text(st, 4, why);
    return step_kept(st) ? sqlite3_last_insert_rowid(yc_db) : 0;
}

bool yc_store_suggest_set(int64_t id, int64_t bot, int state) {   /* an open one only; of those agreed to and those not, the newest YC_SUGGEST_NO each are kept */
    sqlite3_stmt *st = prep_kept("UPDATE bot_suggestions SET state = ? WHERE id = ? AND bot_id = ? AND state = 0");
    if (!st) return false;
    sqlite3_bind_int(st, 1, state); sqlite3_bind_int64(st, 2, id); sqlite3_bind_int64(st, 3, bot);
    bool ok = step_kept(st) && sqlite3_changes(yc_db) > 0;
    st = prep_kept("DELETE FROM bot_suggestions WHERE bot_id = ?1 AND state = ?3 AND id NOT IN (SELECT id FROM bot_suggestions WHERE bot_id = ?1 AND state = ?3 ORDER BY id DESC LIMIT ?2)");
    if (!st) return ok;
    sqlite3_bind_int64(st, 1, bot); sqlite3_bind_int(st, 2, YC_SUGGEST_NO); sqlite3_bind_int(st, 3, state);
    step_kept(st);
    return ok;
}

void yc_store_suggest_drop(int64_t id) {
    sqlite3_stmt *st = prep_kept("DELETE FROM bot_suggestions WHERE id = ?");
    if (!st) return;
    sqlite3_bind_int64(st, 1, id);
    step_kept(st);
}

int yc_store_suggest_list(int64_t bot, int state, yc_suggest_row *out, int max) {   /* the newest max, oldest first; free with yc_suggest_rows_free */
    sqlite3_stmt *st = prep_kept("SELECT id, at, what, why FROM (SELECT id, at, what, why FROM bot_suggestions WHERE bot_id = ? AND state = ? ORDER BY id DESC LIMIT ?) ORDER BY id");
    int n = 0;
    if (!st) return 0;
    sqlite3_bind_int64(st, 1, bot); sqlite3_bind_int(st, 2, state); sqlite3_bind_int(st, 3, max);
    while (n < max && sqlite3_step(st) == SQLITE_ROW)
        out[n++] = (yc_suggest_row){ sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1), yb_strdup(col(st, 2) ? col(st, 2) : ""), yb_strdup(col(st, 3) ? col(st, 3) : "") };
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    return n;
}

void yc_suggest_rows_free(yc_suggest_row *r, int n) { for (int i = 0; i < n; i++) { free(r[i].what); free(r[i].why); } }

void yc_store_look_forget(int64_t bot) {
    static const char *const sql[] = { "DELETE FROM bot_looks WHERE bot_id = ?", "DELETE FROM bot_suggestions WHERE bot_id = ?" };
    for (int i = 0; i < 2; i++) {
        sqlite3_stmt *st = prep(sql[i]);
        sqlite3_bind_int64(st, 1, bot);
        step_done(st);
    }
}

/* ---- on the pool: what lies there. Dates, not "3 days ago": the same things make the same text (its hash says nothing is new) ---- */
#define THREADS_MAX 15        /* conversations with a result nobody looked at; past it the older are left out, said so */
#define SAID_MAX 300          /* bytes of one's last words */
#define CHECK_MAX 1000        /* ... of what a check said last */
#define ROWS_MAX 20           /* questions, checks, failed automations each */

static void day(int64_t at, char *out, size_t cap) {
    struct tm tm;
    yb_localtime((time_t)at, &tm);
    strftime(out, cap, "%Y-%m-%d", &tm);
}

static void words(yb_buf *b, const char *s, size_t most) {   /* on one line, cut */
    size_t n = s ? strlen(s) : 0, k = n > most ? yb_utf8_cut(s, n, most) : n;
    bool gap = false;
    for (size_t i = 0; i < k; i++) {
        if ((unsigned char)s[i] <= ' ') { gap = true; continue; }
        if (gap) yb_buf_puts(b, " ");
        gap = false;
        yb_buf_append(b, s + i, 1);
    }
    if (k < n) yb_buf_puts(b, " [...]");
}

static void head(yb_buf *b, bool *said, const char *title) { if (!*said) { yb_buf_puts(b, "\n## "); yb_buf_puts(b, title); yb_buf_puts(b, "\n"); } *said = true; }

char *yc_store_look_text(int64_t bot, const char *projects, int ask_days) {   /* projects: "1,2,3", ids only */
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return NULL;
    yb_buf b = { 0 };
    sqlite3_stmt *st = NULL;
    char when[24], *sql;
    bool said = false;
    int n = 0;
    if (*projects) {
        sql = yb_printf("SELECT p.name, t.title, t.updated, (SELECT i.kind FROM items i WHERE i.thread_id = t.id ORDER BY i.seq DESC LIMIT 1),"
                        " (SELECT substr(i.text, 1, 1200) FROM items i WHERE i.thread_id = t.id AND i.kind = %d ORDER BY i.seq DESC LIMIT 1), t.branch"
                        " FROM threads t JOIN projects p ON p.id = t.project_id WHERE t.project_id IN (%s) AND t.deleted = 0 AND t.archived = 0 AND t.parent = 0"
                        " AND t.turns > t.seen_turn AND t.turn_open = 0 ORDER BY t.updated DESC LIMIT %d", IT_TEXT, projects, THREADS_MAX + 1);
        if (sqlite3_prepare_v2(rd, sql, -1, &st, NULL) == SQLITE_OK)
            while (sqlite3_step(st) == SQLITE_ROW) {
                head(&b, &said, "Conversations that ended with nobody looking since");
                if (n++ == THREADS_MAX) { yb_buf_puts(&b, "- (and older ones)\n"); break; }
                day(sqlite3_column_int64(st, 2), when, sizeof when);
                yb_buf_puts(&b, "- [");
                words(&b, col(st, 0), 100);
                yb_buf_puts(&b, "] ");
                words(&b, col(st, 1), 160);
                yb_buf_puts(&b, " (");
                yb_buf_puts(&b, when);
                if (col(st, 5) && *col(st, 5)) { yb_buf_puts(&b, ", branch "); words(&b, col(st, 5), 120); }
                yb_buf_puts(&b, sqlite3_column_int(st, 3) == IT_ERROR ? ", stopped on an error)" : ")");
                if (col(st, 4)) { yb_buf_puts(&b, ": "); words(&b, col(st, 4), SAID_MAX); }
                yb_buf_puts(&b, "\n");
            }
        sqlite3_finalize(st);
        free(sql);
    }
    st = NULL;
    said = false;
    if (sqlite3_prepare_v2(rd, "SELECT a.name, r.status, r.started, r.note, a.fails, a.enabled FROM automations a JOIN bot_runs r ON r.id = (SELECT MAX(id) FROM bot_runs WHERE automation_id = a.id)"
                               " WHERE a.bot_id = ? AND r.status IN (2, 5, 6, 8) ORDER BY a.id LIMIT ?", -1, &st, NULL) == SQLITE_OK) {   /* YC_BOTRUN_FAILED, _UNKNOWN, _LIMITED, _CAPPED */
        sqlite3_bind_int64(st, 1, bot);
        sqlite3_bind_int(st, 2, ROWS_MAX);
        while (sqlite3_step(st) == SQLITE_ROW) {
            head(&b, &said, "Its automations whose last run did not go well");
            int s = sqlite3_column_int(st, 1);
            day(sqlite3_column_int64(st, 2), when, sizeof when);
            yb_buf_puts(&b, "- ");
            words(&b, col(st, 0), 100);
            char *l = yb_printf(" (%s, %s, %d in a row%s)", when, s == YC_BOTRUN_FAILED ? "failed" : s == YC_BOTRUN_CAPPED ? "stopped at its caps" : s == YC_BOTRUN_LIMITED ? "at its account's limit" : "cut off",
                                sqlite3_column_int(st, 4), sqlite3_column_int(st, 5) ? "" : ", switched off now");
            yb_buf_puts(&b, l);
            free(l);
            if (col(st, 3)) { yb_buf_puts(&b, ": "); words(&b, col(st, 3), SAID_MAX); }
            yb_buf_puts(&b, "\n");
        }
    }
    sqlite3_finalize(st);
    st = NULL;
    said = false;
    if (sqlite3_prepare_v2(rd, "SELECT question, created FROM bot_asks WHERE bot_id = ? AND state = 0 ORDER BY id LIMIT ?", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, bot);
        sqlite3_bind_int(st, 2, ROWS_MAX);
        while (sqlite3_step(st) == SQLITE_ROW) {
            head(&b, &said, "What it asked its owner, not answered yet");
            day(sqlite3_column_int64(st, 1) + (int64_t)ask_days * 86400, when, sizeof when);
            yb_buf_puts(&b, "- ");
            words(&b, col(st, 0), SAID_MAX);
            yb_buf_puts(&b, " (expires ");
            yb_buf_puts(&b, when);
            yb_buf_puts(&b, ")\n");
        }
    }
    sqlite3_finalize(st);
    st = NULL;
    said = false;
    if (sqlite3_prepare_v2(rd, "SELECT name, check_seen FROM automations WHERE bot_id = ? AND check_seen IS NOT NULL AND check_seen != '' ORDER BY id LIMIT ?", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, bot);
        sqlite3_bind_int(st, 2, ROWS_MAX);
        while (sqlite3_step(st) == SQLITE_ROW) {
            head(&b, &said, "What its automations' checks said last");
            yb_buf_puts(&b, "- ");
            words(&b, col(st, 0), 100);
            yb_buf_puts(&b, ": ");
            words(&b, col(st, 1), CHECK_MAX);
            yb_buf_puts(&b, "\n");
        }
    }
    sqlite3_finalize(st);
    sqlite3_close(rd);
    return yb_buf_take(&b);
}

/* the worktrees ycode made in those projects, there now: "project \t path \t branch \t what it was made from" a line */
char *yc_store_look_trees(const char *projects, int max) {
    sqlite3 *rd = *projects ? yc_db_open_reader() : NULL;
    if (!rd) return NULL;
    yb_buf b = { 0 };
    sqlite3_stmt *st = NULL;
    char *sql = yb_printf("SELECT project_id, path, branch, base_ref FROM worktrees WHERE project_id IN (%s) AND managed = 1 AND state = %d AND branch IS NOT NULL AND branch != ''"
                          " AND base_ref IS NOT NULL AND base_ref != '' ORDER BY id DESC LIMIT %d", projects, YC_WT_READY, max);
    if (sqlite3_prepare_v2(rd, sql, -1, &st, NULL) == SQLITE_OK)
        while (sqlite3_step(st) == SQLITE_ROW) {
            char *l = yb_printf("%lld\t%s\t%s\t%s\n", (long long)sqlite3_column_int64(st, 0), col(st, 1), col(st, 2), col(st, 3));
            yb_buf_puts(&b, l);
            free(l);
        }
    sqlite3_finalize(st);
    sqlite3_close(rd);
    free(sql);
    return yb_buf_take(&b);
}
