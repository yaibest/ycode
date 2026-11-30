/* The database's migrations (core/store.c): schema 11's worktrees table made from the paths the threads named
 * (docs/design/worktree/model-create.md); the worktree rows' calls. */
#include "unit.h"
#include "core/store.h"
#include "proto/msg.h"
#include "base/util.h"
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

typedef struct { int n; int64_t wt[8]; int state[8]; char want[8][64]; } seen;

static void on_project(void *u, int64_t id, const char *name, const char *path) { (void)u; (void)id; (void)name; (void)path; }
static void on_thread(void *u, const yc_thread_row *r) {
    seen *s = u;
    if (s->n == 8) return;
    s->wt[s->n] = r->worktree_id;
    s->state[s->n] = r->worktree_state;
    snprintf(s->want[s->n], sizeof s->want[0], "%s", r->want_config ? r->want_config : "");
    s->n++;
}

static void raw(const char *path, const char *sql) {
    sqlite3 *db = NULL;
    char *err = NULL;
    CHECK(sqlite3_open(path, &db) == SQLITE_OK);
    if (sqlite3_exec(db, sql, NULL, NULL, &err) != SQLITE_OK) { printf("  sql: %s\n", err ? err : "?"); unit_failures++; }
    sqlite3_free(err);
    sqlite3_close(db);
}

void test_store(void) {
    char path[256];
    snprintf(path, sizeof path, "/tmp/ycode-unit-store-%d.db", (int)((long long)(yc_now() * 1000) % 1000000));
    remove(path);
    /* a database at schema 10: what 11 adds taken away, two threads in one worktree, one in another, one in none */
    CHECK(yc_store_open(path));
    yc_store_close();
    raw(path, "DROP TABLE worktrees; ALTER TABLE threads DROP COLUMN worktree_id; ALTER TABLE threads DROP COLUMN refs_ns; ALTER TABLE threads DROP COLUMN agent_next; ALTER TABLE threads DROP COLUMN origin;"
              "ALTER TABLE threads DROP COLUMN resume_at; ALTER TABLE threads DROP COLUMN limit_until; ALTER TABLE threads DROP COLUMN limit_item; PRAGMA user_version = 10;"
              "INSERT INTO projects(id, name, path) VALUES(1, 'p', '/p');"
              "INSERT INTO threads(id, project_id, title, branch, worktree, created) VALUES(1, 1, 'a', 'ycode/thread-1', '/w/one', 1),"
              " (2, 1, 'b', 'ycode/thread-1', '/w/one', 2), (3, 1, 'c', 'ycode/thread-3', '/w/three', 3), (4, 1, 'd', 'main', NULL, 4);"
              "UPDATE threads SET want_config = '{\"mode\":\"untrusted\"}' WHERE id = 3;");
    CHECK(yc_store_open(path));
    seen s = { 0 };
    yc_store_load(&(yc_store_load_cb){ on_project, on_thread }, &s);
    CHECK(s.n == 4);
    int64_t one = 0, three = 0;
    int none = 0, ready = 0;
    for (int i = 0; i < s.n; i++) {   /* newest first: d, c, b, a */
        if (!s.wt[i]) none++;
        if (s.state[i] == YC_WT_READY) ready++;
    }
    one = s.wt[3];
    three = s.wt[1];
    CHECK(none == 1 && ready == 3);
    CHECK(one && one == s.wt[2] && three && three != one);   /* one row a folder, shared by its threads */
    CHECK(!strcmp(s.want[1], "{\"mode\":\"untrusted\"}"));   /* schema 10's column kept */
    yc_wt_row r;
    CHECK(yc_store_wt_get(one, &r) && r.path && !strcmp(r.path, "/w/one") && r.managed && r.state == YC_WT_READY && r.project == 1);
    yc_wt_row_free(&r);
    /* a new one: being made, then ready with its start; the same path again is the same row */
    int64_t n = yc_store_wt_add(1, "/w/new", "ycode/t9", YC_WT_PREPARING);
    CHECK(n > 0 && n != one && n != three);
    int64_t ids[4];
    CHECK(yc_store_wt_in_state(YC_WT_PREPARING, ids, 4) == 1 && ids[0] == n);
    yc_store_wt_set(n, YC_WT_READY, 0, "main", "0123456789012345678901234567890123456789");
    CHECK(yc_store_wt_get(n, &r) && r.state == YC_WT_READY && r.base_oid && !strcmp(r.base_ref, "main"));
    yc_wt_row_free(&r);
    CHECK(yc_store_wt_add(1, "/w/new", "ycode/t9", YC_WT_PREPARING) == n);
    CHECK(yc_store_wt_in_state(YC_WT_PREPARING, ids, 4) == 1);
    /* a thread's id is never given again, a deleted last one's included (its worktree's folder is named by it) */
    int64_t a = yc_store_add_thread(1, "x", "mock");
    yc_store_delete_thread(a);
    int64_t b = yc_store_add_thread(1, "y", "mock");
    CHECK(a > 4 && b == a + 1);
    yc_store_close();
    /* opened again: nothing to migrate, nothing lost */
    CHECK(yc_store_open(path));
    CHECK(yc_store_wt_get(three, &r) && !strcmp(r.path, "/w/three"));
    yc_wt_row_free(&r);
    yc_store_close();
    remove(path);
    char side[300];
    snprintf(side, sizeof side, "%s-wal", path); remove(side);
    snprintf(side, sizeof side, "%s-shm", path); remove(side);
}
