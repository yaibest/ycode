"""Adds synthetic threads with a realistic mix of items to a ycode state.sqlite.

usage: inflate_history.py DB THREADS ITEMS_PER_THREAD (tests/run.sh: the long thread; tests/bench.sh)
Item mix per 10: 1 user (200 B), 3 text (1.5 KB), 2 thought (500 B), 4 tool (300 B input, 6 KB output).
"""
import random
import sqlite3
import sys
import time

db, nthreads, nitems = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
random.seed(7)
words = "the agent reads a file then edits the function and runs the tests again until they pass".split()


def text(n):
    out = []
    size = 0
    while size < n:
        w = random.choice(words)
        out.append(w)
        size += len(w) + 1
    return " ".join(out)


con = sqlite3.connect(db)
pid = con.execute("SELECT id FROM projects ORDER BY id LIMIT 1").fetchone()[0]
# schema 17 (F3): the search's triggers need an FTS5 this Python's SQLite may not have (contentless_delete): off while
# inserting, back after, and ycode indexes the new items itself (its backfill, up to the last rowid)
triggers = con.execute("SELECT name, sql FROM sqlite_master WHERE type = 'trigger' AND name LIKE 'items_fts_%'").fetchall()
for name, _ in triggers:
    con.execute("DROP TRIGGER %s" % name)
now = int(time.time())
for t in range(nthreads):
    cur = con.execute(
        "INSERT INTO threads(project_id, title, agent_id, created, updated) VALUES(?,?,?,?,?)",
        (pid, "Synthetic thread %d" % t, "mock", now - 86400 * (t + 1), now - 86400 * (t + 1)),
    )
    tid = cur.lastrowid
    rows = []
    for s in range(1, nitems + 1):
        k = s % 10
        if k == 1:
            rows.append((tid, s, 1, 0, 0, text(200), None, None, None))
        elif k in (2, 5, 8):
            rows.append((tid, s, 2, 0, 0, text(1500), None, None, None))
        elif k in (3, 6):
            rows.append((tid, s, 3, 0, 0, text(500), None, None, None))
        else:
            rows.append((tid, s, 4, 2, 0, "read", "Read src/file%d.c" % s, text(300), text(6000)))
    item_cols = [r[1] for r in con.execute("PRAGMA table_info(items)")]
    if "text_len" in item_cols:   # schema 2: the sizes beside each item, as ycode writes them
        con.executemany("INSERT INTO items(thread_id, seq, kind, status, resolved, text, title, input, output, text_len, lines, out_len)"
                        " VALUES(?,?,?,?,?,?,?,?,?,?,?,?)",
                        [r + (len(r[5].encode()), r[5].count("\n"), len(r[8].encode()) if r[8] else 0) for r in rows])
    else:
        con.executemany("INSERT INTO items(thread_id, seq, kind, status, resolved, text, title, input, output) VALUES(?,?,?,?,?,?,?,?,?)", rows)
    cols = [r[1] for r in con.execute("PRAGMA table_info(threads)")]
    if "turns" in cols:   # schema 1: the counts in the row, as ycode keeps them
        con.execute("UPDATE threads SET turns = ?, items = ?, last_seq = ? WHERE id = ?",
                    (sum(1 for r in rows if r[2] == 1), len(rows), nitems, tid))
for _, sql in triggers:
    con.execute(sql)
if triggers:
    con.execute("INSERT OR REPLACE INTO ui_state(key, value) SELECT 'fts-backfill-to', COALESCE(MAX(rowid), 0) FROM items")
con.commit()
con.close()
