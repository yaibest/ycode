#!/usr/bin/env python3
"""Projects, a project group with a main conversation and a list of work, and conversations it sent into its members (selftest LISTS), written into a data
folder that one plain run of ycode has made. The app is not running.

    seed_lists.py <data folder> <a folder for the projects> [zh]        (zh: the words in Chinese, to look at)

proj (the first run's), web, api and docs are git repositories with folders in folders and changes; the group has web and api. Of the group's main
conversation: two items being done (stopped), one done and to be looked at, two next, two over; one conversation it sent without an item. A conversation of
proj sent one into docs. One in web whose sender is gone. Each project has some of its own. A space of fourteen projects and one of three."""
import json, os, sqlite3, subprocess, sys, time

QUEUED, DOING, DONE, MERGED = 1, 2, 5, 7
LOOK, HALT = 1, 1 << 5
data, base = sys.argv[1], sys.argv[2]
zh = "zh" in sys.argv[3:]
if os.path.realpath(data) == os.path.realpath(os.path.expanduser("~/.ycode")): sys.exit("seed_lists.py: that is the person's own data folder")
now = int(time.time())
db = sqlite3.connect(os.path.join(data, "state.sqlite"))
db.row_factory = sqlite3.Row
first = db.execute("SELECT * FROM threads WHERE parent = 0 ORDER BY id LIMIT 1").fetchone()
proj = first["project_id"]


def say(en, cn): return cn if zh else en


def insert(table, **row):
    return db.execute(f"INSERT INTO {table}({', '.join(row)}) VALUES({', '.join('?' * len(row))})", list(row.values())).lastrowid


def git(path, *args): subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", *args], cwd=path, check=True, stdout=subprocess.DEVNULL)


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f: f.write(text)


def repo(path):
    for name in ("README.md", "src/main.c", "src/ui/list.c", "src/ui/panel/side.c", "src/ui/panel/edge.c", "src/core/store.c", "docs/notes.md", "tests/unit.c"):
        write(f"{path}/{name}", f"# {name}\n\nA line of it.\n")
    git(path, "init", "-q"); git(path, "add", "-A"); git(path, "commit", "-qm", "one")
    for name in ("src/ui/panel/side.c", "src/ui/list.c", "docs/notes.md"): write(f"{path}/{name}", f"# {name}\n\nAnother line of it.\n")
    write(f"{path}/src/ui/panel/new.c", "int new_one;\n")


order = 10
def project(name, path, **more):
    global order
    order += 1
    return insert("projects", name=name, path=os.path.realpath(path), created=now, sort_order=order, **more)


def thread(where, title, ago, **more):
    """a conversation as the first one's row, and what was said in it"""
    row = {k: first[k] for k in first.keys()}
    row.update(id=db.execute("SELECT MAX(id) FROM threads").fetchone()[0] + 1, project_id=where, title=title, session_id=None, pinned=0, review=None, updated=now - ago, **more)
    insert("threads", **row)
    cols = ", ".join(c[1] for c in db.execute("PRAGMA table_info(items)") if c[1] != "thread_id")
    db.execute(f"INSERT INTO items(thread_id, {cols}) SELECT ?, {cols} FROM items WHERE thread_id = ?", (row["id"], first["id"]))
    return row["id"]


names = [say("web", "商城前端"), say("api", "商城后端"), "docs"]
paths = [f"{base}/{n}" for n in ("web", "api", "docs")]
for p in paths: repo(p)
web, api, docs = (project(n, p) for n, p in zip(names, paths))
space = insert("spaces", name=say("Product", "产品"), sort_order=1, created=now)
other = insert("spaces", name=say("Reading", "资料"), sort_order=2, created=now)
db.execute("UPDATE projects SET space_id = ? WHERE id IN (?, ?, ?)", (space, proj, web, api))
for i, n in enumerate(("billing", "cart", "search", "mail", "admin", "stock", "import", "report", "login", "media", "gateway")):
    os.makedirs(f"{base}/{n}"); project(n, f"{base}/{n}", space_id=space)
db.execute("UPDATE projects SET space_id = ? WHERE id = ?", (other, docs))
for n in ("papers", "books"): os.makedirs(f"{base}/{n}"); project(n, f"{base}/{n}", space_id=other)
folder = f"{data}/groups/group-1"
write(f"{folder}/notes.md", "What the two have to do with each other.\n")
git(folder, "init", "-q"); git(folder, "add", "-A"); git(folder, "commit", "-qm", "one")
group = project(say("Shop", "商城"), folder, kind=1)
for i, m in enumerate((web, api)): insert("group_members", group_id=group, project_id=m, sort_order=i + 1)

keeper = thread(group, say("Keep the list", "商城的主会话"), 30)
lead = insert("leads", project_id=group, thread_id=keeper, mode=0, paused=0, opts=json.dumps({"together": 2}))
place = 0
def work(title, where, state, flags=0, talk=None, ended=0):
    global place
    place += 1
    t = thread(where, title, talk, driven=keeper, origin=keeper) if talk is not None else 0
    item = insert("works", lead_id=lead, place=place, state=state, source=0, project_id=where, title=title, said=json.dumps([{"text": title, "thread": keeper, "seq": 1}]), flags=flags, thread_id=t,
                  result=json.dumps({"report": say("Done, with its tests.", "改好了，测试也补上了。")}) if state in (DONE, MERGED) else None, created=now - 9000, started=0 if state == QUEUED else now - 8000, ended=ended,
                  asked=0)
    if t: db.execute("UPDATE threads SET work = ? WHERE id = ?", (item, t))
    return item
work(say("The cart keeps what was in it after a reload", "刷新以后购物车里的东西还在"), web, DOING, HALT, 60)
work(say("Paging of the orders says how many there are", "订单分页的接口给出总数"), api, DOING, HALT, 120)
work(say("Say why a payment was refused, in words", "付款被拒的时候说清楚为什么"), web, DONE, LOOK, 600)
work(say("Release: push the images first, then publish the new version", "平台发版时先把镜像推好，再公开新版本"), api, QUEUED)
work(say("What is left before the next version of the shared library", "下一版发布前的收尾：共享库和发版说明"), web, QUEUED)
work(say("Sorting by price is wrong for sets", "套装按价格排序不对"), web, MERGED, 0, 90_000, now - 80_000)
work(say("The search box keeps its words", "搜索框里的字切走再回来还在"), web, MERGED, 0, 95_000, now - 85_000)
thread(api, say("How are the two sides told apart in the log?", "日志里怎么区分前后端？"), 300, driven=keeper, origin=keeper)
thread(group, say("What the shop is made of", "商城都由哪些部分组成"), 4000)
for i, (en, cn) in enumerate((("Dark colours for the menu", "菜单的深色配色"), ("Upgrade the build", "升级构建工具"), ("A button that does nothing", "有个按钮点了没反应"))): thread(web, say(en, cn), 1000 + i * 500)
thread(api, say("Rename the two tables", "两张表改名"), 2000)
sender = thread(proj, say("Bring the manual up to date", "把手册更新到最新"), 700)
thread(docs, say("The chapter about installing", "安装那一章"), 650, driven=sender, origin=sender)
gone = thread(proj, "gone", 50)
thread(web, say("Look at the old import once more", "再看看旧的导入"), 5000, driven=gone, origin=gone)
db.execute("DELETE FROM threads WHERE id = ?", (gone,))
db.commit()
print(json.dumps({"group": group, "web": web, "api": api, "docs": docs, "keeper": keeper}))
