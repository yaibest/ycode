/* The worktrees' part of the database (docs/design/worktree/model-create.md, agent-made.md): the rows ycode registered
 * (schema 11, 16, 24) and which conversations they are attached to (schema 40). The rest is store.c's. */
#include "core/store.h"
#include "core/store_internal.h"
#include "base/util.h"
#include "proto/msg.h"   /* YC_WT_* */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

int64_t yc_store_wt_add(int64_t project, const char *path, const char *branch, int state) {
    sqlite3_stmt *st = prep("INSERT INTO worktrees(project_id, path, branch, managed, state, created) VALUES(?, ?, ?, 1, ?, ?)"
                            " ON CONFLICT(path) DO UPDATE SET project_id = excluded.project_id, branch = excluded.branch, state = excluded.state,"
                            " step = 0, base_oid = NULL, removed = NULL");
    if (!st) return 0;
    sqlite3_bind_int64(st, 1, project); bind_text(st, 2, path); bind_text(st, 3, branch); sqlite3_bind_int(st, 4, state);
    sqlite3_bind_int64(st, 5, (int64_t)time(NULL));
    step_done(st);
    st = prep("SELECT id FROM worktrees WHERE path = ?");
    int64_t id = 0;
    if (st) { bind_text(st, 1, path); if (sqlite3_step(st) == SQLITE_ROW) id = sqlite3_column_int64(st, 0); sqlite3_finalize(st); }
    return id;
}

int yc_store_wt_count(int64_t project, int64_t except) {
    sqlite3_stmt *st = prep("SELECT COUNT(*) FROM worktrees WHERE project_id = ? AND id != ? AND state NOT IN (?, ?)");
    int n = 0;
    if (!st) return 0;
    sqlite3_bind_int64(st, 1, project); sqlite3_bind_int64(st, 2, except); sqlite3_bind_int(st, 3, YC_WT_DELETED); sqlite3_bind_int(st, 4, YC_WT_FAILED);
    if (sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return n;
}

void yc_store_wt_set_branch(int64_t id, const char *branch) {
    sqlite3_stmt *st = prep("UPDATE worktrees SET branch = ? WHERE id = ?");
    if (!st) return;
    bind_text(st, 1, branch); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

void yc_store_wt_set_opts(int64_t id, const char *opts) {
    sqlite3_stmt *st = prep("UPDATE worktrees SET opts = ? WHERE id = ?");
    if (!st) return;
    bind_text(st, 1, opts); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

void yc_store_wt_set_path(int64_t id, const char *path) {
    sqlite3_stmt *st = prep("UPDATE worktrees SET path = ? WHERE id = ?");
    if (!st) return;
    bind_text(st, 1, path); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

#define CONSENTS_KEPT 20   /* commands agreed to, a kind in a project: the latest; older ones are asked about again */

void yc_store_consent(int64_t project, int kind, const char *cmd) {
    sqlite3_stmt *st = prep("INSERT OR REPLACE INTO command_consents(project_id, kind, cmd, at) VALUES(?, ?, ?, ?)");
    if (!st) return;
    sqlite3_bind_int64(st, 1, project); sqlite3_bind_int(st, 2, kind); bind_text(st, 3, cmd); sqlite3_bind_int64(st, 4, (int64_t)time(NULL));
    step_done(st);
    st = prep("DELETE FROM command_consents WHERE project_id = ?1 AND kind = ?2 AND rowid NOT IN"
              " (SELECT rowid FROM command_consents WHERE project_id = ?1 AND kind = ?2 ORDER BY at DESC, rowid DESC LIMIT ?3)");
    if (!st) return;
    sqlite3_bind_int64(st, 1, project); sqlite3_bind_int(st, 2, kind); sqlite3_bind_int(st, 3, CONSENTS_KEPT);
    step_done(st);
}

bool yc_store_consented(int64_t project, int kind, const char *cmd) {
    sqlite3 *rd = yc_db_open_reader();
    sqlite3_stmt *st = NULL;
    bool yes = false;
    if (rd && sqlite3_prepare_v2(rd, "SELECT 1 FROM command_consents WHERE project_id = ? AND kind = ? AND cmd = ?", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, project);
        sqlite3_bind_int(st, 2, kind);
        sqlite3_bind_text(st, 3, cmd, -1, SQLITE_STATIC);
        yes = sqlite3_step(st) == SQLITE_ROW;
    }
    if (st) sqlite3_finalize(st);
    if (rd) sqlite3_close(rd);
    return yes;
}

bool yc_store_consented_now(int64_t project, int kind, const char *cmd) {
    sqlite3_stmt *st = prep("SELECT 1 FROM command_consents WHERE project_id = ? AND kind = ? AND cmd = ?");
    if (!st) return false;
    sqlite3_bind_int64(st, 1, project); sqlite3_bind_int(st, 2, kind); bind_text(st, 3, cmd);
    const bool yes = sqlite3_step(st) == SQLITE_ROW;
    sqlite3_finalize(st);
    return yes;
}

char *yc_store_wt_opts(int64_t id) {
    sqlite3_stmt *st = prep("SELECT opts FROM worktrees WHERE id = ?");
    char *r = NULL;
    if (!st) return NULL;
    sqlite3_bind_int64(st, 1, id);
    if (sqlite3_step(st) == SQLITE_ROW && col(st, 0)) r = yb_strdup(col(st, 0));
    sqlite3_finalize(st);
    return r;
}

void yc_store_wt_set(int64_t id, int state, int step, const char *base_ref, const char *base_oid) {
    sqlite3_stmt *st = prep_kept("UPDATE worktrees SET state = ?, step = ?, base_ref = COALESCE(?, base_ref), base_oid = COALESCE(?, base_oid),"
                                 " removed = CASE WHEN ? THEN ? ELSE removed END WHERE id = ?");
    sqlite3_bind_int(st, 1, state); sqlite3_bind_int(st, 2, step); bind_text(st, 3, base_ref); bind_text(st, 4, base_oid);
    sqlite3_bind_int(st, 5, state == YC_WT_DELETED); sqlite3_bind_int64(st, 6, (int64_t)time(NULL)); sqlite3_bind_int64(st, 7, id);
    step_kept(st);
}

bool yc_store_wt_get(int64_t id, yc_wt_row *out) {
    memset(out, 0, sizeof *out);
    sqlite3_stmt *st = prep("SELECT id, project_id, path, branch, base_ref, base_oid, managed, state, step FROM worktrees WHERE id = ?");
    if (!st) return false;
    sqlite3_bind_int64(st, 1, id);
    bool got = sqlite3_step(st) == SQLITE_ROW;
    if (got) {
        out->id = sqlite3_column_int64(st, 0); out->project = sqlite3_column_int64(st, 1);
        out->path = yb_path_fwd_dup(col(st, 2)); out->branch = yb_strdup(col(st, 3)); out->base_ref = yb_strdup(col(st, 4));
        out->base_oid = yb_strdup(col(st, 5)); out->managed = sqlite3_column_int(st, 6) != 0; out->state = sqlite3_column_int(st, 7);
        out->step = sqlite3_column_int(st, 8);
    }
    sqlite3_finalize(st);
    return got;
}

int yc_store_wt_expired(int64_t before, int64_t *ids, char **refs, char **paths, int max) {
    sqlite3_stmt *st = prep("SELECT w.id, w.trash_ref, p.path FROM worktrees w JOIN projects p ON p.id = w.project_id"
                            " WHERE w.state = ? AND w.trash_ref IS NOT NULL AND w.removed < ? ORDER BY w.id");
    int n = 0;
    if (!st) return 0;
    sqlite3_bind_int(st, 1, YC_WT_DELETED);
    sqlite3_bind_int64(st, 2, before);
    while (n < max && sqlite3_step(st) == SQLITE_ROW) { ids[n] = sqlite3_column_int64(st, 0); refs[n] = yb_strdup(col(st, 1)); paths[n++] = yb_strdup(col(st, 2)); }
    sqlite3_finalize(st);
    return n;
}

void yc_store_wt_trash(int64_t id, const char *ref) {
    sqlite3_stmt *st = prep_kept("UPDATE worktrees SET trash_ref = ? WHERE id = ?");
    bind_text(st, 1, ref); sqlite3_bind_int64(st, 2, id);
    step_kept(st);
}

void yc_wt_row_free(yc_wt_row *r) { free(r->path); free(r->branch); free(r->base_ref); free(r->base_oid); memset(r, 0, sizeof *r); }

int yc_store_wt_in_state(int state, int64_t *ids, int max) {
    sqlite3_stmt *st = prep("SELECT id FROM worktrees WHERE state = ? ORDER BY id");
    int n = 0;
    if (!st) return 0;
    sqlite3_bind_int(st, 1, state);
    while (n < max && sqlite3_step(st) == SQLITE_ROW) ids[n++] = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return n;
}

void yc_store_set_thread_wt(int64_t thread, int64_t wt) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET worktree_id = ? WHERE id = ?");
    sqlite3_bind_int64(st, 1, wt); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

/* worktree step 6: the storage page's rows (RK_STORAGE, any thread: a read-only connection), JSON: each registered
 * worktree with its project (removed or not), state, "keep", its snapshot's when deleted, its threads' latest activity */
char *yc_store_storage_json(size_t *n) {
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return NULL;
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(rd, "SELECT w.id, w.path, w.branch, w.state, w.keep, w.trash_ref IS NOT NULL, w.removed, w.managed, p.name, p.deleted,"
                                     " (SELECT MAX(updated) FROM threads t WHERE t.deleted = 0 AND (t.worktree_id = w.id OR t.id IN (SELECT thread_id FROM thread_worktrees x WHERE x.worktree_id = w.id))), w.created, w.project_id,"
                                     " (SELECT thread_id FROM thread_worktrees x JOIN threads t ON t.id = x.thread_id AND t.deleted = 0 WHERE x.worktree_id = w.id ORDER BY x.added, x.how LIMIT 1)"
                                     " FROM worktrees w LEFT JOIN projects p ON p.id = w.project_id"
                                     " WHERE NOT (w.state = ? AND w.base_oid IS NULL AND w.trash_ref IS NULL) ORDER BY p.name, w.id DESC LIMIT 500", -1, &st, NULL) == SQLITE_OK;
    if (ok) sqlite3_bind_int(st, 1, YC_WT_DELETED);   /* (one that never was: asked for, not made) */
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, arr);
    while (ok && sqlite3_step(st) == SQLITE_ROW) {
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        yyjson_mut_obj_add_int(d, o, "id", sqlite3_column_int64(st, 0));
        yyjson_mut_obj_add_strcpy(d, o, "path", col(st, 1) ? col(st, 1) : "");
        yyjson_mut_obj_add_strcpy(d, o, "branch", col(st, 2) ? col(st, 2) : "");
        yyjson_mut_obj_add_int(d, o, "state", sqlite3_column_int(st, 3));
        yyjson_mut_obj_add_bool(d, o, "keep", sqlite3_column_int(st, 4) != 0);
        yyjson_mut_obj_add_bool(d, o, "snapshot", sqlite3_column_int(st, 5) != 0);
        yyjson_mut_obj_add_int(d, o, "removed", sqlite3_column_int64(st, 6));
        yyjson_mut_obj_add_bool(d, o, "managed", sqlite3_column_int(st, 7) != 0);
        yyjson_mut_obj_add_strcpy(d, o, "project", col(st, 8) ? col(st, 8) : "");
        yyjson_mut_obj_add_bool(d, o, "project_gone", sqlite3_column_type(st, 8) == SQLITE_NULL || sqlite3_column_int(st, 9) != 0);
        int64_t act = sqlite3_column_int64(st, 10);
        yyjson_mut_obj_add_int(d, o, "active", act ? act : sqlite3_column_int64(st, 11));
        yyjson_mut_obj_add_int(d, o, "project_id", sqlite3_column_int64(st, 12));
        yyjson_mut_obj_add_int(d, o, "attached", sqlite3_column_int64(st, 13));   /* the conversation it is attached to, 0 none (its own: threads.worktree_id) */
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(rd);
    char *json = ok ? yyjson_mut_write(d, 0, n) : NULL;
    yyjson_mut_doc_free(d);
    return json;
}

void yc_store_wt_set_keep(int64_t id, bool keep) {
    sqlite3_stmt *st = prep("UPDATE worktrees SET keep = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, keep); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

/* the auto clean's candidates: ready, made by ycode, not kept, of a project there, idle since before `before` */
int yc_store_wt_idle(int64_t before, int64_t *ids, int max) {
    sqlite3_stmt *st = prep("SELECT w.id FROM worktrees w JOIN projects p ON p.id = w.project_id AND p.deleted = 0"
                            " WHERE w.state = ? AND w.managed = 1 AND w.keep = 0"
                            " AND COALESCE((SELECT MAX(updated) FROM threads t WHERE t.deleted = 0 AND (t.worktree_id = w.id OR t.worktree = w.path OR t.id IN"
                            " (SELECT thread_id FROM thread_worktrees x WHERE x.worktree_id = w.id))), w.created) < ? ORDER BY w.id");
    int n = 0;
    if (!st) return 0;
    sqlite3_bind_int(st, 1, YC_WT_READY);
    sqlite3_bind_int64(st, 2, before);
    while (n < max && sqlite3_step(st) == SQLITE_ROW) ids[n++] = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return n;
}

char *yc_store_wt_trash_ref(int64_t id) {   /* a deleted worktree's snapshot ref, NULL none */
    sqlite3_stmt *st = prep("SELECT trash_ref FROM worktrees WHERE id = ?");
    char *r = NULL;
    if (!st) return NULL;
    sqlite3_bind_int64(st, 1, id);
    if (sqlite3_step(st) == SQLITE_ROW && col(st, 0)) r = yb_strdup(col(st, 0));
    sqlite3_finalize(st);
    return r;
}

/* ---- attached to a conversation besides its own (schema 40; core/git/wttrees.c) ---- */

int64_t yc_store_wt_add_found(int64_t project, const char *path, const char *branch, const char *base_ref, const char *base_oid) {
    /* a path registered before (deleted, made again by hand): that row, no longer ycode's to clean up */
    sqlite3_stmt *st = prep("INSERT INTO worktrees(project_id, path, branch, base_ref, base_oid, managed, state, created) VALUES(?1, ?2, ?3, ?4, ?5, 0, ?6, ?7)"
                            " ON CONFLICT(path) DO UPDATE SET project_id = ?1, branch = ?3, base_ref = ?4, base_oid = ?5, managed = 0, state = ?6, step = 0, removed = NULL, created = ?7");
    if (!st) return 0;
    sqlite3_bind_int64(st, 1, project); bind_text(st, 2, path); bind_text(st, 3, branch); bind_text(st, 4, base_ref); bind_text(st, 5, base_oid);
    sqlite3_bind_int(st, 6, YC_WT_READY); sqlite3_bind_int64(st, 7, (int64_t)time(NULL));
    step_done(st);
    st = prep("SELECT id FROM worktrees WHERE path = ?");
    int64_t id = 0;
    if (st) { bind_text(st, 1, path); if (sqlite3_step(st) == SQLITE_ROW) id = sqlite3_column_int64(st, 0); sqlite3_finalize(st); }
    return id;
}

void yc_store_wt_set_managed(int64_t id, bool managed) {
    sqlite3_stmt *st = prep("UPDATE worktrees SET managed = ? WHERE id = ?");
    if (!st) return;
    sqlite3_bind_int(st, 1, managed); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

void yc_store_tree_link(int64_t thread, int64_t wt, int how) {
    sqlite3_stmt *st = prep("INSERT OR IGNORE INTO thread_worktrees(thread_id, worktree_id, how, added) VALUES(?, ?, ?, ?)");
    if (!st) return;
    sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int64(st, 2, wt); sqlite3_bind_int(st, 3, how); sqlite3_bind_int64(st, 4, (int64_t)time(NULL));
    step_done(st);
}

void yc_store_tree_unlink(int64_t thread, int64_t wt) {
    sqlite3_stmt *st = prep("DELETE FROM thread_worktrees WHERE thread_id = ? AND worktree_id = ?");
    if (!st) return;
    sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int64(st, 2, wt);
    step_done(st);
}

void yc_store_set_at(int64_t thread, int64_t wt) {
    sqlite3_stmt *st = prep("UPDATE threads SET at_worktree = ? WHERE id = ?");
    if (!st) return;
    sqlite3_bind_int64(st, 1, wt); sqlite3_bind_int64(st, 2, thread);
    step_done(st);
}

void yc_store_load_trees(int64_t project, void (*row)(void *u, int64_t thread, int how, const yc_wt_row *w), void *u) {
    sqlite3_stmt *st = prep("SELECT x.thread_id, x.how, w.id, w.project_id, w.path, w.branch, w.base_ref, w.base_oid, w.managed, w.state, w.step"
                            " FROM thread_worktrees x JOIN worktrees w ON w.id = x.worktree_id JOIN threads t ON t.id = x.thread_id AND t.deleted = 0"
                            " WHERE ?1 = 0 OR t.project_id = ?1 ORDER BY x.added, w.id");
    if (st) sqlite3_bind_int64(st, 1, project);
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        yc_wt_row w = { sqlite3_column_int64(st, 2), sqlite3_column_int64(st, 3), yb_path_fwd_dup(col(st, 4)), yb_strdup(col(st, 5)), yb_strdup(col(st, 6)),
                        yb_strdup(col(st, 7)), sqlite3_column_int(st, 8) != 0, sqlite3_column_int(st, 9), sqlite3_column_int(st, 10) };
        if (w.path) row(u, sqlite3_column_int64(st, 0), sqlite3_column_int(st, 1), &w);
        yc_wt_row_free(&w);
    }
    sqlite3_finalize(st);
}

char *yc_store_wt_known(void) {
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return NULL;
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(rd, "SELECT w.id, w.managed, COALESCE((SELECT id FROM threads t WHERE t.worktree_id = w.id AND t.deleted = 0 AND t.parent = 0 ORDER BY id LIMIT 1),"
                                     " (SELECT x.thread_id FROM thread_worktrees x JOIN threads t ON t.id = x.thread_id AND t.deleted = 0 WHERE x.worktree_id = w.id ORDER BY x.how, x.added LIMIT 1), 0),"
                                     " w.state, w.path FROM worktrees w WHERE w.state != ? ORDER BY w.id DESC LIMIT ?", -1, &st, NULL) == SQLITE_OK;
    yb_buf b = { 0 };
    if (ok) { sqlite3_bind_int(st, 1, YC_WT_DELETED); sqlite3_bind_int(st, 2, YC_WT_KNOWN_MAX); }
    int rc = SQLITE_ERROR;
    while (ok && (rc = sqlite3_step(st)) == SQLITE_ROW) {
        const char *path = col(st, 4);
        if (!path || strpbrk(path, "\t\n")) continue;
        char head[96];
        yb_snprintf(head, sizeof head, "%lld\t%d\t%lld\t%d\t", (long long)sqlite3_column_int64(st, 0), sqlite3_column_int(st, 1) != 0,
                    (long long)sqlite3_column_int64(st, 2), sqlite3_column_int(st, 3));
        yb_buf_puts(&b, head);
        yb_buf_puts(&b, path);
        yb_buf_puts(&b, "\n");
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(rd);
    if (rc != SQLITE_DONE) { yb_buf_free(&b); return NULL; }
    return b.p ? yb_buf_take(&b) : yb_strdup("");
}
