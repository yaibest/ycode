"""A scripted ACP (protocol v1) agent for testing ycode without a model.

Each prompt: a thought, a plan, a tool call that asks for permission, and a
streamed markdown answer ("rich markdown": every block kind; "paced": tools one at a time between thoughts, as a real agent). If the prompt contains "tools", five tool calls (three reads, two
commands) come before the write. If the prompt contains "slow", the answer streams
for about 20 seconds so cancellation can be tested. If the permission is
allowed, the agent really writes mock-output.txt in its working directory.
"""
import json, os, re, sys, threading, time, uuid
for _s in (sys.stdin, sys.stdout, sys.stderr):   # Windows: the console code page (936) otherwise, and a prompt in Korean ends the mock
    _s.reconfigure(encoding="utf-8")

out_lock = threading.Lock()
pending = {}          # request id -> threading.Event + result slot
cancelled = set()
next_id = [1000]

def send(obj):
    with out_lock:
        sys.stdout.write(json.dumps(obj) + "\n")
        sys.stdout.flush()

def update(sid, u):
    send({"jsonrpc": "2.0", "method": "session/update", "params": {"sessionId": sid, "update": u}})

def request(method, params):
    rid = next_id[0]; next_id[0] += 1
    ev = threading.Event(); slot = {}
    pending[rid] = (ev, slot)
    send({"jsonrpc": "2.0", "id": rid, "method": method, "params": params})
    ev.wait()
    return slot.get("result"), slot.get("error")

CONFIG = [
    {"id": "mode", "name": "Mode", "category": "mode", "type": "select", "currentValue": "ask",
     "options": [{"value": "ask", "name": "Ask"}, {"value": "auto", "name": "Auto"}]},
    {"id": "model", "name": "Model", "category": "model", "type": "select", "currentValue": "mock-small",
     # more than the composer lists without a search field (MODEL_SEARCH_AT), more than its rows (MODEL_ROWS)
     "options": [{"value": "mock-small", "name": "Mock Small"}, {"value": "mock-large", "name": "Mock Large"}]
                + [{"value": "mock-%d" % n, "name": "Mock Model %d" % n} for n in range(3, 15)]},
    # the thinking level and the speed, as the Claude and Codex drivers report theirs (ycode's _speed)
    {"id": "thought_level", "name": "Thinking", "category": "thought_level", "type": "select", "currentValue": "low",
     "options": [{"value": "low", "name": "Low"}, {"value": "medium", "name": "Medium"}]},
    {"id": "_speed", "name": "Speed", "category": "_speed", "type": "select", "currentValue": "default",
     "options": [{"value": "default", "name": "Standard"}, {"value": "fast", "name": "Fast", "description": "2x speed, increased usage"}]},
]
FULL = "--dangerously-skip-permissions" in sys.argv   # batch 21: started for full access, as agy: it asks nothing, its modes the same
sessions = {}
USAGE = {"inputTokens": 100, "outputTokens": 20, "totalTokens": 150, "cachedReadTokens": 30}   # J54: a prompt's (omp's shape)

def slow_cfg():   # J59: option requests answered late (the data folder has mock-acp-slowcfg)
    return bool(os.environ.get("YCODE_DATA_DIR")) and os.path.exists(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-acp-slowcfg"))

def slow_start():   # SC2: 3 s before it says it is there (the data folder has mock-acp-slowstart)
    if os.environ.get("YCODE_DATA_DIR") and os.path.exists(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-acp-slowstart")): time.sleep(3)

def steer_on():   # batch 15 AM5: it says it takes a prompt while a turn runs (omp's _meta.steering), when the data folder has mock-acp-steer
    return bool(os.environ.get("YCODE_DATA_DIR")) and os.path.exists(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-acp-steer"))

def forgets():   # it goes back to no session, says so and has a new one each time, when the data folder has mock-acp-forgets
    return bool(os.environ.get("YCODE_DATA_DIR")) and os.path.exists(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-acp-forgets"))

RUNNING = {}   # a session's turn running: the request answered at its end (a prompt steered in takes it over, as omp 19.4.8 does)
STEERED = {}   # a session's prompts steered in, said at the turn's end

def order(what):   # J59: what came in which order, while mock-acp-slowcfg is there (mock-acp-order.txt)
    if slow_cfg():
        with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-acp-order.txt"), "a") as f: f.write(what + "\n")

def run_prompt(rid, sid, text):
    cwd = sessions.get(sid, {}).get("cwd", ".")
    grouped = re.match(r"(?s)^\[ycode project group\]\n(.*?)\[/ycode project group\]\n\n", text)   # plan 26 (GROUP)
    if grouped: text = text[grouped.end():]
    if "which group" in text:
        update(sid, {"sessionUpdate": "agent_message_chunk", "messageId": uuid.uuid4().hex, "content": {"type": "text", "text": "group=%d members=%d" % (grouped is not None, len(re.findall(r"(?m)^- \[\d+\]", grouped.group(1))) if grouped else 0)}})
        send({"jsonrpc": "2.0", "id": rid, "result": {"stopReason": "end_turn"}}); return
    text = re.sub(r"(?s)^\[ycode role: [^\]]*\].*?\[/ycode role\]\n\n", "", text)   # a role's background (batch 8): what it is asked comes after
    if "ycode's set_steps" in text and ("long ask" in text or re.search(r"\bhang\b", text)):   # plan 30: how far one that does an item is, as ACP says it
        update(sid, {"sessionUpdate": "plan", "entries": [{"content": c, "status": k, "priority": "medium"} for c, k in (("Look where it is", "completed"), ("Write it", "in_progress"), ("Its tests", "pending"),
                                                                                                                        ("Try it in the app", "pending"), ("The words for it", "pending"))]})
    if re.search(r"\bhang\b", text):   # (a word: "change" is not it) a stop it never takes: only killing it ends the turn (ycode's force stop)
        update(sid, {"sessionUpdate": "agent_message_chunk", "messageId": "h", "content": {"type": "text", "text": "Working on it"}})
        while True: time.sleep(1)
    if "signed out" in text:   # plan 29 BR6: as a CLI whose login ended says it
        send({"jsonrpc": "2.0", "id": rid, "error": {"code": -32000, "message": "Not logged in \u00b7 Please run /login"}}); return
    if "many tool calls" in text:   # C7: 1200 tool calls at once (written a step at a time, the rest at shutdown)
        for k in range(1200):
            rc = "many_%d" % k
            update(sid, {"sessionUpdate": "tool_call", "toolCallId": rc, "title": "read: f%d" % k, "kind": "read", "status": "completed"})
        update(sid, {"sessionUpdate": "agent_message_chunk", "messageId": uuid.uuid4().hex, "content": {"type": "text", "text": "Read them all."}})
        send({"jsonrpc": "2.0", "id": rid, "result": {"stopReason": "end_turn"}}); return
    if "ycode tools" in text:   # F6: the MCP servers ycode gave it: tools/list from each (HTTP), their names as the answer
        import urllib.request
        names = []
        for srv in sessions.get(sid, {}).get("mcp", []):
            if srv.get("type") != "http": continue
            hdrs = {h["name"]: h["value"] for h in srv.get("headers", [])}
            hdrs["Content-Type"] = "application/json"; hdrs["Accept"] = "application/json, text/event-stream"
            def call(method, params, i):
                req = urllib.request.Request(srv["url"], json.dumps({"jsonrpc": "2.0", "id": i, "method": method, "params": params}).encode(), hdrs)
                with urllib.request.urlopen(req, timeout=10) as r: body = r.read().decode()
                if body.startswith("event:") or body.startswith("data:"): body = [l[5:] for l in body.splitlines() if l.startswith("data:")][0]
                return json.loads(body)
            try:
                call("initialize", {"protocolVersion": "2025-03-26", "capabilities": {}, "clientInfo": {"name": "mock", "version": "1"}}, 1)
                names += [t["name"] for t in call("tools/list", {}, 2).get("result", {}).get("tools", [])]
            except Exception as e:
                names.append("error: %s" % e)
        update(sid, {"sessionUpdate": "agent_message_chunk", "messageId": uuid.uuid4().hex,
                     "content": {"type": "text", "text": "ycode tools: " + (", ".join(names) if names else "none")}})
        send({"jsonrpc": "2.0", "id": rid, "result": {"stopReason": "end_turn"}}); return
    if "Continue where you left off" in text or "the app was restarted while you were working" in text:   # J50: on with it, at once
        update(sid, {"sessionUpdate": "agent_message_chunk", "messageId": uuid.uuid4().hex, "content": {"type": "text", "text": "Went on."}})
        send({"jsonrpc": "2.0", "id": rid, "result": {"stopReason": "end_turn", "usage": USAGE}}); return
    if re.search(r"\bquick\b", text):   # an answer alone, no tool and no permission asked (a bot's automation's run)
        quick = "Done quickly."
        if "rich markdown" in text:   # J60: a report's body as markdown (a heading, a list, code, a table), a second of work
            time.sleep(1.0)
            quick = ("## Export done\n\n- wrote `export.c`\n- added a test\n\n```c\nint export(void) { return 0; }\n```\n\n"
                     "| file | lines |\n|---|---|\n| export.c | 42 |\n")
        update(sid, {"sessionUpdate": "agent_message_chunk", "messageId": uuid.uuid4().hex, "content": {"type": "text", "text": quick}})
        send({"jsonrpc": "2.0", "id": rid, "result": {"stopReason": "end_turn", "usage": USAGE}}); return   # J54: as omp says it
    update(sid, {"sessionUpdate": "agent_thought_chunk", "content": {"type": "text", "text": "Reading the request. "}})
    time.sleep(0.3)
    update(sid, {"sessionUpdate": "agent_thought_chunk", "content": {"type": "text", "text": "I will write a file, then answer."}})
    plan = [{"content": "Write mock-output.txt", "status": "in_progress", "priority": "high"},
            {"content": "Summarize the change", "status": "pending", "priority": "medium"}]
    update(sid, {"sessionUpdate": "plan", "entries": plan})
    if "tools" in text:   # a run of tool calls before the write: the conversation folds them into one row
        for kind, title in (("read", "read: README.md"), ("read", "read: src/main.c"), ("read", "read: mock-output.txt"),
                            ("execute", "run: git status"), ("execute", "run: ls src")):
            rc = "call_" + uuid.uuid4().hex[:8]
            paced = "paced" in text   # as a real agent: a thought, the call running a moment, done, the next thought (scroll self tests)
            if paced:   # a thought, then a whole sentence of answer in one chunk (as Claude Code sends a text block), then the call
                update(sid, {"sessionUpdate": "agent_thought_chunk", "content": {"type": "text", "text": "Next I look at " + title + ". "}})
                time.sleep(0.25)
                update(sid, {"sessionUpdate": "agent_message_chunk", "messageId": uuid.uuid4().hex, "content": {"type": "text",
                             "text": "Now I am going to look at " + title + " to see what it holds, and then I will tell you in a sentence what I found there."}})
                time.sleep(0.25)
            call = {"sessionUpdate": "tool_call", "toolCallId": rc, "title": title, "kind": kind, "status": "in_progress"}
            if "detail" in text and kind == "execute":   # a command with the agent's words for it (the tool view, selftest TOOLVIEW)
                call["rawInput"] = {"command": title[5:] + " && echo " + "x" * 160, "description": "Look at " + title[5:]}
            if "detail" in text and kind == "read":   # a read: its file and line
                call["locations"] = [{"path": os.path.join(cwd, title[6:]), "line": 3}]
            update(sid, call)
            if paced: time.sleep(0.3)
            update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": rc, "status": "completed",
                         "content": [{"type": "content", "content": {"type": "text", "text": "ok"}}]})
            if paced: time.sleep(0.2)
    if "big output" in text:   # SC7: 200 KB of output at once
        rc = "call_" + uuid.uuid4().hex[:8]
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": rc, "title": "run: cat big.log", "kind": "execute", "status": "in_progress"})
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": rc, "status": "completed",
                     "content": [{"type": "content", "content": {"type": "text", "text": "\n".join("big line %06d" % i for i in range(13000))}}]})
    if "wide output" in text:   # a command whose output's lines are far wider than the conversation (selftest WIDECODE)
        rc = "call_" + uuid.uuid4().hex[:8]
        update(sid, {"sessionUpdate": "tool_call", "toolCallId": rc, "title": "run: cat wide.log", "kind": "execute", "status": "in_progress"})
        out = "\n".join("line %02d: " % i + " ".join("field%03d=%d" % (k, i * k) for k in range(40)) for i in range(8))
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": rc, "status": "completed",
                     "content": [{"type": "content", "content": {"type": "text", "text": out}}]})
    if "detail" in text:   # a fetch, and another agent's tool with arguments (an MCP tool's): its words as markdown
        for call in ({"title": "fetch: example", "kind": "fetch", "rawInput": {"url": "https://example.com/docs"}, "out": "Example Domain"},
                     {"title": "docs: lookup", "kind": "other", "rawInput": {"query": "yyjson read", "limit": 5, "flags": ["a", "b"]},
                      "out": "**Found** 2 entries:\n\n- yyjson_read\n- yyjson_read_opts"}):
            rc = "call_" + uuid.uuid4().hex[:8]
            update(sid, {"sessionUpdate": "tool_call", "toolCallId": rc, "title": call["title"], "kind": call["kind"], "status": "in_progress",
                         "rawInput": call["rawInput"]})
            update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": rc, "status": "completed",
                         "content": [{"type": "content", "content": {"type": "text", "text": call["out"]}}]})
    tc = "call_" + uuid.uuid4().hex[:8]
    write = {"sessionUpdate": "tool_call", "toolCallId": tc, "title": "write: mock-output.txt", "kind": "edit",
             "status": "pending", "rawInput": {"path": "mock-output.txt", "content": "hello from the mock agent\n"}}
    if "detail" in text:   # the write as a diff of the file's text before and after
        path = os.path.join(cwd, "mock-output.txt")
        old = open(path).read() if os.path.exists(path) else None
        write["content"] = [{"type": "diff", "path": path, "oldText": old, "newText": (old or "") + "hello from the mock agent\n"}]
    if "long ask" in text:   # the request is a long command: paths with no break in them, many lines (selftest ASKLONG)
        long_path = "/private/tmp/claude-501/" + "-Volumes-WorkSpace-Projects-Idea-ycode--worktrees-t19" * 3 + "/scratchpad/editing_fix.py"
        cmd = "python3 " + long_path + " && cd " + long_path + " && " + " && ".join("sed -i '' 's#src/syntax/suggest.c src/syntax/symbols.c#src/syntax/x%d.c#' CMakeLists.txt" % k for k in range(40))
        # "unmatched": the request's title is not its tool's (as Claude Code's can be): the card shows the title's command
        write = {"sessionUpdate": "tool_call", "toolCallId": tc, "title": ("run: " if "unmatched" in text else "Bash: ") + cmd, "kind": "execute",
                 "status": "pending", "rawInput": {"command": cmd}}
    update(sid, write)
    if CONFIG[0]["currentValue"] == "auto" or FULL or ("steady" in text and steer_on()):   # (AM5's steer test: nobody answers there)
        allowed = True
    else:
        ask = {"sessionId": sid,
            "toolCall": {"toolCallId": tc, "title": "Bash: " + write["title"][5:] if "unmatched" in text else write["title"]},
            "options": [{"optionId": "allow", "name": "Allow once", "kind": "allow_once"},
                        {"optionId": "always", "name": "Always allow", "kind": "allow_always"},
                        {"optionId": "reject", "name": "Reject", "kind": "reject_once"}]}
        if "reviewed" in text:   # batch 15 AM4: agy 1.5.28's own review escalated it (its shape, 2026-12-11)
            ask["_meta"] = {"antigravity": {"autoReview": {"decision": "escalated", "mode": "accept-edits", "trigger": {"type": "default_fallback"}}}}
        res, err = request("session/request_permission", ask)
        outcome = (res or {}).get("outcome", {})
        if outcome.get("outcome") == "cancelled":
            update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": tc, "status": "failed"})
            send({"jsonrpc": "2.0", "id": rid, "result": {"stopReason": "cancelled"}}); return
        allowed = outcome.get("optionId") in ("allow", "always")
    if allowed:
        with open(os.path.join(cwd, "mock-output.txt"), "a") as f: f.write("hello from the mock agent\n")
        if "broken code" in text:   # lint step 3: a C file with a "(" never closed, as a careless turn would leave it
            with open(os.path.join(cwd, "broken.c"), "w") as f: f.write("int f(void) {\n    return (1;\n}\n")
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": tc, "status": "completed",
                     "content": [{"type": "content", "content": {"type": "text", "text": "Wrote 26 bytes"}}]})
    else:
        update(sid, {"sessionUpdate": "tool_call_update", "toolCallId": tc, "status": "failed",
                     "content": [{"type": "content", "content": {"type": "text", "text": "The user rejected the write"}}]})
    plan[0]["status"] = "completed"; plan[1]["status"] = "in_progress"
    update(sid, {"sessionUpdate": "plan", "entries": plan})
    answer = ("Done. I %s `mock-output.txt`.\n\n- model: **%s**\n- mode: %s%s\n\n```c\nint main(void) { return 0; }\n```\n"
              % ("wrote" if allowed else "did **not** write", CONFIG[1]["currentValue"], CONFIG[0]["currentValue"], " (started for full access)" if FULL else ""))
    if "rich markdown" in text or "paced" in text:   # every block kind, for selecting across them (selftest MDSELECT)
        answer = ("## Heading two\n\nA paragraph with `inline code` and a [link](https://example.com).\n\n"
                  "| Name | Value |\n|---|---|\n| alpha | 1 |\n| beta | 2 |\n\n"
                  "> quoted line\n\n1. first item\n2. second item\n\n- [x] done task\n\n"
                  "```c\nint rich(void) { return 7; }\n```\n\n---\n\nLast paragraph.\n")
    if "md links" in text:   # the ways answers name files, a paragraph each; Chinese beside a URL and bold (selftest CHATLINKS)
        answer = ("[relative](src/cl/one/only.c:12)\n\n[whole path](%s/src/cl/one/only.c:5-9)\n\n`only.c:20`\n\n`util.c`\n\n`nothing.c`\n\n"
                  "https://example.com/a，后面是中文\n\n[gone](src/cl/nope.md)\n\n**foo()**是粗体，这一段中文足够长，用来看换行时标点会不会落在行首；它也有“引号”和（括号），还要再长一些，这样窄窗口里至少有三行。\n\n"
                  "- [x] done\n- [ ] open\n\n> [!NOTE]\n> A note with a footnote[^1].\n\n| [cell](src/main.c) | a |\n|---|---|\n| `x \\| y` | <kbd>K</kbd> |\n\n[^1]: The footnote.\n"
                  % cwd.replace(os.sep, "/"))
    if "stream" in text:   # as a real agent streams a long answer: a chunk every 30 ms for about 15 s (bench busy)
        answer = answer * (48 if "long" in text else 16)
    chunks = [answer[i:i + 7] for i in range(0, len(answer), 7)]
    delay = 0.03 if "stream" in text else 20.0 / len(chunks) if "slow" in text else 3.0 / len(chunks) if "steady" in text else 0.02
    mid = uuid.uuid4().hex
    for c in chunks:
        if sid in cancelled:
            cancelled.discard(sid)
            STEERED.pop(sid, None)
            send({"jsonrpc": "2.0", "id": RUNNING.pop(sid, rid), "result": {"stopReason": "cancelled"}}); return
        update(sid, {"sessionUpdate": "agent_message_chunk", "messageId": mid, "content": {"type": "text", "text": c}})
        time.sleep(delay)
    for said in STEERED.pop(sid, []):   # AM5: what was steered in, answered in this same turn
        update(sid, {"sessionUpdate": "agent_message_chunk", "messageId": mid, "content": {"type": "text", "text": "\n\nsteered: " + said}})
    plan[1]["status"] = "completed"
    update(sid, {"sessionUpdate": "plan", "entries": plan})
    update(sid, {"sessionUpdate": "usage_update", "used": 1234, "size": 100000, "cost": {"amount": 0.01, "currency": "USD"}})
    send({"jsonrpc": "2.0", "id": RUNNING.pop(sid, rid), "result": {"stopReason": "end_turn"}})

for line in sys.stdin:
    line = line.strip()
    if not line: continue
    msg = json.loads(line)
    if "method" not in msg:
        ent = pending.pop(msg.get("id"), None)
        if ent: ent[1]["result"] = msg.get("result"); ent[1]["error"] = msg.get("error"); ent[0].set()
        continue
    m, rid, p = msg["method"], msg.get("id"), msg.get("params", {})
    if m == "initialize":
        slow_start()
        send({"jsonrpc": "2.0", "id": rid, "result": {"protocolVersion": 1, "agentInfo": {"name": "mock", "version": "1"},
              "authMethods": [], "agentCapabilities": {"loadSession": False, "sessionCapabilities": {} if forgets() else {"resume": {}},
                                                      "mcpCapabilities": {"http": True}},
              **({"_meta": {"steering": {"supported": True}}} if steer_on() else {})}})
    elif m in ("session/new", "session/resume"):
        sid = p.get("sessionId") or ("mock-" + uuid.uuid4().hex[:8])
        sessions[sid] = {"cwd": p.get("cwd", "."), "new": m == "session/new", "mcp": p.get("mcpServers") or []}
        send({"jsonrpc": "2.0", "id": rid, "result": {"sessionId": sid, "configOptions": CONFIG}})
        update(sid, {"sessionUpdate": "available_commands_update", "availableCommands": [   # its "/" commands (ACP's shape)
            {"name": "review", "description": "Review the changes so far", "input": {"hint": "[files]"}},
            {"name": "plan", "description": "Write a plan first\nthen wait", "input": None},
            {"name": "compact", "description": "Summarize the conversation"}]})
    elif m == "session/set_config_option":
        if str(p.get("configId", "")).startswith("_auto") and os.environ.get("YCODE_DATA_DIR"):   # batch 15 AA3: YCode's, never sent here
            with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-acp-got-auto"), "a") as f: f.write("got\n")
        for c in CONFIG:
            if c["id"] == p.get("configId"): c["currentValue"] = p.get("value")
        order("set " + str(p.get("configId")))
        def answer_cfg(rid=rid, cid=p.get("configId")):   # J59: late when asked (mock-acp-slowcfg): the first message must wait for it
            if slow_cfg(): time.sleep(0.4)
            order("answered " + str(cid))
            send({"jsonrpc": "2.0", "id": rid, "result": {"configOptions": CONFIG}})
        threading.Thread(target=answer_cfg, daemon=True).start() if slow_cfg() else answer_cfg()
    elif m == "session/prompt":
        text = " ".join(b.get("text", "") for b in p.get("prompt", []))
        order("prompt")
        if os.environ.get("YCODE_DATA_DIR"):   # what it got and in which session, for the self tests (G28)
            s0 = sessions.get(p.get("sessionId"), {})
            with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-acp-prompt.txt"), "w", encoding="utf-8") as f:
                f.write(("new " if s0.get("new") else "resumed ") + str(p.get("sessionId")) + "\n" + text)
            with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-acp-blocks.txt"), "w", encoding="utf-8") as f:   # the blocks' order (pictures' labels)
                f.write(",".join(b.get("type", "?") + (":" + b.get("text", "")[:16] if b.get("type") == "text" and b.get("text", "").startswith("[") else "") for b in p.get("prompt", [])))
        sid = p["sessionId"]
        if steer_on() and sid in RUNNING:   # AM5 (omp 19.4.8): the running request ends "cancelled", the new one carries the turn on
            send({"jsonrpc": "2.0", "id": RUNNING[sid], "result": {"stopReason": "cancelled", "usage": {"inputTokens": 10, "outputTokens": 2}}})
            RUNNING[sid] = rid
            STEERED.setdefault(sid, []).append(text)
            continue
        RUNNING[sid] = rid
        def run_one(rid=rid, sid=sid, text=text):
            try: run_prompt(rid, sid, text)
            finally: RUNNING.pop(sid, None); STEERED.pop(sid, None)   # (the early answers end it too)
        threading.Thread(target=run_one, daemon=True).start()
    elif m == "session/cancel":
        cancelled.add(p.get("sessionId"))
    elif rid is not None:
        send({"jsonrpc": "2.0", "id": rid, "error": {"code": -32601, "message": "unknown method " + m}})
