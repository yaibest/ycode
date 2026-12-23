/* What a conversation's turns changed in the folders it works in besides its own (schema 43; docs/design/group/turn-folders.md
 * TF3): the rows git/turnfolders.c keeps, a folder a turn each. The rest is store.c's. */
#include "core/store.h"
#include "core/store_internal.h"
#include "base/util.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

int64_t yc_store_turn_add(int64_t thread, int turn, int64_t project, int64_t worktree, const char *path) {
    sqlite3_stmt *st = prep_kept("INSERT INTO turn_folders(thread_id, turn, project_id, worktree_id, path, at) VALUES(?, ?, ?, ?, ?, ?)");
    if (!st) return 0;
    sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int(st, 2, turn); sqlite3_bind_int64(st, 3, project); sqlite3_bind_int64(st, 4, worktree);
    bind_text(st, 5, path); sqlite3_bind_int64(st, 6, (int64_t)time(NULL));
    return step_kept(st) ? sqlite3_last_insert_rowid(yc_db) : 0;
}

void yc_store_turn_end(int64_t id, int files, int added, int removed, bool missed) {
    sqlite3_stmt *st = prep_kept("UPDATE turn_folders SET files = ?, added = ?, removed = ?, missed = ? WHERE id = ?");
    if (!st) return;
    sqlite3_bind_int(st, 1, files); sqlite3_bind_int(st, 2, added); sqlite3_bind_int(st, 3, removed); sqlite3_bind_int(st, 4, missed);
    sqlite3_bind_int64(st, 5, id);
    step_kept(st);
}

void yc_store_turn_delete(int64_t id) {
    sqlite3_stmt *st = prep_kept("DELETE FROM turn_folders WHERE id = ?");
    if (!st) return;
    sqlite3_bind_int64(st, 1, id);
    step_kept(st);
}

void yc_turn_rows_free(yc_turn_row *r, int n) {
    for (int i = 0; i < n; i++) free(r[i].path);
    free(r);
}

#define COLS "SELECT id, thread_id, turn, project_id, worktree_id, path, files, added, removed, missed, at FROM turn_folders "

static int rows(sqlite3_stmt *st, yc_turn_row **out) {
    int n = 0, cap = 0;
    *out = NULL;
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        if (n == cap) { cap = cap ? 2 * cap : 16; *out = realloc(*out, sizeof **out * (size_t)cap); if (!*out) abort(); }
        const char *path = col(st, 5);
        (*out)[n++] = (yc_turn_row){ sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1), sqlite3_column_int(st, 2), sqlite3_column_int64(st, 3),
                                     sqlite3_column_int64(st, 4), yb_strdup(path ? path : ""), sqlite3_column_int(st, 6), sqlite3_column_int(st, 7),
                                     sqlite3_column_int(st, 8), sqlite3_column_int(st, 9) != 0, sqlite3_column_int64(st, 10) };
    }
    sqlite3_finalize(st);
    return n;
}

int yc_store_turns(int64_t thread, int from, int to, yc_turn_row **out) {
    sqlite3_stmt *st = prep(COLS "WHERE thread_id = ? AND turn BETWEEN ? AND ? ORDER BY path, turn");
    if (st) { sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int(st, 2, from); sqlite3_bind_int(st, 3, to); }
    return rows(st, out);
}

bool yc_store_turn(int64_t id, yc_turn_row *r) {
    sqlite3_stmt *st = prep(COLS "WHERE id = ?");
    if (st) sqlite3_bind_int64(st, 1, id);
    yc_turn_row *one;
    int n = rows(st, &one);
    if (n) *r = one[0];   /* (its path is the caller's now) */
    free(one);
    return n > 0;
}

int yc_store_turns_left(int64_t undo_before, yc_turn_row **out) {
    sqlite3_stmt *st = prep(COLS "WHERE files < 0 OR (turn = 0 AND at < ?) ORDER BY id");
    if (st) sqlite3_bind_int64(st, 1, undo_before);
    return rows(st, out);
}

char *yc_store_turns_text(int64_t thread) {
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return NULL;
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(rd, COLS "WHERE thread_id = ? AND files >= 0 ORDER BY turn, id", -1, &st, NULL) == SQLITE_OK;
    yb_buf b = { 0 };
    if (ok) sqlite3_bind_int64(st, 1, thread);
    int rc = SQLITE_ERROR;
    while (ok && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        const char *path = col(st, 5);
        if (!path || strchr(path, '\n')) continue;
        char head[200];
        yb_snprintf(head, sizeof head, "%lld\t%d\t%lld\t%lld\t%d\t%d\t%d\t%d\t", (long long)sqlite3_column_int64(st, 0), sqlite3_column_int(st, 2),
                    (long long)sqlite3_column_int64(st, 3), (long long)sqlite3_column_int64(st, 4), sqlite3_column_int(st, 6), sqlite3_column_int(st, 7),
                    sqlite3_column_int(st, 8), sqlite3_column_int(st, 9) != 0);
        yb_buf_puts(&b, head);
        yb_buf_puts(&b, path);
        yb_buf_puts(&b, "\n");
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(rd);
    if (rc != SQLITE_DONE) { yb_buf_free(&b); return NULL; }
    return b.p ? yb_buf_take(&b) : yb_strdup("");
}
