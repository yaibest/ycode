#include "core/store.h"
#include "core/store_internal.h"
#include "core/bot/toolargs.h"
#include "base/util.h"
#include "os/fs.h"
#include "proto/items.h"
#include "proto/msg.h"   /* YC_WT_* */
#include <stdlib.h>
#include <sqlite3.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <yyjson.h>

sqlite3 *yc_db;   /* (store_internal.h: the worktrees' part, storewt.c, uses them too) */
#define db yc_db
static char *db_path;   /* for yc_store_read_items' connections */
static int newer;       /* yc_store_newer: the schema of a database a newer build made, 0 none */

/* the schema migrate() brings a database to. A database of a higher one comes from a newer build (an update undone,
 * or an older copy started): it is not opened at all, as a write by this build could break what the newer one keeps */
#define STORE_VERSION 50
#define STORE_BACKUPS 2              /* copies kept from before a migration (backup/state-v<N>.sqlite); the oldest goes */
#define STORE_BACKUP_MAX (1LL << 30) /* a database bigger than this is migrated without a copy (the time, the disk) */

/* SC7: a write that did not go in. The kinds a person can do something about (the disk full, the file damaged or read
 * only) are kept till the items are written again: yc_store_failing */
static int fail_code;       /* the primary result code, 0 none */
static bool tx_failed;      /* since yc_store_begin */
static void write_failed(void) {
    tx_failed = true;
    int rc = db ? sqlite3_errcode(db) & 0xff : SQLITE_CANTOPEN;
    if (rc == SQLITE_FULL || rc == SQLITE_IOERR || rc == SQLITE_CORRUPT || rc == SQLITE_NOTADB || rc == SQLITE_READONLY || rc == SQLITE_CANTOPEN) fail_code = rc;
}
const char *yc_store_failing(void) { return fail_code ? sqlite3_errstr(fail_code) : NULL; }
void yc_store_works(void) { fail_code = 0; }

/* the tests' full disk: while the file YCODE_TEST_DB_FULL names is there, the database cannot grow */
static const char *full_file;
static int full_was = -1;
static void test_full(void) {
    if (!full_file || !db) return;
    int now = yb_fs_exists(full_file);
    if (now == full_was) return;
    full_was = now;
    sqlite3_exec(db, now ? "PRAGMA max_page_count = 1" : "PRAGMA max_page_count = 4294967294", NULL, NULL, NULL);   /* (1: as large as it is) */
}

static bool exec(const char *sql) {
    char *err = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &err) != SQLITE_OK) {
        fprintf(stderr, "ycode: sqlite: %s\n  in: %.120s\n", err ? err : "?", sql);
        sqlite3_free(err);
        return false;
    }
    return true;
}

sqlite3_stmt *yc_db_prep(const char *sql) {
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        fprintf(stderr, "ycode: sqlite prepare: %s\n", sqlite3_errmsg(db));
    return st;
}

/* K5: an item's texts (up to 16 MB) bound without SQLite's copy: they do not change while the statement runs, and the
 * kept statement's bindings are cleared right after (step_kept) */
static void bind_text_kept(sqlite3_stmt *st, int i, const char *s) {
    if (s) sqlite3_bind_text(st, i, s, -1, SQLITE_STATIC); else sqlite3_bind_null(st, i);
}

void yc_db_step_done(sqlite3_stmt *st) {
    if (!st) { write_failed(); return; }
    if (sqlite3_step(st) != SQLITE_DONE) { fprintf(stderr, "ycode: sqlite step: %s\n", sqlite3_errmsg(db)); write_failed(); }
    sqlite3_finalize(st);
}

/* The statements written often (an item a second, threads, the window's state): prepared once and
 * kept, by the SQL text's address (each is a literal at one place). */
#define CACHED_MAX 64   /* K7: about 45 places keep theirs; full (a debug build asserts): prepared and finalized each time */
static struct { const char *sql; sqlite3_stmt *st; } cached[CACHED_MAX];

sqlite3_stmt *yc_db_prep_kept(const char *sql) {
    int free_at = -1;
    for (int i = 0; i < CACHED_MAX; i++) {
        if (cached[i].sql == sql) return cached[i].st;
        if (!cached[i].sql && free_at < 0) free_at = i;
    }
    sqlite3_stmt *st = prep(sql);
    assert(free_at >= 0 && "store.c: CACHED_MAX too small for the statements kept");
    if (st && free_at >= 0) { cached[free_at].sql = sql; cached[free_at].st = st; }
    return st;
}

/* steps a kept statement, then makes it ready for the next use (a statement not kept: finalized) */
bool yc_db_step_kept(sqlite3_stmt *st) {
    if (!st) { write_failed(); return false; }
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    if (!ok) { fprintf(stderr, "ycode: sqlite step: %s\n", sqlite3_errmsg(db)); write_failed(); }
    for (int i = 0; i < CACHED_MAX; i++)
        if (cached[i].st == st) { sqlite3_reset(st); sqlite3_clear_bindings(st); return ok; }
    sqlite3_finalize(st);
    return ok;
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
    if (user_version() < 9 && !migrate_to(9, to9, sizeof to9 / sizeof to9[0])) return;
    /* 10: the choices (mode, model, thinking) its next session starts with: what was in effect when the last one
     * ended, or chosen while it had none (G7: after a sleep or a restart the permission mode is not wider) */
    static const char *const to10[] = {
        "ALTER TABLE threads ADD COLUMN want_config TEXT",
        "PRAGMA user_version = 10",
    };
    if (user_version() < 10 && !migrate_to(10, to10, sizeof to10 / sizeof to10[0])) return;
    /* 11: the worktrees ycode made, registered (docs/design/worktree/model-create.md): what owns them is the row, not
     * the path. Each folder the threads named so far becomes one, made by ycode and ready */
    static const char *const to11[] = {
        "CREATE TABLE IF NOT EXISTS worktrees(id INTEGER PRIMARY KEY, project_id INTEGER NOT NULL REFERENCES projects(id) ON DELETE CASCADE,"
        "  path TEXT NOT NULL UNIQUE, branch TEXT, base_ref TEXT, base_oid TEXT, managed INTEGER NOT NULL DEFAULT 1,"
        "  state INTEGER NOT NULL DEFAULT 0, step INTEGER NOT NULL DEFAULT 0, keep INTEGER NOT NULL DEFAULT 0, trash_ref TEXT,"
        "  created INTEGER, removed INTEGER)",
        "ALTER TABLE threads ADD COLUMN worktree_id INTEGER NOT NULL DEFAULT 0",
        "INSERT OR IGNORE INTO worktrees(project_id, path, branch, managed, state, created)"
        "  SELECT project_id, worktree, MIN(branch), 1, 2, MIN(created) FROM threads WHERE worktree IS NOT NULL AND worktree != '' GROUP BY worktree",
        "UPDATE threads SET worktree_id = (SELECT id FROM worktrees WHERE worktrees.path = threads.worktree)"
        "  WHERE worktree IS NOT NULL AND worktree != ''",
        "PRAGMA user_version = 11",
    };
    if (user_version() < 11 && !migrate_to(11, to11, sizeof to11 / sizeof to11[0])) return;
    /* 12: the install id its checkpoint refs are under (B1), NULL: an older thread's refs/ycode/checkpoints/<id> */
    static const char *const to12[] = {
        "ALTER TABLE threads ADD COLUMN refs_ns TEXT",
        "PRAGMA user_version = 12",
    };
    if (user_version() < 12 && !migrate_to(12, to12, sizeof to12 / sizeof to12[0])) return;
    /* 13: the agent (and model) its next message goes to (G20: a switch is done when that is sent), "agent \t model" */
    static const char *const to13[] = {
        "ALTER TABLE threads ADD COLUMN agent_next TEXT",
        "PRAGMA user_version = 13",
    };
    if (user_version() < 13 && !migrate_to(13, to13, sizeof to13 / sizeof to13[0])) return;
    /* 14: the thread that started it (G40: an agent's start_thread), 0 the person: limits counted from it, across restarts */
    static const char *const to14[] = {
        "ALTER TABLE threads ADD COLUMN origin INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 14",
    };
    if (user_version() < 14 && !migrate_to(14, to14, sizeof to14 / sizeof to14[0])) return;
    /* 15: G8: where a rewound Claude session goes on, and the usage limit's reset it goes on at (and its error item) */
    static const char *const to15[] = {
        "ALTER TABLE threads ADD COLUMN resume_at TEXT",
        "ALTER TABLE threads ADD COLUMN limit_until INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN limit_item INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 15",
    };
    if (user_version() < 15 && !migrate_to(15, to15, sizeof to15 / sizeof to15[0])) return;
    /* 16: a worktree's options as asked (its start, its changes carried, where from: worktree step 3), for a retry */
    static const char *const to16[] = {
        "ALTER TABLE worktrees ADD COLUMN opts TEXT",
        "PRAGMA user_version = 16",
    };
    if (user_version() < 16 && !migrate_to(16, to16, sizeof to16 / sizeof to16[0])) return;
    /* 17 (F3): the conversations' words, searched by FTS5 (trigram: any script, any part of a word). Contentless, deletes by
     * rowid (contentless_delete), kept by triggers as items are written; the person's messages and the replies only (kinds
     * 1, 2, 10: user, text, steer). The items there before are added later, a few at a time (yc_store_fts_backfill), up to
     * the rowid they had now (ui_state "fts-backfill": next rowid, "fts-backfill-to": the last) */
    static const char *const to17[] = {
        "CREATE VIRTUAL TABLE IF NOT EXISTS items_fts USING fts5(text, content='', contentless_delete=1, tokenize='trigram')",
        "CREATE TRIGGER IF NOT EXISTS items_fts_ai AFTER INSERT ON items WHEN new.kind IN (1, 2, 10) BEGIN"
        " INSERT OR REPLACE INTO items_fts(rowid, text) VALUES (new.rowid, new.text); END",
        "CREATE TRIGGER IF NOT EXISTS items_fts_ad AFTER DELETE ON items BEGIN DELETE FROM items_fts WHERE rowid = old.rowid; END",
        "CREATE TRIGGER IF NOT EXISTS items_fts_au AFTER UPDATE OF text ON items BEGIN DELETE FROM items_fts WHERE rowid = old.rowid;"
        " INSERT OR REPLACE INTO items_fts(rowid, text) SELECT new.rowid, new.text WHERE new.kind IN (1, 2, 10); END",
        "INSERT OR REPLACE INTO ui_state(key, value) SELECT 'fts-backfill-to', COALESCE(MAX(rowid), 0) FROM items",
        "INSERT OR REPLACE INTO ui_state(key, value) VALUES ('fts-backfill', '0')",
        "PRAGMA user_version = 17",
    };
    if (user_version() < 17 && !migrate_to(17, to17, sizeof to17 / sizeof to17[0])) return;
    /* 18 (bot, step 1, docs/design/bot/bot.md): a bot, an identity with its own folder (a project); members, projects and
     * limits are JSON, for the later steps */
    static const char *const to18[] = {
        "CREATE TABLE IF NOT EXISTS bots(id INTEGER PRIMARY KEY, name TEXT NOT NULL, folder TEXT NOT NULL, project_id INTEGER,"
        " agent TEXT, model TEXT, mode TEXT, paused INTEGER NOT NULL DEFAULT 0, created INTEGER, members TEXT, projects TEXT, limits TEXT)",
        "PRAGMA user_version = 18",
    };
    if (user_version() < 18 && !migrate_to(18, to18, sizeof to18 / sizeof to18[0])) return;
    /* 19 (bot, step 2): automations (a bot's schedules) and their runs (the latest YC_RUNS_KEPT of each) */
    static const char *const to19[] = {
        "CREATE TABLE IF NOT EXISTS automations(id INTEGER PRIMARY KEY, bot_id INTEGER NOT NULL, name TEXT NOT NULL, prompt TEXT NOT NULL,"
        " schedule TEXT NOT NULL, grace_min INTEGER NOT NULL DEFAULT 720, enabled INTEGER NOT NULL DEFAULT 1, next_at INTEGER NOT NULL DEFAULT 0,"
        " precheck TEXT, created INTEGER)",
        ("CREATE TABLE IF NOT EXISTS bot_runs(id INTEGER PRIMARY KEY, automation_id INTEGER NOT NULL, bot_id INTEGER NOT NULL, thread_id INTEGER,"
        " due INTEGER, started INTEGER, ended INTEGER, status INTEGER NOT NULL, note TEXT)"),
        "CREATE INDEX IF NOT EXISTS bot_runs_auto ON bot_runs(automation_id, id)",
        "CREATE INDEX IF NOT EXISTS bot_runs_bot ON bot_runs(bot_id, id)",
        "PRAGMA user_version = 19",
    };
    if (user_version() < 19 && !migrate_to(19, to19, sizeof to19 / sizeof to19[0])) return;
    /* 20 (C7): a thread or project deleted is marked so at once (gone from the list) and its rows removed a few at a time
     * (yc_store_purge_step), the rest at the next start */
    static const char *const to20[] = {
        "ALTER TABLE threads ADD COLUMN deleted INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE projects ADD COLUMN deleted INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 20",
    };
    if (user_version() < 20 && !migrate_to(20, to20, sizeof to20 / sizeof to20[0])) return;
    /* 21 (batch 8): the role a thread runs as (docs/design/roles/roles.md J3), NULL none: the agent's own */
    static const char *const to21[] = {
        "ALTER TABLE threads ADD COLUMN role TEXT",
        "PRAGMA user_version = 21",
    };
    if (user_version() < 21 && !migrate_to(21, to21, sizeof to21 / sizeof to21[0])) return;
    /* 22 (batch 8 J15): the thread that drives it (a session sent out: no composer of its own), 0 none. The threads
     * started before stay the person's own (their origin kept for showing only) */
    static const char *const to22[] = {
        "ALTER TABLE threads ADD COLUMN driven INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 22",
    };
    if (user_version() < 22 && !migrate_to(22, to22, sizeof to22 / sizeof to22[0])) return;
    /* 23 (batch 8 step 6, J7): a bot's role (its agent, choices, persona as background); NULL an older bot, SOUL.md kept */
    static const char *const to23[] = {
        "ALTER TABLE bots ADD COLUMN role_id TEXT",
        "PRAGMA user_version = 23",
    };
    if (user_version() < 23 && !migrate_to(23, to23, sizeof to23 / sizeof to23[0])) return;
    /* bot memory (docs/design/bot/memory.md M1, M2): each change to a home's MEMORY.md, the lines kept for the owner */
    static const char *const to24[] = {
        ("CREATE TABLE IF NOT EXISTS bot_memory_history(id INTEGER PRIMARY KEY, bot_id INTEGER NOT NULL, at INTEGER NOT NULL, by INTEGER NOT NULL,"
         " label TEXT, thread_id INTEGER, added TEXT, removed TEXT, undone INTEGER NOT NULL DEFAULT 0)"),
        "CREATE INDEX IF NOT EXISTS bot_memory_history_bot ON bot_memory_history(bot_id, id)",
        "CREATE TABLE IF NOT EXISTS bot_memory_pending(id INTEGER PRIMARY KEY, bot_id INTEGER NOT NULL, at INTEGER NOT NULL, label TEXT, line TEXT NOT NULL)",
        "ALTER TABLE bots ADD COLUMN tidy INTEGER NOT NULL DEFAULT 0",          /* M4: tidied up each night */
        "ALTER TABLE bots ADD COLUMN tidy_day TEXT",                           /* the day it last was */
        "ALTER TABLE bots ADD COLUMN tidy_fails INTEGER NOT NULL DEFAULT 0",   /* in a row; at 3 the switch goes off */
        "PRAGMA user_version = 24",
    };
    if (user_version() < 24 && !migrate_to(24, to24, sizeof to24 / sizeof to24[0])) return;
    /* the bot page (docs/design/bot/page.md P1): a home's main conversation; an automation run in it */
    static const char *const to25[] = {
        "ALTER TABLE bots ADD COLUMN home_thread INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE automations ADD COLUMN runs_in INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 25",
    };
    if (user_version() < 25 && !migrate_to(25, to25, sizeof to25 / sizeof to25[0])) return;
    /* a tool's detail (core/agent/tooldetail.h): what its row and card draw, beside its raw input and output */
    static const char *const to26[] = {
        "ALTER TABLE items ADD COLUMN detail TEXT",
        "PRAGMA user_version = 26",
    };
    if (user_version() < 26 && !migrate_to(26, to26, sizeof to26 / sizeof to26[0])) return;
    /* 27 (batch 12 J59): the options in effect for its session, JSON {id: value}, written as the agent reports them, so a
     * crash (no exit of the agent seen) or a session that cannot be reopened starts the next one as it was */
    static const char *const to27[] = {
        "ALTER TABLE threads ADD COLUMN config_now TEXT",
        "PRAGMA user_version = 27",
    };
    if (user_version() < 27 && !migrate_to(27, to27, sizeof to27 / sizeof to27[0])) return;
    /* 28 (batch 12 J50, J56): the turn open when the app went (0 none: it ended), and the dispatch chain's state that was
     * only in memory: its queue held, its reports off, the turns its driver sent, waiting for room */
    static const char *const to28[] = {
        "ALTER TABLE threads ADD COLUMN turn_open INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN queue_held INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN report_quiet INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN driven_turns INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN cap_wait INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 28",
    };
    if (user_version() < 28 && !migrate_to(28, to28, sizeof to28 / sizeof to28[0])) return;
    /* 29 (batch 12 J54): what its agents spent in all, "in out cache_read cache_write usd" (usd -1 not said) */
    static const char *const to29[] = {
        "ALTER TABLE threads ADD COLUMN spent TEXT",
        "PRAGMA user_version = 29",
    };
    if (user_version() < 29 && !migrate_to(29, to29, sizeof to29 / sizeof to29[0])) return;
    /* 30 (batch 12 J51): an automation's auto mode, -1 its bot's, 0 off, 1 on */
    static const char *const to30[] = {
        "ALTER TABLE automations ADD COLUMN auto_mode INTEGER NOT NULL DEFAULT -1",
        "PRAGMA user_version = 30",
    };
    if (user_version() < 30 && !migrate_to(30, to30, sizeof to30 / sizeof to30[0])) return;
    /* 31 (batch 12 J53): the turn the person took a driven thread over at, 0 not taken (it can be given back) */
    static const char *const to31[] = {
        "ALTER TABLE threads ADD COLUMN taken INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 31",
    };
    if (user_version() < 31 && !migrate_to(31, to31, sizeof to31 / sizeof to31[0])) return;
    /* 32 (batch 14 D1): the last turn the person saw of a thread (CMD_THREAD_SEEN); the turns there are now count as seen */
    static const char *const to32[] = {
        "ALTER TABLE threads ADD COLUMN seen_turn INTEGER NOT NULL DEFAULT 0",
        "UPDATE threads SET seen_turn = turns",
        "PRAGMA user_version = 32",
    };
    if (user_version() < 32 && !migrate_to(32, to32, sizeof to32 / sizeof to32[0])) return;
    /* 33 (batch 14 D1, D6): the projects' order (the thread list's, the Dock's; CMD_PROJECT_MOVE), their order until now
     * kept; the icon the person chose (a file in the data folder's icons/), "-" its initials, NULL found in the folder */
    static const char *const to33[] = {
        "ALTER TABLE projects ADD COLUMN sort_order INTEGER NOT NULL DEFAULT 0",
        "UPDATE projects SET sort_order = id",
        "ALTER TABLE projects ADD COLUMN icon TEXT",
        "PRAGMA user_version = 33",
    };
    if (user_version() < 33 && !migrate_to(33, to33, sizeof to33 / sizeof to33[0])) return;
    /* 34 (docs/design/agent/translation.md TR5): replies translated, apart from the items (never part of the conversation);
     * src_hash the reply's text's (yc_translate_hash): a changed reply's translation is not shown */
    static const char *const to34[] = {
        "CREATE TABLE IF NOT EXISTS translations(thread_id INTEGER NOT NULL REFERENCES threads(id) ON DELETE CASCADE, seq INTEGER NOT NULL,"
        " lang TEXT NOT NULL, src_hash INTEGER NOT NULL, text TEXT NOT NULL, cut INTEGER NOT NULL DEFAULT 0, agent TEXT, model TEXT,"
        " at INTEGER NOT NULL, PRIMARY KEY(thread_id, seq, lang))",
        "PRAGMA user_version = 34",
    };
    if (user_version() < 34 && !migrate_to(34, to34, sizeof to34 / sizeof to34[0])) return;
    /* 35 (batch 15 AA3): YCode answers this thread's permission requests itself ("allow once"), switched on per thread */
    static const char *const to35[] = {
        "ALTER TABLE threads ADD COLUMN auto_approve INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 35",
    };
    if (user_version() < 35 && !migrate_to(35, to35, sizeof to35 / sizeof to35[0])) return;
    /* 36 (bot page P5b): an automation's own agent, model and effort (NULL: the bot's) */
    static const char *const to36[] = {
        "ALTER TABLE automations ADD COLUMN agent TEXT",
        "ALTER TABLE automations ADD COLUMN model TEXT",
        "ALTER TABLE automations ADD COLUMN effort TEXT",
        "PRAGMA user_version = 36",
    };
    if (user_version() < 36 && !migrate_to(36, to36, sizeof to36 / sizeof to36[0])) return;
    /* 37 (bot step 3): a bot's channels, the events they brought (a repeat known by its key), which thread a place
     * talks in, and the answers waiting to go (docs/bots.md) */
    static const char *const to37[] = {
        "CREATE TABLE IF NOT EXISTS bot_channels(id INTEGER PRIMARY KEY, bot_id INTEGER NOT NULL, kind TEXT NOT NULL,"
        " enabled INTEGER NOT NULL DEFAULT 1, owner TEXT, members TEXT, saved TEXT, created INTEGER NOT NULL)",
        "CREATE TABLE IF NOT EXISTS bot_events(id INTEGER PRIMARY KEY, channel_id INTEGER NOT NULL, key TEXT NOT NULL, at INTEGER,"
        " received INTEGER NOT NULL, from_id TEXT, from_name TEXT, place TEXT, state INTEGER NOT NULL, thread_id INTEGER, UNIQUE(channel_id, key))",
        "CREATE TABLE IF NOT EXISTS bot_places(channel_id INTEGER NOT NULL, place TEXT NOT NULL, thread_id INTEGER NOT NULL, ref TEXT,"
        " PRIMARY KEY(channel_id, place))",
        "CREATE INDEX IF NOT EXISTS bot_places_thread ON bot_places(thread_id)",
        "CREATE TABLE IF NOT EXISTS bot_outbox(id INTEGER PRIMARY KEY, channel_id INTEGER NOT NULL, ref TEXT NOT NULL, text TEXT NOT NULL,"
        " tries INTEGER NOT NULL DEFAULT 0, next_try INTEGER NOT NULL, created INTEGER NOT NULL, state INTEGER NOT NULL, why TEXT)",
        "PRAGMA user_version = 37",
    };
    if (user_version() < 37 && !migrate_to(37, to37, sizeof to37 / sizeof to37[0])) return;
    /* 38 (batch 21, docs/design/bot/assistant.md BT13): a bot's own definition, and who it is as it was made or wrote itself (BT9); a thread others speak in, a tier lower;
     * an automation once, at one time, until then, its check's last output ("when it changes"), how often in a row it failed,
     * a permission of its own; what waits for the owner (questions, automations proposed); a channel where the owner's words
     * are a tier lower too, where to write to them (Telegram: their id), and its settings; which message a question went as. A bot whose projects were never chosen (none listed): NULL, all */
    static const char *const to38[] = {
        "ALTER TABLE bots ADD COLUMN def TEXT",
        "ALTER TABLE bots ADD COLUMN purpose TEXT",
        "UPDATE bots SET projects = NULL WHERE projects = '{\"all\":false,\"ids\":[]}'",
        "ALTER TABLE threads ADD COLUMN bot_low INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE automations ADD COLUMN once INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE automations ADD COLUMN until INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE automations ADD COLUMN at INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE automations ADD COLUMN check_when INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE automations ADD COLUMN check_seen TEXT",
        "ALTER TABLE automations ADD COLUMN fails INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE automations ADD COLUMN permission TEXT",
        "ALTER TABLE bot_channels ADD COLUMN owner_low INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE bot_channels ADD COLUMN owner_addr TEXT",
        "UPDATE bot_channels SET owner_addr = owner WHERE kind = 'telegram'",
        "ALTER TABLE bot_channels ADD COLUMN config TEXT",
        "ALTER TABLE bot_outbox ADD COLUMN ask INTEGER NOT NULL DEFAULT 0",
        "CREATE TABLE IF NOT EXISTS bot_ask_sent(channel_id INTEGER NOT NULL, msg TEXT NOT NULL, ask_id INTEGER NOT NULL, PRIMARY KEY(channel_id, msg))",
        "CREATE TABLE IF NOT EXISTS bot_asks(id INTEGER PRIMARY KEY, bot_id INTEGER NOT NULL, thread_id INTEGER NOT NULL, kind INTEGER NOT NULL,"
        " question TEXT NOT NULL, detail TEXT, options TEXT, payload TEXT, state INTEGER NOT NULL DEFAULT 0, answer TEXT, created INTEGER NOT NULL,"
        " answered INTEGER NOT NULL DEFAULT 0)",
        "CREATE INDEX IF NOT EXISTS bot_asks_bot ON bot_asks(bot_id, state)",
        "PRAGMA user_version = 38",
    };
    if (user_version() < 38 && !migrate_to(38, to38, sizeof to38 / sizeof to38[0])) return;
    /* 39 (batch 23, docs/design/product/spaces.md SP2): spaces, groups of projects in the person's order (an id never used
     * again: a window remembers what it looked at by it), and the one a project is in, 0 none */
    static const char *const to39[] = {
        "CREATE TABLE IF NOT EXISTS spaces(id INTEGER PRIMARY KEY AUTOINCREMENT, name TEXT NOT NULL, sort_order INTEGER NOT NULL, created INTEGER NOT NULL)",
        "ALTER TABLE projects ADD COLUMN space_id INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 39",
    };
    if (user_version() < 39 && !migrate_to(39, to39, sizeof to39 / sizeof to39[0])) return;
    /* 40 (plan 25, docs/design/worktree/agent-made.md AW2): the worktrees attached to a conversation besides its own (how:
     * YC_TREE_*), and the one its agent works in now, 0 its own folder (or not known) */
    static const char *const to40[] = {
        ("CREATE TABLE IF NOT EXISTS thread_worktrees(thread_id INTEGER NOT NULL, worktree_id INTEGER NOT NULL, how INTEGER NOT NULL,"
         " added INTEGER NOT NULL, PRIMARY KEY(thread_id, worktree_id)) WITHOUT ROWID"),
        "CREATE INDEX IF NOT EXISTS thread_worktrees_wt ON thread_worktrees(worktree_id)",
        "ALTER TABLE threads ADD COLUMN at_worktree INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 40",
    };
    if (user_version() < 40 && !migrate_to(40, to40, sizeof to40 / sizeof to40[0])) return;
    /* 41 (plan 26 step 2, docs/design/group/intro.md IN2): what a project is (JSON, core/agent/introtext.c), gone with it */
    static const char *const to41[] = {
        "CREATE TABLE IF NOT EXISTS project_intros(project_id INTEGER PRIMARY KEY REFERENCES projects(id) ON DELETE CASCADE, card TEXT NOT NULL)",
        "PRAGMA user_version = 41",
    };
    if (user_version() < 41 && !migrate_to(41, to41, sizeof to41 / sizeof to41[0])) return;
    /* 42 (plan 26 step 3, docs/design/group/group.md PG1): a project's kind (1 a group) and a group's members, in their order.
     * One set aside (taken off the list) keeps its row, so it is a member again when it comes back */
    static const char *const to42[] = {
        "ALTER TABLE projects ADD COLUMN kind INTEGER NOT NULL DEFAULT 0",
        ("CREATE TABLE IF NOT EXISTS group_members(group_id INTEGER NOT NULL REFERENCES projects(id) ON DELETE CASCADE,"
         " project_id INTEGER NOT NULL REFERENCES projects(id) ON DELETE CASCADE, sort_order INTEGER NOT NULL, PRIMARY KEY(group_id, project_id)) WITHOUT ROWID"),
        "CREATE INDEX IF NOT EXISTS group_members_project ON group_members(project_id)",
        "PRAGMA user_version = 42",
    };
    if (user_version() < 42 && !migrate_to(42, to42, sizeof to42 / sizeof to42[0])) return;
    /* 43 (plan 26 step 3b, docs/design/group/turn-folders.md TF3): what a turn changed in a folder besides the conversation's own
     * (storeturns.c). files -1: its turn runs, or was cut off; turn 0: the files as they were before the last going back. Its id
     * names its refs, so it is never given again (AUTOINCREMENT) */
    static const char *const to43[] = {
        ("CREATE TABLE IF NOT EXISTS turn_folders(id INTEGER PRIMARY KEY AUTOINCREMENT, thread_id INTEGER NOT NULL REFERENCES threads(id) ON DELETE CASCADE,"
         " turn INTEGER NOT NULL, project_id INTEGER NOT NULL DEFAULT 0, worktree_id INTEGER NOT NULL DEFAULT 0, path TEXT NOT NULL,"
         " files INTEGER NOT NULL DEFAULT -1, added INTEGER NOT NULL DEFAULT 0, removed INTEGER NOT NULL DEFAULT 0, missed INTEGER NOT NULL DEFAULT 0,"
         " at INTEGER NOT NULL)"),
        "CREATE INDEX IF NOT EXISTS turn_folders_thread ON turn_folders(thread_id, turn)",
        "PRAGMA user_version = 43",
    };
    if (user_version() < 43 && !migrate_to(43, to43, sizeof to43 / sizeof to43[0])) return;
    /* 44 (plan 28, docs/design/agent/accounts.md AC1): its session goes on under an account of its CLI that did not begin it */
    static const char *const to44[] = {
        "ALTER TABLE threads ADD COLUMN account_ok INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 44",
    };
    if (user_version() < 44 && !migrate_to(44, to44, sizeof to44 / sizeof to44[0])) return;
    /* 45 (plan 29 BR3): what wakes a bot without a schedule: a command kept running, a request to an address of its own */
    static const char *const to45[] = {
        "ALTER TABLE automations ADD COLUMN watch TEXT",
        "ALTER TABLE automations ADD COLUMN match TEXT",
        "ALTER TABLE automations ADD COLUMN hook INTEGER NOT NULL DEFAULT 0",
        "PRAGMA user_version = 45",
    };
    if (user_version() < 45 && !migrate_to(45, to45, sizeof to45 / sizeof to45[0])) return;
    /* 46 (plan 29 BR4): an answer that is a file: {path, name, size, mtime, thread ...} */
    static const char *const to46[] = { "ALTER TABLE bot_outbox ADD COLUMN file TEXT", "PRAGMA user_version = 46" };
    if (user_version() < 46 && !migrate_to(46, to46, sizeof to46 / sizeof to46[0])) return;
    /* 47 (plan 29 BR7): a bot's last look (sig: the hash of what it was given) and what its looks suggested (state YC_SUGGEST_*) */
    static const char *const to47[] = {
        ("CREATE TABLE IF NOT EXISTS bot_looks(bot_id INTEGER PRIMARY KEY, at INTEGER NOT NULL, state INTEGER NOT NULL, note TEXT, sig INTEGER NOT NULL DEFAULT 0,"
         " tokens INTEGER NOT NULL DEFAULT 0, thread_id INTEGER NOT NULL DEFAULT 0)"),
        ("CREATE TABLE IF NOT EXISTS bot_suggestions(id INTEGER PRIMARY KEY AUTOINCREMENT, bot_id INTEGER NOT NULL, at INTEGER NOT NULL, what TEXT NOT NULL,"
         " why TEXT, state INTEGER NOT NULL DEFAULT 0)"),
        "CREATE INDEX IF NOT EXISTS bot_suggestions_bot ON bot_suggestions(bot_id, state)",
        "PRAGMA user_version = 47",
    };
    if (user_version() < 47 && !migrate_to(47, to47, sizeof to47 / sizeof to47[0])) return;
    /* 48 (plan 30 WL1): the commands from a repository that the person agreed to, in their project (YC_CONSENT_*). Until now a setup's was found
     * in the options of a worktree made with it, forgotten with its row */
    static const char *const to48[] = {
        ("CREATE TABLE IF NOT EXISTS command_consents(project_id INTEGER NOT NULL REFERENCES projects(id) ON DELETE CASCADE, kind INTEGER NOT NULL,"
         " cmd TEXT NOT NULL, at INTEGER NOT NULL, PRIMARY KEY(project_id, kind, cmd))"),
        ("INSERT OR IGNORE INTO command_consents(project_id, kind, cmd, at) SELECT project_id, 0, cmd, at FROM (SELECT project_id, COALESCE(created, 0) AS at,"
         " CASE WHEN json_valid(opts) THEN json_extract(opts, '$.setup') END AS cmd FROM worktrees) WHERE typeof(cmd) = 'text' AND cmd != ''"
         " AND project_id IN (SELECT id FROM projects) ORDER BY at DESC"),
        "PRAGMA user_version = 48",
    };
    if (user_version() < 48 && !migrate_to(48, to48, sizeof to48 / sizeof to48[0])) return;
    /* 49 (plan 30 WL1; storelead.c): a project's list of work, at most one; its items; what happened to them, and the numbers (n: tokens, seconds);
     * what a conversation's agent was told last of keeping it (YC_PART_*, lead/leads.h); the item a conversation does or did; and what it was told of itself (agent/knows.c: only those that were told
     * something; read when one is first sent a message) */
    static const char *const to49[] = {
        ("CREATE TABLE IF NOT EXISTS leads(id INTEGER PRIMARY KEY AUTOINCREMENT, project_id INTEGER NOT NULL UNIQUE REFERENCES projects(id) ON DELETE CASCADE,"
         " thread_id INTEGER NOT NULL DEFAULT 0, mode INTEGER NOT NULL DEFAULT 0, paused INTEGER NOT NULL DEFAULT 0, opts TEXT)"),
        ("CREATE TABLE IF NOT EXISTS works(id INTEGER PRIMARY KEY AUTOINCREMENT, lead_id INTEGER NOT NULL REFERENCES leads(id) ON DELETE CASCADE,"
         " place INTEGER NOT NULL, state INTEGER NOT NULL, source INTEGER NOT NULL, project_id INTEGER NOT NULL, title TEXT NOT NULL,"
         " said TEXT, done TEXT, brief TEXT, waits TEXT, touches TEXT, who TEXT, flags INTEGER NOT NULL DEFAULT 0, thread_id INTEGER NOT NULL DEFAULT 0,"
         " fails INTEGER NOT NULL DEFAULT 0, backs INTEGER NOT NULL DEFAULT 0, result TEXT, git TEXT, tokens INTEGER NOT NULL DEFAULT 0,"
         " created INTEGER NOT NULL, started INTEGER NOT NULL DEFAULT 0, ended INTEGER NOT NULL DEFAULT 0, asked INTEGER NOT NULL DEFAULT 0)"),
        "CREATE INDEX IF NOT EXISTS works_lead ON works(lead_id, state)",
        ("CREATE TABLE IF NOT EXISTS work_log(id INTEGER PRIMARY KEY AUTOINCREMENT, lead_id INTEGER NOT NULL REFERENCES leads(id) ON DELETE CASCADE,"
         " work_id INTEGER NOT NULL DEFAULT 0, at INTEGER NOT NULL, kind INTEGER NOT NULL, whose INTEGER NOT NULL, n INTEGER NOT NULL DEFAULT 0, text TEXT)"),
        "CREATE INDEX IF NOT EXISTS work_log_lead ON work_log(lead_id, id)",
        "CREATE INDEX IF NOT EXISTS work_log_work ON work_log(work_id)",
        "ALTER TABLE threads ADD COLUMN part_told INTEGER NOT NULL DEFAULT 0",
        "ALTER TABLE threads ADD COLUMN work INTEGER NOT NULL DEFAULT 0",
        "CREATE TABLE IF NOT EXISTS told(thread_id INTEGER PRIMARY KEY REFERENCES threads(id) ON DELETE CASCADE, what TEXT NOT NULL)",
        "PRAGMA user_version = 49",
    };
    if (user_version() < 49 && !migrate_to(49, to49, sizeof to49 / sizeof to49[0])) return;
    /* 50 (tasks.md TK5; storetask.c): the background tasks agents started that are not over; began 0: the person is still asked */
    static const char *const to50[] = {
        ("CREATE TABLE IF NOT EXISTS tasks(id INTEGER PRIMARY KEY AUTOINCREMENT, thread_id INTEGER NOT NULL REFERENCES threads(id) ON DELETE CASCADE,"
         " title TEXT NOT NULL, cmd TEXT NOT NULL, dir TEXT NOT NULL, every INTEGER NOT NULL DEFAULT 0, since INTEGER NOT NULL DEFAULT 0,"
         " began INTEGER NOT NULL DEFAULT 0, until INTEGER NOT NULL DEFAULT 0)"),
        "PRAGMA user_version = 50",
    };
    if (user_version() < 50) migrate_to(50, to50, sizeof to50 / sizeof to50[0]);
    assert(STORE_VERSION == 50 && "store.c: STORE_VERSION is the last step's");
}

/* C7: a deleted thread's items, YC_PURGE_ROWS at a time (a small write on the loop), then the thread itself (its
 * checkpoints' rows with it), then a deleted project with no threads left; false when nothing is left to remove */
#define YC_PURGE_ROWS 500
bool yc_store_purge_step(void) {
    sqlite3_stmt *st = prep("DELETE FROM items WHERE rowid IN (SELECT i.rowid FROM items i JOIN threads t ON t.id = i.thread_id WHERE t.deleted = 1 LIMIT ?)");
    sqlite3_bind_int(st, 1, YC_PURGE_ROWS);
    step_done(st);
    if (sqlite3_changes(db) > 0) return true;
    st = prep("DELETE FROM thread_worktrees WHERE thread_id IN (SELECT id FROM threads WHERE deleted = 1 LIMIT 50)");   /* (the worktrees stay registered) */
    step_done(st);
    st = prep("DELETE FROM threads WHERE id IN (SELECT id FROM threads WHERE deleted = 1 LIMIT 50)");
    step_done(st);
    if (sqlite3_changes(db) > 0) return true;
    st = prep("DELETE FROM projects WHERE deleted = 1 AND NOT EXISTS (SELECT 1 FROM threads WHERE threads.project_id = projects.id)");
    step_done(st);
    return sqlite3_changes(db) > 0;
}

/* ---- a bot's channels (schema 37, core/bot/chanhost.c, botchan.c) ---- */
#define YC_EVENTS_KEPT 1000   /* a channel's latest events (their keys: repeats); older ones deleted as new ones come */

int64_t yc_store_chan_save(const yc_chan_row *c) {
    sqlite3_stmt *st = c->id ? prep("UPDATE bot_channels SET bot_id = ?, kind = ?, enabled = ?, owner = ?, members = ?, owner_low = ?, owner_addr = ?, config = ? WHERE id = ?")
                             : prep("INSERT INTO bot_channels(bot_id, kind, enabled, owner, members, owner_low, owner_addr, config, created) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)");
    sqlite3_bind_int64(st, 1, c->bot); bind_text(st, 2, c->kind); sqlite3_bind_int(st, 3, c->enabled); bind_text(st, 4, c->owner); bind_text(st, 5, c->members);
    sqlite3_bind_int(st, 6, c->owner_low); bind_text(st, 7, c->owner_addr); bind_text(st, 8, c->config);
    sqlite3_bind_int64(st, 9, c->id ? c->id : (int64_t)time(NULL));
    step_done(st);
    return c->id ? c->id : sqlite3_last_insert_rowid(db);
}

void yc_store_chan_saved(int64_t id, const char *saved) {
    sqlite3_stmt *st = prep("UPDATE bot_channels SET saved = ? WHERE id = ?");
    bind_text(st, 1, saved); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

void yc_store_chan_delete(int64_t id) {   /* its events, places and outbox with it */
    static const char *const sql[] = { "DELETE FROM bot_events WHERE channel_id = ?", "DELETE FROM bot_places WHERE channel_id = ?",
                                       "DELETE FROM bot_outbox WHERE channel_id = ?", "DELETE FROM bot_ask_sent WHERE channel_id = ?",
                                       "DELETE FROM bot_channels WHERE id = ?" };
    for (size_t i = 0; i < sizeof sql / sizeof sql[0]; i++) { sqlite3_stmt *st = prep(sql[i]); sqlite3_bind_int64(st, 1, id); step_done(st); }
}

void yc_store_load_chans(void (*row)(void *u, const yc_chan_row *c), void *u) {
    sqlite3_stmt *st = prep("SELECT id, bot_id, kind, enabled, owner, members, saved, owner_low, owner_addr, config FROM bot_channels ORDER BY id");
    while (st && sqlite3_step(st) == SQLITE_ROW)
        row(u, &(yc_chan_row){ .id = sqlite3_column_int64(st, 0), .bot = sqlite3_column_int64(st, 1), .kind = col(st, 2), .enabled = sqlite3_column_int(st, 3) != 0,
                               .owner = col(st, 4), .members = col(st, 5), .saved = col(st, 6), .owner_low = sqlite3_column_int(st, 7) != 0,
                               .owner_addr = col(st, 8), .config = col(st, 9) });
    sqlite3_finalize(st);
}

/* an event's key kept: false when it was there already (a repeat: not run again) */
bool yc_store_event_add(int64_t chan, const char *key, int64_t at, const char *from_id, const char *from_name, const char *place, int state, int64_t *id) {
    sqlite3_stmt *st = prep("INSERT OR IGNORE INTO bot_events(channel_id, key, at, received, from_id, from_name, place, state) VALUES(?, ?, ?, ?, ?, ?, ?, ?)");
    sqlite3_bind_int64(st, 1, chan); bind_text(st, 2, key); sqlite3_bind_int64(st, 3, at); sqlite3_bind_int64(st, 4, (int64_t)time(NULL));
    bind_text(st, 5, from_id); bind_text(st, 6, from_name); bind_text(st, 7, place); sqlite3_bind_int(st, 8, state);
    step_done(st);
    if (sqlite3_changes(db) == 0) return false;
    *id = sqlite3_last_insert_rowid(db);
    st = prep("DELETE FROM bot_events WHERE channel_id = ? AND id NOT IN (SELECT id FROM bot_events WHERE channel_id = ? ORDER BY id DESC LIMIT ?)");
    sqlite3_bind_int64(st, 1, chan); sqlite3_bind_int64(st, 2, chan); sqlite3_bind_int(st, 3, YC_EVENTS_KEPT);
    step_done(st);
    return true;
}

void yc_store_event_set(int64_t id, int state, int64_t thread) {
    sqlite3_stmt *st = prep("UPDATE bot_events SET state = ?, thread_id = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, state); sqlite3_bind_int64(st, 2, thread); sqlite3_bind_int64(st, 3, id);
    step_done(st);
}

int64_t yc_store_place_thread(int64_t chan, const char *place) {   /* 0 none */
    sqlite3_stmt *st = prep("SELECT thread_id FROM bot_places WHERE channel_id = ? AND place = ?");
    sqlite3_bind_int64(st, 1, chan); bind_text(st, 2, place);
    int64_t t = st && sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int64(st, 0) : 0;
    sqlite3_finalize(st);
    return t;
}

void yc_store_place_set(int64_t chan, const char *place, int64_t thread, const char *ref) {
    sqlite3_stmt *st = prep("INSERT OR REPLACE INTO bot_places(channel_id, place, thread_id, ref) VALUES(?, ?, ?, ?)");
    sqlite3_bind_int64(st, 1, chan); bind_text(st, 2, place); sqlite3_bind_int64(st, 3, thread); bind_text(st, 4, ref);
    step_done(st);
}

/* the channel a thread talks to and the message its answer replies to; false none */
bool yc_store_thread_place(int64_t thread, int64_t *chan, char **ref) {
    sqlite3_stmt *st = prep("SELECT channel_id, ref FROM bot_places WHERE thread_id = ? LIMIT 1");
    sqlite3_bind_int64(st, 1, thread);
    bool got = st && sqlite3_step(st) == SQLITE_ROW;
    if (got) { *chan = sqlite3_column_int64(st, 0); *ref = col(st, 1) ? yb_strdup(col(st, 1)) : NULL; }
    sqlite3_finalize(st);
    return got;
}

int64_t yc_store_outbox_add(int64_t chan, const char *ref, const char *text, int64_t ask) {
    sqlite3_stmt *st = prep("INSERT INTO bot_outbox(channel_id, ref, text, ask, next_try, created, state) VALUES(?, ?, ?, ?, 0, ?, 0)");
    sqlite3_bind_int64(st, 1, chan); bind_text(st, 2, ref); bind_text(st, 3, text); sqlite3_bind_int64(st, 4, ask); sqlite3_bind_int64(st, 5, (int64_t)time(NULL));
    step_done(st);
    return sqlite3_last_insert_rowid(db);
}

static int64_t one_id(sqlite3_stmt *st) {
    int64_t id = st && sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int64(st, 0) : 0;
    sqlite3_finalize(st);
    return id;
}

int64_t yc_store_outbox_ask(int64_t id) {
    sqlite3_stmt *st = prep("SELECT ask FROM bot_outbox WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    return one_id(st);
}

void yc_store_outbox_file_set(int64_t id, const char *file) {
    sqlite3_stmt *st = prep("UPDATE bot_outbox SET file = ? WHERE id = ?");
    bind_text(st, 1, file); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

char *yc_store_outbox_file(int64_t id) {
    sqlite3_stmt *st = prep("SELECT file FROM bot_outbox WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    char *file = st && sqlite3_step(st) == SQLITE_ROW && col(st, 0) ? yb_strdup(col(st, 0)) : NULL;
    sqlite3_finalize(st);
    return file;
}

void yc_store_ask_sent(int64_t ask, int64_t chan, const char *msg) {
    sqlite3_stmt *st = prep("INSERT OR REPLACE INTO bot_ask_sent(channel_id, msg, ask_id) SELECT ?, ?, id FROM bot_asks WHERE id = ? AND state = 0");
    sqlite3_bind_int64(st, 1, chan); bind_text(st, 2, msg); sqlite3_bind_int64(st, 3, ask);
    step_done(st);
}

int64_t yc_store_ask_of(int64_t chan, const char *msg) {
    sqlite3_stmt *st = prep("SELECT ask_id FROM bot_ask_sent WHERE channel_id = ? AND msg = ?");
    sqlite3_bind_int64(st, 1, chan); bind_text(st, 2, msg);
    return one_id(st);
}

int yc_store_outbox_count(int64_t chan) {   /* waiting to go */
    sqlite3_stmt *st = prep("SELECT COUNT(*) FROM bot_outbox WHERE channel_id = ? AND state = 0");
    sqlite3_bind_int64(st, 1, chan);
    int n = st && sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int(st, 0) : 0;
    sqlite3_finalize(st);
    return n;
}

/* sent (state 1: the row goes), again (tries + 1, next try then), or given up (state 2, why kept) */
void yc_store_outbox_set(int64_t id, int state, int64_t next_try, const char *why) {
    sqlite3_stmt *st = state == 1 ? prep("DELETE FROM bot_outbox WHERE id = ?")
                     : prep("UPDATE bot_outbox SET state = ?, tries = tries + 1, next_try = ?, why = ? WHERE id = ?");
    if (state == 1) sqlite3_bind_int64(st, 1, id);
    else { sqlite3_bind_int(st, 1, state); sqlite3_bind_int64(st, 2, next_try); bind_text(st, 3, why); sqlite3_bind_int64(st, 4, id); }
    step_done(st);
    if (state == 2) yc_store_outbox_tidy((int64_t)time(NULL));
}

/* the given up ones kept to be looked into (SC11: they stayed, whole answers, until their channel was deleted): the
 * newest YC_OUTBOX_LOST_KEPT, and none older than YC_OUTBOX_LOST_DAYS. At the start and when one more is given up */
void yc_store_outbox_tidy(int64_t now) {
    sqlite3_stmt *st = prep("DELETE FROM bot_outbox WHERE state = 2 AND (created < ? OR id NOT IN (SELECT id FROM bot_outbox WHERE state = 2 ORDER BY id DESC LIMIT ?))");
    sqlite3_bind_int64(st, 1, now - YC_OUTBOX_LOST_DAYS * 86400LL); sqlite3_bind_int(st, 2, YC_OUTBOX_LOST_KEPT);
    step_done(st);
}

/* the ones due (waiting, their time come), at most `most`: id, channel, ref, text, file (NULL none), created; row() each */
void yc_store_outbox_due(int64_t now, int most, void (*row)(void *u, int64_t id, int64_t chan, const char *ref, const char *text, const char *file, int64_t created), void *u) {
    sqlite3_stmt *st = prep("SELECT id, channel_id, ref, text, file, created FROM bot_outbox WHERE state = 0 AND next_try <= ? ORDER BY id LIMIT ?");
    sqlite3_bind_int64(st, 1, now); sqlite3_bind_int(st, 2, most);
    while (st && sqlite3_step(st) == SQLITE_ROW) row(u, sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1), col(st, 2), col(st, 3), col(st, 4), sqlite3_column_int64(st, 5));
    sqlite3_finalize(st);
}

int64_t yc_store_outbox_next(void) {
    sqlite3_stmt *st = prep("SELECT MIN(next_try) FROM bot_outbox WHERE state = 0");
    int64_t at = 0;
    if (st && sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) { at = sqlite3_column_int64(st, 0); if (at < 1) at = 1; }
    sqlite3_finalize(st);
    return at;
}

int yc_store_outbox_now(int64_t chan, const char *why) {
    sqlite3_stmt *st = prep("UPDATE bot_outbox SET next_try = 0 WHERE state = 0 AND channel_id = ? AND why = ?");
    sqlite3_bind_int64(st, 1, chan);
    bind_text(st, 2, why);
    step_done(st);
    return sqlite3_changes(db);
}

/* the next id of a table whose ids are never used again (a deleted one's included; SQLite alone gives a deleted last one's
 * again): the highest one given is kept in ui_state under key */
static int64_t fresh_id(const char *max_sql, const char *key) {
    int64_t high = 0;
    char *h = yc_store_get_ui(key);
    if (h) { high = atoll(h); free(h); }
    sqlite3_stmt *mx = prep(max_sql);
    if (mx && sqlite3_step(mx) == SQLITE_ROW && sqlite3_column_int64(mx, 0) > high) high = sqlite3_column_int64(mx, 0);
    sqlite3_finalize(mx);
    char v[24];
    yb_snprintf(v, sizeof v, "%lld", (long long)(high + 1));
    yc_store_put_ui(key, v);
    return high + 1;
}

/* ---- automations and runs (schema 19, core/bot/auto.c) ----
 * An id is never used again: the conversation's cards name an automation by it, and one deleted must not show the next one */
int64_t yc_store_auto_save(const yc_auto_row *a) {
    int64_t id = a->id ? a->id : fresh_id("SELECT COALESCE(MAX(id), 0) FROM automations", "automation-id-high");
    sqlite3_stmt *st = a->id
        ? prep("UPDATE automations SET bot_id = ?, name = ?, prompt = ?, schedule = ?, grace_min = ?, enabled = ?, next_at = ?, precheck = ?, runs_in = ?, auto_mode = ?, agent = ?, model = ?, effort = ?, at = ?, until = ?, once = ?, check_when = ?, fails = ?, permission = ?, watch = ?, match = ?, hook = ? WHERE id = ?")
        : prep("INSERT INTO automations(bot_id, name, prompt, schedule, grace_min, enabled, next_at, precheck, runs_in, auto_mode, agent, model, effort, at, until, once,"
               " check_when, fails, permission, watch, match, hook, created, id) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
    sqlite3_bind_int64(st, 1, a->bot); bind_text(st, 2, a->name); bind_text(st, 3, a->prompt); bind_text(st, 4, a->schedule);
    sqlite3_bind_int(st, 5, a->grace_min); sqlite3_bind_int(st, 6, a->enabled); sqlite3_bind_int64(st, 7, a->next_at); bind_text(st, 8, a->precheck);
    sqlite3_bind_int(st, 9, a->runs_in);
    sqlite3_bind_int(st, 10, a->auto_mode);
    bind_text(st, 11, a->agent); bind_text(st, 12, a->model); bind_text(st, 13, a->effort);
    sqlite3_bind_int64(st, 14, a->at); sqlite3_bind_int64(st, 15, a->until); sqlite3_bind_int(st, 16, a->once); sqlite3_bind_int(st, 17, a->check_when);
    sqlite3_bind_int(st, 18, a->fails); bind_text(st, 19, a->permission);
    bind_text(st, 20, a->watch); bind_text(st, 21, a->match); sqlite3_bind_int(st, 22, a->hook);
    sqlite3_bind_int64(st, 23, a->id ? a->id : (int64_t)time(NULL));
    if (!a->id) sqlite3_bind_int64(st, 24, id);
    step_done(st);
    return id;
}

int64_t yc_store_auto_last(int64_t id, int *status) {
    sqlite3_stmt *st = prep("SELECT started, status FROM bot_runs WHERE automation_id = ? ORDER BY id DESC LIMIT 1");
    sqlite3_bind_int64(st, 1, id);
    int64_t at = 0;
    if (st && sqlite3_step(st) == SQLITE_ROW) { at = sqlite3_column_int64(st, 0); *status = sqlite3_column_int(st, 1); }
    sqlite3_finalize(st);
    return at;
}

char *yc_store_auto_seen(int64_t id) {
    sqlite3_stmt *st = prep("SELECT check_seen FROM automations WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    char *s = st && sqlite3_step(st) == SQLITE_ROW ? yb_strdup(col(st, 0)) : NULL;
    sqlite3_finalize(st);
    return s;
}

void yc_store_auto_seen_set(int64_t id, const char *text) {
    sqlite3_stmt *st = prep("UPDATE automations SET check_seen = ? WHERE id = ?");
    bind_text(st, 1, text); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

void yc_store_auto_delete(int64_t id) {
    sqlite3_stmt *st = prep("DELETE FROM bot_runs WHERE automation_id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
    st = prep("DELETE FROM automations WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
}

/* ---- what a bot asks its owner (schema 38, core/bot/asks.c) ---- */
int64_t yc_store_ask_save(const yc_ask_row *a) {
    sqlite3_stmt *st;
    if (!a->id) {
        st = prep("INSERT INTO bot_asks(bot_id, thread_id, kind, question, detail, options, payload, state, created) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)");
        sqlite3_bind_int64(st, 1, a->bot); sqlite3_bind_int64(st, 2, a->thread); sqlite3_bind_int(st, 3, a->kind); bind_text(st, 4, a->question);
        bind_text(st, 5, a->detail); bind_text(st, 6, a->options); bind_text(st, 7, a->payload); sqlite3_bind_int(st, 8, a->state);
        sqlite3_bind_int64(st, 9, a->created);
        step_done(st);
        return sqlite3_last_insert_rowid(db);
    }
    st = prep("UPDATE bot_asks SET state = ?, answer = ?, answered = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, a->state); bind_text(st, 2, a->answer); sqlite3_bind_int64(st, 3, a->answered); sqlite3_bind_int64(st, 4, a->id);
    step_done(st);
    if (a->state) {
        st = prep("DELETE FROM bot_ask_sent WHERE ask_id = ?");
        sqlite3_bind_int64(st, 1, a->id);
        step_done(st);
        st = prep("DELETE FROM bot_asks WHERE bot_id = ?1 AND state != 0 AND id NOT IN (SELECT id FROM bot_asks WHERE bot_id = ?1 AND state != 0 ORDER BY id DESC LIMIT ?2)");
        sqlite3_bind_int64(st, 1, a->bot); sqlite3_bind_int(st, 2, YC_ASKS_KEPT);
        step_done(st);
    }
    return a->id;
}

void yc_store_load_asks(void (*row)(void *u, const yc_ask_row *a), void *u) {
    sqlite3_stmt *st = prep("SELECT id, bot_id, thread_id, created, kind, question, detail, options, payload FROM bot_asks WHERE state = 0 ORDER BY id");
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        yc_ask_row a = { .id = sqlite3_column_int64(st, 0), .bot = sqlite3_column_int64(st, 1), .thread = sqlite3_column_int64(st, 2), .created = sqlite3_column_int64(st, 3),
                         .kind = sqlite3_column_int(st, 4), .question = col(st, 5), .detail = col(st, 6), .options = col(st, 7), .payload = col(st, 8) };
        row(u, &a);
    }
    sqlite3_finalize(st);
}

void yc_store_bot_forget(int64_t bot) {   /* a deleted bot's automations, runs and questions */
    sqlite3_stmt *st = prep("DELETE FROM bot_runs WHERE bot_id = ?");
    sqlite3_bind_int64(st, 1, bot);
    step_done(st);
    st = prep("DELETE FROM bot_ask_sent WHERE ask_id IN (SELECT id FROM bot_asks WHERE bot_id = ?)");
    sqlite3_bind_int64(st, 1, bot);
    step_done(st);
    st = prep("DELETE FROM bot_asks WHERE bot_id = ?");
    sqlite3_bind_int64(st, 1, bot);
    step_done(st);
    st = prep("DELETE FROM automations WHERE bot_id = ?");
    sqlite3_bind_int64(st, 1, bot);
    step_done(st);
}

void yc_store_load_autos(void (*row)(void *u, const yc_auto_row *a), void *u) {
    sqlite3_stmt *st = prep("SELECT id, bot_id, name, prompt, schedule, grace_min, enabled, next_at, precheck, runs_in, auto_mode, agent, model, effort, at, until, once, check_when, fails, permission,"
                            " watch, match, hook FROM automations ORDER BY id");
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        yc_auto_row a = { sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1), col(st, 2), col(st, 3), col(st, 4), col(st, 8),
                          sqlite3_column_int(st, 5), sqlite3_column_int(st, 6) != 0, sqlite3_column_int64(st, 7), sqlite3_column_int(st, 9),
                          sqlite3_column_int(st, 10), col(st, 11), col(st, 12), col(st, 13), sqlite3_column_int64(st, 14), sqlite3_column_int64(st, 15),
                          sqlite3_column_int(st, 16) != 0, sqlite3_column_int(st, 17), sqlite3_column_int(st, 18), col(st, 19),
                          col(st, 20), col(st, 21), sqlite3_column_int(st, 22) != 0 };
        row(u, &a);
    }
    sqlite3_finalize(st);
}

#define YC_RUNS_KEPT 100   /* each automation's latest runs; older ones deleted as new ones come */

int64_t yc_store_run_add(int64_t automation, int64_t bot, int64_t thread, int64_t due, int status, const char *note) {
    sqlite3_stmt *st = prep("INSERT INTO bot_runs(automation_id, bot_id, thread_id, due, started, ended, status, note) VALUES(?, ?, ?, ?, ?, ?, ?, ?)");
    int64_t now = (int64_t)time(NULL);
    sqlite3_bind_int64(st, 1, automation); sqlite3_bind_int64(st, 2, bot); sqlite3_bind_int64(st, 3, thread); sqlite3_bind_int64(st, 4, due);
    sqlite3_bind_int64(st, 5, now); sqlite3_bind_int64(st, 6, status == YC_BOTRUN_RUNNING ? 0 : now); sqlite3_bind_int(st, 7, status); bind_text(st, 8, note);
    step_done(st);
    int64_t id = sqlite3_last_insert_rowid(db);
    st = prep("DELETE FROM bot_runs WHERE automation_id = ? AND id NOT IN (SELECT id FROM bot_runs WHERE automation_id = ? ORDER BY id DESC LIMIT ?)");
    sqlite3_bind_int64(st, 1, automation); sqlite3_bind_int64(st, 2, automation); sqlite3_bind_int(st, 3, YC_RUNS_KEPT);
    step_done(st);
    return id;
}

void yc_store_run_unchanged(int64_t automation, int64_t bot, int64_t due) {
    sqlite3_stmt *st = prep("UPDATE bot_runs SET due = ?, started = ?, ended = ? WHERE status = ? AND id = (SELECT MAX(id) FROM bot_runs WHERE automation_id = ?)");
    int64_t now = (int64_t)time(NULL);
    sqlite3_bind_int64(st, 1, due); sqlite3_bind_int64(st, 2, now); sqlite3_bind_int64(st, 3, now);
    sqlite3_bind_int(st, 4, YC_BOTRUN_UNCHANGED); sqlite3_bind_int64(st, 5, automation);
    step_done(st);
    if (!sqlite3_changes(db)) yc_store_run_add(automation, bot, 0, due, YC_BOTRUN_UNCHANGED, NULL);
}

void yc_store_run_set(int64_t id, int64_t thread, int status, const char *note) {
    sqlite3_stmt *st = prep("UPDATE bot_runs SET thread_id = ?, status = ?, ended = ?, note = COALESCE(?, note) WHERE id = ?");
    sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int(st, 2, status);
    sqlite3_bind_int64(st, 3, status == YC_BOTRUN_RUNNING ? 0 : (int64_t)time(NULL)); bind_text(st, 4, note); sqlite3_bind_int64(st, 5, id);
    step_done(st);
}

void yc_store_run_note(int64_t run, const char *note) {
    sqlite3_stmt *st = prep("UPDATE bot_runs SET note = ? WHERE id = ?");
    bind_text(st, 1, note); sqlite3_bind_int64(st, 2, run);
    step_done(st);
}

int yc_store_runs_going(yc_run_ref *out, int cap) {
    sqlite3_stmt *st = prep("SELECT id, thread_id, bot_id, automation_id FROM bot_runs WHERE status = ? ORDER BY id");
    sqlite3_bind_int(st, 1, YC_BOTRUN_RUNNING);
    int n = 0;
    while (st && n < cap && sqlite3_step(st) == SQLITE_ROW)
        out[n++] = (yc_run_ref){ sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1), sqlite3_column_int64(st, 2), sqlite3_column_int64(st, 3) };
    sqlite3_finalize(st);
    return n;
}

int yc_store_runs_unknown(void) {   /* at start: the ones left running (quit or crashed meanwhile) are of unknown outcome */
    sqlite3_stmt *st = prep("UPDATE bot_runs SET status = ?, ended = ? WHERE status = ?");
    sqlite3_bind_int(st, 1, YC_BOTRUN_UNKNOWN); sqlite3_bind_int64(st, 2, (int64_t)time(NULL)); sqlite3_bind_int(st, 3, YC_BOTRUN_RUNNING);
    step_done(st);
    return sqlite3_changes(db);
}

/* RK_BOT_HOME (the pool, a read-only connection; docs/design/bot/assistant.md BT8): a bot's automations, what it asks, its memory
 * lines waiting, and what went on lately: runs (kind 0, status YC_BOTRUN_*), memory changes (1, YC_MEMBY_*), work its
 * conversations sent out (2), newest first; runs that found nothing new, one after another, are one row ("times") */
#define YC_BOT_RECENT_SHOWN 100
#define YC_BOT_RECENT_LOOKED 5000   /* rows looked at for them (the unchanged ones put together): past it the older are left out */
#define YC_BOT_ASKS_SHOWN 100   /* what it asks: the open ones (36 at most) first */
static void bot_recent(sqlite3 *rd, int64_t bot, int64_t project, yyjson_mut_doc *d, yyjson_mut_val *arr, bool *ok) {
    sqlite3_stmt *st = NULL;
    *ok = *ok && sqlite3_prepare_v2(rd,
        "SELECT * FROM ("
        " SELECT COALESCE(NULLIF(r.started, 0), r.due) AS at, 0 AS kind, a.name AS title, r.status AS status, r.thread_id AS thread, NULL AS added, NULL AS removed, r.id AS id, r.note AS note"
        "  FROM bot_runs r LEFT JOIN automations a ON a.id = r.automation_id WHERE r.bot_id = ?1"
        " UNION ALL"
        " SELECT h.at, 1, h.label, h.by, h.thread_id, h.added, h.removed, h.id, NULL FROM bot_memory_history h WHERE h.bot_id = ?1"
        " UNION ALL"
        " SELECT c.created, 2, c.title, 0, c.id, NULL, NULL, c.id, NULL FROM threads c WHERE c.origin IN (SELECT id FROM threads WHERE project_id = ?2)"
        "  AND c.deleted = 0"
        ") ORDER BY at DESC, id DESC LIMIT ?3", -1, &st, NULL) == SQLITE_OK;
    if (!*ok) return;
    sqlite3_bind_int64(st, 1, bot);
    sqlite3_bind_int64(st, 2, project);
    sqlite3_bind_int(st, 3, YC_BOT_RECENT_LOOKED);
    yyjson_mut_val *same = NULL;   /* the row the next unchanged run joins */
    int times = 0, shown = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        int kind = sqlite3_column_int(st, 1), status = sqlite3_column_int(st, 3);
        const char *title = col(st, 2) ? col(st, 2) : "";
        bool quiet = kind == 0 && status == YC_BOTRUN_UNCHANGED;
        if (quiet && same) {
            yyjson_mut_obj_put(same, yyjson_mut_str(d, "times"), yyjson_mut_int(d, ++times));
            if (!yyjson_mut_equals_str(yyjson_mut_obj_get(same, "title"), title)) yyjson_mut_obj_put(same, yyjson_mut_str(d, "title"), yyjson_mut_str(d, ""));   /* (of several automations) */
            continue;
        }
        if (shown == YC_BOT_RECENT_SHOWN) break;
        shown++;
        yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, arr);
        same = quiet ? o : NULL;
        times = 1;
        yyjson_mut_obj_add_int(d, o, "at", sqlite3_column_int64(st, 0));
        yyjson_mut_obj_add_int(d, o, "kind", kind);
        yyjson_mut_obj_add_strcpy(d, o, "title", title);
        yyjson_mut_obj_add_int(d, o, "status", status);
        yyjson_mut_obj_add_int(d, o, "thread", sqlite3_column_int64(st, 4));
        if (kind == 0 && col(st, 8)) yyjson_mut_obj_add_strcpy(d, o, "note", col(st, 8));
        if (kind != 1) continue;
        int added = 0, removed = 0;   /* (a memory change: its lines counted) */
        for (const char *p = col(st, 5); p && *p; p++) added += *p == '\n';
        for (const char *p = col(st, 6); p && *p; p++) removed += *p == '\n';
        yyjson_mut_obj_add_int(d, o, "added", added);
        yyjson_mut_obj_add_int(d, o, "removed", removed);
    }
    sqlite3_finalize(st);
}

char *yc_store_bot_home_json(int64_t bot, int64_t project, size_t *n) {
    if (!db_path) return NULL;
    sqlite3 *rd = NULL;
    if (sqlite3_open_v2(db_path, &rd, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { sqlite3_close(rd); return NULL; }
    sqlite3_busy_timeout(rd, 2000);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *autos = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_val(d, root, "automations", autos);
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(rd, "SELECT a.id, a.name, a.prompt, a.schedule, a.grace_min, a.enabled, a.next_at, a.precheck, a.runs_in, a.auto_mode, a.agent, a.model, a.effort,"
                                     " (SELECT status FROM bot_runs r WHERE r.automation_id = a.id ORDER BY r.id DESC LIMIT 1),"
                                     " (SELECT started FROM bot_runs r WHERE r.automation_id = a.id ORDER BY r.id DESC LIMIT 1),"
                                     " a.at, a.until, a.once, a.check_when, a.fails, a.permission,"
                                     " (SELECT note FROM bot_runs r WHERE r.automation_id = a.id ORDER BY r.id DESC LIMIT 1),"
                                     " a.watch, a.match, a.hook"
                                     " FROM automations a WHERE a.bot_id = ? ORDER BY a.id", -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_int64(st, 1, bot);
        while (sqlite3_step(st) == SQLITE_ROW) {
            yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, autos);
            yyjson_mut_obj_add_int(d, o, "id", sqlite3_column_int64(st, 0));
            yyjson_mut_obj_add_strcpy(d, o, "name", col(st, 1) ? col(st, 1) : "");
            yyjson_mut_obj_add_strcpy(d, o, "prompt", col(st, 2) ? col(st, 2) : "");
            yyjson_mut_obj_add_strcpy(d, o, "schedule", col(st, 3) ? col(st, 3) : "");
            yyjson_mut_obj_add_int(d, o, "grace", sqlite3_column_int(st, 4));
            yyjson_mut_obj_add_bool(d, o, "enabled", sqlite3_column_int(st, 5) != 0);
            yyjson_mut_obj_add_int(d, o, "next", sqlite3_column_int64(st, 6));
            yyjson_mut_obj_add_strcpy(d, o, "precheck", col(st, 7) ? col(st, 7) : "");
            yyjson_mut_obj_add_int(d, o, "runs_in", sqlite3_column_int(st, 8));
            yyjson_mut_obj_add_int(d, o, "auto", sqlite3_column_int(st, 9));   /* J51 */
            const char *own[3] = { "agent", "model", "effort" };   /* P5b: "" the bot's */
            for (int k = 0; k < 3; k++) yyjson_mut_obj_add_strcpy(d, o, own[k], col(st, 10 + k) ? col(st, 10 + k) : "");
            yyjson_mut_obj_add_int(d, o, "last_status", sqlite3_column_type(st, 13) == SQLITE_NULL ? -1 : sqlite3_column_int(st, 13));
            yyjson_mut_obj_add_int(d, o, "last_at", sqlite3_column_int64(st, 14));
            yyjson_mut_obj_add_int(d, o, "at", sqlite3_column_int64(st, 15));   /* BT4, BT5 */
            yyjson_mut_obj_add_int(d, o, "until", sqlite3_column_int64(st, 16));
            yyjson_mut_obj_add_bool(d, o, "once", sqlite3_column_int(st, 17) != 0);
            yyjson_mut_obj_add_int(d, o, "check_when", sqlite3_column_int(st, 18));
            yyjson_mut_obj_add_int(d, o, "fails", sqlite3_column_int(st, 19));
            yyjson_mut_obj_add_strcpy(d, o, "permission", col(st, 20) ? col(st, 20) : "");
            if (col(st, 21)) yyjson_mut_obj_add_strcpy(d, o, "last_note", col(st, 21));
            if (col(st, 22)) yyjson_mut_obj_add_strcpy(d, o, "watch", col(st, 22));   /* BR3 */
            if (col(st, 23)) yyjson_mut_obj_add_strcpy(d, o, "match", col(st, 23));
            if (sqlite3_column_int(st, 24)) {   /* (its command, not its address: hook.h) */
                const char *end = db_path;
                for (const char *p = db_path; *p; p++) if (*p == '/' || *p == '\\') end = p;
                char *cmd = yc_hook_command_in(db_path, (size_t)(end - db_path), sqlite3_column_int64(st, 0));
                yyjson_mut_obj_add_bool(d, o, "hook", true);
                yyjson_mut_obj_add_strcpy(d, o, "hook_cmd", cmd);
                free(cmd);
            }
        }
        sqlite3_finalize(st);
    }
    /* BT7: what it asks: the open ones, then the latest answered (their cards in the conversations still say how) */
    yyjson_mut_val *asks = yyjson_mut_obj_add_arr(d, root, "asks");
    ok = ok && sqlite3_prepare_v2(rd, "SELECT id, kind, thread_id, question, detail, options, payload, state, answer, created, answered FROM bot_asks"
                                      " WHERE bot_id = ? ORDER BY state != 0, id DESC LIMIT ?", -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_int64(st, 1, bot);
        sqlite3_bind_int(st, 2, YC_BOT_ASKS_SHOWN);
        while (sqlite3_step(st) == SQLITE_ROW) {
            yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, asks);
            yyjson_mut_obj_add_int(d, o, "id", sqlite3_column_int64(st, 0));
            yyjson_mut_obj_add_int(d, o, "kind", sqlite3_column_int(st, 1));
            yyjson_mut_obj_add_int(d, o, "thread", sqlite3_column_int64(st, 2));
            static const char *const texts[2][2] = { { "question", "detail" }, { "options", "payload" } };   /* the latter two: JSON as they are */
            for (int k = 0; k < 2; k++) yyjson_mut_obj_add_strcpy(d, o, texts[0][k], col(st, 3 + k) ? col(st, 3 + k) : "");
            for (int k = 0; k < 2; k++) if (col(st, 5 + k)) yyjson_mut_obj_add_val(d, o, texts[1][k], yyjson_mut_rawcpy(d, col(st, 5 + k)));
            yyjson_mut_obj_add_int(d, o, "state", sqlite3_column_int(st, 7));
            yyjson_mut_obj_add_strcpy(d, o, "answer", col(st, 8) ? col(st, 8) : "");
            yyjson_mut_obj_add_int(d, o, "created", sqlite3_column_int64(st, 9));
            yyjson_mut_obj_add_int(d, o, "answered", sqlite3_column_int64(st, 10));
        }
        sqlite3_finalize(st);
    }
    yyjson_mut_val *mem = yyjson_mut_obj_add_arr(d, root, "memory");
    ok = ok && sqlite3_prepare_v2(rd, "SELECT id, at, label, line FROM bot_memory_pending WHERE bot_id = ? ORDER BY id", -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_int64(st, 1, bot);
        while (sqlite3_step(st) == SQLITE_ROW) {
            yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, mem);
            yyjson_mut_obj_add_int(d, o, "id", sqlite3_column_int64(st, 0));
            yyjson_mut_obj_add_int(d, o, "at", sqlite3_column_int64(st, 1));
            yyjson_mut_obj_add_strcpy(d, o, "label", col(st, 2) ? col(st, 2) : "");
            yyjson_mut_obj_add_strcpy(d, o, "line", col(st, 3) ? col(st, 3) : "");
        }
        sqlite3_finalize(st);
    }
    bot_recent(rd, bot, project, d, yyjson_mut_obj_add_arr(d, root, "recent"), &ok);
    if (ok && sqlite3_prepare_v2(rd, "SELECT at, state, note, tokens, thread_id FROM bot_looks WHERE bot_id = ?", -1, &st, NULL) == SQLITE_OK) {   /* BR7 */
        sqlite3_bind_int64(st, 1, bot);
        if (sqlite3_step(st) == SQLITE_ROW) {
            yyjson_mut_val *o = yyjson_mut_obj_add_obj(d, root, "look");
            yyjson_mut_obj_add_int(d, o, "at", sqlite3_column_int64(st, 0));
            yyjson_mut_obj_add_int(d, o, "state", sqlite3_column_int(st, 1));
            if (col(st, 2)) yyjson_mut_obj_add_strcpy(d, o, "note", col(st, 2));
            yyjson_mut_obj_add_int(d, o, "tokens", sqlite3_column_int64(st, 3));
            yyjson_mut_obj_add_int(d, o, "thread", sqlite3_column_int64(st, 4));
        }
        sqlite3_finalize(st);
    }
    yyjson_mut_val *sug = yyjson_mut_obj_add_arr(d, root, "suggestions");
    if (ok && sqlite3_prepare_v2(rd, "SELECT id, what, why FROM bot_suggestions WHERE bot_id = ? AND state = 0 ORDER BY id LIMIT 20", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, bot);
        while (sqlite3_step(st) == SQLITE_ROW) {
            yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, sug);
            yyjson_mut_obj_add_int(d, o, "id", sqlite3_column_int64(st, 0));
            yyjson_mut_obj_add_strcpy(d, o, "what", col(st, 1) ? col(st, 1) : "");
            yyjson_mut_obj_add_strcpy(d, o, "why", col(st, 2) ? col(st, 2) : "");
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(rd);
    char *out = ok ? yyjson_mut_write(d, 0, n) : NULL;
    yyjson_mut_doc_free(d);
    return out;
}

/* ---- bots (schema 18) ---- */
int64_t yc_store_add_bot(const char *name, const char *agent) {
    sqlite3_stmt *st = prep("INSERT INTO bots(name, folder, agent, created) VALUES(?, '', ?, ?)");
    bind_text(st, 1, name); bind_text(st, 2, agent); sqlite3_bind_int64(st, 3, (sqlite3_int64)time(NULL));
    step_done(st);
    return sqlite3_last_insert_rowid(db);
}

void yc_store_update_bot(const yc_bot_row *b) {
    sqlite3_stmt *st = prep("UPDATE bots SET name = ?, folder = ?, project_id = ?, agent = ?, model = ?, mode = ?, paused = ?, role_id = ?, home_thread = ?, limits = ?, projects = ?, def = ?, purpose = ? WHERE id = ?");
    bind_text(st, 1, b->name); bind_text(st, 2, b->folder); sqlite3_bind_int64(st, 3, b->project); bind_text(st, 4, b->agent);
    bind_text(st, 5, b->model); bind_text(st, 6, b->mode); sqlite3_bind_int(st, 7, b->paused); bind_text(st, 8, b->role); sqlite3_bind_int64(st, 9, b->home_thread);
    bind_text(st, 10, b->limits);
    bind_text(st, 11, b->projects);
    bind_text(st, 12, b->def);
    bind_text(st, 13, b->purpose);
    sqlite3_bind_int64(st, 14, b->id);
    step_done(st);
}

void yc_store_delete_bot(int64_t id) {
    sqlite3_stmt *st = prep("DELETE FROM bots WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
}

/* each its own statement and safe to do again (bots.def, saved after, says it was done) */
void yc_store_bot_threads_over(int64_t project, const char *was, const char *now) {
    static const char *const sql[] = {   /* ?1 the project, ?2 was, ?3 now */
        "UPDATE items SET title = 'role:' || ?3 WHERE title = 'role:' || ?2 AND thread_id IN (SELECT id FROM threads WHERE project_id = ?1)",
        "UPDATE threads SET parked = replace(parked, '#' || ?2 || '\"', '#' || ?3 || '\"') WHERE project_id = ?1 AND parked IS NOT NULL",
        "UPDATE threads SET agent_next = replace(agent_next, 'role:' || ?2 || char(9), 'role:' || ?3 || char(9)) WHERE project_id = ?1 AND agent_next IS NOT NULL",
        "UPDATE threads SET role = ?3 WHERE project_id = ?1 AND (role IS NULL OR role = ?2)",
    };
    for (size_t i = 0; i < sizeof sql / sizeof sql[0]; i++) {
        sqlite3_stmt *st = prep(sql[i]);
        sqlite3_bind_int64(st, 1, project); bind_text(st, 2, was); bind_text(st, 3, now);
        step_done(st);
    }
}

bool yc_store_role_used(const char *role, int64_t but) {
    sqlite3_stmt *st = prep("SELECT 1 FROM threads WHERE role = ? AND project_id != ? AND deleted = 0 LIMIT 1");
    bind_text(st, 1, role); sqlite3_bind_int64(st, 2, but);
    bool yes = st && sqlite3_step(st) == SQLITE_ROW;
    sqlite3_finalize(st);
    return yes;
}

void yc_store_load_bots(void (*bot)(void *u, const yc_bot_row *b), void *u) {
    sqlite3_stmt *st = prep("SELECT id, name, folder, project_id, agent, model, mode, paused, role_id, home_thread, limits, projects, def, purpose FROM bots ORDER BY id");
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        yc_bot_row b = { sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 3), col(st, 1), col(st, 2), col(st, 4), col(st, 5), col(st, 6),
                         sqlite3_column_int(st, 7) != 0, col(st, 8), sqlite3_column_int64(st, 9), col(st, 10), col(st, 11), col(st, 12), col(st, 13) };
        bot(u, &b);
    }
    sqlite3_finalize(st);
}

/* ---- a bot's memory (schema 24, bot/memory.c): small writes on the loop ---- */
void yc_store_mem_history_add(int64_t bot, int by, const char *label, int64_t thread, const char *added, const char *removed, int keep) {
    sqlite3_stmt *st = prep("INSERT INTO bot_memory_history(bot_id, at, by, label, thread_id, added, removed) VALUES(?, ?, ?, ?, ?, ?, ?)");
    sqlite3_bind_int64(st, 1, bot); sqlite3_bind_int64(st, 2, (int64_t)time(NULL)); sqlite3_bind_int(st, 3, by); bind_text(st, 4, label);
    sqlite3_bind_int64(st, 5, thread); bind_text(st, 6, added); bind_text(st, 7, removed);
    step_done(st);
    st = prep("DELETE FROM bot_memory_history WHERE bot_id = ? AND id <= (SELECT id FROM bot_memory_history WHERE bot_id = ? ORDER BY id DESC LIMIT 1 OFFSET ?)");
    sqlite3_bind_int64(st, 1, bot); sqlite3_bind_int64(st, 2, bot); sqlite3_bind_int(st, 3, keep);
    step_done(st);   /* (past `keep`: the oldest go) */
}

int yc_store_mem_pending_add(int64_t bot, const char *label, const char *line, int keep) {
    sqlite3_stmt *st = prep("INSERT INTO bot_memory_pending(bot_id, at, label, line) VALUES(?, ?, ?, ?)");
    sqlite3_bind_int64(st, 1, bot); sqlite3_bind_int64(st, 2, (int64_t)time(NULL)); bind_text(st, 3, label); bind_text(st, 4, line);
    step_done(st);
    st = prep("DELETE FROM bot_memory_pending WHERE bot_id = ? AND id <= (SELECT id FROM bot_memory_pending WHERE bot_id = ? ORDER BY id DESC LIMIT 1 OFFSET ?)");
    sqlite3_bind_int64(st, 1, bot); sqlite3_bind_int64(st, 2, bot); sqlite3_bind_int(st, 3, keep);
    step_done(st);
    return sqlite3_changes(db);   /* the oldest dropped to stay within `keep` */
}

char *yc_store_mem_pending_take(int64_t id, int64_t bot) {   /* its line, the row gone; NULL none */
    sqlite3_stmt *st = prep("SELECT line FROM bot_memory_pending WHERE id = ? AND bot_id = ?");
    sqlite3_bind_int64(st, 1, id); sqlite3_bind_int64(st, 2, bot);
    char *line = st && sqlite3_step(st) == SQLITE_ROW ? yb_strdup(col(st, 0)) : NULL;
    sqlite3_finalize(st);
    st = prep("DELETE FROM bot_memory_pending WHERE id = ? AND bot_id = ?");
    sqlite3_bind_int64(st, 1, id); sqlite3_bind_int64(st, 2, bot);
    step_done(st);
    return line;
}

int yc_store_mem_pending_count(int64_t bot) {
    sqlite3_stmt *st = prep("SELECT COUNT(*) FROM bot_memory_pending WHERE bot_id = ?");
    sqlite3_bind_int64(st, 1, bot);
    int n = st && sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int(st, 0) : 0;
    sqlite3_finalize(st);
    return n;
}

/* a change undone: its lines, and every line changed by a later one of the bot's (those stay as they are); false none */
bool yc_store_mem_undo_info(int64_t id, int64_t bot, char **added, char **removed, char **later) {
    *added = *removed = *later = NULL;
    sqlite3_stmt *st = prep("SELECT added, removed FROM bot_memory_history WHERE id = ? AND bot_id = ? AND undone = 0");
    sqlite3_bind_int64(st, 1, id); sqlite3_bind_int64(st, 2, bot);
    bool ok = st && sqlite3_step(st) == SQLITE_ROW;
    if (ok) { *added = yb_strdup(col(st, 0) ? col(st, 0) : ""); *removed = yb_strdup(col(st, 1) ? col(st, 1) : ""); }
    sqlite3_finalize(st);
    if (!ok) return false;
    yb_buf b = { 0 };
    st = prep("SELECT added, removed FROM bot_memory_history WHERE bot_id = ? AND id > ?");
    sqlite3_bind_int64(st, 1, bot); sqlite3_bind_int64(st, 2, id);
    while (st && sqlite3_step(st) == SQLITE_ROW) { yb_buf_puts(&b, col(st, 0) ? col(st, 0) : ""); yb_buf_puts(&b, col(st, 1) ? col(st, 1) : ""); }
    sqlite3_finalize(st);
    *later = b.len ? yb_buf_take(&b) : yb_strdup("");
    yb_buf_free(&b);
    st = prep("UPDATE bot_memory_history SET undone = 1 WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
    return true;
}

void yc_store_bot_tidy(int64_t bot, bool *on, char *day, size_t cap, int *fails) {
    sqlite3_stmt *st = prep("SELECT tidy, tidy_day, tidy_fails FROM bots WHERE id = ?");
    sqlite3_bind_int64(st, 1, bot);
    *on = false; *fails = 0; if (cap) day[0] = 0;
    if (st && sqlite3_step(st) == SQLITE_ROW) { *on = sqlite3_column_int(st, 0) != 0; yb_snprintf(day, cap, "%s", col(st, 1) ? col(st, 1) : ""); *fails = sqlite3_column_int(st, 2); }
    sqlite3_finalize(st);
}

void yc_store_bot_tidy_set(int64_t bot, bool on, const char *day, int fails) {
    sqlite3_stmt *st = prep("UPDATE bots SET tidy = ?, tidy_day = ?, tidy_fails = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, on); bind_text(st, 2, day); sqlite3_bind_int(st, 3, fails); sqlite3_bind_int64(st, 4, bot);
    step_done(st);
}

char *yc_store_mem_tidied(int64_t bot, int64_t since) {   /* the lines tidy-ups took out since then, a line each */
    sqlite3_stmt *st = prep("SELECT removed FROM bot_memory_history WHERE bot_id = ? AND by = ? AND undone = 0 AND at >= ?");
    sqlite3_bind_int64(st, 1, bot); sqlite3_bind_int(st, 2, YC_MEMBY_TIDY); sqlite3_bind_int64(st, 3, since);
    yb_buf b = { 0 };
    while (st && sqlite3_step(st) == SQLITE_ROW) yb_buf_puts(&b, col(st, 0) ? col(st, 0) : "");
    sqlite3_finalize(st);
    char *s = b.len ? yb_buf_take(&b) : NULL;
    yb_buf_free(&b);
    return s;
}

void yc_store_mem_forget_bot(int64_t bot) {   /* a home taken down: its memory's rows with it */
    sqlite3_stmt *st = prep("DELETE FROM bot_memory_history WHERE bot_id = ?");
    sqlite3_bind_int64(st, 1, bot);
    step_done(st);
    st = prep("DELETE FROM bot_memory_pending WHERE bot_id = ?");
    sqlite3_bind_int64(st, 1, bot);
    step_done(st);
}

/* RK_BOT_MEMORY (the pool, a read-only connection): its pending lines and newest `shown` changes as JSON members */
#define YC_MEM_HISTORY_SHOWN 50
char *yc_store_mem_json(int64_t bot, size_t *n) {
    if (!db_path) return NULL;
    sqlite3 *rd = NULL;
    if (sqlite3_open_v2(db_path, &rd, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { sqlite3_close(rd); return NULL; }
    sqlite3_busy_timeout(rd, 2000);
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    yyjson_mut_val *root = yyjson_mut_obj(d), *pend = yyjson_mut_arr(d), *hist = yyjson_mut_arr(d);
    yyjson_mut_doc_set_root(d, root);
    yyjson_mut_obj_add_val(d, root, "pending", pend);
    yyjson_mut_obj_add_val(d, root, "history", hist);
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(rd, "SELECT id, at, label, line FROM bot_memory_pending WHERE bot_id = ? ORDER BY id", -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_int64(st, 1, bot);
        while (sqlite3_step(st) == SQLITE_ROW) {
            yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, pend);
            yyjson_mut_obj_add_int(d, o, "id", sqlite3_column_int64(st, 0));
            yyjson_mut_obj_add_int(d, o, "at", sqlite3_column_int64(st, 1));
            yyjson_mut_obj_add_strcpy(d, o, "label", col(st, 2) ? col(st, 2) : "");
            yyjson_mut_obj_add_strcpy(d, o, "line", col(st, 3) ? col(st, 3) : "");
        }
        sqlite3_finalize(st);
    }
    ok = ok && sqlite3_prepare_v2(rd, "SELECT id, at, by, label, thread_id, added, removed, undone FROM bot_memory_history WHERE bot_id = ? ORDER BY id DESC LIMIT ?",
                                  -1, &st, NULL) == SQLITE_OK;
    if (ok) {
        sqlite3_bind_int64(st, 1, bot);
        sqlite3_bind_int(st, 2, YC_MEM_HISTORY_SHOWN);
        while (sqlite3_step(st) == SQLITE_ROW) {
            yyjson_mut_val *o = yyjson_mut_arr_add_obj(d, hist);
            yyjson_mut_obj_add_int(d, o, "id", sqlite3_column_int64(st, 0));
            yyjson_mut_obj_add_int(d, o, "at", sqlite3_column_int64(st, 1));
            yyjson_mut_obj_add_int(d, o, "by", sqlite3_column_int(st, 2));
            yyjson_mut_obj_add_strcpy(d, o, "label", col(st, 3) ? col(st, 3) : "");
            yyjson_mut_obj_add_int(d, o, "thread", sqlite3_column_int64(st, 4));
            yyjson_mut_obj_add_strcpy(d, o, "added", col(st, 5) ? col(st, 5) : "");
            yyjson_mut_obj_add_strcpy(d, o, "removed", col(st, 6) ? col(st, 6) : "");
            yyjson_mut_obj_add_bool(d, o, "undone", sqlite3_column_int(st, 7) != 0);
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(rd);
    char *out = ok ? yyjson_mut_write(d, 0, n) : NULL;
    yyjson_mut_doc_free(d);
    return out;
}

/* F3: the next FTS_CHUNK items of before the search existed, into it; false when none are left. On the loop: a small write */
#define FTS_CHUNK 100
bool yc_store_fts_backfill(void) {
    char *at = yc_store_get_ui("fts-backfill"), *to = yc_store_get_ui("fts-backfill-to");
    long long from = at ? atoll(at) : -1, last = to ? atoll(to) : -1;
    free(at);
    free(to);
    if (from < 0 || last < 0 || from > last) return false;
    sqlite3_stmt *st = prep("SELECT MAX(rowid) FROM (SELECT rowid FROM items WHERE rowid > ? AND rowid <= ? ORDER BY rowid LIMIT ?)");
    long long next = last + 1;
    if (st) {
        sqlite3_bind_int64(st, 1, from); sqlite3_bind_int64(st, 2, last); sqlite3_bind_int(st, 3, FTS_CHUNK);
        if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL) next = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    if (next <= last) {
        st = prep("INSERT OR REPLACE INTO items_fts(rowid, text) SELECT rowid, text FROM items WHERE rowid > ? AND rowid <= ? AND kind IN (1, 2, 10)");
        if (st) { sqlite3_bind_int64(st, 1, from); sqlite3_bind_int64(st, 2, next); step_done(st); }
    }
    char v[32];
    yb_snprintf(v, sizeof v, "%lld", next >= last ? last + 1 : next);
    yc_store_put_ui("fts-backfill", v);
    return next < last;
}

/* RK_PROMPTS: the person's messages in a project's conversations (not a sub-agent's, not a report of ycode's or another conversation's words: they
 * have cards, core.c yc_card_json), newest first: its
 * threads by their last change, each one's from its last; on a connection of its own (the pool). limit messages at most, from
 * YC_PROMPT_THREADS threads at most (each one a seek on items' key); fn gets each one's thread and text */
#define YC_PROMPT_THREADS 200
bool yc_store_prompts(int64_t project, int limit, void (*fn)(void *u, int64_t thread, const char *text), void *u) {
    if (!db_path) return true;
    sqlite3 *rd = NULL;
    if (sqlite3_open_v2(db_path, &rd, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { sqlite3_close(rd); return false; }
    sqlite3_busy_timeout(rd, 2000);
    sqlite3_stmt *th = NULL, *it = NULL;
    bool ok = sqlite3_prepare_v2(rd, "SELECT id FROM threads WHERE project_id = ? AND deleted = 0 AND COALESCE(parent, 0) = 0"
                                     " ORDER BY updated DESC, id DESC LIMIT ?", -1, &th, NULL) == SQLITE_OK
           && sqlite3_prepare_v2(rd, "SELECT text FROM items WHERE thread_id = ? AND kind IN (1, 10) AND COALESCE(title, '') <> 'report'"
                                     " AND COALESCE(input, '') NOT LIKE '[{\"kind\":%'"
                                     " AND text <> '' ORDER BY seq DESC LIMIT ?", -1, &it, NULL) == SQLITE_OK;
    int got = 0;
    if (ok) {
        sqlite3_bind_int64(th, 1, project);
        sqlite3_bind_int(th, 2, YC_PROMPT_THREADS);
        while (got < limit && sqlite3_step(th) == SQLITE_ROW) {
            int64_t id = sqlite3_column_int64(th, 0);
            sqlite3_reset(it);
            sqlite3_bind_int64(it, 1, id);
            sqlite3_bind_int(it, 2, limit - got);
            while (sqlite3_step(it) == SQLITE_ROW) { fn(u, id, col(it, 0)); got++; }
        }
    }
    sqlite3_finalize(th);
    sqlite3_finalize(it);
    sqlite3_close(rd);
    return ok;
}

/* a copy of the database as it is, before migrate() changes its schema: VACUUM INTO <dir>/backup/state-v<from>.sqlite.
 * Only when a schema step is due (after an update), at start, before the loop runs; STORE_BACKUPS kept */
static void backup_before_migrate(const char *path, int from) {
    sqlite3_int64 pages = 0, page = 0;
    sqlite3_stmt *st = prep("PRAGMA page_count");
    if (st && sqlite3_step(st) == SQLITE_ROW) pages = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    st = prep("PRAGMA page_size");
    if (st && sqlite3_step(st) == SQLITE_ROW) page = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    if (pages * page > STORE_BACKUP_MAX) { fprintf(stderr, "ycode: the database is too big for a copy before its migration\n"); return; }
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *bs = strrchr(path, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
#endif
    char *dir = slash ? yb_printf("%.*s/backup", (int)(slash - path), path) : yb_strdup("backup");
    if (!yb_fs_mkdirs(dir, YB_FS_SHARED, NULL)) { free(dir); return; }
    for (int v = from - STORE_BACKUPS; v >= 0 && v >= from - STORE_BACKUPS - 64; v--) {   /* the older copies */
        char *old = yb_printf("%s/state-v%d.sqlite", dir, v);
        yb_fs_remove(old, NULL);
        free(old);
    }
    char *to = yb_printf("%s/state-v%d.sqlite", dir, from);
    yb_fs_remove(to, NULL);   /* (VACUUM INTO wants no file there) */
    char *sql = sqlite3_mprintf("VACUUM INTO %Q", to);
    char *err = NULL;
    if (sql && sqlite3_exec(db, sql, NULL, NULL, &err) != SQLITE_OK) {
        fprintf(stderr, "ycode: the copy before the migration failed: %s\n", err ? err : "?");
        yb_fs_remove(to, NULL);
    }
    sqlite3_free(err);
    sqlite3_free(sql);
    free(to);
    free(dir);
}

int yc_store_newer(void) { return newer; }

bool yc_store_open(const char *path) {
    newer = 0;
    fail_code = 0;
    full_file = getenv("YCODE_TEST_DB_FULL");
    full_was = -1;
    if (sqlite3_open(path, &db) != SQLITE_OK) return false;
    int found = user_version();
    if (found > STORE_VERSION) {   /* a newer build's: not touched (no WAL setting, no table made, no write) */
        fprintf(stderr, "ycode: %s has schema %d, this build knows %d: not opened\n", path, found, STORE_VERSION);
        newer = found;
        sqlite3_close(db);
        db = NULL;
        return false;
    }
    exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON; PRAGMA recursive_triggers=ON;");   /* (F3: REPLACE's delete fires items' delete trigger) */
    exec("CREATE TABLE IF NOT EXISTS projects(id INTEGER PRIMARY KEY, name TEXT NOT NULL, path TEXT NOT NULL UNIQUE, created INTEGER);"
         "CREATE TABLE IF NOT EXISTS threads(id INTEGER PRIMARY KEY, project_id INTEGER NOT NULL REFERENCES projects(id) ON DELETE CASCADE,"
         "  title TEXT, agent_id TEXT, session_id TEXT, branch TEXT, worktree TEXT, created INTEGER, updated INTEGER);"
         "CREATE TABLE IF NOT EXISTS items(thread_id INTEGER NOT NULL REFERENCES threads(id) ON DELETE CASCADE, seq INTEGER NOT NULL,"
         "  kind INTEGER, status INTEGER, resolved INTEGER, text TEXT, title TEXT, input TEXT, output TEXT, PRIMARY KEY(thread_id, seq));"
         "CREATE TABLE IF NOT EXISTS checkpoints(thread_id INTEGER NOT NULL REFERENCES threads(id) ON DELETE CASCADE, turn INTEGER NOT NULL,"
         "  ref TEXT NOT NULL, PRIMARY KEY(thread_id, turn));"
         "CREATE TABLE IF NOT EXISTS ui_state(key TEXT PRIMARY KEY, value TEXT NOT NULL);");
    if (found > 0 && found < STORE_VERSION && !getenv("YCODE_NO_DB_BACKUP")) backup_before_migrate(path, found);
    migrate();
    free(db_path);
    db_path = yb_strdup(path);
    return true;
}

void yc_store_close(void) {
    for (int i = 0; i < CACHED_MAX; i++) { if (cached[i].st) sqlite3_finalize(cached[i].st); cached[i].sql = NULL; cached[i].st = NULL; }
    if (db) sqlite3_close(db);
    db = NULL;
    free(db_path);
    db_path = NULL;
}
void yc_store_begin(void) { test_full(); tx_failed = false; exec("BEGIN"); }
/* false: nothing since yc_store_begin is written (one step failed, or the commit): a full disk may have undone all of it
 * by itself, so all of it is undone */
bool yc_store_commit(void) {
    if (!tx_failed && exec("COMMIT")) return true;
    if (!tx_failed) write_failed();
    if (!sqlite3_get_autocommit(db)) exec("ROLLBACK");
    return false;
}

void yc_store_load(const yc_store_load_cb *cb, void *u) { yc_store_load_project(0, cb, u); }

/* project 0: every project shown and its threads (startup); else that one's alone (one taken back) */
void yc_store_load_project(int64_t project, const yc_store_load_cb *cb, void *u) {
    sqlite3_stmt *st = prep("SELECT id, name, path, sort_order, icon, space_id, kind FROM projects WHERE deleted = 0 AND (?1 = 0 OR id = ?1) ORDER BY sort_order, id");
    if (st) sqlite3_bind_int64(st, 1, project);
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        yc_project_row p = { sqlite3_column_int64(st, 0), col(st, 1), col(st, 2), sqlite3_column_int(st, 3), col(st, 4), sqlite3_column_int64(st, 5), sqlite3_column_int(st, 6) == 1 };
        cb->project(u, &p);
    }
    sqlite3_finalize(st);
    st = prep("SELECT id, project_id, title, agent_id, session_id, branch, worktree, updated, turns, items, last_seq, review, usage, parent, parent_seq, queue, pinned, archived, snooze_until, handoff, handoff_from, parked, want_config, worktree_id, refs_ns, agent_next, origin, resume_at, limit_until, limit_item, (SELECT base_oid FROM worktrees WHERE worktrees.id = threads.worktree_id),"
              " (SELECT state FROM worktrees WHERE worktrees.id = threads.worktree_id), role, driven, config_now, turn_open, queue_held, report_quiet, driven_turns, cap_wait, spent, taken, seen_turn, auto_approve, bot_low, at_worktree, account_ok, part_told, work, (SELECT l.project_id FROM works w JOIN leads l ON l.id = w.lead_id WHERE w.id = threads.work) FROM threads WHERE deleted = 0"
              " AND project_id IN (SELECT id FROM projects WHERE deleted = 0) AND (?1 = 0 OR project_id = ?1)"   /* (not a set-aside project's) */
              " ORDER BY updated DESC, id DESC");
    if (st) sqlite3_bind_int64(st, 1, project);
    while (st && sqlite3_step(st) == SQLITE_ROW) {
        yc_thread_row r = { sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1), sqlite3_column_int64(st, 7), col(st, 2), col(st, 3),
                            col(st, 4), col(st, 5), col(st, 6), sqlite3_column_int(st, 8), sqlite3_column_int(st, 9), sqlite3_column_int(st, 10),
                            col(st, 11), col(st, 12), sqlite3_column_int64(st, 13), sqlite3_column_int(st, 14), col(st, 15), sqlite3_column_int(st, 16) != 0,
                            sqlite3_column_int(st, 17) != 0, sqlite3_column_int64(st, 18), sqlite3_column_int(st, 19), sqlite3_column_int(st, 20),
                            col(st, 21), col(st, 22), sqlite3_column_int64(st, 23), sqlite3_column_int(st, 31), col(st, 24), col(st, 30), col(st, 25),
                            sqlite3_column_int64(st, 26), col(st, 27), sqlite3_column_int64(st, 28), sqlite3_column_int(st, 29), col(st, 32), sqlite3_column_int64(st, 33), col(st, 34),
                            sqlite3_column_int(st, 35), sqlite3_column_int(st, 36) != 0, sqlite3_column_int(st, 37) != 0, sqlite3_column_int(st, 38),
                            sqlite3_column_int(st, 39) != 0, col(st, 40), sqlite3_column_int(st, 41) };
        r.seen_turn = sqlite3_column_int(st, 42);
        r.auto_approve = sqlite3_column_int(st, 43) != 0;
        r.bot_low = sqlite3_column_int(st, 44) != 0;
        r.at_worktree = sqlite3_column_int64(st, 45);
        r.account_ok = sqlite3_column_int(st, 46) != 0;
        r.part_told = sqlite3_column_int(st, 47);
        r.work = sqlite3_column_int64(st, 48);
        r.work_of = sqlite3_column_int64(st, 49);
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
    if (sqlite3_prepare_v2(rd, "SELECT thread_id, seq, kind, status, resolved, text, title, input, output, detail FROM items WHERE thread_id = ? ORDER BY seq"
                               " LIMIT ? OFFSET ?", -1, &st, NULL) != SQLITE_OK) { sqlite3_close(rd); return false; }
    sqlite3_bind_int64(st, 1, thread);
    sqlite3_bind_int(st, 2, limit);
    sqlite3_bind_int(st, 3, offset);
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        yc_item_row r = { sqlite3_column_int64(st, 0), sqlite3_column_int(st, 1), sqlite3_column_int(st, 2), sqlite3_column_int(st, 3),
                          sqlite3_column_int(st, 4), col(st, 5), col(st, 6), col(st, 7), col(st, 8) };
        r.detail = col(st, 9);
        item(u, &r);
    }
    if (rc != SQLITE_DONE) fprintf(stderr, "ycode: thread %lld's items: %s\n", (long long)thread, sqlite3_errmsg(rd));
    sqlite3_finalize(st);
    sqlite3_close(rd);
    return rc == SQLITE_DONE;   /* SC8: a row that cannot be read is not the end of them */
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
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        yc_index_row r = { sqlite3_column_int(st, 0), sqlite3_column_int(st, 1), sqlite3_column_int(st, 2), sqlite3_column_int(st, 3),
                           sqlite3_column_int64(st, 4), sqlite3_column_int64(st, 5), sqlite3_column_int64(st, 6) };
        item(u, &r);
    }
    if (rc != SQLITE_DONE) fprintf(stderr, "ycode: thread %lld's index: %s\n", (long long)thread, sqlite3_errmsg(rd));
    sqlite3_finalize(st);
    sqlite3_close(rd);
    return rc == SQLITE_DONE;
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
            out = yb_strndup(p ? p : "", *n);
        }
    }
    sqlite3_finalize(st);
    sqlite3_close(rd);
    return out;
}

void yc_store_find_row(int64_t thread, const char *has, const char *named,
                       bool (*take)(void *u, int64_t thread, int seq, const char *title, const char *output, const char *detail), void *u) {
    sqlite3 *rd = db_path ? yc_db_open_reader() : NULL;
    sqlite3_stmt *st = NULL;
    if (rd && sqlite3_prepare_v2(rd, "SELECT thread_id, seq, title, substr(output, 1, 200), detail FROM items"
                                     " WHERE (thread_id = ?1 OR thread_id IN (SELECT id FROM threads WHERE parent = ?1)) AND kind = ?2"
                                     " AND (instr(detail, ?3) OR instr(title, ?4)) ORDER BY thread_id, seq DESC", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int(st, 2, IT_TOOL); bind_text(st, 3, has); bind_text(st, 4, named);
        while (sqlite3_step(st) == SQLITE_ROW && !take(u, sqlite3_column_int64(st, 0), sqlite3_column_int(st, 1), col(st, 2), col(st, 3), col(st, 4))) {}
    }
    sqlite3_finalize(st);
    sqlite3_close(rd);
}

void yc_store_update_counts(int64_t thread, int turns, int items, int last_seq) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET turns = ?, items = ?, last_seq = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, turns); sqlite3_bind_int(st, 2, items); sqlite3_bind_int(st, 3, last_seq); sqlite3_bind_int64(st, 4, thread);
    step_kept(st);
}

/* A project's id is never used again either: a job or a reply still holding a removed one's id (the purge took its row,
 * and SQLite would give the last row's id again) must not find a new project under it. The highest one given is kept
 * in ui_state ("project-id-high"), as threads' are */
int64_t yc_store_add_project(const char *name, const char *path) {
    int64_t id = fresh_id("SELECT COALESCE(MAX(id), 0) FROM projects", "project-id-high");
    sqlite3_stmt *st = prep("INSERT INTO projects(id, name, path, created, sort_order) VALUES(?, ?, ?, ?, (SELECT COALESCE(MAX(sort_order), 0) + 1 FROM projects))");
    sqlite3_bind_int64(st, 1, id);
    bind_text(st, 2, name); bind_text(st, 3, path); sqlite3_bind_int64(st, 4, (sqlite3_int64)time(NULL));
    int rc = st ? sqlite3_step(st) : SQLITE_ERROR;
    if (rc != SQLITE_DONE) fprintf(stderr, "ycode: sqlite step: %s\n", sqlite3_errmsg(db));
    if (st) sqlite3_finalize(st);
    /* not added (its path is another project's row, a deleted one waiting for the purge too): 0. Not the last row id, which
     * is another project's: a bot's home made so was the person's own project, and deleting the bot deleted it (12-05) */
    return rc == SQLITE_DONE ? id : 0;
}

void yc_store_thread_seen(int64_t id, int turn) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET seen_turn = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, turn); sqlite3_bind_int64(st, 2, id);
    step_kept(st);
}

void yc_store_set_auto(int64_t id, bool on) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET auto_approve = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, on ? 1 : 0); sqlite3_bind_int64(st, 2, id);
    step_kept(st);
}

void yc_store_set_bot_low(int64_t id, bool low) {
    sqlite3_stmt *st = prep("UPDATE threads SET bot_low = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, low ? 1 : 0); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

void yc_store_project_order(const int64_t *ids, int n) {
    bool own = sqlite3_get_autocommit(db) != 0;   /* (inside a caller's transaction: part of it) */
    if (own) exec("BEGIN");
    sqlite3_stmt *st = prep("UPDATE projects SET sort_order = ? WHERE id = ?");   /* (a move now and then: not kept) */
    for (int i = 0; i < n && st; i++) {
        sqlite3_reset(st);
        sqlite3_bind_int(st, 1, i + 1); sqlite3_bind_int64(st, 2, ids[i]);
        if (sqlite3_step(st) != SQLITE_DONE) fprintf(stderr, "ycode: sqlite step: %s\n", sqlite3_errmsg(db));
    }
    if (st) sqlite3_finalize(st);
    if (own) exec("COMMIT");
}

/* ---- the projects' intros (plan 26) ---- */

void yc_store_load_intros(int64_t project, void (*one)(void *u, int64_t project, const char *card), void *u) {
    sqlite3_stmt *st = prep("SELECT i.project_id, i.card FROM project_intros i JOIN projects p ON p.id = i.project_id WHERE p.deleted = 0 AND (?1 = 0 OR i.project_id = ?1)");
    sqlite3_bind_int64(st, 1, project);
    while (st && sqlite3_step(st) == SQLITE_ROW) one(u, sqlite3_column_int64(st, 0), col(st, 1));
    sqlite3_finalize(st);
}

void yc_store_put_intro(int64_t project, const char *card) {
    sqlite3_stmt *st = prep("INSERT INTO project_intros(project_id, card) VALUES(?, ?) ON CONFLICT(project_id) DO UPDATE SET card = excluded.card");
    sqlite3_bind_int64(st, 1, project); bind_text(st, 2, card);
    step_done(st);
}

/* ---- project groups (plan 26 step 3) ---- */

void yc_store_load_groups(void (*one)(void *u, int64_t id, int64_t project, const char *name), void *u) {
    sqlite3_stmt *st = prep("SELECT m.group_id, m.project_id, p.name FROM group_members m JOIN projects g ON g.id = m.group_id JOIN projects p ON p.id = m.project_id"
                            " WHERE g.deleted = 0 ORDER BY m.group_id, m.sort_order");
    while (st && sqlite3_step(st) == SQLITE_ROW) one(u, sqlite3_column_int64(st, 0), sqlite3_column_int64(st, 1), col(st, 2));
    sqlite3_finalize(st);
}

void yc_store_project_group(int64_t project) {
    sqlite3_stmt *st = prep("UPDATE projects SET kind = 1 WHERE id = ?");
    sqlite3_bind_int64(st, 1, project);
    step_done(st);
}

void yc_store_group_members(int64_t id, const int64_t *projects, int n) {   /* (in a caller's transaction) */
    sqlite3_stmt *st = prep("DELETE FROM group_members WHERE group_id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
    for (int i = 0; i < n; i++) {
        st = prep("INSERT OR IGNORE INTO group_members(group_id, project_id, sort_order) VALUES(?, ?, ?)");
        sqlite3_bind_int64(st, 1, id); sqlite3_bind_int64(st, 2, projects[i]); sqlite3_bind_int(st, 3, i + 1);
        step_done(st);
    }
}

/* ---- spaces (batch 23) ---- */

void yc_store_load_spaces(void (*space)(void *u, int64_t id, const char *name), void *u) {
    sqlite3_stmt *st = prep("SELECT id, name FROM spaces ORDER BY sort_order, id");
    while (st && sqlite3_step(st) == SQLITE_ROW) space(u, sqlite3_column_int64(st, 0), col(st, 1));
    sqlite3_finalize(st);
}

int64_t yc_store_add_space(const char *name) {
    sqlite3_stmt *st = prep("INSERT INTO spaces(name, sort_order, created) VALUES(?, (SELECT COALESCE(MAX(sort_order), 0) + 1 FROM spaces), ?)");
    bind_text(st, 1, name); sqlite3_bind_int64(st, 2, (sqlite3_int64)time(NULL));
    int rc = st ? sqlite3_step(st) : SQLITE_ERROR;
    if (rc != SQLITE_DONE) fprintf(stderr, "ycode: sqlite step: %s\n", sqlite3_errmsg(db));
    sqlite3_finalize(st);
    return rc == SQLITE_DONE ? sqlite3_last_insert_rowid(db) : 0;
}

void yc_store_rename_space(int64_t id, const char *name) {
    sqlite3_stmt *st = prep("UPDATE spaces SET name = ? WHERE id = ?");
    bind_text(st, 1, name); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

void yc_store_space_place(int64_t id, int order) {
    sqlite3_stmt *st = prep("UPDATE spaces SET sort_order = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, order); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

void yc_store_delete_space(int64_t id) {   /* (a set-aside project's row too: added again, it is in none) */
    sqlite3_stmt *st = prep("UPDATE projects SET space_id = 0 WHERE space_id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
    st = prep("DELETE FROM spaces WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
}

void yc_store_project_space(int64_t project, int64_t space) {
    sqlite3_stmt *st = prep("UPDATE projects SET space_id = ? WHERE id = ?");
    sqlite3_bind_int64(st, 1, space); sqlite3_bind_int64(st, 2, project);
    step_done(st);
}

void yc_store_project_icon(int64_t id, const char *icon) {
    sqlite3_stmt *st = prep("UPDATE projects SET icon = ? WHERE id = ?");
    bind_text(st, 1, icon); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

void yc_store_rename_project(int64_t id, const char *name) {
    sqlite3_stmt *st = prep("UPDATE projects SET name = ? WHERE id = ?");
    bind_text(st, 1, name); sqlite3_bind_int64(st, 2, id);
    step_done(st);
}

bool yc_store_project_path_taken(const char *path) {   /* any project's row has it, a deleted one too */
    sqlite3_stmt *st = prep("SELECT 1 FROM projects WHERE path = ? LIMIT 1");
    bind_text(st, 1, path);
    bool taken = st && sqlite3_step(st) == SQLITE_ROW;
    sqlite3_finalize(st);
    return taken;
}

bool yc_store_move_project(int64_t id, const char *path) {
    sqlite3_stmt *st = prep("UPDATE OR IGNORE projects SET path = ? WHERE id = ?");
    bind_text(st, 1, path); sqlite3_bind_int64(st, 2, id);
    step_done(st);
    return sqlite3_changes(db) > 0;
}

void yc_store_delete_project(int64_t id) {   /* C7: marked; removed by the purge once its threads are */
    sqlite3_stmt *st = prep("UPDATE projects SET deleted = 1 WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
    st = prep("UPDATE threads SET deleted = 1 WHERE project_id = ?");   /* (its threads with it: the purge takes them, then it) */
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
}

/* 12-10: a project the person removed from the list, its threads kept: deleted = 2 (the purge takes only 1). Its threads'
 * rows stay as they are, not loaded while it is set aside; adding its folder again brings it back with them */
void yc_store_set_aside_project(int64_t id) {
    sqlite3_stmt *st = prep("UPDATE projects SET deleted = 2 WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
}

int64_t yc_store_take_back_project(const char *path) {   /* the set-aside project on that folder: shown again; 0 none */
    /* (1 too: one removed before 12-10 kept its threads' rows, and they come back with it; one whose threads were deleted
     * is the purge's, and taken back it is an empty project) */
    sqlite3_stmt *st = prep("SELECT id FROM projects WHERE path = ? AND deleted != 0 ORDER BY deleted DESC LIMIT 1");
    bind_text(st, 1, path);
    int64_t id = st && sqlite3_step(st) == SQLITE_ROW ? sqlite3_column_int64(st, 0) : 0;
    sqlite3_finalize(st);
    if (!id) return 0;
    st = prep("UPDATE projects SET deleted = 0, sort_order = (SELECT COALESCE(MAX(sort_order), 0) + 1 FROM projects) WHERE id = ?");
    sqlite3_bind_int64(st, 1, id);
    step_done(st);
    return id;
}

/* A thread's id is never used again (a deleted one's included): its worktree's folder and branch are named by it, and
 * Claude Code keeps sessions by folder (docs/design/worktree/model-create.md). The highest one given is kept in
 * ui_state ("thread-id-high"); SQLite alone would give a deleted last one's id again */
int64_t yc_store_add_thread(int64_t project, const char *title, const char *agent) {
    int64_t id = fresh_id("SELECT COALESCE(MAX(id), 0) FROM threads", "thread-id-high");
    sqlite3_stmt *st = prep("INSERT INTO threads(id, project_id, title, agent_id, created, updated) VALUES(?, ?, ?, ?, ?, ?)");
    sqlite3_bind_int64(st, 1, id);
    sqlite3_bind_int64(st, 2, project); bind_text(st, 3, title); bind_text(st, 4, agent);
    sqlite3_bind_int64(st, 5, (sqlite3_int64)time(NULL)); sqlite3_bind_int64(st, 6, (sqlite3_int64)time(NULL));
    step_done(st);
    return id;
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
    sqlite3_stmt *st = prep("UPDATE threads SET deleted = 1 WHERE id = ? OR parent = ?");   /* its sub-agents' with it; C7: its rows later */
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

void yc_store_set_account_ok(int64_t thread, bool ok) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET account_ok = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, ok); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_part_told(int64_t thread, int part) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET part_told = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, part); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_work(int64_t thread, int64_t item) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET work = ? WHERE id = ?");
    sqlite3_bind_int64(st, 1, item); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

char *yc_store_told(int64_t thread) {
    sqlite3_stmt *st = prep("SELECT what FROM told WHERE thread_id = ?");
    sqlite3_bind_int64(st, 1, thread);
    char *s = sqlite3_step(st) == SQLITE_ROW ? yb_strdup(col(st, 0)) : NULL;
    sqlite3_finalize(st);
    return s;
}

void yc_store_set_told(int64_t thread, const char *what) {
    sqlite3_stmt *st = prep(what ? "INSERT INTO told(thread_id, what) VALUES(?, ?) ON CONFLICT(thread_id) DO UPDATE SET what = excluded.what" : "DELETE FROM told WHERE thread_id = ?");
    sqlite3_bind_int64(st, 1, thread);
    if (what) bind_text(st, 2, what);
    step_done(st);
}

void yc_store_set_parked(int64_t thread, int handoff_from, const char *parked) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET handoff_from = ?, parked = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, handoff_from); bind_text(st, 2, parked); sqlite3_bind_int64(st, 3, thread);
    step_kept(st);
}

void yc_store_set_resume(int64_t thread, const char *resume_at, int64_t limit_until, int limit_item) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET resume_at = ?, limit_until = ?, limit_item = ? WHERE id = ?");
    bind_text(st, 1, resume_at); sqlite3_bind_int64(st, 2, limit_until); sqlite3_bind_int(st, 3, limit_item); sqlite3_bind_int64(st, 4, thread);
    step_kept(st);
}

void yc_store_set_origin(int64_t thread, int64_t origin) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET origin = ? WHERE id = ?");
    sqlite3_bind_int64(st, 1, origin); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_agent_next(int64_t thread, const char *v) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET agent_next = ? WHERE id = ?");
    bind_text(st, 1, v); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_role(int64_t thread, const char *role) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET role = ? WHERE id = ?");
    bind_text(st, 1, role); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_driven(int64_t thread, int64_t driven) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET driven = ? WHERE id = ?");
    sqlite3_bind_int64(st, 1, driven); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_refs_ns(int64_t thread, const char *ns) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET refs_ns = ? WHERE id = ?");
    bind_text(st, 1, ns); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}


void yc_store_set_want(int64_t thread, const char *want_config) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET want_config = ? WHERE id = ?");
    bind_text(st, 1, want_config); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_taken(int64_t thread, int turn) {   /* J53 */
    sqlite3_stmt *st = prep_kept("UPDATE threads SET taken = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, turn); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_spent(int64_t thread, const char *spent) {   /* J54: as a turn ends */
    sqlite3_stmt *st = prep_kept("UPDATE threads SET spent = ? WHERE id = ?");
    bind_text(st, 1, spent); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_turn_open(int64_t thread, int turn) {   /* J50: a small write as a turn begins and ends */
    sqlite3_stmt *st = prep_kept("UPDATE threads SET turn_open = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, turn); sqlite3_bind_int64(st, 2, thread);
    step_kept(st);
}

void yc_store_set_chain(int64_t thread, bool held, bool quiet, int driven_turns, bool cap_wait) {   /* J56 */
    sqlite3_stmt *st = prep_kept("UPDATE threads SET queue_held = ?, report_quiet = ?, driven_turns = ?, cap_wait = ? WHERE id = ?");
    sqlite3_bind_int(st, 1, held); sqlite3_bind_int(st, 2, quiet); sqlite3_bind_int(st, 3, driven_turns); sqlite3_bind_int(st, 4, cap_wait);
    sqlite3_bind_int64(st, 5, thread);
    step_kept(st);
}

void yc_store_set_config_now(int64_t thread, const char *config_now) {
    sqlite3_stmt *st = prep_kept("UPDATE threads SET config_now = ? WHERE id = ?");
    bind_text(st, 1, config_now); sqlite3_bind_int64(st, 2, thread);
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

bool yc_store_put_item(const yc_item_row *r) {
    test_full();
    if (r->keep_output) {   /* read cut: the row is there, and its output is left as it is */
        sqlite3_stmt *st = prep_kept("UPDATE items SET kind = ?, status = ?, resolved = ?, text = ?, title = ?, input = ?, text_len = ?, lines = ?,"
                                     " detail = ? WHERE thread_id = ? AND seq = ?");
        sqlite3_bind_int(st, 1, r->kind); sqlite3_bind_int(st, 2, r->status); sqlite3_bind_int(st, 3, r->resolved);
        bind_text_kept(st, 4, r->text); bind_text_kept(st, 5, r->title); bind_text_kept(st, 6, r->input);
        size_t tn = r->text ? strlen(r->text) : 0;
        sqlite3_bind_int64(st, 7, (sqlite3_int64)tn);
        sqlite3_bind_int64(st, 8, (sqlite3_int64)yc_count_lines(r->text, tn));
        bind_text_kept(st, 9, r->detail);
        sqlite3_bind_int64(st, 10, r->thread); sqlite3_bind_int(st, 11, r->seq);
        return step_kept(st);
    }
    sqlite3_stmt *st = prep_kept("INSERT OR REPLACE INTO items(thread_id, seq, kind, status, resolved, text, title, input, output, text_len, lines, out_len,"
                                 " detail) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)");
    sqlite3_bind_int64(st, 1, r->thread); sqlite3_bind_int(st, 2, r->seq); sqlite3_bind_int(st, 3, r->kind);
    sqlite3_bind_int(st, 4, r->status); sqlite3_bind_int(st, 5, r->resolved);
    bind_text_kept(st, 6, r->text); bind_text_kept(st, 7, r->title); bind_text_kept(st, 8, r->input); bind_text_kept(st, 9, r->output);
    size_t tn = r->text ? strlen(r->text) : 0;
    sqlite3_bind_int64(st, 10, (sqlite3_int64)tn);
    sqlite3_bind_int64(st, 11, (sqlite3_int64)yc_count_lines(r->text, tn));
    sqlite3_bind_int64(st, 12, r->output ? (sqlite3_int64)strlen(r->output) : 0);
    bind_text_kept(st, 13, r->detail);
    return step_kept(st);
}

void yc_store_delete_items_from(int64_t thread, int seq) {
    sqlite3_stmt *st = prep("DELETE FROM items WHERE thread_id = ? AND seq >= ?");
    sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int(st, 2, seq);
    step_done(st);
}

/* ---- translations (docs/design/agent/translation.md TR5) ---- */

void yc_store_put_translation(int64_t thread, int seq, const char *lang, uint64_t hash, const char *text, bool cut, const char *agent,
                              const char *model) {
    sqlite3_stmt *st = prep("INSERT OR REPLACE INTO translations(thread_id, seq, lang, src_hash, text, cut, agent, model, at)"
                            " VALUES(?, ?, ?, ?, ?, ?, ?, ?, strftime('%s','now'))");
    if (!st) return;
    sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int(st, 2, seq); bind_text(st, 3, lang);
    sqlite3_bind_int64(st, 4, (sqlite3_int64)hash); bind_text(st, 5, text ? text : ""); sqlite3_bind_int(st, 6, cut);
    bind_text(st, 7, agent); bind_text(st, 8, model);
    step_done(st);
}

void yc_store_delete_translations_from(int64_t thread, int seq) {
    sqlite3_stmt *st = prep("DELETE FROM translations WHERE thread_id = ? AND seq >= ?");
    if (!st) return;
    sqlite3_bind_int64(st, 1, thread); sqlite3_bind_int(st, 2, seq);
    step_done(st);
}

sqlite3 *yc_db_open_reader(void) {
    sqlite3 *rd = NULL;
    if (!db_path || sqlite3_open_v2(db_path, &rd, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { sqlite3_close(rd); return NULL; }
    sqlite3_busy_timeout(rd, 2000);
    return rd;
}

char *yc_store_read_item_text(int64_t thread, int seq, int *kind) {
    *kind = 0;
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return NULL;
    sqlite3_stmt *st = NULL;
    char *out = NULL;
    if (sqlite3_prepare_v2(rd, "SELECT kind, text FROM items WHERE thread_id = ? AND seq = ?", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, thread);
        sqlite3_bind_int(st, 2, seq);
        if (sqlite3_step(st) == SQLITE_ROW) {
            *kind = sqlite3_column_int(st, 0);
            const char *p = (const char *)sqlite3_column_text(st, 1);
            out = yb_strndup(p ? p : "", (size_t)sqlite3_column_bytes(st, 1));
        }
    }
    sqlite3_finalize(st);
    sqlite3_close(rd);
    return out;
}

int yc_store_read_translation(int64_t thread, int seq, const char *lang, uint64_t hash, char **text, bool *cut, char **agent, char **model) {
    *text = *agent = *model = NULL;
    *cut = false;
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return -1;
    sqlite3_stmt *st = NULL;
    int found = -1;
    if (sqlite3_prepare_v2(rd, "SELECT text, cut, agent, model, src_hash FROM translations WHERE thread_id = ? AND seq = ? AND lang = ?",
                           -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, thread);
        sqlite3_bind_int(st, 2, seq);
        sqlite3_bind_text(st, 3, lang, -1, SQLITE_TRANSIENT);
        int rc = sqlite3_step(st);
        found = 0;
        if (rc == SQLITE_ROW && (uint64_t)sqlite3_column_int64(st, 4) == hash) {
            const char *p = (const char *)sqlite3_column_text(st, 0);
            *text = yb_strndup(p ? p : "", (size_t)sqlite3_column_bytes(st, 0));
            *cut = sqlite3_column_int(st, 1) != 0;
            *agent = yb_strdup((const char *)sqlite3_column_text(st, 2));
            *model = yb_strdup((const char *)sqlite3_column_text(st, 3));
            found = 1;
        } else if (rc != SQLITE_ROW && rc != SQLITE_DONE) found = -1;
    }
    sqlite3_finalize(st);
    sqlite3_close(rd);
    return found;
}

bool yc_store_list_translations(int64_t thread, const char *lang, int max, yb_buf *out) {
    sqlite3 *rd = yc_db_open_reader();
    if (!rd) return false;
    sqlite3_stmt *st = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(rd, "SELECT seq FROM translations WHERE thread_id = ? AND lang = ? ORDER BY seq DESC LIMIT ?", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, thread);
        sqlite3_bind_text(st, 2, lang, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 3, max);
        int rc;
        char line[24];
        while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
            int w = yb_snprintf(line, sizeof line, "%d\n", sqlite3_column_int(st, 0));
            yb_buf_append(out, line, (size_t)w);
        }
        ok = rc == SQLITE_DONE;
    }
    sqlite3_finalize(st);
    sqlite3_close(rd);
    return ok;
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
    if (sqlite3_step(st) == SQLITE_ROW && col(st, 0)) v = yb_strdup(col(st, 0));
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

char *yc_store_project_paths(int max) {
    if (!db_path) return NULL;
    sqlite3 *rd = NULL;
    if (sqlite3_open_v2(db_path, &rd, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) { sqlite3_close(rd); return NULL; }
    sqlite3_busy_timeout(rd, 2000);
    sqlite3_stmt *st = NULL;
    bool ok = sqlite3_prepare_v2(rd, "SELECT path FROM projects WHERE deleted = 0 ORDER BY id LIMIT ?", -1, &st, NULL) == SQLITE_OK;
    yb_buf b = { 0 };
    if (ok) sqlite3_bind_int(st, 1, max);
    while (ok && sqlite3_step(st) == SQLITE_ROW) {
        const char *p = col(st, 0);
        if (p && *p && !strchr(p, '\n')) { yb_buf_puts(&b, p); yb_buf_puts(&b, "\n"); }
    }
    if (st) sqlite3_finalize(st);
    sqlite3_close(rd);
    return ok ? (b.p ? yb_buf_take(&b) : yb_strdup("")) : (free(b.p), NULL);
}
