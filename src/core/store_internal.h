/* What store.c shares with storewt.c: the one connection (the loop's) and its statements. Nobody else includes this. */
#ifndef YC_STORE_INTERNAL_H
#define YC_STORE_INTERNAL_H

#include <sqlite3.h>
#include <stdbool.h>

extern sqlite3 *yc_db;                               /* NULL: not open */
sqlite3_stmt *yc_db_prep(const char *sql);           /* NULL: said on stderr */
sqlite3_stmt *yc_db_prep_kept(const char *sql);      /* prepared once and kept, by the literal's address (CACHED_MAX) */
void yc_db_step_done(sqlite3_stmt *st);              /* stepped to its end, finalized */
bool yc_db_step_kept(sqlite3_stmt *st);              /* ... a kept one: made ready for its next use */
sqlite3 *yc_db_open_reader(void);                    /* a read-only connection of its own (any thread); NULL failed. sqlite3_close it */

/* (the short names both files use) */
static inline sqlite3_stmt *prep(const char *sql) { return yc_db_prep(sql); }
static inline void step_done(sqlite3_stmt *st) { yc_db_step_done(st); }
static inline const char *col(sqlite3_stmt *st, int i) { return (const char *)sqlite3_column_text(st, i); }
static inline void bind_text(sqlite3_stmt *st, int i, const char *s) {
    if (s) sqlite3_bind_text(st, i, s, -1, SQLITE_TRANSIENT); else sqlite3_bind_null(st, i);
}
#define prep_kept yc_db_prep_kept
#define step_kept yc_db_step_kept

#endif
