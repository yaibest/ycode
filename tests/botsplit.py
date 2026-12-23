#!/usr/bin/env python3
"""The bots of a data folder put back as they were before batch 21 (their definitions entries of a version 1
roles.json), for the self test BOTSPLIT; "check": what the split left there. Usage: botsplit.py <data folder> [check]"""
import json, os, sqlite3, sys

data = sys.argv[1]
db = sqlite3.connect(os.path.join(data, "state.sqlite"))
roles_path = os.path.join(data, "roles.json")
ids = {name: bot for bot, name in db.execute("SELECT id, name FROM bots")}

def entry(rid, name, **more):
    return dict({"id": rid, "name": name, "enabled": True, "sessions": True, "bot": False, "dispatch": False, "agent": "mock",
                 "background": "PERSONA-%s: you keep watch." % name}, **more)

if len(sys.argv) < 3:
    roles = [entry("homed-1", "Homed", callable=False, mode="ask"), entry("kept-1", "Kept", callable=True, mode="auto"), entry("lone-1", "Lone")]
    for r in roles[:2]:
        db.execute("UPDATE bots SET def=NULL, limits=NULL, role_id=? WHERE id=?", (r["id"], ids[r["name"]]))
        db.execute("UPDATE threads SET role=? WHERE role=?", (r["id"], "bot:%d" % ids[r["name"]]))
    db.commit()
    json.dump({"roles": roles}, open(roles_path, "w"))
    sys.exit(0)

now = json.load(open(roles_path))
before = json.load(open(os.path.join(data, "roles.before-bots.json")))
defs = {name: (json.loads(d) if d else {}, json.loads(l) if l else {}) for name, d, l in db.execute("SELECT name, def, limits FROM bots")}
own = all("PERSONA-%s" % n in json.dumps(defs[n][0]) for n in ("Homed", "Kept"))
mode = defs["Homed"][1].get("mode") == "ask" and not defs["Kept"][1].get("mode")   # (what asks is kept; "auto" is full access now)
left = sorted(r["name"] for r in now["roles"]) == ["Kept (role)", "Lone"] and now.get("version") == 2
threads = [r for r, in db.execute("SELECT role FROM threads WHERE role LIKE 'homed%' OR role LIKE 'kept%'")]
print("botsplit own=%d mode=%d left=%d backup=%d stale=%d" % (own, mode, left, len(before["roles"]) == 3, len(threads)))
