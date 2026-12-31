"""Threads of the first project driven by a thread of another one (J55, SC17), in a ycode state.sqlite.

usage: sent_threads.py DB COUNT FOLDER (tests/run.sh; after inflate_history.py made the threads)
"""
import sqlite3
import sys
import time

db, count, folder = sys.argv[1], int(sys.argv[2]), sys.argv[3]
con = sqlite3.connect(db)
now = int(time.time())
project = con.execute("INSERT INTO projects(name, path, created) VALUES('far', ?, ?)", (folder, now)).lastrowid
driver = con.execute("INSERT INTO threads(project_id, title, agent_id, created, updated) VALUES(?, 'The driver', 'mock', ?, ?)", (project, now, now)).lastrowid
con.execute("UPDATE threads SET driven = ?, origin = ? WHERE id IN (SELECT id FROM threads WHERE title LIKE 'Synthetic%' ORDER BY id LIMIT ?)", (driver, driver, count))
con.commit()
