#!/usr/bin/env python3
"""A scripted stand-in for `codex app-server` (newline-delimited JSON-RPC without the "jsonrpc" member), so
the Codex driver is tested without a model. Shapes follow the schema the installed codex generates
(`codex app-server generate-json-schema`, 2026-11-27).

A message with "subagents" in it: the main agent starts two sub-agents, each a thread of its own whose text,
tool calls and turn end come interleaved with the main agent's reply (its threadId tells them apart). The
first is announced the older way (collabAgentToolCall spawnAgent, with its prompt), the second as codex
0.16x does (subAgentActivity started / completed with agentThreadId and agentPath, no prompt; captured
2026-11-27). Any other message: a short answer."""
import json, sys, threading, time, uuid
for _s in (sys.stdin, sys.stdout, sys.stderr):   # Windows: the console code page (936) otherwise, and a prompt in Korean ends the mock
    _s.reconfigure(encoding="utf-8")

LOCK = threading.Lock()
BG = {}       # F5: commands left running: item id -> (turn, item)
ACTIVE = {}   # a "steady" turn running in a thread: its id; turn/steer goes into it
STEERS = []
LIMITED = []
STOPPED = set()   # turns asked to stop (turn/interrupt): a steady one ends "interrupted", saying nothing
MAIN = "th-main-" + uuid.uuid4().hex[:6]
import os
if os.environ.get("YCODE_DATA_DIR") and os.environ.get("YCODE_PROBE_RUN"):   # the catalog's probe (catalog.c): counted apart
    with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-codex-probes"), "a") as f: f.write("probe\n")
elif os.environ.get("YCODE_DATA_DIR"):   # each start: a provider's options and whether its key came (compared, never written)
    with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-codex-starts"), "a") as f:
        f.write(" ".join(a for a in sys.argv[1:] if a.startswith("model_provider")) + " key=" +
                ("1" if os.environ.get("YCODE_PROVIDER_KEY") and os.environ.get("YCODE_PROVIDER_KEY") == os.environ.get("YCODE_TEST_KEY") else "0") + "\n")
MODELS = [
    {"id": "mock-codex", "model": "mock-codex", "displayName": "Mock Codex", "isDefault": True,
     "supportedReasoningEfforts": [{"reasoningEffort": "low"}, {"reasoningEffort": "medium"}], "defaultReasoningEffort": "low"},
]

def send(obj):
    with LOCK:
        sys.stdout.write(json.dumps(obj) + "\n")
        sys.stdout.flush()

def note(method, params):
    send({"method": method, "params": params})

def delta(thread, turn, item, text):
    note("item/agentMessage/delta", {"threadId": thread, "turnId": turn, "itemId": item, "delta": text})

def item(thread, turn, it, done):
    note("item/completed" if done else "item/started", {"threadId": thread, "turnId": turn, "item": it,
                                                         ("completedAtMs" if done else "startedAtMs"): int(time.time() * 1000)})

def snapshot(primary, sparse=False):   # a RateLimitSnapshot; sparse: the primary window only (codex's rolling updates)
    rl = {"limitId": "codex",
          "primary": {"usedPercent": primary, "windowDurationMins": 300, "resetsAt": int(time.time()) + (2 if primary >= 100 else 3600)}}
    if not sparse: rl["secondary"] = {"usedPercent": 81, "windowDurationMins": 10080, "resetsAt": int(time.time()) + 86400}
    return rl

def limits(primary, sparse=False):
    note("account/rateLimits/updated", {"rateLimits": snapshot(primary, sparse)})

STARTED = {}   # thread/start's parameters
MCP = {}   # the MCP servers thread/start gave (batch 8 step 5)
ANSWERS = {}   # our requests (request_user_input): its result, by id, and its event
SKILLS_CFG, ROOTS = [], []   # the skills it turned off, its extra roots (J32, J33)

NAME_FILE = os.path.join(os.environ.get("YCODE_DATA_DIR", "/tmp"), "mock-codex-name")   # the thread's name, kept for a resume
def set_name(name):   # as 0.172: thread/name/updated after each change
    with open(NAME_FILE, "w", encoding="utf-8") as f: f.write(name)
    note("thread/name/updated", {"threadId": MAIN, "threadName": name})

def turn(text, tid=None):
    if text.startswith("Another agent sent you to find something out."):   # plan 26 (LOOK): how it was started written down, a short answer
        import re
        q = text.split("The question:\n", 1)[1].split("\n\nHow to answer", 1)[0]
        if os.environ.get("YCODE_DATA_DIR"):
            with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-errands"), "a", encoding="utf-8") as f:
                f.write(json.dumps({"cli": "codex", "start": STARTED, "argv": sys.argv[1:], "cwd": os.getcwd().replace(os.sep, "/"), "question": q.splitlines()[0]}) + "\n")
        def run():
            note("turn/started", {"threadId": MAIN, "turn": {"id": tid}})
            c = {"type": "commandExecution", "id": "e-" + uuid.uuid4().hex[:6], "command": "cat src/main.c", "status": "inProgress"}
            item(MAIN, tid, c, False)
            item(MAIN, tid, dict(c, status="completed", exitCode=0, aggregatedOutput="int main(void) { return 0; }"), True)
            m = re.search(r"MOCK-WAIT (\d+(?:\.\d+)?)", q)
            if m: time.sleep(float(m.group(1)))
            rq = 9000 + len(ANSWERS)   # (it is told never to ask: one that does all the same)
            ev = ANSWERS[rq] = [threading.Event(), None]
            send({"id": rq, "method": "item/commandExecution/requestApproval", "params": {"threadId": MAIN, "turnId": tid, "itemId": "cmd-1", "startedAtMs": 0, "command": "touch x", "cwd": "/tmp"}})
            ev[0].wait(20)
            said = "Found: src/main.c:1 has main. Asked: " + json.dumps(ev[1], sort_keys=True)
            mid = "msg-" + uuid.uuid4().hex[:6]
            delta(MAIN, tid, mid, said)
            item(MAIN, tid, {"type": "agentMessage", "id": mid, "text": said}, True)
            note("turn/completed", {"threadId": MAIN, "turn": {"id": tid, "status": "completed"}})
        threading.Thread(target=run, daemon=True).start()
        return tid
    tid = tid or "turn-" + uuid.uuid4().hex[:6]
    if text.startswith("name yourself "): set_name(text[len("name yourself "):])   # renamed in codex itself
    if "limit" in text and not LIMITED:   # the usage limit hit, reset in 2 s: the turn fails with usageLimitExceeded
        LIMITED.append(1)
        note("turn/started", {"threadId": MAIN, "turn": {"id": tid}})
        limits(100)
        note("turn/completed", {"threadId": MAIN, "turn": {"id": tid, "status": "failed",
             "error": {"message": "You've hit your usage limit.", "codexErrorInfo": "usageLimitExceeded"}}})
        return tid
    limits(42, sparse=True)   # the weekly 81% comes from account/rateLimits/read and stays (F11: merged, not replaced)
    if "questions" in text:   # request_user_input (plan mode) as codex asks: a choice with one's own allowed, then a secret typed
        def run():
            note("turn/started", {"threadId": MAIN, "turn": {"id": tid}})
            rq = 9000 + len(ANSWERS)
            ev = ANSWERS[rq] = [threading.Event(), None]
            send({"id": rq, "method": "item/tool/requestUserInput", "params": {"threadId": MAIN, "turnId": tid, "itemId": "ui-1", "questions": [
                {"id": "place", "header": "Place", "question": "Where should the key file go?", "isOther": True, "isSecret": False,
                 "options": [{"label": "Secrets file", "description": "A YAML file."}, {"label": "Environment", "description": "A variable."}]},
                {"id": "token", "header": "Token", "question": "Paste the token", "isOther": True, "isSecret": True, "options": None}]}})
            ev[0].wait(120)
            m = "msg-" + uuid.uuid4().hex[:6]
            said = "answers: " + json.dumps((ev[1] or {}).get("answers", {}), sort_keys=True)
            delta(MAIN, tid, m, said)
            item(MAIN, tid, {"type": "agentMessage", "id": m, "text": said}, True)
            ACTIVE.clear()
            note("turn/completed", {"threadId": MAIN, "turn": {"id": tid, "status": "completed"}})
        ACTIVE["id"] = tid
        threading.Thread(target=run, daemon=True).start()
        return tid
    if "ask permissions" in text:   # 12-17: more than the sandbox gives (request_permissions: the network and a folder to
        def run():                  # write), then a command its network rules stopped (the host named); says what it got
            note("turn/started", {"threadId": MAIN, "turn": {"id": tid}})
            got = []
            asks = [("item/permissions/requestApproval", {"threadId": MAIN, "turnId": tid, "itemId": "perm-1", "cwd": "/tmp", "startedAtMs": 0,
                       "reason": "Needs the registry and its cache",
                       "permissions": {"network": {"enabled": True}, "fileSystem": {"entries": [{"access": "write", "path": {"type": "path", "path": "/tmp/mock-cache"}}]}}}),
                    ("item/commandExecution/requestApproval", {"threadId": MAIN, "turnId": tid, "itemId": "cmd-1", "startedAtMs": 0,
                       "command": "curl -sS https://example.com", "cwd": "/tmp", "networkApprovalContext": {"host": "example.com", "protocol": "https"}})]
            for method, params in asks:
                rq = 9000 + len(ANSWERS)
                ev = ANSWERS[rq] = [threading.Event(), None]
                send({"id": rq, "method": method, "params": params})
                ev[0].wait(120)
                got.append(json.dumps(ev[1], sort_keys=True))
            m = "msg-" + uuid.uuid4().hex[:6]
            said = "granted: " + " | ".join(got)
            delta(MAIN, tid, m, said)
            item(MAIN, tid, {"type": "agentMessage", "id": m, "text": said}, True)
            ACTIVE.clear()
            note("turn/completed", {"threadId": MAIN, "turn": {"id": tid, "status": "completed"}})
        ACTIVE["id"] = tid
        threading.Thread(target=run, daemon=True).start()
        return tid
    if "ask to call" in text:   # plan 25: the question before a server's tool is called (0.178: _meta says the call): one of
        def run():              # ycode's own, then another server's; says what it got
            note("turn/started", {"threadId": MAIN, "turn": {"id": tid}})
            got = []
            for server, tool, params in (("ycode", "start_thread", {"task": "Fix the parser:\n\n- the crash on an empty file", "agent": "mock-claude", "mode": "plan", "priority": "high"}),
                                         ("linear", "create_issue", {"title": "The parser crashes", "team": "core"})):
                rq = 9000 + len(ANSWERS)
                ev = ANSWERS[rq] = [threading.Event(), None]
                send({"id": rq, "method": "mcpServer/elicitation/request", "params": {"threadId": MAIN, "turnId": tid, "serverName": server, "mode": "form",
                      "message": "Allow the %s MCP server to run tool \"%s\"?" % (server, tool), "requestedSchema": {"type": "object", "properties": {}},
                      "_meta": {"codex_approval_kind": "mcp_tool_call", "tool_name": tool, "tool_description": "", "tool_params": params}}})
                ev[0].wait(120)
                got.append((ev[1] or {}).get("action", "-"))
            m = "msg-" + uuid.uuid4().hex[:6]
            said = "calls: " + " ".join(got)
            delta(MAIN, tid, m, said)
            item(MAIN, tid, {"type": "agentMessage", "id": m, "text": said}, True)
            ACTIVE.clear()
            note("turn/completed", {"threadId": MAIN, "turn": {"id": tid, "status": "completed"}})
        ACTIVE["id"] = tid
        threading.Thread(target=run, daemon=True).start()
        return tid
    if "steady" in text:   # a turn that takes a while, in a thread: turn/steer meanwhile goes into it
        def run():
            note("turn/started", {"threadId": MAIN, "turn": {"id": tid}})
            for _ in range(25):
                time.sleep(0.1)
                if tid in STOPPED:
                    ACTIVE.clear()
                    note("turn/completed", {"threadId": MAIN, "turn": {"id": tid, "status": "interrupted"}})
                    return
            m = "msg-" + uuid.uuid4().hex[:6]
            said = "first" + "".join(" / " + s for s in STEERS)
            del STEERS[:]
            delta(MAIN, tid, m, said)
            item(MAIN, tid, {"type": "agentMessage", "id": m, "text": said}, True)
            ACTIVE.clear()
            note("turn/completed", {"threadId": MAIN, "turn": {"id": tid, "status": "completed"}})
        ACTIVE["id"] = tid
        threading.Thread(target=run, daemon=True).start()
        return tid
    note("turn/started", {"threadId": MAIN, "turn": {"id": tid}})
    m = "msg-" + uuid.uuid4().hex[:6]
    if "subagents" in text:
        subs = []
        for k, what in enumerate(("the runtime", "the plugins")):
            sid, sub = "spawn-%d" % k, "th-sub-%d-" % k + uuid.uuid4().hex[:4]
            if k == 0:
                spawn = {"type": "collabAgentToolCall", "id": sid, "tool": "spawnAgent", "prompt": "Check " + what,
                         "senderThreadId": MAIN, "receiverThreadIds": [], "agentsStates": {}, "status": "inProgress"}
                item(MAIN, tid, spawn, False)
                spawn = dict(spawn, receiverThreadIds=[sub], agentsStates={sub: {"status": "running"}}, status="completed")
                item(MAIN, tid, spawn, True)
            else:
                act = {"type": "subAgentActivity", "model": "mock-codex", "reasoningEffort": "low", "id": "call_" + sid, "kind": "started",
                       "agentThreadId": sub, "agentPath": "/root/check_plugins"}
                item(MAIN, tid, act, False)
                item(MAIN, tid, act, True)
            subs.append((sub, what))
        delta(MAIN, tid, m, "I split it ")
        for n, (sub, what) in enumerate(subs):   # the sub-agents speak and work between the main agent's words
            st = "t-" + sub
            note("turn/started", {"threadId": sub, "turn": {"id": st}})
            delta(sub, st, "m-" + sub, "I own " + what)
            delta(MAIN, tid, m, ["into ", "two lines. "][n])
            cmd = {"type": "commandExecution", "id": "c-" + sub, "command": "/bin/zsh -lc 'cat README.md'",
                   "commandActions": [{"type": "read", "command": "cat README.md", "name": "README.md", "path": "README.md"}], "status": "inProgress"}
            item(sub, st, cmd, False)
            item(sub, st, dict(cmd, status="completed", aggregatedOutput="# demo\n"), True)
            note("thread/tokenUsage/updated", {"threadId": sub, "turnId": st, "tokenUsage": {
                "last": {"totalTokens": 99999, "inputTokens": 99000, "cachedInputTokens": 0, "outputTokens": 999, "reasoningOutputTokens": 0},
                "total": {"totalTokens": 99999, "inputTokens": 99000, "cachedInputTokens": 0, "outputTokens": 999, "reasoningOutputTokens": 0},
                "modelContextWindow": 100000}})
            item(sub, st, {"type": "agentMessage", "id": "m-" + sub, "text": "I own " + what + ": fine."}, True)
            note("turn/completed", {"threadId": sub, "turn": {"id": st, "status": "completed"}})
            if n == 1:   # the newer way also says it in the main thread
                act = {"type": "subAgentActivity", "model": None, "reasoningEffort": None, "id": "subagent-completed-" + sub, "kind": "completed",
                       "agentThreadId": sub, "agentPath": "/root/check_plugins"}
                item(MAIN, tid, act, False)
                item(MAIN, tid, act, True)
        delta(MAIN, tid, m, "Done.")
        item(MAIN, tid, {"type": "agentMessage", "id": m, "text": "I split it into two lines. Done."}, True)
    elif "bgagent" in text:   # G11: a sub-agent still working when the main turn ends; 2.5 s later it ends, and the
        # app-server begins a turn of the main thread by itself (turn/started with no turn/start of ours)
        sid, sub = "spawn-bg", "th-bgsub-" + uuid.uuid4().hex[:4]
        spawn = {"type": "collabAgentToolCall", "id": sid, "tool": "spawnAgent", "prompt": "Write the docs",
                 "senderThreadId": MAIN, "receiverThreadIds": [], "agentsStates": {}, "status": "inProgress"}
        item(MAIN, tid, spawn, False)
        item(MAIN, tid, dict(spawn, receiverThreadIds=[sub], agentsStates={sub: {"status": "running"}}, status="completed"), True)
        delta(MAIN, tid, m, "It runs on.")
        item(MAIN, tid, {"type": "agentMessage", "id": m, "text": "It runs on."}, True)
        def later():
            time.sleep(2.5)
            st = "t-" + sub
            note("turn/started", {"threadId": sub, "turn": {"id": st}})
            item(sub, st, {"type": "agentMessage", "id": "m-" + sub, "text": "The docs are written."}, True)
            note("turn/completed", {"threadId": sub, "turn": {"id": st, "status": "completed"}})
            ut, um = "turn-" + uuid.uuid4().hex[:6], "msg-" + uuid.uuid4().hex[:6]
            note("turn/started", {"threadId": MAIN, "turn": {"id": ut}})
            delta(MAIN, ut, um, "The sub-agent ")
            time.sleep(1.0)   # (long enough for the window to see it running)
            delta(MAIN, ut, um, "finished.")
            item(MAIN, ut, {"type": "agentMessage", "id": um, "text": "The sub-agent finished."}, True)
            note("turn/completed", {"threadId": MAIN, "turn": {"id": ut, "status": "completed"}})
        threading.Thread(target=later, daemon=True).start()
    elif "stream output" in text:   # a command printing as it runs: its output as deltas, then whole at its end
        cmd = {"type": "commandExecution", "id": "so-" + tid, "command": "/bin/zsh -lc 'make'", "cwd": "/w", "commandActions": [], "status": "inProgress"}
        item(MAIN, tid, cmd, False)
        lines = []
        for k in range(30):
            line = "step %02d of 30\n" % (k + 1)
            lines.append(line)
            note("item/commandExecution/outputDelta", {"threadId": MAIN, "turnId": tid, "itemId": cmd["id"], "delta": line})
            time.sleep(0.1)
        done = dict(cmd, status="completed", aggregatedOutput="".join(lines), exitCode=0, durationMs=3000)
        item(MAIN, tid, done, True)
        delta(MAIN, tid, m, "Built it.")
        item(MAIN, tid, {"type": "agentMessage", "id": m, "text": "Built it."}, True)
    elif "background" in text:   # F5: a command left running past the turn, until thread/backgroundTerminals/terminate
        cmd = {"type": "commandExecution", "id": "bgc-1", "command": "/bin/zsh -lc 'sleep 600'", "commandActions": [], "status": "inProgress"}
        item(MAIN, tid, cmd, False)
        BG["bgc-1"] = (tid, cmd)
        delta(MAIN, tid, m, "Started it.")
        item(MAIN, tid, {"type": "agentMessage", "id": m, "text": "Started it."}, True)
    elif "list skill settings" in text:   # batch 8 J32, J33: config.skills.config, skills/extraRoots/set
        off = sorted(os.path.basename(os.path.dirname(c["path"])) for c in SKILLS_CFG if c.get("enabled") is False)
        said = "skills off: %s roots: %s" % (",".join(off) or "-", ",".join(os.path.basename(os.path.dirname(r)) for r in ROOTS) or "-")
        delta(MAIN, tid, m, said)
        item(MAIN, tid, {"type": "agentMessage", "id": m, "text": said}, True)
    elif "list mcp servers" in text:   # batch 8 step 5: thread/start's config.mcp_servers, variables expanded or not
        parts = []
        for name in sorted(MCP):
            if MCP[name].get("enabled") is False: parts.append(name + "(off)"); continue
            env = MCP[name].get("env", {})
            parts.append("%s(%s)" % (name, "expanded" if env and all("${" not in v for v in env.values()) else "raw" if env else "noenv"))
        cfg = STARTED.get("config") or {}
        if (cfg.get("features") or {}).get("apps") is False: parts.append("codex_apps(off)")
        parts += ["%s(off)" % n for p in (cfg.get("plugins") or {}).values() for n, c in (p.get("mcp_servers") or {}).items() if c.get("enabled") is False]
        said = "mcp servers: " + " ".join(parts)
        delta(MAIN, tid, m, said)
        item(MAIN, tid, {"type": "agentMessage", "id": m, "text": said}, True)
    elif text.startswith("skill:"):   # a skill sent as its own input: said back
        _, name, rest = text.split(":", 2)
        said = "Used the skill %s: %s" % (name, rest)
        delta(MAIN, tid, m, said)
        item(MAIN, tid, {"type": "agentMessage", "id": m, "text": said}, True)
    else:
        delta(MAIN, tid, m, "Done.")
        item(MAIN, tid, {"type": "agentMessage", "id": m, "text": "Done."}, True)
    note("thread/tokenUsage/updated", {"threadId": MAIN, "turnId": tid, "tokenUsage": {
        "last": {"totalTokens": 2000, "inputTokens": 1800, "cachedInputTokens": 1500, "outputTokens": 200, "reasoningOutputTokens": 0},
        "total": {"totalTokens": 2000, "inputTokens": 1800, "cachedInputTokens": 1500, "outputTokens": 200, "reasoningOutputTokens": 0},
        "modelContextWindow": 100000}})
    note("turn/completed", {"threadId": MAIN, "turn": {"id": tid, "status": "completed"}})
    return tid

for line in sys.stdin:
    try:
        msg = json.loads(line)
    except ValueError:
        continue
    method, rid = msg.get("method"), msg.get("id")
    if rid is None:   # a notification ("initialized")
        continue
    if method is None:   # the answer to one of ours (request_user_input)
        ev = ANSWERS.get(rid)
        if ev: ev[1] = msg.get("result"); ev[0].set()
        continue
    if method == "initialize":
        send({"id": rid, "result": {"userAgent": "mock-codex"}})
    elif method in ("thread/start", "thread/resume"):
        STARTED.clear(); STARTED.update(msg.get("params") or {})
        odd = [n for n, c in (((msg.get("params") or {}).get("config") or {}).get("mcp_servers") or {}).items() if not (c.get("command") or c.get("url") or n in ("node_repl", "pencil"))]
        if odd:   # as codex 0.178 answers a server with no transport: one its config.toml does not have
            send({"id": rid, "error": {"code": -32600, "message": "failed to load configuration: invalid transport\nin `mcp_servers.%s`\n" % odd[0]}})
            continue
        MCP.clear(); MCP.update(((msg.get("params") or {}).get("config") or {}).get("mcp_servers") or {})
        SKILLS_CFG[:] = (((msg.get("params") or {}).get("config") or {}).get("skills") or {}).get("config") or []
        if os.environ.get("YCODE_DATA_DIR"):   # the model it was asked to use (a provider's)
            with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-codex-starts"), "a") as f:
                f.write("model=" + str((msg.get("params") or {}).get("model")) +   # J59: the mode it was given, and a resume
                        " approval=" + str((msg.get("params") or {}).get("approvalPolicy")) + " sandbox=" + str((msg.get("params") or {}).get("sandbox")) + (" resume" if method == "thread/resume" else "") + "\n")
        if method == "thread/start" and os.path.exists(NAME_FILE): os.remove(NAME_FILE)   # a new thread has no name
        name = open(NAME_FILE, encoding="utf-8").read() if method == "thread/resume" and os.path.exists(NAME_FILE) else None
        send({"id": rid, "result": {"thread": {"id": MAIN, "name": name}, "model": (msg.get("params") or {}).get("model") or "mock-codex", "reasoningEffort": "low",
                                    "approvalPolicy": "never", "sandbox": {"type": "workspaceWrite"}}})
        for name in MCP:   # J42: each server given started, as codex 0.172 reports it
            note("mcpServer/startupStatus/updated", {"threadId": MAIN, "name": name, "environmentId": None, "status": "ready", "error": None, "failureReason": None})
    elif method == "mcpServerStatus/list":   # J44: its own servers (the global ones), as codex 0.178 lists them: the connectors' and a plugin's too
        own = [{"name": "node_repl", "pluginId": None}, {"name": "pencil", "pluginId": None}]
        if "features.apps=false" not in sys.argv: own.append({"name": "codex_apps", "pluginId": None})
        if "features.plugins=false" not in sys.argv: own.append({"name": "cua_repl", "pluginId": "computer-use@mock"})
        send({"id": rid, "result": {"data": own, "nextCursor": None}})
    elif method == "skills/extraRoots/set":
        ROOTS[:] = (msg.get("params") or {}).get("extraRoots") or []
        send({"id": rid, "result": {}})
    elif method == "account/read":   # its login in a file of CODEX_HOME's (else the data dir's)
        st = os.path.join(os.environ.get("CODEX_HOME") or os.environ.get("YCODE_DATA_DIR") or ".", "mock-codex-auth.json")
        acc = json.load(open(st)) if os.path.exists(st) else None
        send({"id": rid, "result": {"account": acc, "requiresOpenaiAuth": True}})
    elif method == "account/login/start":
        p = msg.get("params") or {}
        st = os.path.join(os.environ.get("CODEX_HOME") or os.environ.get("YCODE_DATA_DIR") or ".", "mock-codex-auth.json")
        if p.get("type") == "apiKey":
            with open(st, "w") as f: json.dump({"type": "apiKey"}, f)
            send({"id": rid, "result": {"type": "apiKey"}})
        else:
            home = os.environ.get("CODEX_HOME") or os.environ.get("YCODE_DATA_DIR") or "."
            if p.get("type") == "chatgpt" and os.path.exists(os.path.join(home, "manual")):
                # as codex does it: a local server the sign-in page redirects to (/auth/callback?code=...); here only
                # the address pasted into ycode reaches it, and "good" is the code that signs in
                import http.server
                class CB(http.server.BaseHTTPRequestHandler):
                    def do_GET(self):
                        ok = self.path.startswith("/auth/callback") and "code=good" in self.path
                        if ok:
                            with open(st, "w") as f: json.dump({"type": "chatgpt", "email": "manual@example.com", "planType": "pro"}, f)
                        self.send_response(200 if ok else 400); self.end_headers(); self.wfile.write(b"done" if ok else b"bad code")
                        if ok: note("account/login/completed", {"loginId": "L1", "success": True, "error": None})
                    def log_message(self, *a): pass
                srv = http.server.HTTPServer(("127.0.0.1", 0), CB)
                threading.Thread(target=srv.serve_forever, daemon=True).start()
                port = srv.server_address[1]
                send({"id": rid, "result": {"type": "chatgpt", "loginId": "L1",
                                            "authUrl": "https://example.test/codex-auth?redirect_uri=http%%3A%%2F%%2Flocalhost%%3A%d%%2Fauth%%2Fcallback" % port}})
                continue
            if p.get("type") == "chatgptDeviceCode":
                send({"id": rid, "result": {"type": "chatgptDeviceCode", "loginId": "L1", "userCode": "ABCD-1234", "verificationUrl": "https://example.test/device"}})
            else:
                send({"id": rid, "result": {"type": "chatgpt", "loginId": "L1", "authUrl": "https://example.test/codex-auth"}})
            def done():   # the person finishes in the browser a moment later
                time.sleep(0.8)
                with open(st, "w") as f: json.dump({"type": "chatgpt", "email": "mock@example.com", "planType": "plus"}, f)
                note("account/login/completed", {"loginId": "L1", "success": True, "error": None})
            threading.Thread(target=done, daemon=True).start()
    elif method == "account/logout":
        st = os.path.join(os.environ.get("CODEX_HOME") or os.environ.get("YCODE_DATA_DIR") or ".", "mock-codex-auth.json")
        if os.path.exists(st): os.remove(st)
        send({"id": rid, "result": {}})
    elif method == "account/login/cancel":
        send({"id": rid, "result": {"status": "canceled"}})
    elif method == "model/list":
        send({"id": rid, "result": {"data": MODELS}})
    elif method == "config/read":   # its config.toml's defaults (the catalog's probe reads them): none set here
        send({"id": rid, "result": {"config": {}}})
    elif method == "mcpServer/oauth/login":   # J45: a login page to open; the login reported done a moment later (as codex does once the browser's part is done)
        name = (msg.get("params") or {}).get("name", "")
        send({"id": rid, "result": {"authorizationUrl": "https://example.com/oauth/authorize?server=" + name, "loginId": "l1"}})
        time.sleep(1.5)
        note("mcpServer/oauthLogin/completed", {"name": name, "success": True, "loginId": "l1"})
    elif method == "account/rateLimits/read":   # F11: the whole snapshot, asked when the thread opens
        if os.environ.get("YCODE_QUOTA_RUN") == "1" and os.environ.get("MOCK_CLI_QUOTA") != "1":   # batch 13: ycode's own question,
            send({"id": rid, "error": {"code": -32600, "message": "chatgpt authentication required to read rate limits"}})   # outside the quota test
        else:
            rl = snapshot(12)
            rl["planType"] = "plus"
            send({"id": rid, "result": {"rateLimits": rl}})
    elif method == "turn/steer":   # into the running turn when its id is the one expected, else refused (as codex 0.172)
        p = msg.get("params", {})
        if ACTIVE.get("id") and ACTIVE["id"] == p.get("expectedTurnId"):
            STEERS.append(" ".join(x.get("text", "") for x in p.get("input", []) if isinstance(x, dict) and x.get("type") == "text"))
            send({"id": rid, "result": {"turnId": ACTIVE["id"]}})
        else:
            send({"id": rid, "error": {"code": -32600, "message": "no active turn to steer"}})
    elif method == "skills/list":
        send({"id": rid, "result": {"data": [{"cwd": ".", "skills": [
            {"name": "mock-skill", "description": "A skill for the tests", "path": "/tmp/mock-skill/SKILL.md", "scope": "user", "enabled": True, "pluginId": None},
            {"name": "off-skill", "description": "Switched off", "path": "/tmp/off/SKILL.md", "scope": "user", "enabled": False}]}]}})
    elif method == "thread/compact/start":   # its own turn: a contextCompaction item, the usage after it (captured 2026-11-27)
        send({"id": rid, "result": {}})
        ct = "turn-c-" + uuid.uuid4().hex[:6]
        note("turn/started", {"threadId": MAIN, "turn": {"id": ct}})
        cid = "cc-" + uuid.uuid4().hex[:6]
        item(MAIN, ct, {"type": "contextCompaction", "id": cid}, False)
        note("thread/tokenUsage/updated", {"threadId": MAIN, "turnId": ct, "tokenUsage": {
            "last": {"totalTokens": 500, "inputTokens": 450, "cachedInputTokens": 0, "outputTokens": 50, "reasoningOutputTokens": 0},
            "total": {"totalTokens": 2500, "inputTokens": 2250, "cachedInputTokens": 0, "outputTokens": 250, "reasoningOutputTokens": 0},
            "modelContextWindow": 100000}})
        item(MAIN, ct, {"type": "contextCompaction", "id": cid}, True)
        note("turn/completed", {"threadId": MAIN, "turn": {"id": ct, "status": "completed"}})
    elif method == "thread/backgroundTerminals/list":   # F5 (experimental API)
        send({"id": rid, "result": {"data": [{"itemId": k, "processId": "proc-" + k, "command": v[1]["command"], "cwd": "/"} for k, v in BG.items()],
                                    "nextCursor": None}})
    elif method == "thread/backgroundTerminals/terminate":
        k = msg.get("params", {}).get("processId", "")[5:]
        send({"id": rid, "result": {}})
        if k in BG:
            tid0, cmd = BG.pop(k)
            item(MAIN, tid0, dict(cmd, status="failed", exitCode=143, aggregatedOutput=""), True)
    elif method == "turn/interrupt":
        STOPPED.add(msg.get("params", {}).get("turnId"))
        send({"id": rid, "result": {}})
    elif method == "thread/name/set":   # ycode's rename: kept, said back; what came written down for the test
        if os.environ.get("YCODE_DATA_DIR"):
            with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-codex-renames"), "a", encoding="utf-8") as f: f.write((msg.get("params") or {}).get("name", "") + "\n")
        send({"id": rid, "result": {}})
        set_name((msg.get("params") or {}).get("name", ""))
    elif method == "thread/revert":   # SC1: answered, or as the data folder's mock-codex-revert says: "exit" (it ends instead), "never" (no answer)
        how = os.path.join(os.environ.get("YCODE_DATA_DIR") or "/nonexistent", "mock-codex-revert")
        how = open(how).read().strip() if os.path.exists(how) else ""
        if how == "exit": os._exit(3)
        if how != "never": send({"id": rid, "result": {}})
    elif method == "thread/inject_items" and os.environ.get("YCODE_DATA_DIR"):   # as 0.178: into the thread, the model sees them (written down). The data folder's mock-codex-old: one from
        if os.path.exists(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-codex-old")):   # before it had that
            send({"id": rid, "error": {"code": -32600, "message": "Invalid request: unknown variant `thread/inject_items`"}})
            continue
        with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-codex-injected"), "a", encoding="utf-8") as f:
            for it in (msg.get("params") or {}).get("items") or []: f.write("%s: %s\n" % (it.get("role"), "".join(c.get("text", "") for c in it.get("content") or [])))
        send({"id": rid, "result": {}})
    elif method == "turn/start":
        if not msg.get("params", {}).get("threadId"):   # (as codex says it)
            send({"id": rid, "error": {"code": -32600, "message": "Invalid request: missing field `threadId`"}})
            continue
        inp = msg.get("params", {}).get("input", [])
        text = " ".join(x.get("text", "") for x in inp if isinstance(x, dict) and x.get("type") == "text")
        skills = [x.get("name") for x in inp if isinstance(x, dict) and x.get("type") == "skill"]
        if skills: text = "skill:%s:%s" % (skills[0], text)
        if os.environ.get("YCODE_DATA_DIR"):   # the message, as it came
            with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-codex-prompt.txt"), "w", encoding="utf-8") as f: f.write(text)
        tid = "turn-" + uuid.uuid4().hex[:6]   # the turn's id in the answer, as codex gives it
        send({"id": rid, "result": {"turn": {"id": tid, "status": "inProgress"}}})
        turn(text, tid)
    else:
        send({"id": rid, "result": {}})
