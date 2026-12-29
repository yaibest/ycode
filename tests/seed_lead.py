#!/usr/bin/env python3
"""A project's list of work as it is after some weeks (plan 30; selftest LEADPANEL), written into a data folder that one plain run of ycode has made: its
first conversation keeps the list. The app is not running.

    seed_lead.py <data folder> [whole|few|bare|stood|empty] [zh]        (zh: the words in Chinese, to look at)

whole  a hundred items that are not over, in every state there is; five hundred that are; what happened over eight weeks
few    a week-old list: what waits holds up what comes after it; a setup command nobody has agreed to; nothing being done
bare   a list no conversation keeps: by hand
stood  three in a row could not go on, and it stopped by itself; the next one begins once it goes on, and what looks at that never comes to an end
empty  none

What the mock agent is told to do in an item's brief decides how it stays on the screen: "hang" is at it until it is killed, "long ask" asks to run a
long command and waits for the answer."""
import json, os, random, sqlite3, sys, time

IDEA, QUEUED, DOING, CHECK, BACK, DONE, STUCK, MERGED, DROPPED, UNDONE = range(10)
SAID, ADDED, AGREED, HANDED = range(4)
LOOK, SEEN, LATER, TAKEN, GO, HALT, EMPTY, TELL, LOOSE, URGED, NUDGED, SILENT, WAITS, GOAHEAD, LAND = (1 << i for i in range(15))
APP, LEAD, PERSON, WORKER = range(4)
(L_ADDED, L_YES, L_LATER, L_READY, L_GO, L_STARTED, L_BACK, L_STUCK, L_STOPPED, L_AGAIN, L_PASSED, L_RETURNED, L_LOOKED, L_MERGED, L_DROPPED, L_UNDONE,
 L_DECIDED, L_CHANGED, L_TAKEN, L_GIVEN, L_SPOKE, L_AGREED, L_KEEPER, L_MODE, L_TURN, L_WAITED) = range(1, 27)

data, args = sys.argv[1], sys.argv[2:]
zh = "zh" in args
how = next((a for a in args if a != "zh"), "whole")
if os.path.realpath(data) == os.path.realpath(os.path.expanduser("~/.ycode")): sys.exit("seed_lead.py: that is the person's own data folder")
rnd = random.Random(30)
now = int(time.time())
db = sqlite3.connect(os.path.join(data, "state.sqlite"))
db.row_factory = sqlite3.Row
keeper = db.execute("SELECT * FROM threads WHERE parent = 0 ORDER BY id LIMIT 1").fetchone()
project = keeper["project_id"]


def say(en, cn):
    return cn if zh else en


db.execute("UPDATE threads SET title = ? WHERE id = ?", (say("Keep the list", "这个项目的主会话"), keeper["id"]))


def thread(title, **more):
    """a conversation that does an item: the first one's row, and what was said in it"""
    row = {k: keeper[k] for k in keeper.keys()}
    row.update(id=db.execute("SELECT MAX(id) FROM threads").fetchone()[0] + 1, title=title, driven=keeper["id"], origin=keeper["id"], session_id=None, pinned=0, **more)
    db.execute(f"INSERT INTO threads({', '.join(row)}) VALUES({', '.join('?' * len(row))})", list(row.values()))
    cols = [c[1] for c in db.execute("PRAGMA table_info(items)") if c[1] != "thread_id"]
    db.execute(f"INSERT INTO items(thread_id, {', '.join(cols)}) SELECT ?, {', '.join(cols)} FROM items WHERE thread_id = ?", (row["id"], keeper["id"]))
    return row["id"]


lead = places = 0
if how != "empty":
    db.execute("INSERT INTO leads(project_id, thread_id, mode, paused, opts) VALUES(?, ?, 1, 0, ?)", (project, 0 if how == "bare" else keeper["id"], json.dumps({"together": 2})))
    lead = db.execute("SELECT last_insert_rowid()").fetchone()[0]
events = []   # (when, which item, what, whose, a number, text)


def steps(done):   # as the item keeps them (core/lead/lead.h YC_STEP_*)
    all = (("Look where it is", "看清楚现在怎么做的"), ("The smallest one that works", "先做通最小的一个"), ("The rest of it", "补齐其余的"), ("Its tests", "补测试"), ("Try it in the app", "在应用里走一遍"))
    return "\n".join(("+" if i < done else ">" if i == done else "-") + say(*one) for i, one in enumerate(all)) if done else None


def work(title, state, said=None, source=SAID, flags=0, done=None, brief=None, after=(), gone=None, touches=None, who=None, talk=False, report=None, watch=None,
         files=None, tokens=0, ago=3600, took=0, ended=0, fails=0, backs=0, branch=None, yours=0, at=0):
    """yours: so many seconds it has waited for the person (without it the core says now, and which of them comes first is chance); at: how many of the steps are done, which it said"""
    global places
    places += 1
    waits = {}
    if after: waits["after"] = list(after)
    if gone: waits.update(gone=9999, gone_title=gone)
    result = {k: v for k, v in (("report", report), ("watch", watch), ("files", files), ("steps", steps(at))) if v}
    created = now - ago
    cur = db.execute(
        "INSERT INTO works(lead_id, place, state, source, project_id, title, said, done, brief, waits, touches, who, flags, thread_id, fails, backs, result, git, tokens, created, started, ended, asked)"
        " VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
        (lead, places, state, source, project, title, json.dumps([{"text": said, "thread": keeper["id"], "seq": 1}]) if said else None, done, brief, json.dumps(waits) if waits else None,
         touches, json.dumps(who) if who else None, flags, thread(title) if talk else 0, fails, backs, json.dumps(result) if result else None,
         json.dumps({"branch": branch}) if branch else None, tokens, created, created + 60 if state not in (IDEA, QUEUED) or took else 0, ended, now - yours if yours else 0))
    return cur.lastrowid


def log(item, at, kind, whose, n=0, text=None):
    db.execute("INSERT INTO work_log(lead_id, work_id, at, kind, whose, n, text) VALUES(?, ?, ?, ?, ?, ?, ?)", (lead, item, at, kind, whose, n, text))


# ---- what is in the main conversation ----
seq = db.execute("SELECT MAX(seq) FROM items WHERE thread_id = ?", (keeper["id"],)).fetchone()[0]
USER, TEXT, TOOL = 1, 2, 4


def item(kind, text, status=0, resolved=0, title=None, input=None, output=None, detail=None):
    global seq
    seq += 1
    db.execute("INSERT INTO items(thread_id, seq, kind, status, resolved, text, title, input, output, text_len, lines, out_len, detail) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
               (keeper["id"], seq, kind, status, resolved, text, title, input, output, len(text.encode()), text.count("\n"), len((output or "").encode()), detail))


def set_work(did, ids, args, out, more=0):
    names = {i: db.execute("SELECT title FROM works WHERE id = ?", (i,)).fetchone()[0] for i in ids}
    own = {"t": "set_work", "did": did, "item": ids[0]}
    if did == "add": own["items"] = [[i, names[i][:20] if zh else names[i][:60]] for i in ids]
    if more: own["more"] = more
    own.update(name=names[ids[0]][:40], ms=3, n=len(ids))
    item(TOOL, "other", 2, 0, "mcp__ycode__set_work", json.dumps(args, ensure_ascii=False), out,
         json.dumps({"v": 1, "tool": "mcp__ycode__set_work", "own": own}, ensure_ascii=False, separators=(",", ":")))   # (as the core writes it: read by its words)


def woke(ids, passed=0, back=0, off=0, asks=False, account=None):
    """accounts of those came (proto/items.h yc_woke: what became of them is on the message)"""
    text, cards = "", []
    for i in ids:
        w = db.execute("SELECT * FROM works WHERE id = ?", (i,)).fetchone()
        text += ("\n\n" if text else "") + f"[From ycode: item #{i} of the list is back. This is not a message of the person.]\n#{i} {w['title']}\n\n"
        body = account or say("Done, with its tests. Nothing else calls it.", "改好了，测试也补上了。别处没有人用它。")
        cards.append({"kind": "report", "thread": w["thread_id"] or 0, "title": w["title"], "agent": "mock-claude", "work": i, "end": "done", "secs": 95 + i % 200, "files": 1 + i % 4,
                      "turn_tokens": 90_000 + i * 700, "ended": now - 3000, "body_at": len(text.encode()), "body_len": len(body.encode())})
        text += body
    item(USER, text, 20 + len(ids) * 9, 1 | (2 if asks else 0) | len(ids) << 2 | passed << 9 | back << 16 | off << 23, "report", json.dumps(cards, ensure_ascii=False))


AREAS = [("the export", "导出"), ("the sign-in page", "登录页"), ("search", "搜索"), ("the settings", "设置"), ("the reports", "报表"), ("uploads", "上传"), ("the audit log", "操作记录"),
         ("notifications", "通知"), ("the player", "播放器"), ("the API's paging", "接口的分页")]
DOES = [("Fix the time zone in", "时间差八小时：{}"), ("Say why it failed in", "失败的时候说清楚原因：{}"), ("Keep the filters in", "回来以后筛选还在：{}"), ("Make it quick with 100,000 rows in", "十万行的时候不卡：{}"),
        ("Tests for", "补测试：{}"), ("Empty state of", "没有数据时的样子：{}"), ("Keyboard in", "只用键盘也能走完：{}"), ("Narrow windows in", "窗口窄的时候不挤成一团：{}")]


def title(i):
    a, d = AREAS[i % len(AREAS)], DOES[(i // len(AREAS) + i) % len(DOES)]
    return d[1].format(a[1]) + f"（{i}）" if zh else f"{d[0]} {a[0]} ({i})"


# ---- after some weeks ----
def whole():
    # over: five hundred, a dozen a day
    for i in range(500):
        at = now - (500 - i) * 7000
        state = MERGED if i % 11 else UNDONE if i % 2 else DROPPED
        tok = rnd.randrange(80_000, 2_600_000)
        w = work(title(i), state, said=say("As it is said.", "就照我说的改。"), ago=now - at + 5400, tokens=tok, took=1, ended=at, report=say("Done, with its tests.", "改好了，测试也补上了。"))
        events.extend([(at - 5400, w, L_ADDED, LEAD, SAID, None), (at - 5300, w, L_STARTED, APP, 0, None), (at - 900, w, L_BACK, WORKER, tok, None), (at - 800, w, L_PASSED, LEAD, 0, None)])
        if i % 9 == 0: events.append((at - 850, w, L_RETURNED, LEAD if i % 2 else PERSON, 0, say("The list is still empty after a reload.", "刷新以后列表还是空的。")))
        if i % 13 == 0:
            events.append((at - 700, w, L_DECIDED, LEAD, 0, json.dumps({"what": say("Dates are shown in the reader's own time zone", "日期按看的人所在的时区显示"), "why": say("The rest of the page does", "页面上别处都是这样"),
                                                                    "undo": say("Say so, and it is one line to change back", "说一声就行，改回去只有一行")}, ensure_ascii=False)))
        events.append((at, w, L_MERGED if state == MERGED else L_DROPPED if state == DROPPED else L_UNDONE, APP if state == MERGED else PERSON, 0, say("Not needed any more", "不需要了") if state == DROPPED else None))
        events.append((at - 600, 0, L_TURN, PERSON if i % 5 == 0 else APP, rnd.randrange(9_000, 60_000), None))
        if i % 4 == 0: events.append((at - 500, w, L_WAITED, PERSON, rnd.randrange(40, 5400), None))

    # not over: the hundred
    csv = work(say("The exported CSV is garbled in Excel", "导出的 CSV 在 Excel 里是乱码"), QUEUED, said=say("The exported CSV opens garbled in Excel, fix it", "导出的 CSV 用 Excel 打开中文是乱码，修一下"),
               done=say("Excel opens it right with a double click", "Excel 双击打开，中文正常"), brief=say("hang on to the encoding: a BOM in front", "写文件的地方在 src/export.c；hang"), ago=5400, touches="src/export.c")
    login = squeezed = work(say("The sign-in page is squeezed in a narrow window", "登录页在窄窗口里挤成一团"), QUEUED, said=say("The sign-in page is squeezed when the window is narrow", "窗口拉窄的时候登录页挤成一团，看一下"),
                 brief=say("long ask", "long ask"), done=say("Nothing overlaps at 360 points", "360 宽的时候不重叠"), ago=5000, touches="src/login")
    upload = work(say("Say why an upload failed", "上传失败的时候说清楚原因"), QUEUED, said=say("Say why an upload failed", "上传失败就说为什么失败"), brief="hang", ago=4800, touches="src/upload")
    work(say("Drag an item in the folder tree to move it", "目录树里拖动就能移动文件"), DOING, flags=HALT, talk=True, tokens=412_000, at=3, said=say("I want to drag files in the tree", "目录树里我想直接拖"), ago=9000, yours=7000)
    work(say("The old import script talks to the new API", "旧的导入脚本换成新接口"), DOING, flags=TAKEN, talk=True, tokens=1_240_000, at=2, said=say("Move the import script over to the new API", "导入脚本还在用旧接口，换掉"), ago=30_000, yours=21_000)
    work(say("One place for the colours", "颜色收到一个地方管"), DOING, flags=HALT | WAITS, source=HANDED, talk=True, tokens=88_000, said=say("Show me a plan before you touch anything", "先给我看方案，别动手"), ago=20_000, yours=12_000)
    sorting = work(say("Sorting by size is wrong for folders", "文件夹按大小排序不对"), STUCK, flags=SILENT, talk=True, fails=2, tokens=2_300_000, at=2, said=say("Sorting by size is wrong for folders", "文件夹按大小排不对"), ago=40_000, yours=9_000,
         report=say("Waiting for the person: is a folder's size what is in it, or nothing? The two views in the app do not agree.", "等你定：文件夹的大小算里面的总和，还是不算？现在两个视图做法不一样。"))
    work(say("Right-to-left text in the editor", "编辑器里从右往左的文字"), BACK, flags=LOOSE | SILENT, talk=True, tokens=640_000, said=say("Arabic is drawn backwards", "阿拉伯文是反着的"), ago=26_000, yours=6_000,
         report=say("The caret and the selection follow the text now. Two files are changed and not committed: the hook of the repository refuses them.", "光标和选区都跟着文字走了。有两个文件改了没提交：仓库的钩子不让。"),
         files="src/ui/edit.c +120 -44\ntests/unit/test_edit.c +61 -0")
    work(say("Cache the thumbnails", "缩略图留一份缓存"), BACK, talk=True, tokens=310_000, at=5, said=say("Thumbnails are slow", "缩略图太慢"), ago=8000, report=say("They are kept in a folder of 200 MB at most, the oldest go.", "存在一个最多 200 MB 的目录里，满了丢最旧的。"),
         files="src/thumb.c +88 -12\nsrc/thumb.h +6 -1\ntests/unit/test_thumb.c +40 -0")
    work(say("Rights of a shared folder", "共享文件夹的权限"), QUEUED, gone=say("The table of rights", "权限表"), flags=SILENT, said=say("Then the rights of a shared folder", "然后做共享文件夹的权限"), ago=60_000, yours=4_000)
    for en, cn, more in (("A setting nobody reads is still saved", "有个没人用的设置还在保存", "src/settings.c"), ("The test of the clock fails near midnight", "时钟的测试在半夜会失败", "tests/clock.c"),
                         ("Two copies of the same date code", "日期的代码有两份一样的", "src/date.c")):
        work(say(en, cn), IDEA, source=ADDED, brief=say(f"Found while at {more}.", f"改 {more} 的时候看到的。"), ago=7000)
    for i, (en, cn) in enumerate((("The empty page has a drawing", "空页面配了一张图"), ("The colours of the chart", "图表的配色换了一套"))):
        work(say(en, cn), DONE, flags=LOOK, talk=True, tokens=205_000, at=5, said=say("Make it look better", "弄好看一点"), ago=90_000 - i, report=say("Three states are drawn: nothing yet, nothing found, no rights.", "画了三种：还没有、没找到、没权限。"),
             files="src/ui/empty.c +70 -3", branch="ycode/empty")
    for i in range(6):
        work(title(700 + i), DONE, talk=i < 2, tokens=rnd.randrange(90_000, 900_000), said=say("As it is said.", "照这个改。"), ago=70_000 - i * 1000, report=say("Done, with its tests.", "改好了，测试也补上了。"),
             files="\n".join(f"src/part{k}/file{k}.c +{k * 7 + 1} -{k}" for k in range(30 if not i else 3)), branch=f"ycode/part-{i}", backs=i % 2, watch=say("The old files stay until the next release.", "旧文件留到下个版本再删。") if not i else None)
    for i in range(5):
        work(title(800 + i), QUEUED, flags=LATER, said=say("Some day.", "以后再说。"), ago=800_000 + i)
    work(say("Rows of the table keep their height", "表格的行高保持不变"), QUEUED, after=[csv], said=say("And then the row height", "再把行高弄对"), ago=4000)
    work(say("The table's header stays in view", "表头一直看得见"), QUEUED, after=[csv, login], said=say("And keep the header in view", "表头别滚走"), ago=3900)
    while places < 600:
        i = places
        work(title(i) + (say(", and a title that is much too long to be shown in one line of a panel", "，这个标题特别长，长到面板的一行里怎么也放不下，要在后面淡出去") if i % 17 == 0 else ""), QUEUED,
             said=say("As it is said.", "照这个做。"), touches=f"src/area{i}", ago=3800 - i, who={"agent": "mock-claude", "model": "haiku"} if i % 19 == 0 else None)

    for i in range(8):
        events.append((now - i * 9000 - 50, 0, L_MODE, PERSON, i % 2, None))
    events.append((now - 3_600_000, 0, L_KEEPER, PERSON, keeper["id"], None))

    # what was said in the main conversation: the person's words, what it put on the list, the turns the list woke it for
    def over_at(i): return i + 1   # the i-th of those over: they were made first

    item(USER, say("The exported CSV is garbled in Excel; the sign-in page is squeezed in a narrow window; and say why an upload failed. Put them in order and see to them.",
                   "导出的 CSV 在 Excel 里是乱码；登录页窗口窄了挤成一团；还有上传失败的时候说清楚原因。排一下，盯着做完。"), 31, 0, "agent:mock-claude")
    set_work("add", [csv, squeezed, upload], {"add": [{"title": "…"}] * 3, "start": [csv]}, f"#{csv} added\n#{squeezed} added\n#{upload} added\n#{csv} set to start", more=1)
    item(TEXT, say("They are on the list, the CSV first: the two others touch nothing it does, so they can go on beside it.", "都排上了，先做 CSV。另外两件和它不碰同样的地方，可以一起走。"))
    woke([over_at(470)], passed=1)
    item(TEXT, say("The diff is small and its test covers the case.", "改动很小，测试也盖住了那种情况。"))
    woke([over_at(471), over_at(472)], passed=1, back=1)
    set_work("return", [over_at(472)], {"judge": [{"id": over_at(472), "verdict": "return", "wrong": "…"}]}, f"#{over_at(472)} returned: its conversation goes on with it")
    item(TEXT, say("One is fine; the other forgot the empty state, so it goes back.", "一件没问题；另一件漏了没数据时的样子，退回去补。"))
    woke([sorting], asks=True, account=say("A folder has no size of its own. Is it what is in it, or nothing?", "文件夹自己没有大小：算里面的总和，还是不算？"))
    item(TEXT, say("**Sorting by size**: the app does not agree with itself. The list counts what is in a folder, the grid says nothing. Which of the two do you want?",
                   "**文件夹按大小排序**：现在两个地方做法不一样，列表里算的是里面的总和，网格里不算。你要哪一种？"))
    item(USER, say("What is in it, everywhere.", "都算里面的总和。"), 12, 0, "agent:mock-claude")
    set_work("return", [sorting], {"judge": [{"id": sorting, "verdict": "return", "wrong": "…"}]}, f"#{sorting} returned: its conversation goes on with it")
    item(TEXT, say("Told it so.", "已经告诉它了。"))
    for k in range(8):
        ids = [over_at(480 + k * 2), over_at(481 + k * 2)] if k % 3 == 0 else [over_at(480 + k * 2)]
        woke(ids, passed=len(ids) - (k == 3), back=k == 3, off=0)
        if k % 2: set_work("pass", ids, {"judge": [{"id": i, "verdict": "pass"} for i in ids]}, "\n".join(f"#{i} passed" for i in ids))
        item(TEXT, say(f"Looked at the change of {len(ids)}: it does what was asked, and no more.", f"看了{len(ids)}件的改动：做到了要求的，没有多做。")
             + (say("\n\nThat was the last of the export. What is left there is the row height, which waits for the CSV.", "\n\n导出这一块就剩行高了，它等 CSV 做完。") if k == 7 else ""))


# ---- one of a few days: what is done, or only thought of, holds up what comes after it ----
SETUP = "[ -f package.json ] && npm ci --no-audit --no-fund; cp -n .env.example .env; touch ready"


def few():
    folder = db.execute("SELECT path FROM projects WHERE id = ?", (project,)).fetchone()[0]
    os.makedirs(os.path.join(folder, ".ycode"), exist_ok=True)
    with open(os.path.join(folder, ".ycode", "run.json"), "w") as f: json.dump({"worktree": {"setup": SETUP}}, f)
    for i, (en, cn) in enumerate((("The list of members can be sorted", "成员列表能排序"), ("A photo that is too large is made smaller", "照片太大就先缩小"), ("The tests run without the network", "测试不连网也能跑"))):
        at = now - 80_000 + i * 9000
        w = work(say(en, cn), MERGED, said=say("As it is said.", "就照我说的做。"), ago=now - at + 4000, tokens=300_000 + i * 170_000, took=1, ended=at, report=say("Done, with its tests.", "改好了，测试也补上了。"))
        events.extend([(at - 4000, w, L_ADDED, LEAD, SAID, None), (at - 3900, w, L_STARTED, APP, 0, None), (at - 600, w, L_BACK, WORKER, 300_000, None), (at - 500, w, L_PASSED, LEAD, 0, None), (at, w, L_MERGED, APP, 0, None)])
    idea = work(say("One place that turns text into a date", "把文字变成日期的地方只留一处"), IDEA, source=ADDED, ago=9000, yours=8900,
                brief=say("There are three, and they do not agree about two-digit years.", "现在有三处，两位数的年份各算各的。"))
    work(say("The calendar begins on Monday where that is usual", "有的地区日历从周一开始"), QUEUED, after=[idea], said=say("The calendar should begin on Monday for me", "日历从周一开始"), ago=8900)
    looks = work(say("A new drawing for the empty calendar", "空日历换一张图"), DONE, flags=LOOK, talk=True, tokens=240_000, said=say("The empty calendar looks sad, do something", "空日历太难看了，弄一下"), ago=50_000, yours=30_000, branch="ycode/empty-calendar",
                 report=say("A quiet drawing of a desk by a window, in the two themes. The words under it are shorter.", "画了一张靠窗的桌子，深色浅色各一张；下面那句话也改短了。"), files="assets/empty.svg +210 -0\nsrc/calendar/empty.c +22 -9")
    work(say("The same drawing in the week's view", "周视图也用这张图"), QUEUED, after=[looks], said=say("And then the week's view", "周视图也一样"), ago=49_000)
    done = work(say("Appointments repeat every other week", "日程能隔周重复"), DONE, talk=True, tokens=1_150_000, said=say("I need things that repeat every two weeks", "要能隔周重复"), ago=60_000, yours=40_000, branch="ycode/every-other-week",
                report=say("Every N weeks, on the days chosen. The old ones are read as before.", "能选每 N 周的哪几天；旧的日程照原样读。"), files="src/calendar/repeat.c +164 -31\ntests/repeat.c +120 -0")
    work(say("Leave one day out of a repeated appointment", "重复的日程可以跳过某一天"), QUEUED, after=[done], said=say("And leave out a single day", "还要能跳过某一天"), ago=59_000)
    work(say("Print a month on one page", "一个月打印在一页上"), DONE, flags=LAND | SEEN, talk=True, tokens=310_000, said=say("I want to print a month", "想把一个月打印出来"), ago=30_000, branch="ycode/print",   # (there is no such branch: it cannot be merged, and says so)
         report=say("One page, on A4 and on Letter.", "一页，A4 和 Letter 都行。"), files="src/calendar/print.c +88 -0")
    hello = work(say("Say which calendar an invitation goes to", "邀请进了哪个日历，要写出来"), QUEUED, brief="hang", said=say("I never know where an invitation ends up", "每次都不知道邀请进了哪个日历"), done=say("The card names the calendar", "卡片上写着日历的名字"), ago=3000)
    item(USER, say("I never know where an invitation ends up. Put it on the list.", "每次都不知道邀请进了哪个日历，记上。"), 9, 0, "agent:mock-claude")
    set_work("add", [hello], {"add": [{"title": "…"}]}, f"#{hello} added")
    item(TEXT, say("It is on the list, and begins as soon as you have agreed to the setup command of the repository.", "记上了。仓库的准备命令你同意以后就开工。"))


# ---- one that no conversation keeps: the person starts what is on it, and says what is right ----
def bare():
    for i, (en, cn) in enumerate((("Send the bill as a PDF", "账单能以 PDF 发出去"), ("A bill in two currencies", "一张账单可以有两种币种"))):
        at = now - 200_000 + i * 50_000
        w = work(say(en, cn), MERGED if i else DROPPED, said=say("As it is said.", "就照我说的做。"), ago=now - at + 4000, tokens=0 if not i else 700_000, took=i, ended=at)
        events.extend([(at - 4000, w, L_ADDED, PERSON, SAID, None), (at, w, L_MERGED if i else L_DROPPED, PERSON, 0, None)])
    work(say("Totals are rounded once, at the end", "合计只在最后四舍五入一次"), BACK, talk=True, tokens=410_000, said=say("The total is a cent off", "合计差一分钱"), ago=30_000, yours=25_000, branch="ycode/round-once",
         report=say("The lines keep their full numbers, the total is rounded. Two old tests had the wrong sum in them; they are right now.", "每一行留着完整的数，只有合计取整。两个旧测试里写的和本来就是错的，也改对了。"),
         files="src/bill/total.c +18 -26\ntests/total.c +44 -6")
    work(say("Remind of a bill that is late", "过期没付的账单提醒一下"), STUCK, talk=True, fails=2, tokens=900_000, at=1, said=say("Remind them when a bill is late", "过期了就提醒对方"), ago=26_000, yours=20_000,
         report=say("There is no address to send from: the settings have none.", "没有发件地址：设置里是空的。"))
    for i, (en, cn) in enumerate((("Search in the bills", "账单里能搜索"), ("Copy last month's bill", "照上个月的再开一张"))):
        work(say(en, cn), DONE, talk=True, tokens=250_000 + i * 90_000, said=say("As it is said.", "照这个做。"), ago=70_000 - i * 1000, report=say("Done, with its tests.", "改好了，测试也补上了。"), files=f"src/bill/part{i}.c +{40 + i} -3", branch=f"ycode/bill-{i}")
    for en, cn in (("The bill's number says the year", "账单编号里带年份"), ("A line can have a note", "每一行可以写备注"), ("Print two copies", "一次打印两份")):
        work(say(en, cn), QUEUED, brief="hang", said=say("As it is said.", "照这个做。"), ago=5000)
    work(say("The font of the bill is in two places", "账单的字体写在两个地方"), IDEA, source=ADDED, brief=say("Found while at src/bill/total.c.", "改 src/bill/total.c 的时候看到的。"), ago=20_000)
    work(say("Bills for other countries", "别的国家的账单"), QUEUED, flags=LATER, said=say("Some day.", "以后再说。"), ago=500_000)


# ---- one that stopped by itself ----
def stood():
    held = []
    for i, (en, cn, why, wieso) in enumerate((
            ("Undo for an album that was deleted", "删掉的相册能撤回", "The photos of a deleted album are gone from the disk at once: there is nothing to bring back.", "相册一删，照片马上就从磁盘上没了，没有东西可以撤回。"),
            ("An album can be shared with a link", "相册能用一个链接分享",
             "The link opens here and does not behind the proxy. Tried: the address with and without the port, the certificate of the test server, the older protocol. "
             "Behind the proxy the first request is answered by the proxy itself, with a page that asks to sign in; the app takes that for the album and shows a grey square. "
             "It needs either an address outside, or that the proxy lets this one through: neither is in this repository, and I do not know who looks after the proxy here.",
             "链接在这里能打开，隔着代理就不行。试过：地址带端口和不带端口、测试服务器的证书、旧一点的协议。隔着代理的时候，第一个请求是代理自己回的，回来的是一个要登录的页面，应用把它当成相册，显示成一块灰。"
             "要么有一个外面的地址，要么让代理放行这一个；这两样都不在仓库里，我也不知道这里的代理归谁管。"),
            ("Photos keep the place where they were taken", "照片留着拍摄的地方", "The library that reads the place does not build with this compiler.", "读拍摄地点的那个库，用这里的编译器编不过。"))):
        at = now - 3000 + i * 700
        w = work(say(en, cn), STUCK, flags=SILENT, talk=True, fails=2, tokens=600_000 + i * 200_000, at=4, said=say("I want that.", "我要这个。"), ago=now - at + 4000, yours=now - at, report=say(why, wieso), branch=f"ycode/album-{i}")
        events.extend([(at - 4000, w, L_ADDED, LEAD, SAID, None), (at - 3900, w, L_STARTED, APP, 0, None), (at, w, L_STUCK, WORKER, 600_000, None)])
        held.append(w)
    db.execute("UPDATE leads SET opts = ? WHERE id = ?", (json.dumps({"together": 2, "stuck": held}), lead))
    was = work(say("The first photo of an album is its cover", "相册的第一张照片当封面"), MERGED, said=say("As it is said.", "就照我说的做。"), ago=60_000, tokens=350_000, took=1, ended=now - 20_000)
    events.extend([(now - 30_000, was, L_PASSED, LEAD, 0, None), (now - 20_000, was, L_WAITED, PERSON, 6900, None), (now - 20_000, was, L_MERGED, PERSON, 0, None)])
    # (the words in its title keep the mock agent at it when it is told that this is back)
    work(say("Say where the lamps hang", "写明灯在哪里（hang）"), QUEUED, who={"agent": "mock-claude"}, said=say("I cannot find the lamps on the plan", "图上找不到灯在哪里"), ago=2500,
         brief='ycode ops: lamps.json [{"run":"echo over the table > lamps.txt"},{"sleep":0.5}]')


{"whole": whole, "few": few, "bare": bare, "stood": stood, "empty": lambda: None}[how]()
for at, item, kind, whose, n, text in sorted(events, key=lambda e: e[0]):
    log(item, at, kind, whose, n, text)

db.commit()
print(f"seeded: {how}: list {lead} of project {project}, kept by {0 if how == 'bare' else keeper['id']}; {places} items, {len(events)} lines of what happened")
