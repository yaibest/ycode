/* The database's part of the background tasks (agent/tasks.h; schema 50): those that are not over. The rest is store.c's. */
#include "core/agent/tasks.h"
#include "core/store.h"
#include "core/store_internal.h"
#include <string.h>

int64_t yc_store_task_add(const yc_task *k) {
    sqlite3_stmt *st = prep("INSERT INTO tasks(thread_id, title, cmd, dir, every) VALUES(?, ?, ?, ?, ?)");
    if (!st) return 0;
    sqlite3_bind_int64(st, 1, k->thread); bind_text(st, 2, k->title); bind_text(st, 3, k->cmd); bind_text(st, 4, k->dir); sqlite3_bind_int(st, 5, k->every);
    const bool did = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return did ? sqlite3_last_insert_rowid(yc_db) : 0;
}

void yc_store_task_begin(const yc_task *k) {
    sqlite3_stmt *st = prep("UPDATE tasks SET since = ?, began = ?, until = ? WHERE id = ?");
    if (!st) return;
    sqlite3_bind_int(st, 1, k->since); sqlite3_bind_int64(st, 2, k->began); sqlite3_bind_int64(st, 3, k->until); sqlite3_bind_int64(st, 4, k->id);
    step_done(st);
}

void yc_store_task_gone(int64_t id) {
    sqlite3_stmt *st = prep("DELETE FROM tasks WHERE id = ?");
    if (!st) return;
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
}

void yc_store_load_tasks(void (*row)(void *u, const yc_task *k), void *u) {
    sqlite3_stmt *st = prep("DELETE FROM tasks WHERE began = 0");   /* (what the person was asked lapsed with the last run) */
    if (st) step_done(st);
    st = prep("SELECT id, thread_id, title, cmd, dir, every, since, began, until FROM tasks ORDER BY id");
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        yc_task k = { .id = sqlite3_column_int64(st, 0), .thread = sqlite3_column_int64(st, 1), .title = (char *)col(st, 2), .cmd = (char *)col(st, 3), .dir = (char *)col(st, 4),
                      .every = sqlite3_column_int(st, 5), .since = sqlite3_column_int(st, 6), .began = sqlite3_column_int64(st, 7), .until = sqlite3_column_int64(st, 8) };
        if (k.title && k.cmd && k.dir) row(u, &k);
    }
    sqlite3_finalize(st);
}
