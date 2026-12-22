"""Adds synthetic threads with a realistic mix of items to a ycode state.sqlite.

usage: inflate_history.py DB THREADS ITEMS_PER_THREAD [code|tools] (tests/run.sh: the long thread; tests/bench.sh)
code: each answer a fenced block of 3,000 lines of C. tools: every item but the first a tool call with a detail (a command and
its output, every fourth an edit with its diff). Otherwise:
Item mix per 10: 1 user (200 B), 3 text (1.5 KB), 2 thought (500 B), 4 tool (300 B input, 6 KB output).
"""
import json
import random
import sqlite3
import sys
import time

db, nthreads, nitems = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
mode = sys.argv[4] if len(sys.argv) > 4 else ""
random.seed(7)
words = "the agent reads a file then edits the function and runs the tests again until they pass".split()


def code_block(lines):
    return "```c\n" + "".join("    if (state->items[%d].count > %d) return finish(state, \"line %d\");   /* checked */\n" % (i, i * 3, i) for i in range(lines)) + "```\n"


def detail(s):
    if s % 4:
        return json.dumps({"about": "Run the tests of part %d" % s, "cmd": {"line": "make test-part-%d" % s, "exit": 0, "ms": 1200}})
    diff = "@@ -1,40 +1,40 @@\n" + "".join("-old line %d of the file\n+new line %d of the file\n" % (i, i) for i in range(400))
    return json.dumps({"files": [{"path": "src/file%d.c" % s, "add": 400, "del": 400, "diff": diff}]})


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
        if mode == "code" and s > 1:
            rows.append((tid, s, 2, 0, 0, code_block(3000), None, None, None))
        elif mode == "tools" and s > 1:
            rows.append((tid, s, 4, 2, 0, "execute", "make test-part-%d" % s, text(300), "ok\n"))
        elif k == 1:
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
    if mode == "tools":
        con.executemany("UPDATE items SET detail = ? WHERE thread_id = ? AND seq = ?", [(detail(r[1]), tid, r[1]) for r in rows if r[2] == 4])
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
