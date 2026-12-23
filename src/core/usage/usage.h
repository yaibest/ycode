/* The usage statistics (docs/design/product/usage.md Q1-Q6): the agent CLIs' own session files on this computer,
 * indexed a batch at a time into <data>/usage.db (hourly sums, never the requests), and the queries the Usage page
 * shows (RK_USAGE, RK_USAGE_HEAT).
 *
 *   uparse.c   a line of a session file to its requests (pure)
 *   udb.c      usage.db: opened, migrated; a batch's sums and cursors written in one transaction; the dedupe ledger
 *   uindex.c   the loop's side: which files, when; the pool's: a scan (stat only), then batches of new bytes
 *   uquery.c   RK_USAGE, RK_USAGE_HEAT from the sums (on the pool, a read connection of its own)
 *
 * usage.db is derived: a version it does not know, or a broken file, is deleted and built again. Nothing in it is
 * the conversations' text. */
#ifndef YC_USAGE_H
#define YC_USAGE_H

#include "core/usage/uparse.h"
#include "drv/driver.h"
#include "model/modelmeta.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YC_USAGE_ROOTS 64              /* folders looked through; past them the rest are left out */
#define YC_USAGE_FILES 50000           /* files kept track of; past them the oldest (by mtime) are left out (counted) */
#define YC_USAGE_BATCH (64u << 20)     /* bytes read by one task; the rest of a file waits for the next */
#define YC_USAGE_LINE_MAX (4u << 20)   /* a longer line is skipped to its end (counted): a tool's huge result, never usage */
#define YC_USAGE_DIMS 10000            /* models, providers, profiles, projects each; past it a new one counts as "other" */
#define YC_USAGE_SEEN_DAYS 400         /* the dedupe ledger's keys kept this long */
#define YC_USAGE_RESCAN 600.0          /* seconds between looks for changed files while the page is open */
#define YC_USAGE_SERIES 400            /* buckets a query gives at most */
#define YC_USAGE_RANK 2000             /* rows of a ranking at most; past it "more" */
#define YC_USAGE_SESSIONS 20000        /* ycode's threads' sessions given to a batch (which profile ran one) */

/* ---- the database (udb.c; on the pool, one connection per task) ---- */
typedef struct yc_udb yc_udb;
yc_udb *yc_udb_open(const char *path, bool write, char **err);   /* NULL and *err: could not (a broken one is rebuilt when write) */
void yc_udb_close(yc_udb *db);
struct sqlite3 *yc_udb_sql(yc_udb *db);

/* a file's cursor: where the next read starts and the parser's state there */
typedef struct {
    char *path;
    int src;
    int64_t dev, ino, size, mtime, off;
    unsigned char tail[64];
    int ntail;
    char *state;       /* yc_uparse_save's, NULL none */
} yc_ufile;
bool yc_udb_file(yc_udb *db, const char *path, yc_ufile *out);   /* false: not known yet (out zeroed, path set) */
void yc_ufile_clear(yc_ufile *f);

/* a batch: requests added, deduplicated against the ledger, summed by the hour; written with the cursors at commit */
typedef struct yc_ubatch yc_ubatch;
yc_ubatch *yc_ubatch_begin(yc_udb *db, const ya_meta *prices, const char *sessions);   /* sessions: "session \t profile" lines */
void yc_ubatch_add(yc_ubatch *b, int src, const yc_urec *r);
void yc_ubatch_cursor(yc_ubatch *b, const yc_ufile *f);
bool yc_ubatch_commit(yc_ubatch *b, char **err);   /* ends it either way */
typedef struct { unsigned long records, duplicates, replays, priced, unpriced, rows; } yc_ubatch_stats;
void yc_ubatch_stats_get(const yc_ubatch *b, yc_ubatch_stats *out);

/* a request's price (Q5): the log's own, else at models.dev's rates; < 0 none known */
double yc_usage_price(const ya_meta *m, const char *provider, const char *model, const yc_urec *r, const char **provider_id);

/* the file to look in, and the clearing ("rebuild": everything deleted) */
char *yc_usage_db_path(const char *data_dir);
bool yc_udb_reset(const char *path);

/* ---- the loop's side (uindex.c) ---- */
void yc_usage_start(void);                 /* at start: a first look a little later */
void yc_usage_stop(void);                  /* quitting: what runs stops at its next batch */
void yc_usage_asked(bool rebuild);   /* CMD_USAGE: as below, not within 10 s of the last look */
void yc_usage_refresh(bool rebuild);       /* CMD_USAGE: look for changed files now (rebuild: from nothing) */
/* api-client.md AP9: one of ycode's own direct requests (no session file has it): source "ycode", profile its id, priced by
 * models.dev; written by a small task of its own (BULK lane, the database's serial key) */
void yc_usage_add_direct(const char *profile, const char *provider, const char *model, int64_t in, int64_t out);
/* plan 26: an errand's (agent/errand.c): its CLI kept no session file to be read. Its source the CLI's; model: its full name; folder:
 * the project's it looked in, NULL none */
struct ya_agent;
void yc_usage_add_errand(const struct ya_agent *a, const char *model, const char *folder, const ya_spent *s);
char *yc_usage_extra(void);                /* RK_USAGE's extra: the database, the index's progress, projects' and profiles' names */
typedef struct {
    int state;                 /* YC_USAGE_IDLE, _SCANNING, _INDEXING */
    int64_t done, total;       /* bytes of this round read, to read */
    unsigned long files, rounds, batches, records, duplicates, replays, skipped_lines, rewritten, refused, failures;
    double last_round;         /* seconds the last round took, its look and its batches */
} yc_usage_stats;
enum { YC_USAGE_IDLE = 0, YC_USAGE_SCANNING, YC_USAGE_INDEXING };
void yc_usage_get_stats(yc_usage_stats *out);

/* ---- quotas (quota.c; the loop) ---- */
void yc_quota_start(void);
void yc_quota_stop(void);
void yc_quota_refresh(const char *agent);            /* CMD_QUOTA */
void yc_quota_test(int64_t seq, const char *entry_json);   /* CMD_QUOTA_TEST: once, nothing kept; EV_QUOTA_TEST */
void yc_quota_session_said(const char *agent);       /* a session reported its limits */
void yc_quota_get_stats(unsigned long *asked, unsigned long *failed, int *profiles);

/* ---- the queries (uquery.c; on the pool) ---- */
char *yc_usage_query(const char *db_path, const char *spec, const char *extra, int64_t now, size_t *n, char **err);
char *yc_usage_heat(const char *db_path, const char *spec, const char *extra, int64_t now, size_t *n, char **err);

#endif
