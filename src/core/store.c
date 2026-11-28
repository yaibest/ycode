#include "core/store.h"
#include "base/util.h"
#include "proto/items.h"
#include <stdlib.h>
#include <sqlite3.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static sqlite3 *db;
static char *db_path;   /* for yc_store_read_items' connections */

static void exec(const char *sql) {
    char *err = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &err) != SQLITE_OK) {
        fprintf(stderr, "ycode: sqlite: %s\n  in: %.120s\n", err ? err : "?", sql);
        sqlite3_free(err);
    }
}

static sqlite3_stmt *prep(const char *sql) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        fprintf(stderr, "ycode: sqlite prepare: %s\n", sqlite3_errmsg(db));
    return st;
}

static void bind_text(sqlite3_stmt *st, int i, const char *s) {
    if (s) sqlite3_bind_text(st, i, s, -1, SQLITE_TRANSIENT); else sqlite3_bind_null(st, i);
}

static const char *col(sqlite3_stmt *st, int i) { return (const char *)sqlite3_column_text(st, i); }

static void step_done(sqlite3_stmt *st) {
    if (!st) return;
    if (sqlite3_step(st) != SQLITE_DONE) fprintf(stderr, "ycode: sqlite step: %s\n", sqlite3_errmsg(db));
    sqlite3_finalize(st);
}

/* The statements written often (an item a second, threads, the window's state): prepared once and
 * kept, by the SQL text's address (each is a literal at one place). */
#define CACHED_MAX 8
static struct { const char *sql; sqlite3_stmt *st; } cached[CACHED_MAX];

static sqlite3_stmt *prep_kept(const char *sql) {
    int free_at = -1;
    for (int i = 0; i < CACHED_MAX; i++) {
        if (cached[i].sql == sql) return cached[i].st;
        if (!cached[i].sql && free_at < 0) free_at = i;
    }
    sqlite3_stmt *st = prep(sql);
    if (st && free_at >= 0) { cached[free_at].sql = sql; cached[free_at].st = st; }
    return st;
}

/* steps a kept statement, then makes it ready for the next use (a statement not kept: finalized) */
static void step_kept(sqlite3_stmt *st) {
    if (!st) return;
    if (sqlite3_step(st) != SQLITE_DONE) fprintf(stderr, "ycode: sqlite step: %s\n", sqlite3_errmsg(db));
    for (int i = 0; i < CACHED_MAX; i++)
        if (cached[i].st == st) { sqlite3_reset(st); sqlite3_clear_bindings(st); return; }
    sqlite3_finalize(st);
}

static int user_version(void) {
    sqlite3_stmt *st = prep("PRAGMA user_version");
    int v = st && sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int(st, 0) : 0;
    sqlite3_finalize(st);
    return v;
}

/* Schema 1: a thread's counts in its row, so starting needs no pass over the items (a big history took
 * hundreds of ms and its whole size in memory). Counted once from the items, in one transaction. */
/* one schema version's steps, all or nothing */
static bool migrate_to(int version, const char *const *steps, size_t n) {
    exec("BEGIN");
    for (size_t i = 0; i < n; i++) {
        char *err = NULL;
        if (sqlite3_exec(db, steps[i], NULL, NULL, &err) != SQLITE_OK) {
            fprintf(stderr, "ycode: sqlite: the schema could not be brought to %d: %s\n", version, err ? err : "?");
            sqlite3_free(err);
            exec("ROLLBACK");
            return false;
        }
    }
    exec("COMMIT");
    return true;
}

static void migrate(void) {
    /* 1: a thread's counts in its row (its items are read only when it is opened) */
    static const char *const to1[] = {
        "ALTER TABLE threads ADD COLUMN turns INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN items INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN last_seq INTEGER NOT NULL DEFAULT 0",
        "UPDATE threads SET turns = (SELECT count(*) FROM items WHERE thread_id = threads.id AND kind = 1),"
        "  items = (SELECT count(*) FROM items WHERE thread_id = threads.id),"
        "  last_seq = (SELECT coalesce(max(seq), 0) FROM items WHERE thread_id = threads.id)",
        "PRAGMA user_version = 1",
    };
    /* 2: an item's sizes beside it, and an index that holds them: a thread's index (RK_ITEMS) is read
     * from it alone, a few dozen bytes an item, not from the items' pages (a long output fills one each) */
    static const char *const to2[] = {
        "ALTER TABLE items ADD COLUMN text_len INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE items ADD COLUMN lines INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE items ADD COLUMN out_len INTEGER NOT NULL DEFAULT 0",
        "UPDATE items SET text_len = coalesce(octet_length(text), 0), lines = coalesce(length(text) - length(replace(text, char(10), '')), 0), out_len = coalesce(octet_length(output), 0)",
        "CREATE INDEX IF NOT EXISTS items_index ON items(thread_id, seq, kind, status, resolved, text_len, lines, out_len)",
        "PRAGMA user_version = 2",
    };
    /* 3: the turn waiting for review (yc_review), in the thread's row */
    static const char *const to3[] = {
        "ALTER TABLE threads ADD COLUMN review TEXT",
        "PRAGMA user_version = 3",
    };
    if (user_version() < 1 && !migrate_to(1, to1, sizeof to1 / sizeof to1[0])) return;
    if (user_version() < 2 && !migrate_to(2, to2, sizeof to2 / sizeof to2[0])) return;
    /* 4: the context used, its size and the cost text when it last said (yc_ev_usage): "used size\tcost" */
    static const char *const to4[] = {
        "ALTER TABLE threads ADD COLUMN usage TEXT",
        "PRAGMA user_version = 4",
    };
    if (user_version() < 3 && !migrate_to(3, to3, sizeof to3 / sizeof to3[0])) return;
    /* 5: a sub-agent's conversation is a thread of its own under its parent's row */
    static const char *const to5[] = {
        "ALTER TABLE threads ADD COLUMN parent INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN parent_seq INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 5",
    };
    if (user_version() < 4 && !migrate_to(4, to4, sizeof to4 / sizeof to4[0])) return;
    /* 6: the messages queued for after the running turn, JSON [{text, files}] */
    static const char *const to6[] = {
        "ALTER TABLE threads ADD COLUMN queue TEXT",
        "PRAGMA user_version = 6",
    };
    if (user_version() < 5 && !migrate_to(5, to5, sizeof to5 / sizeof to5[0])) return;
    /* 7: how the thread list shows it: pinned, archived, snoozed until */
    static const char *const to7[] = {
        "ALTER TABLE threads ADD COLUMN pinned INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN archived INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN snooze_until INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 7",
    };
    if (user_version() < 6 && !migrate_to(6, to6, sizeof to6 / sizeof to6[0])) return;
    if (user_version() < 7 && !migrate_to(7, to7, sizeof to7 / sizeof to7[0])) return;
    /* 8: the turns before its agent was switched (core/agent/handoff.c), 0 never */
    static const char *const to8[] = {
        "ALTER TABLE threads ADD COLUMN handoff INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 8",
    };
    if (user_version() < 8 && !migrate_to(8, to8, sizeof to8 / sizeof to8[0])) return;
    /* 9: the sessions it left on switching profiles, and where the next message's handoff starts
     * (research/ycode-多账号与多供应商设计.html 4); a switch waiting for its first message before it: all of it */
    static const char *const to9[] = {
        "ALTER TABLE threads ADD COLUMN parked TEXT",
        "ALTER TABLE threads ADD COLUMN handoff_from INTEGER NOT NULL DEFAULT -1",
        "UPDATE threads SET handoff_from = 0 WHERE handoff > 0 AND handoff = turns AND session_id IS NULL",
        "PRAGMA user_version = 9",
    };
    if (user_version() < 9) migrate_to(9, to9, sizeof to9 / sizeof to9[0]);
}

bool yc_store_open(const char *path) {
    if (sqlite3_open(path, &db) != SQLITE_OK) return false;
    exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON;");
    exec("CREATE TABLE IF NOT EXISTS projects(id INTEGER PRIMARY KEY, name TEXT NOT NULL, path TEXT NOT NULL UNIQUE, created INTEGER);"
         "CREATE TABLE IF NOT EXISTS threads(id INTEGER PRIMARY KEY, project_id INTEGER NOT NULL REFERENCES projects(id) ON DELETE CASCADE,"
         "  title TEXT, agent_id TEXT, session_id TEXT, branch TEXT, worktree TEXT, created INTEGER, updated INTEGER);"
         "CREATE TABLE IF NOT EXISTS items(thread_id INTEGER NOT NULL REFERENCES threads(id) ON DELETE CASCADE, seq INTEGER NOT NULL,"
         "  kind INTEGER, status INTEGER, resolved INTEGER, text TEXT, title TEXT, input TEXT, output TEXT, PRIMARY KEY(thread_id, seq));"
         "CREATE TABLE IF NOT EXISTS checkpoints(thread_id INTEGER NOT NULL REFERENCES threads(id) ON DELETE CASCADE, turn INTEGER NOT NULL,"
         "  ref TEXT NOT NULL, PRIMARY KEY(thread_id, turn));"
         "CREATE TABLE IF NOT EXISTS ui_state(key TEXT PRIMARY KEY, value TEXT NOT NULL);");
    migrate();
    free(db_path);
    db_path = yc_strdup(path);
    return true;
}

void yc_store_close(void) {
    for (int i = 0; i < CACHED_MAX; i++) { if (cached[i].st) sqlite3_finalize(cached[i].st); cached[i].sql = NULL; cached[i].st = NULL; }
    if (db) sqlite3_close(db);
    db = NULL;
    free(db_path);
    db_path = NULL;
}
void yc_store_begin(void) { exec("BEGIN"); }
void yc_store_commit(void) { exec("COMMIT"); }

void yc_store_load(const yc_store_load_cb *cb, void *u) {
    sqlite3_stmt *st = prep("SELECT id, name, path FROM projects ORDER BY id");
    while (st && sqlite3_step(st) == SQLITE_ROW) cb->project(u, sqlite3_column_int64(st, 0), col(st, 1), col(st, 2));
    sqlite3_finalize(st);
    st = prep("SELECT id, project_id, title, agent_id, session_id, branch, worktree, updated, turns, items, last_seq, review, usage, parent, parent_seq, queue, pinned, archived, snooze_until, handoff, handoff_from, parked FROM threads"
              " ORDER BY updated DESC, id DESC");
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        yc_thread_row r = { sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1), sqlite3_column_int64(st, 7), col(st, 2), col(st, 3),
                            col(st, 4), col(st, 5), col(st, 6), sqlite3_column_int(st, 8), sqlite3_column_int(st, 9), sqlite3_column_int(st, 10),
                            col(st, 11), col(st, 12), sqlite3_column_int64(st, 13), sqlite3_column_int(st, 14), col(st, 15), sqlite3_column_int(st, 16) != 0,
                            sqlite3_column_int(st, 17) != 0, sqlite3_column_int64(st, 18), sqlite3_column_int(st, 19), sqlite3_column_int(st, 20),
                            col(st, 21) };
        cb->thread(u, &r);
    }
    sqlite3_finalize(st);
}

bool yc_store_read_items(int64_t thread, void (*item)(void *u, const yc_item_row *row), void *u) {
    return yc_store_read_items_at(thread, 0, -1, item, u);
}

bool yc_store_read_items_at(int64_t thread, int offset, int limit, void (*item)(void *u, const yc_item_row *row), void *u) {
    if (!db_path) return false;
    sqlite3 *rd = NULL;
    if (sqlite3_open_v2(db_path, &rd, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { sqlite3_close(rd); return false; }
    sqlite3_busy_timeout(rd, 2000);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(rd, "SELECT thread_id, seq, kind, status, resolved, text, title, input, output FROM items WHERE thread_id = ? ORDER BY seq"
                               " LIMIT ? OFFSET ?", -1, &st, NULL) != SQLITE_OK) { sqlite3_close(rd); return false; }
    sqlite3_bind_int64(st, 1, thread);
    sqlite3_bind_int(st, 2, limit);
    sqlite3_bind_int(st, 3, offset);
    while (sqlite3_step(st) == SQLITE_ROW) {
        yc_item_row r = { sqlite3_column_int64(st, 0), sqlite3_column_int(st, 1), sqlite3_column_int(st, 2), sqlite3_column_int(st, 3),
                          sqlite3_column_int(st, 4), col(st, 5), col(st, 6), col(st, 7), col(st, 8) };
        item(u, &r);
    }
    sqlite3_finalize(st);
    sqlite3_close(rd);
    return true;
}

/* a thread's items without their content, for the index (RK_ITEMS of a thread not in memory): their
 * sizes, from items_index alone (schema 2) */
bool yc_store_read_index(int64_t thread, void (*item)(void *u, const yc_index_row *row), void *u) {
    if (!db_path) return false;
    sqlite3 *rd = NULL;
    if (sqlite3_open_v2(db_path, &rd, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { sqlite3_close(rd); return false; }
    sqlite3_busy_timeout(rd, 2000);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(rd, "SELECT seq, kind, status, resolved, text_len, lines, out_len FROM items WHERE thread_id = ? ORDER BY seq",
                           -1, &st, NULL) != SQLITE_OK) { sqlite3_close(rd); return false; }
    sqlite3_bind_int64(st, 1, thread);
    while (sqlite3_step(st) == SQLITE_ROW) {
        yc_index_row r = { sqlite3_column_int(st, 0), sqlite3_column_int(st, 1), sqlite3_column_int(st, 2), sqlite3_column_int(st, 3),
                           sqlite3_column_int64(st, 4), sqlite3_column_int64(st, 5), sqlite3_column_int64(st, 6) };
        item(u, &r);
    }
    sqlite3_finalize(st);
    sqlite3_close(rd);
    return true;
}

/* one item's output whole, on the read-only connection (RK_TOOLOUT, on the pool): malloc'd, NULL none */
char *yc_store_read_output(int64_t thread, int seq, size_t *n) {
    *n = 0;
    if (!db_path) return NULL;
    sqlite3 *rd = NULL;
    if (sqlite3_open_v2(db_path, &rd, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { sqlite3_close(rd); return NULL; }
    sqlite3_busy_timeout(rd, 2000);
    sqlite3_stmt *st = NULL;
    char *out = NULL;
    if (sqlite3_prepare_v2(rd, "SELECT output FROM items WHERE thread_id = ? AND seq = ?", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, thread);
        sqlite3_bind_int(st, 2, seq);
        if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) {
            const char *p = (const char *)sqlite3_column_text(st, 0);
            *n = (size_t)sqlite3_column_bytes(st, 0);
            out = yc_strndup(p ? p : "", *n);
        }
    }
    sqlite3_finalize(st);
    sqlite3_close(rd);
    return out;
}

void yc_store_update_counts(int64_t thread, int turns, int items, int last_seq) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET turns = ?, items = ?, last_seq = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, turns); sqlite3_bind_int(st, 2, items); sqlite3_bind_int(st, 3, last_seq); sqlite3_bind_int64(st, 4, thread);
    step_kept(st);
}

int64_t yc_store_add_project(const char *name, const char *path) {
    sqlite3_stmt *st = prep("INSERT INTO projects(name, path, created) VALUES(?, ?, ?)");
    bind_text(st, 1, name); bind_text(st, 2, path); sqlite3_bind_int64(st, 3, (sqlite3_int64)time(NULL));
    step_done(st);
    return sqlite3_last_insert_rowid(db);
}

void yc_store_delete_project(int64_t id) {
    sqlite3_stmt *st = prep("DELETE FROM projects WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
}

int64_t yc_store_add_thread(int64_t project, const char *title, const char *agent) {
    sqlite3_stmt *st = prep("INSERT INTO threads(project_id, title, agent_id, created, updated) VALUES(?, ?, ?, ?, ?)");
    sqlite3_bind_int64(st, 1, project); bind_text(st, 2, title); bind_text(st, 3, agent);
    sqlite3_bind_int64(st, 4, (sqlite3_int64)time(NULL)); sqlite3_bind_int64(st, 5, (sqlite3_int64)time(NULL));
    step_done(st);
    return sqlite3_last_insert_rowid(db);
}

void yc_store_update_thread(int64_t id, const char *title, const char *agent, const char *session,
                            const char *branch, const char *worktree) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET title = ?, agent_id = ?, session_id = ?, branch = ?, worktree = ?, updated = ? WHERE id = ?");
    bind_text(st, 1, title); bind_text(st, 2, agent); bind_text(st, 3, session); bind_text(st, 4, branch); bind_text(st, 5, worktree);
    sqlite3_bind_int64(st, 6, (sqlite3_int64)time(NULL)); sqlite3_bind_int64(st, 7, id);
    step_kept(st);
}

void yc_store_set_usage(int64_t thread, const char *usage) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET usage = ? WHERE id = ?");
    bind_text(st, 1, usage); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_review(int64_t thread, const char *review) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET review = ? WHERE id = ?");
    bind_text(st, 1, review); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_delete_thread(int64_t id) {
    sqlite3_stmt *st = prep("DELETE FROM threads WHERE id = ? OR parent = ?");   /* its sub-agents' with it */
    sqlite3_bind_int64(st, 1, id);
    sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

void yc_store_set_marks(int64_t thread, bool pinned, bool archived, int64_t snooze_until) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET pinned = ?, archived = ?, snooze_until = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, pinned); sqlite3_bind_int(st, 2, archived); sqlite3_bind_int64(st, 3, snooze_until); sqlite3_bind_int64(st, 4, thread);
    step_kept(st);
}

void yc_store_set_handoff(int64_t thread, int turn) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET handoff = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, turn); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_parked(int64_t thread, int handoff_from, const char *parked) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET handoff_from = ?, parked = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, handoff_from); bind_text(st, 2, parked); sqlite3_bind_int64(st, 3, thread);
    step_kept(st);
}

void yc_store_set_queue(int64_t thread, const char *queue) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET queue = ? WHERE id = ?");
    bind_text(st, 1, queue); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_parent(int64_t thread, int64_t parent, int parent_seq) {
    sqlite3_stmt *st = prep("UPDATE threads SET parent = ?, parent_seq = ? WHERE id = ?");
    sqlite3_bind_int64(st, 1, parent); sqlite3_bind_int(st, 2, parent_seq); sqlite3_bind_int64(st, 3, thread);
    step_done(st);
}

void yc_store_put_item(const yc_item_row *r) {
    if (r->keep_output) {   /* read cut: the row is there, and its output is left as it is */
        sqlite3_stmt *st = prep_kept("UPDATE items SET kind = ?, status = ?, resolved = ?, text = ?, title = ?, input = ?, text_len = ?, lines = ?"
                                     " WHERE thread_id = ? AND seq = ?");
        sqlite3_bind_int(st, 1, r->kind); sqlite3_bind_int(st, 2, r->status); sqlite3_bind_int(st, 3, r->resolved);
        bind_text(st, 4, r->text); bind_text(st, 5, r->title); bind_text(st, 6, r->input);
        size_t tn = r->text ? strlen(r->text) : 0;
        sqlite3_bind_int64(st, 7, (sqlite3_int64)tn);
        sqlite3_bind_int64(st, 8, (sqlite3_int64)yc_count_lines(r->text, tn));
        sqlite3_bind_int64(st, 9, r->thread); sqlite3_bind_int(st, 10, r->seq);
        step_kept(st);
        return;
    }
    sqlite3_stmt *st = prep_kept("INSERT OR REPLACE INTO items(thread_id, seq, kind, status, resolved, text, title, input, output, text_len, lines, out_len)"
                                 " VALUES(?,?,?,?,?,?,?,?,?,?,?,?)");
    sqlite3_bind_int64(st, 1, r->thread); sqlite3_bind_int(st, 2, r->seq); sqlite3_bind_int(st, 3, r->kind);
    sqlite3_bind_int(st, 4, r->status); sqlite3_bind_int(st, 5, r->resolved);
    bind_text(st, 6, r->text); bind_text(st, 7, r->title); bind_text(st, 8, r->input); bind_text(st, 9, r->output);
    size_t tn = r->text ? strlen(r->text) : 0;
    sqlite3_bind_int64(st, 10, (sqlite3_int64)tn);
    sqlite3_bind_int64(st, 11, (sqlite3_int64)yc_count_lines(r->text, tn));
    sqlite3_bind_int64(st, 12, r->output ? (sqlite3_int64)strlen(r->output) : 0);
    step_kept(st);
}

void yc_store_delete_items_from(int64_t thread, int seq) {
    sqlite3_stmt *st = prep("DELETE FROM items WHERE thread_id = ? AND seq >= ?");
    sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int(st, 2, seq);
    step_done(st);
}

void yc_store_put_checkpoint(int64_t thread, int turn, const char *ref) {
    sqlite3_stmt *st = prep_kept("INSERT OR REPLACE INTO checkpoints(thread_id, turn, ref) VALUES(?, ?, ?)");
    sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int(st, 2, turn); bind_text(st, 3, ref);
    step_kept(st);
}

char *yc_store_get_ui(const char *key) {
    sqlite3_stmt *st = prep("SELECT value FROM ui_state WHERE key = ?");
    char *v = NULL;
    if (!st) return NULL;
    bind_text(st, 1, key);
    if (sqlite3_step(st) == SQLITE_ROW && col(st, 0)) v = yc_strdup(col(st, 0));
    sqlite3_finalize(st);
    return v;
}

void yc_store_put_ui(const char *key, const char *value) {
    sqlite3_stmt *st = prep_kept("INSERT OR REPLACE INTO ui_state(key, value) VALUES(?, ?)");
    bind_text(st, 1, key); bind_text(st, 2, value);
    step_kept(st);
}

void yc_store_delete_checkpoints_after(int64_t thread, int turn) {
    sqlite3_stmt *st = prep("DELETE FROM checkpoints WHERE thread_id = ? AND turn > ?");
    sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int(st, 2, turn);
    step_done(st);
}
