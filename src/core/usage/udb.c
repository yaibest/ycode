/* usage.db (usage.h): the files' cursors, the hourly sums, the names they use, the dedupe ledger. On the pool only,
 * a connection per task (one writer at a time: the index's tasks are serial). */
#include "core/usage/usage.h"
#include "base/util.h"
#include "os/fs.h"
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UDB_VERSION 1
#define UDB_BUSY_MS 5000

struct yc_udb { sqlite3 *db; bool write; };

static const char *const SCHEMA[] = {
    "CREATE TABLE IF NOT EXISTS files(path TEXT PRIMARY KEY, src INT, dev INT, ino INT, size INT, mtime INT, off INT, tail BLOB, state TEXT)",
    "CREATE TABLE IF NOT EXISTS dims(id INTEGER PRIMARY KEY, kind INT, text TEXT, UNIQUE(kind, text))",
    "CREATE TABLE IF NOT EXISTS hourly(hour INT, src INT, model INT, provider INT, profile INT, project INT,"
    " inp INT, outp INT, cr INT, cw5 INT, cw1h INT, req INT, cost INT, cost_n INT,"
    " PRIMARY KEY(hour, src, model, provider, profile, project)) WITHOUT ROWID",
    "CREATE TABLE IF NOT EXISTS seen(h INTEGER PRIMARY KEY, day INT)",
    "CREATE INDEX IF NOT EXISTS seen_day ON seen(day)",
    "CREATE TABLE IF NOT EXISTS quota(profile TEXT PRIMARY KEY, at INT, body TEXT)",
};

char *yc_usage_db_path(const char *data_dir) { return yb_printf("%s/usage.db", data_dir); }

static void remove_files(const char *path) {
    yb_fs_remove(path, NULL);
    char *w = yb_printf("%s-wal", path), *s = yb_printf("%s-shm", path);
    yb_fs_remove(w, NULL);
    yb_fs_remove(s, NULL);
    free(w);
    free(s);
}

static int version_of(sqlite3 *db) {
    sqlite3_stmt *st = NULL;
    int v = -1;
    if (sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) v = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return v;
}

static bool exec_all(sqlite3 *db, const char *const *sql, int n) {
    for (int i = 0; i < n; i++)
        if (sqlite3_exec(db, sql[i], NULL, NULL, NULL) != SQLITE_OK) return false;
    return true;
}

static sqlite3 *open_once(const char *path, bool write, char **err) {
    sqlite3 *db = NULL;
    int flags = write ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE : SQLITE_OPEN_READONLY;
    if (sqlite3_open_v2(path, &db, flags | SQLITE_OPEN_NOMUTEX, NULL) != SQLITE_OK) {
        if (err) *err = yb_strdup(db ? sqlite3_errmsg(db) : "sqlite");
        sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, UDB_BUSY_MS);
    if (!write) return db;
    sqlite3_exec(db, "PRAGMA journal_mode=WAL", NULL, NULL, NULL);
    sqlite3_exec(db, "PRAGMA synchronous=NORMAL", NULL, NULL, NULL);
    int v = version_of(db);
    if (v < 0 || v > UDB_VERSION) { sqlite3_close(db); return NULL; }   /* broken, or a newer build's: rebuilt */
    if (v < 1) {
        bool ok = sqlite3_exec(db, "BEGIN", NULL, NULL, NULL) == SQLITE_OK && exec_all(db, SCHEMA, (int)(sizeof SCHEMA / sizeof SCHEMA[0]))
               && sqlite3_exec(db, "PRAGMA user_version = 1", NULL, NULL, NULL) == SQLITE_OK && sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK;
        if (!ok) { sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL); sqlite3_close(db); return NULL; }
    }
    return db;
}

yc_udb *yc_udb_open(const char *path, bool write, char **err) {
    sqlite3 *db = open_once(path, write, err);
    if (!db && write) {   /* derived data: a file it cannot use is made again */
        remove_files(path);
        if (err) { free(*err); *err = NULL; }
        db = open_once(path, write, err);
    }
    if (!db) return NULL;
    yc_udb *u = calloc(1, sizeof *u);
    if (!u) abort();
    u->db = db;
    u->write = write;
    return u;
}

void yc_udb_close(yc_udb *u) {
    if (!u) return;
    sqlite3_close(u->db);
    free(u);
}

sqlite3 *yc_udb_sql(yc_udb *u) { return u ? u->db : NULL; }

bool yc_udb_reset(const char *path) {
    remove_files(path);
    return true;
}

void yc_ufile_clear(yc_ufile *f) {
    free(f->path);
    free(f->state);
    memset(f, 0, sizeof *f);
}

bool yc_udb_file(yc_udb *u, const char *path, yc_ufile *out) {
    memset(out, 0, sizeof *out);
    out->path = yb_strdup(path);
    sqlite3_stmt *st = NULL;
    bool found = false;
    if (sqlite3_prepare_v2(u->db, "SELECT src, dev, ino, size, mtime, off, tail, state FROM files WHERE path = ?", -1, &st, NULL) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, path, -1, SQLITE_STATIC);
    if (sqlite3_step(st) == SQLITE_ROW) {
        found = true;
        out->src = sqlite3_column_int(st, 0);
        out->dev = sqlite3_column_int64(st, 1);
        out->ino = sqlite3_column_int64(st, 2);
        out->size = sqlite3_column_int64(st, 3);
        out->mtime = sqlite3_column_int64(st, 4);
        out->off = sqlite3_column_int64(st, 5);
        int n = sqlite3_column_bytes(st, 6);
        if (n > (int)sizeof out->tail) n = (int)sizeof out->tail;
        if (n > 0) memcpy(out->tail, sqlite3_column_blob(st, 6), (size_t)n);
        out->ntail = n > 0 ? n : 0;
        const char *s = (const char *)sqlite3_column_text(st, 7);
        out->state = s ? yb_strdup(s) : NULL;
    }
    sqlite3_finalize(st);
    return found;
}

/* ---- prices ---- */

static bool anthropic_like(const char *provider_id, const char *model) {
    return (provider_id && !strcmp(provider_id, "anthropic")) || (model && !strncmp(model, "claude", 6));
}

double yc_usage_price(const ya_meta *m, const char *provider, const char *model, const yc_urec *r, const char **provider_id) {
    if (provider_id) *provider_id = NULL;
    const ya_meta_model *x = m ? ya_meta_priced(m, provider, model) : NULL;
    if (x && provider_id) *provider_id = m->providers[x->provider].id;
    if (r->usd >= 0) return r->usd;
    if (!x) return -1;
    ya_meta_rates t = ya_meta_rates_at(x, r->in + r->cache_read + r->cache_write5 + r->cache_write1h);
    if (t.in < 0 || t.out < 0) return -1;
    bool an = anthropic_like(m->providers[x->provider].id, model);
    double cr = t.cache_read >= 0 ? t.cache_read : t.in * 0.1;
    double cw = t.cache_write >= 0 ? t.cache_write : t.in * (an ? 1.25 : 1.0);
    double cw1h = an ? t.in * 2.0 : cw;   /* Anthropic's hour long writes: twice the input */
    return ((double)r->in * t.in + (double)r->out * t.out + (double)r->cache_read * cr + (double)r->cache_write5 * cw + (double)r->cache_write1h * cw1h) / 1e6;
}

/* ---- a batch ---- */

enum { DIM_MODEL = 1, DIM_PROVIDER, DIM_PROFILE, DIM_PROJECT };
#define DIM_CACHE 8   /* the last names of each kind and their ids (a file's requests share them) */

typedef struct { char *s; int64_t id; } dim_slot;
typedef struct { char *session, *profile, *provider; } session_row;

struct yc_ubatch {
    yc_udb *u;
    const ya_meta *prices;
    sqlite3_stmt *seen_get, *seen_put, *dim_get, *dim_put, *dim_count, *row, *file;
    dim_slot cache[5][DIM_CACHE];
    int cache_next[5];
    session_row *sessions;
    int nsessions;
    yc_ubatch_stats stats;
    bool failed;
};

static int cmp_session(const void *a, const void *b) { return strcmp(((const session_row *)a)->session, ((const session_row *)b)->session); }

static void take_sessions(yc_ubatch *b, const char *text) {   /* "session \t profile \t provider" lines */
    if (!text) return;
    int cap = 0;
    for (const char *p = text; *p && b->nsessions < YC_USAGE_SESSIONS;) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char *line = yb_strndup(p, n);
        char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (t1 && t2) {
            *t1 = *t2 = 0;
            if (b->nsessions == cap) {
                cap = cap ? cap * 2 : 64;
                b->sessions = realloc(b->sessions, (size_t)cap * sizeof *b->sessions);
                if (!b->sessions) abort();
            }
            b->sessions[b->nsessions++] = (session_row){ yb_strdup(line), yb_strdup(t1 + 1), t2[1] ? yb_strdup(t2 + 1) : NULL };
        }
        free(line);
        p += n + (e ? 1 : 0);
    }
    yb_qsort(b->sessions, (size_t)b->nsessions, sizeof *b->sessions, cmp_session);
}

static const session_row *session_of(const yc_ubatch *b, const char *session) {
    if (!session || !b->nsessions) return NULL;
    session_row key = { (char *)session, NULL, NULL };
    return bsearch(&key, b->sessions, (size_t)b->nsessions, sizeof *b->sessions, cmp_session);
}

static bool prep(yc_ubatch *b, sqlite3_stmt **st, const char *sql) {
    if (sqlite3_prepare_v2(b->u->db, sql, -1, st, NULL) == SQLITE_OK) return true;
    b->failed = true;
    return false;
}

yc_ubatch *yc_ubatch_begin(yc_udb *u, const ya_meta *prices, const char *sessions) {
    yc_ubatch *b = calloc(1, sizeof *b);
    if (!b) abort();
    b->u = u;
    b->prices = prices;
    take_sessions(b, sessions);
    if (sqlite3_exec(u->db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) b->failed = true;
    prep(b, &b->seen_get, "SELECT 1 FROM seen WHERE h = ?");
    prep(b, &b->seen_put, "INSERT OR IGNORE INTO seen(h, day) VALUES(?, ?)");
    prep(b, &b->dim_get, "SELECT id FROM dims WHERE kind = ? AND text = ?");
    prep(b, &b->dim_put, "INSERT INTO dims(kind, text) VALUES(?, ?)");
    prep(b, &b->dim_count, "SELECT count(*) FROM dims WHERE kind = ?");
    prep(b, &b->row, "INSERT INTO hourly(hour, src, model, provider, profile, project, inp, outp, cr, cw5, cw1h, req, cost, cost_n)"
                     " VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 1, ?, ?) ON CONFLICT(hour, src, model, provider, profile, project) DO UPDATE SET"
                     " inp = inp + excluded.inp, outp = outp + excluded.outp, cr = cr + excluded.cr, cw5 = cw5 + excluded.cw5,"
                     " cw1h = cw1h + excluded.cw1h, req = req + 1, cost = cost + excluded.cost, cost_n = cost_n + excluded.cost_n");
    prep(b, &b->file, "INSERT OR REPLACE INTO files(path, src, dev, ino, size, mtime, off, tail, state) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)");
    return b;
}

static bool seen(yc_ubatch *b, uint64_t h) {
    sqlite3_reset(b->seen_get);
    sqlite3_bind_int64(b->seen_get, 1, (sqlite3_int64)h);
    return sqlite3_step(b->seen_get) == SQLITE_ROW;
}

static void mark(yc_ubatch *b, uint64_t h, int64_t ts) {
    sqlite3_reset(b->seen_put);
    sqlite3_bind_int64(b->seen_put, 1, (sqlite3_int64)h);
    sqlite3_bind_int64(b->seen_put, 2, ts / 86400);
    if (sqlite3_step(b->seen_put) != SQLITE_DONE) b->failed = true;
}

/* a name's id (0: none told); a kind full: the "other" one */
static int64_t dim(yc_ubatch *b, int kind, const char *s) {
    if (!s || !*s) return 0;
    for (int i = 0; i < DIM_CACHE; i++)
        if (b->cache[kind][i].s && !strcmp(b->cache[kind][i].s, s)) return b->cache[kind][i].id;
    int64_t id = 0;
    sqlite3_reset(b->dim_get);
    sqlite3_bind_int(b->dim_get, 1, kind);
    sqlite3_bind_text(b->dim_get, 2, s, -1, SQLITE_STATIC);
    if (sqlite3_step(b->dim_get) == SQLITE_ROW) id = sqlite3_column_int64(b->dim_get, 0);
    else {
        sqlite3_reset(b->dim_count);
        sqlite3_bind_int(b->dim_count, 1, kind);
        bool full = sqlite3_step(b->dim_count) == SQLITE_ROW && sqlite3_column_int(b->dim_count, 0) >= YC_USAGE_DIMS;
        const char *name = full ? "\x01other" : s;
        if (full) {   /* the "other" one, made once */
            sqlite3_reset(b->dim_get);
            sqlite3_bind_int(b->dim_get, 1, kind);
            sqlite3_bind_text(b->dim_get, 2, name, -1, SQLITE_STATIC);
            if (sqlite3_step(b->dim_get) == SQLITE_ROW) id = sqlite3_column_int64(b->dim_get, 0);
        }
        if (!id) {
            sqlite3_reset(b->dim_put);
            sqlite3_bind_int(b->dim_put, 1, kind);
            sqlite3_bind_text(b->dim_put, 2, name, -1, SQLITE_STATIC);
            if (sqlite3_step(b->dim_put) == SQLITE_DONE) id = sqlite3_last_insert_rowid(b->u->db);
            else b->failed = true;
        }
    }
    dim_slot *slot = &b->cache[kind][b->cache_next[kind]];
    b->cache_next[kind] = (b->cache_next[kind] + 1) % DIM_CACHE;
    free(slot->s);
    slot->s = yb_strdup(s);
    slot->id = id;
    return id;
}

void yc_ubatch_add(yc_ubatch *b, int src, const yc_urec *r) {
    if (b->failed) return;
    if (r->sidechain && r->key_msg && seen(b, r->key_msg)) { b->stats.replays++; return; }   /* a sub-agent's copy of a main message */
    if (r->key) {
        uint64_t k = r->key ^ (uint64_t)src * 0x9e3779b97f4a7c15ULL;
        if (seen(b, k)) { b->stats.duplicates++; return; }
        mark(b, k, r->ts);
    }
    if (r->key_msg && !r->sidechain) mark(b, r->key_msg, r->ts);
    const session_row *who = session_of(b, r->session);
    const char *provider_id = NULL;
    double usd = yc_usage_price(b->prices, r->provider, r->model, r, &provider_id);
    const char *provider = who && who->provider ? who->provider : r->provider ? r->provider : provider_id;
    sqlite3_stmt *st = b->row;
    sqlite3_reset(st);
    sqlite3_bind_int64(st, 1, r->ts / 3600);
    sqlite3_bind_int(st, 2, src);
    sqlite3_bind_int64(st, 3, dim(b, DIM_MODEL, r->model));
    sqlite3_bind_int64(st, 4, dim(b, DIM_PROVIDER, provider));
    sqlite3_bind_int64(st, 5, dim(b, DIM_PROFILE, who ? who->profile : NULL));
    sqlite3_bind_int64(st, 6, dim(b, DIM_PROJECT, r->project));
    sqlite3_bind_int64(st, 7, r->in);
    sqlite3_bind_int64(st, 8, r->out);
    sqlite3_bind_int64(st, 9, r->cache_read);
    sqlite3_bind_int64(st, 10, r->cache_write5);
    sqlite3_bind_int64(st, 11, r->cache_write1h);
    sqlite3_bind_int64(st, 12, usd >= 0 ? (sqlite3_int64)(usd * 1e6 + 0.5) : 0);
    sqlite3_bind_int(st, 13, usd >= 0 ? 1 : 0);
    if (sqlite3_step(st) != SQLITE_DONE) { b->failed = true; return; }
    b->stats.records++;
    if (usd >= 0) b->stats.priced++;
    else b->stats.unpriced++;
}

void yc_ubatch_cursor(yc_ubatch *b, const yc_ufile *f) {
    if (b->failed) return;
    sqlite3_stmt *st = b->file;
    sqlite3_reset(st);
    sqlite3_bind_text(st, 1, f->path, -1, SQLITE_STATIC);
    sqlite3_bind_int(st, 2, f->src);
    sqlite3_bind_int64(st, 3, f->dev);
    sqlite3_bind_int64(st, 4, f->ino);
    sqlite3_bind_int64(st, 5, f->size);
    sqlite3_bind_int64(st, 6, f->mtime);
    sqlite3_bind_int64(st, 7, f->off);
    sqlite3_bind_blob(st, 8, f->tail, f->ntail, SQLITE_STATIC);
    if (f->state) sqlite3_bind_text(st, 9, f->state, -1, SQLITE_STATIC);
    else sqlite3_bind_null(st, 9);
    if (sqlite3_step(st) != SQLITE_DONE) b->failed = true;
}

void yc_ubatch_stats_get(const yc_ubatch *b, yc_ubatch_stats *out) { *out = b->stats; }

bool yc_ubatch_commit(yc_ubatch *b, char **err) {
    bool ok = !b->failed;
    if (ok && sqlite3_exec(b->u->db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) ok = false;
    if (!ok) {
        if (err) *err = yb_strdup(sqlite3_errmsg(b->u->db));
        sqlite3_exec(b->u->db, "ROLLBACK", NULL, NULL, NULL);
    }
    sqlite3_finalize(b->seen_get);
    sqlite3_finalize(b->seen_put);
    sqlite3_finalize(b->dim_get);
    sqlite3_finalize(b->dim_put);
    sqlite3_finalize(b->dim_count);
    sqlite3_finalize(b->row);
    sqlite3_finalize(b->file);
    for (int k = 0; k < 5; k++)
        for (int i = 0; i < DIM_CACHE; i++) free(b->cache[k][i].s);
    for (int i = 0; i < b->nsessions; i++) { free(b->sessions[i].session); free(b->sessions[i].profile); free(b->sessions[i].provider); }
    free(b->sessions);
    free(b);
    return ok;
}
