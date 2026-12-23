#!/usr/bin/env python3
"""The phone apps' tests of what bots wait for their owner with (tools/android-test.sh --bots): five things put into a test
host's database while its core is stopped (a question with options, a proposed automation, an open question, a line for its
memory, an automation stopped by failures).   phone_bots.py <data dir>; `phone_bots.py <data dir> check`: all answered?"""
import json
import os
import sqlite3
import sys
import time

data = os.path.realpath(sys.argv[1])
if data.startswith(os.path.realpath(os.path.expanduser("~/.ycode"))):
    sys.exit("phone_bots: not the person's own data")
db = sqlite3.connect(os.path.join(data, "state.sqlite"))
bot, project = db.execute("SELECT id, project_id FROM bots ORDER BY id LIMIT 1").fetchone()
if sys.argv[2:] == ["check"]:
    states = [s for (s,) in db.execute("SELECT state FROM bot_asks ORDER BY id")]
    pending = db.execute("SELECT COUNT(*) FROM bot_memory_pending").fetchone()[0]
    autos = db.execute("SELECT name, enabled FROM automations ORDER BY id").fetchall()
    ok = states == [1, 1, 1] and not pending and all(on for _, on in autos) and len(autos) == 2
    print("phone_bots:", "ok" if ok else "FAIL", states, pending, autos)
    sys.exit(not ok)
now = int(time.time())
db.execute("INSERT OR REPLACE INTO ui_state VALUES('settings', '{\"bots.enabled\":true}')")
db.execute("INSERT INTO automations(bot_id, name, prompt, schedule, enabled, fails) VALUES(?, 'Nightly notes', 'write them', '0 3 * * *', 0, 3)", (bot,))
fields = {"name": "Watch the release pipeline", "prompt": "Tell me which jobs failed and why.", "schedule": "*/7 9-18 * * 1-5", "precheck": "echo same", "check_when": 1}
asks = [("Which channel should the daily summary go to?", None, None, None, 0, 90000),
        ("Watch the release pipeline", None, None, json.dumps({"op": "create", "fields": fields}), 1, 7200),
        ("MR !128 is green and approved. Merge it now?", "Pipeline #5521 passed; 2 approvals; it closes issue #97. The release branch is cut at 18:00 today, after that it waits for next week.",
         json.dumps(["Merge it", "Wait for me", "Close it"]), None, 0, 300)]
for q, detail, options, payload, kind, ago in asks:
    db.execute("INSERT INTO bot_asks(bot_id, thread_id, kind, question, detail, options, payload, created) VALUES(?, 0, ?, ?, ?, ?, ?, ?)", (bot, kind, q, detail, options, payload, now - ago))
db.execute("INSERT INTO bot_memory_pending(bot_id, at, label, line) VALUES(?, ?, 'Ann', '- (user) Ann prefers short summaries in the morning')", (bot, now - 600))
db.commit()
