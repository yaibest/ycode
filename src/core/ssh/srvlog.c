/* What was done on the servers (ssh.h; servers.md SV10): <data>/ssh/log.db, a database of its own: up to
 * YC_SRVLOG_ROWS rows and YC_SRVLOG_OUT_BYTES of outputs, and it stays when a conversation, a project or a server goes,
 * so it does not weigh on state.sqlite nor follow its rules. A row is written before the thing is done.
 *
 * Written on the loop (a small row; WAL, synchronous=NORMAL); read on the DB lane with a connection of its own. */
#include "core/ssh/ssh.h"
#include "core/res.h"
#include "os/fs.h"
#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>

#define LOG_VERSION 1
#define TRIM_EVERY 200   /* rows added between two looks at the limits */

static sqlite3 *db;
static int since_trim;

static char *log_path(void) { return yb_printf("%s/ssh/log.db", CORE.data_dir); }

static int version_of(sqlite3 *d) {
    sqlite3_stmt *st = NULL;
    int v = -1;
    if (sqlite3_prepare_v2(d, "PRAGMA user_version", -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) v = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return v;
}

bool yc_srvlog_open(void) {
    if (db) return true;
    char *dir = yb_printf("%s/ssh", CORE.data_dir), *path = log_path();
    yb_fs_mkdirs(dir, YB_FS_PRIVATE, NULL);
    bool ok = sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOMUTEX, NULL) == SQLITE_OK;
    int v = -1;
    if (ok) {
        sqlite3_busy_timeout(db, 2000);
        sqlite3_exec(db, "PRAGMA journal_mode=WAL", NULL, NULL, NULL);
        sqlite3_exec(db, "PRAGMA synchronous=NORMAL", NULL, NULL, NULL);
        v = version_of(db);
        ok = v >= 0 && v <= LOG_VERSION;   /* a newer build's: left alone (then nothing is done on a server either) */
    }
    if (ok && v < 1)
        ok = sqlite3_exec(db, "BEGIN;"
            "CREATE TABLE log(id INTEGER PRIMARY KEY, at INT, server TEXT, name TEXT, login TEXT, thread INT, title TEXT, turn INT, kind INT,"
            " text TEXT, cwd TEXT, sudo INT, by INT, status INT, exit INT, ms INT, bytes INT, head BLOB, tail BLOB, note TEXT);"
            "CREATE INDEX log_server ON log(server, id);"
            "PRAGMA user_version = 1; COMMIT", NULL, NULL, NULL) == SQLITE_OK;
    if (ok) {   /* going when the core went: nobody knows how they ended */
        char *sql = yb_printf("UPDATE log SET status = %d WHERE status = %d", YC_SRVLOG_UNKNOWN, YC_SRVLOG_RUNNING);
        sqlite3_exec(db, sql, NULL, NULL, NULL);
        free(sql);
    } else {
        fprintf(stderr, "ycode core: the servers' log cannot be used: %s\n", db ? sqlite3_errmsg(db) : "sqlite");
        sqlite3_close(db);
        db = NULL;
    }
#ifndef _WIN32
    uv_fs_t req;
    uv_fs_chmod(NULL, &req, path, 0600, NULL);
    uv_fs_req_cleanup(&req);
#endif
    free(dir);
    free(path);
    return ok;
}

void yc_srvlog_close(void) { sqlite3_close(db); db = NULL; }

static void told(void) { yc_res_invalidate_kind(RK_SRVLOG); }

static void trim(void) {
    if (since_trim++ % TRIM_EVERY) return;
    char *sql = yb_printf(
        "DELETE FROM log WHERE id <= (SELECT max(id) FROM log) - %d;"
        "UPDATE log SET head = NULL, tail = NULL WHERE head IS NOT NULL AND id < coalesce((SELECT min(id) FROM (SELECT id,"
        " sum(coalesce(length(head), 0) + coalesce(length(tail), 0)) OVER (ORDER BY id DESC) AS s FROM log) WHERE s <= %u), 0)",
        YC_SRVLOG_ROWS, YC_SRVLOG_OUT_BYTES);
    sqlite3_exec(db, sql, NULL, NULL, NULL);
    free(sql);
}

static void text_at(sqlite3_stmt *st, int i, const char *s, size_t max) {
    if (!s) { sqlite3_bind_null(st, i); return; }
    size_t n = strlen(s);
    if (n > max) n = yb_utf8_cut(s, n, max);
    sqlite3_bind_text(st, i, s, (int)n, SQLITE_TRANSIENT);
}

int64_t yc_srvlog_begin(const yc_srvlog_row *r, int status) {
    if (!yc_srvlog_open()) return 0;
    trim();
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO log(at, server, name, login, thread, title, turn, kind, text, cwd, sudo, by, status) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)", -1, &st, NULL) != SQLITE_OK) return 0;
    char login[YC_SSH_USER + YC_SSH_HOST + 16];
    yc_srv_login(r->srv, login, sizeof login);
    sqlite3_bind_int64(st, 1, (int64_t)yb_now());
    text_at(st, 2, r->srv->id, 64);
    text_at(st, 3, r->srv->name, YC_SRV_FIELD);
    text_at(st, 4, login, sizeof login);
    sqlite3_bind_int64(st, 5, r->thread);
    text_at(st, 6, r->thread_title, 400);
    sqlite3_bind_int(st, 7, r->turn);
    sqlite3_bind_int(st, 8, r->kind);
    text_at(st, 9, r->text, YC_SRVLOG_TEXT);
    text_at(st, 10, r->cwd, 1024);
    sqlite3_bind_int(st, 11, r->sudo);
    sqlite3_bind_int(st, 12, r->by);
    sqlite3_bind_int(st, 13, status);
    int64_t id = sqlite3_step(st) == SQLITE_DONE ? sqlite3_last_insert_rowid(db) : 0;
    if (!id) fprintf(stderr, "ycode core: the servers' log was not written: %s\n", sqlite3_errmsg(db));
    sqlite3_finalize(st);
    told();
    return id;
}

void yc_srvlog_end(int64_t id, int status, int exit_status, double ms, int64_t bytes, const char *head, size_t nhead, const char *tail, size_t ntail, const char *note) {
    sqlite3_stmt *st = NULL;
    if (!db || !id || sqlite3_prepare_v2(db, "UPDATE log SET status = ?, exit = ?, ms = ?, bytes = ?, head = ?, tail = ?, note = ? WHERE id = ?", -1, &st, NULL) != SQLITE_OK) return;
    sqlite3_bind_int(st, 1, status);
    sqlite3_bind_int(st, 2, exit_status);
    sqlite3_bind_int64(st, 3, (int64_t)ms);
    sqlite3_bind_int64(st, 4, bytes);
    if (nhead) sqlite3_bind_blob(st, 5, head, (int)(nhead < YC_SRVLOG_HEAD ? nhead : YC_SRVLOG_HEAD), SQLITE_TRANSIENT); else sqlite3_bind_null(st, 5);
    if (ntail) { size_t k = ntail < YC_SRVLOG_TAIL ? ntail : YC_SRVLOG_TAIL; sqlite3_bind_blob(st, 6, tail + (ntail - k), (int)k, SQLITE_TRANSIENT); } else sqlite3_bind_null(st, 6);
    text_at(st, 7, note, 600);
    sqlite3_bind_int64(st, 8, id);
    sqlite3_step(st);
    sqlite3_finalize(st);
    told();
}

/* ---- RK_SRVLOG ---- */

static bool part(const char *path, const char *name, char *out, size_t cap) {   /* "name=value" of a path's parts (\x1f between) */
    size_t k = strlen(name);
    out[0] = 0;
    for (const char *p = path; p && *p;) {
        const char *e = strchr(p, '\x1f');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n > k && !memcmp(p, name, k) && p[k] == '=') { n -= k + 1; if (n >= cap) n = yb_utf8_cut(p + k + 1, n, cap - 1); memcpy(out, p + k + 1, n); out[n] = 0; return out[0] != 0; }
        p = e ? e + 1 : NULL;
    }
    return false;
}

/* an output's bytes as text: what is not UTF-8 as "?" */
static void add_text(yyjson_mut_doc *d, yyjson_mut_val *o, const char *key, const void *b, int n) {
    char *t = yb_malloc((size_t)n + 1);
    memcpy(t, b, (size_t)n);
    for (int i = 0; i < n;) {
        int k = n - i < 4 ? n - i : 4, take = 0;
        for (int c = 1; c <= k && !take; c++) if (yb_utf8_valid(t + i, (size_t)c)) take = c;
        if (take) i += take; else t[i++] = '?';
    }
    t[n] = 0;
    yyjson_mut_obj_add_strncpy(d, o, key, t, (size_t)n);
    free(t);
}

/* path "server=<id> \x1f q=<words> \x1f status=<n>" and n the page; or "id=<row>", that one with its output */
YC_RES_COMPUTE(yc_res_srvlog) {
    (void)root; (void)extra;
    char *path = log_path(), server[64], q[256], status[16], one[32];
    part(key.path, "server", server, sizeof server);
    part(key.path, "q", q, sizeof q);
    part(key.path, "status", status, sizeof status);
    bool single = part(key.path, "id", one, sizeof one);
    sqlite3 *r = NULL;
    sqlite3_stmt *st = NULL;
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *top = yyjson_mut_obj(d), *rows = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, top);
    yyjson_mut_obj_add_val(d, top, "rows", rows);
    int got = 0;
    if (sqlite3_open_v2(path, &r, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, NULL) == SQLITE_OK) {   /* (none yet: nothing done) */
        sqlite3_busy_timeout(r, 2000);
        char *sql = yb_printf("SELECT id, at, server, name, login, thread, title, turn, kind, text, cwd, sudo, by, status, exit, ms, bytes, note%s FROM log WHERE 1%s%s%s%s ORDER BY id DESC LIMIT %d OFFSET %d",
                              single ? ", head, tail" : "", single ? " AND id = ?4" : "", server[0] ? " AND server = ?1" : "",
                              q[0] ? " AND (instr(lower(text), lower(?2)) OR instr(lower(name), lower(?2)) OR instr(lower(title), lower(?2)))" : "",
                              status[0] ? " AND status = ?3" : "", YC_SRVLOG_PAGE + 1, single || key.n < 0 ? 0 : key.n * YC_SRVLOG_PAGE);
        if (sqlite3_prepare_v2(r, sql, -1, &st, NULL) == SQLITE_OK) {
            if (server[0]) sqlite3_bind_text(st, 1, server, -1, SQLITE_STATIC);
            if (q[0]) sqlite3_bind_text(st, 2, q, -1, SQLITE_STATIC);
            if (status[0]) sqlite3_bind_int(st, 3, atoi(status));
            if (single) sqlite3_bind_int64(st, 4, strtoll(one, NULL, 10));
            static const char *const TEXT[] = { NULL, NULL, "server", "name", "login", NULL, "title", NULL, NULL, "text", "cwd", NULL, NULL, NULL, NULL, NULL, NULL, "note" };
            static const char *const NUM[] = { "id", "at", NULL, NULL, NULL, "thread", NULL, "turn", "kind", NULL, NULL, "sudo", "by", "status", "exit", "ms", "bytes", NULL };
            while (sqlite3_step(st) == SQLITE_ROW) {
                if (got++ >= YC_SRVLOG_PAGE) break;   /* (one more: there is another page) */
                yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, rows);
                for (int i = 0; i < 18; i++) {
                    if (NUM[i]) yyjson_mut_obj_add_int(d, o, NUM[i], sqlite3_column_int64(st, i));
                    else { const char *t = (const char *)sqlite3_column_text(st, i); if (t && *t) add_text(d, o, TEXT[i], t, sqlite3_column_bytes(st, i)); }
                }
                if (single) for (int i = 18; i < 20; i++) { int k = sqlite3_column_bytes(st, i); if (k > 0) add_text(d, o, i == 18 ? "head" : "tail", sqlite3_column_blob(st, i), k); }
            }
        }
        sqlite3_finalize(st);
        free(sql);
    }
    sqlite3_close(r);
    free(path);
    yyjson_mut_obj_add_bool(d, top, "more", got > YC_SRVLOG_PAGE);
    char *json = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    char *out = yb_strdup(json ? json : "{}");
    free(json);
    *n = strlen(out);
    *err = NULL;
    return out;
}
