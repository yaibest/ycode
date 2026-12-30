#!/usr/bin/env python3
"""A scripted stand-in for Claude Code's stream-json control protocol (the flags drv_claude.c passes are
taken and ignored), so the Claude driver is tested without a model. Shapes follow Claude Code 2.1.319
as captured on 2026-11-27 (research/ycode-对话页优化设计.html 11).

A message with "subagent" in it: an Agent tool call whose sub-agent reads a file and runs a command
(its messages carry parent_tool_use_id), then hands its report back. Any other message: a short answer."""
import json, sys, threading, time, uuid
for _s in (sys.stdin, sys.stdout, sys.stderr):   # Windows: the console code page (936) otherwise, and a prompt in Korean ends the mock
    _s.reconfigure(encoding="utf-8")

SESSION = "mock-claude-" + uuid.uuid4().hex[:8]
import os
if os.environ.get("YCODE_TEXT_RUN"):   # a text job (core/agent/textjob.c: a translation): its flags kept, the text in <text> streamed
    # back as "[lang] text" in pieces; MOCK-FAIL in it: an error result; MOCK-SLOW: slow pieces (to be stopped)
    if os.environ.get("YCODE_DATA_DIR"):
        with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-claude-text"), "a", encoding="utf-8") as f:
            f.write(json.dumps({"argv": sys.argv[1:], "cwd": os.getcwd().replace(os.sep, "/")}) + "\n")   # (with /: Windows' C:\\...)
    msg = json.loads(sys.stdin.readline() or "{}").get("message", {}).get("content", "")
    import re
    if "<repository>" in msg:   # a project's intro (core/agent/intro.c): what its README says after its title; MOCK-ODD in it: no intro the first time
        said = (re.search(r"== README\.md ==\n#[^\n]*\n+(?:\[[^\n]*\n+)?([^\n]*)", msg) or [None, "nothing"])[1]
        odd = os.path.join(os.environ.get("YCODE_DATA_DIR", "."), "mock-intro-odd")
        if "MOCK-ODD" in said and not os.path.exists(odd):
            open(odd, "w").close()
            out = "I looked at it and it seems fine."
        else:
            out = f"WHAT: Mock: {said}\nPARTS: src/main.c, where it begins\nOFFERS: api/none.yaml and lib/nowhere.c\nNEEDS: none\nRUN: `make`\nNOT: the pictures (in the site)"
        bad = "MOCK-FAIL" in said
        time.sleep(0.3)
        sys.stdout.write(json.dumps({"type": "result", "subtype": "success", "is_error": bad, "result": "mock failure" if bad else out, "usage": {"input_tokens": 10, "output_tokens": 5}}) + "\n")
        sys.stdout.flush()
        sys.exit(0)
    m = re.search(r"<text>\n(.*)\n</text>", msg, re.S)
    lang = re.search(r"\(([A-Za-z-]+)\)\.", msg) or re.search(r"into ([A-Za-z-]+)\.", msg)
    inner = m.group(1) if m else ""
    def piece(t):
        sys.stdout.write(json.dumps({"type": "stream_event", "event": {"type": "content_block_delta", "index": 0,
                                     "delta": {"type": "text_delta", "text": t}}}) + "\n")
        sys.stdout.flush()
    if "MOCK-FAIL" in inner:
        sys.stdout.write(json.dumps({"type": "result", "subtype": "success", "is_error": True, "result": "mock failure"}) + "\n")
        sys.stdout.flush()
        sys.exit(0)
    out = "[" + (lang.group(1) if lang else "?") + "] " + inner
    slow = "MOCK-SLOW" in inner
    n = 12 if slow else 3
    step = max(1, (len(out) + n - 1) // n)
    for i in range(0, len(out), step):
        piece(out[i:i + step])
        time.sleep(0.6 if slow else 0.12)
    sys.stdout.write(json.dumps({"type": "result", "subtype": "success", "is_error": False, "result": out,
                                 "usage": {"input_tokens": 10, "output_tokens": 5}}) + "\n")
    sys.stdout.flush()
    sys.exit(0)
if len(sys.argv) > 1 and "auth" in sys.argv[1:3]:   # claude auth status / login / logout, as 2.1.319 does them (its login state in a file)
    home = os.environ.get("CLAUDE_CONFIG_DIR") or os.environ.get("YCODE_DATA_DIR") or "."
    state = os.path.join(home, "mock-auth.json")
    cmd = sys.argv[sys.argv.index("auth") + 1] if sys.argv.index("auth") + 1 < len(sys.argv) else ""
    if cmd == "status":
        inn = os.path.exists(state)
        print(json.dumps({"loggedIn": inn, "authMethod": "claude.ai" if inn else "none", "email": "mock@example.com" if inn else None,
                          "subscriptionType": "max" if inn else None, "configDirectory": home}))
        sys.exit(0)
    if cmd == "login":
        print("Opening browser to sign in\u2026")
        print("If the browser didn't open, visit: https://example.test/oauth/authorize?code=true&state=mock")
        sys.stdout.write("Paste code here if prompted > ")
        sys.stdout.flush()
        code = sys.stdin.readline().strip()
        if code == "good-code":
            with open(state, "w") as f: f.write("{}")
            print("Login successful.")
            sys.exit(0)
        print("OAuth error: Invalid code")
        sys.exit(1)
    if cmd == "logout":
        if os.path.exists(state): os.remove(state)
        print("Successfully logged out from your Anthropic account.")
        sys.exit(0)
    sys.exit(2)
for a in sys.argv:   # resumed: the session it was given goes on under its id, as Claude Code's does
    if a.startswith("--resume="): SESSION = a[len("--resume="):]
MODEL_ARG = next((a[len("--model="):] for a in sys.argv if a.startswith("--model=")), "-")
def name_file():   # the session's name (a rename), kept for the next start as Claude Code keeps it in the transcript
    return os.path.join(os.environ.get("YCODE_DATA_DIR", "/tmp"), "mock-claude-name-" + SESSION)
def owner_stops():   # only with a mock-claude-accounts file (PROFILES): whose the session is, kept as it goes on
    d = os.environ.get("YCODE_DATA_DIR")
    if not d or not os.path.exists(os.path.join(d, "mock-claude-accounts")): return False
    f, me = os.path.join(d, "mock-claude-owner-" + SESSION), os.environ.get("CLAUDE_CONFIG_DIR", "-")
    was = open(f, encoding="utf-8").read() if os.path.exists(f) else me
    if was != me and not os.environ.get("CLAUDE_CODE_DISABLE_ACCOUNT_DIALOG"): return True
    with open(f, "w", encoding="utf-8") as o: o.write(me)
    return False
def cwd_file(): return os.path.join(os.environ.get("YCODE_DATA_DIR", "/tmp"), "mock-claude-cwd-" + SESSION)
def cwd():   # where the session works: its folder, or the worktree it went into (kept for a --resume, as 2.1.355 does)
    if not os.path.exists(cwd_file()): return os.getcwd()
    with open(cwd_file(), encoding="utf-8") as f: return f.read()
def set_name(title):   # as 2.1.319: session_title_changed after each rename
    with open(name_file(), "w", encoding="utf-8") as f: f.write(title)
    send({"type": "system", "subtype": "session_title_changed", "title": title, "session_id": SESSION})
def added():   # what this start adds to the system prompt (--append-system-prompt-file)
    at = next((i + 1 for i, a in enumerate(sys.argv) if a == "--append-system-prompt-file"), 0)
    if not 0 < at < len(sys.argv) or not os.path.exists(sys.argv[at]): return ""
    with open(sys.argv[at], encoding="utf-8") as f: return f.read()
ADDED = added()
# What the model of a session has of what it was told. Its system prompt is the one the session began with: Claude Code keeps that and gives it again at
# each --resume, whatever a later start adds, until the session is compacted (2.1.267 on; tried with 2.1.355 on 2026-12-27). And what was said since
def context_file(): return os.path.join(os.environ.get("YCODE_DATA_DIR", "/tmp"), "mock-claude-context-" + SESSION)
def context():
    if not os.path.exists(context_file()): return {"system": ADDED, "said": ""}
    with open(context_file(), encoding="utf-8") as f: return json.load(f)
def hears(text, compacted=False):   # a message comes; compacted: what was said before is gone, and the system prompt is this start's
    c = {"system": ADDED, "said": ""} if compacted else context()
    c["said"] += text.split("ycode ops:", 1)[0].split("memory ops:", 1)[0] + "\n"   # (not the words those ask after)
    with open(context_file() + ".tmp", "w", encoding="utf-8") as f: json.dump(c, f)
    os.replace(context_file() + ".tmp", context_file())
def told(words):   # which of them it was told: "1,0"
    c = context()
    return ",".join(str(int(w in c["system"] or w in c["said"])) for w in words)
EFFORT_ARG = next((a[len("--effort="):] for a in sys.argv if a.startswith("--effort=")), "-")
if os.environ.get("YCODE_DATA_DIR") and os.environ.get("YCODE_PROBE_RUN"):   # the catalog's probe (catalog.c): counted apart, and
    # it must not read the person's settings (their hooks would run): --setting-sources= with nothing
    with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-claude-probes"), "a") as f:
        f.write("probe settings=" + next((a[len("--setting-sources="):] or "none" for a in sys.argv if a.startswith("--setting-sources=")), "-") + "\n")
elif os.environ.get("YCODE_DATA_DIR"):   # each start: the hibernation test counts them, the profiles test reads where it ran
    with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-claude-starts"), "a") as f:
        f.write(SESSION + (" resume" if any(a.startswith("--resume") for a in sys.argv) else "") +
                " home=" + os.environ.get("CLAUDE_CONFIG_DIR", "-") + " model=" + MODEL_ARG +
                " token=" + ("1" if os.environ.get("MOCK_TOKEN") else "0") + " host=" + ("1" if os.environ.get("CLAUDECODE") else "0") +
                " url=" + os.environ.get("ANTHROPIC_BASE_URL", "-") +   # a provider's (its key compared, never written)
                " key=" + ("1" if os.environ.get("ANTHROPIC_AUTH_TOKEN") and os.environ.get("ANTHROPIC_AUTH_TOKEN") == os.environ.get("YCODE_TEST_KEY") else "0") +
                " haiku=" + os.environ.get("ANTHROPIC_DEFAULT_HAIKU_MODEL", "-") + " effort=" + EFFORT_ARG +
                " mode=" + next((a[len("--permission-mode="):] for a in sys.argv if a.startswith("--permission-mode=")), "-") + "\n")   # J59
MODELS = [
    {"value": "default", "resolvedModel": "mock-big", "displayName": "Default", "supportsEffort": True,
     "supportedEffortLevels": ["low", "medium", "high"]},
    {"value": "small", "resolvedModel": "mock-small", "displayName": "Small", "supportsEffort": False},
]
if os.environ.get("MOCK_CLAUDE_MODELS"):   # the website's demo (tools/site/demo-env.sh): the names a person would see (JSON, or a file of it)
    _m = os.environ["MOCK_CLAUDE_MODELS"]
    MODELS = json.loads(_m) if _m.lstrip().startswith("[") else json.load(open(_m, encoding="utf-8"))
DEFAULT_MODEL = MODELS[0].get("resolvedModel", "mock-big") if os.environ.get("MOCK_CLAUDE_MODELS") else "mock-big"   # what it says it runs
effort = "medium"

LOCK = threading.Lock()   # the background branch writes from a thread of its own
ACTIVE = threading.Event()   # a "steady" turn runs (in a thread): a user message now is steered into it
INTERRUPT = threading.Event()   # control_request interrupt: the steady turn ends as 2.1.319 ends a stopped one
STEERS = []
LIMITED = []   # "limit" was refused once: the next time it goes through
ANSWERS = {}   # a control request of ours (can_use_tool): its response, by request id, and its event

def send(obj):
    with LOCK:
        sys.stdout.write(json.dumps(obj) + "\n")
        sys.stdout.flush()

def control_answer(rid, response):
    send({"type": "control_response", "response": {"subtype": "success", "request_id": rid, "response": response}})

def assistant(content, parent=None):
    send({"type": "assistant", "uuid": uuid.uuid4().hex, "parent_tool_use_id": parent,
          "message": {"id": "msg_" + uuid.uuid4().hex[:8], "role": "assistant", "content": content}})

def say(text):   # the driver takes text from the stream (--include-partial-messages), as Claude Code sends it
    send({"type": "stream_event", "parent_tool_use_id": None,
          "event": {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": text}}})
    assistant([{"type": "text", "text": text}])

def tool_result(tool_id, text, parent=None, fields=None, error=False):   # fields: the CLI's own (tool_use_result)
    send({"type": "user", "parent_tool_use_id": parent, **({"tool_use_result": fields} if fields else {}),
          "message": {"role": "user", "content": [{"type": "tool_result", "tool_use_id": tool_id, "content": text, **({"is_error": True} if error else {})}]}})

NAMED = []   # the last message that named roles (J10)

def mcp_servers():   # every --mcp-config file's servers (ycode's own, its library's: batch 8 step 5)
    out = {}
    for i, a in enumerate(sys.argv):
        if a == "--mcp-config" and i + 1 < len(sys.argv):
            with open(sys.argv[i + 1]) as f: out.update(json.load(f).get("mcpServers", {}))
    return out

def mcp_config():   # ycode's MCP service as drv_claude passes it: --mcp-config <file>
    return mcp_servers().get("ycode")

def memory_ops(text):   # bot memory (docs/design/bot/memory.md): MEMORY.md written, ycode's memory tools called, in order
    import urllib.request
    ops = json.loads(text.split("memory ops:", 1)[1].strip().splitlines()[0])
    cfg = mcp_config()
    def call(name, args):
        if not cfg: return "mcp: none"
        body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": name, "arguments": args}}).encode()
        headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
        headers.update(cfg.get("headers", {}))
        req = urllib.request.Request(cfg["url"], data=body, headers=headers, method="POST")
        with urllib.request.urlopen(req, timeout=60) as r: res = json.loads(r.read() or b"{}")
        return res.get("result", {}).get("content", [{}])[0].get("text", "")
    out = []
    if cfg:
        body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}}).encode()
        headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
        headers.update(cfg.get("headers", {}))
        with urllib.request.urlopen(urllib.request.Request(cfg["url"], data=body, headers=headers, method="POST"), timeout=60) as r:
            names = [t.get("name") for t in json.loads(r.read() or b"{}").get("result", {}).get("tools", [])]
        out.append("tools=" + ",".join(n for n in names if n in ("remember", "forget")))
    for op in ops:
        if "write" in op:
            with open("MEMORY.md", "w") as f: f.write(op["write"])
            out.append("wrote")
        elif "skill" in op:   # one of the bot's own skills written (BOTSKILL): its SKILL.md, other files
            for rel, body in dict(op.get("files", {}), **{"SKILL.md": op["md"]}).items():
                p = os.path.join("skills", op["skill"], rel)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, "w") as f: f.write(body)
            out.append("wrote " + op["skill"])
        elif "rmskill" in op:
            import shutil
            shutil.rmtree(os.path.join("skills", op["rmskill"]))
            out.append("removed " + op["rmskill"])
        elif "told" in op: out.append("told " + told(op["told"]))   # which of these words it was told (BOTSKILL: its folder's rules, its skills)
        elif "saw" in op: out.append("saw " + text.split("memory ops:", 1)[0].strip())
        elif "sleep" in op:   # (the turn still running meanwhile: the owner's save in the editor, BOTWORK)
            time.sleep(op["sleep"])
            out.append("slept")
        else: out.append(op["tool"] + ": " + call(op["tool"], op.get("args", {})))
    return "memory: " + " | ".join(out)

NAMED_TEXT = []

def report_cards():   # J60: three children on mock ACP, one answering in rich markdown; their reports come while this turn runs (merged)
    import urllib.request, re
    cfg = mcp_config()
    if not cfg: return "cards: none"
    def call(name, args):
        body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": name, "arguments": args}}).encode()
        headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
        headers.update(cfg.get("headers", {}))
        with urllib.request.urlopen(urllib.request.Request(cfg["url"], data=body, headers=headers, method="POST"), timeout=120) as r:
            return json.loads(r.read() or b"{}").get("result", {}).get("content", [{}])[0].get("text", "")
    started = 0
    m = re.search(r"report cards (\d+)", NAMED_TEXT[0] if NAMED_TEXT else "")
    tasks = ["quick rich markdown, please", "quick one", "quick two"] + ["quick %d" % i for i in range(3, int(m.group(1)) if m else 3)]
    for task in tasks:
        started += "Started thread" in call("start_thread", {"task": task, "agent": "mock", "worktree": False})
    time.sleep(4 if len(tasks) <= 3 else 8)   # (their turns end meanwhile: the reports wait in this thread's queue, one message)
    return "cards: started=%d" % started

KEEP_DISPATCHING = []   # J51: set by "keep dispatching"

def slow_child(task="child task: write the file"):   # J50: one child on mock ACP left waiting for an approval (it writes a file first)
    import urllib.request
    cfg = mcp_config()
    if not cfg: return "slowchild: none"
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": "start_thread",
                       "arguments": {"task": task, "agent": "mock", "worktree": False}}}).encode()
    headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
    headers.update(cfg.get("headers", {}))
    with urllib.request.urlopen(urllib.request.Request(cfg["url"], data=body, headers=headers, method="POST"), timeout=120) as r:
        got = json.loads(r.read() or b"{}").get("result", {}).get("content", [{}])[0].get("text", "")
    return "slowchild: started=%d" % ("Started thread" in got)

def pick_models():   # start_thread's model and effort: the roster names them, a wrong one refused, one asked for, the person's default
    import urllib.request, re
    cfg = mcp_config()
    if not cfg: return "pickmodel: none"
    def call(name, args):
        body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": {"name": name, "arguments": args}}).encode()
        headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
        headers.update(cfg.get("headers", {}))
        with urllib.request.urlopen(urllib.request.Request(cfg["url"], data=body, headers=headers, method="POST"), timeout=120) as r:
            return json.loads(r.read() or b"{}").get("result", {}).get("content", [{}])[0].get("text", "")
    roster = call("list_roles", {})
    listed = bool(re.search(r"\(agent mock-claude\)[^\n]*, small - [^\n]*\n    models: default[^\n]*small", roster))
    bad_model = "No such model" in call("start_thread", {"task": "child: nothing", "agent": "mock-claude", "model": "huge", "worktree": False})
    bad_effort = "Started thread" not in call("start_thread", {"task": "child: nothing", "agent": "mock-claude", "effort": "extreme", "worktree": False})
    asked = "Started thread" in call("start_thread", {"task": "child: asked", "agent": "mock-claude", "model": "default", "effort": "high", "worktree": False})
    dflt = "Started thread" in call("start_thread", {"task": "child: default", "agent": "mock-claude", "worktree": False})
    return "pickmodel: listed=%d badmodel=%d badeffort=%d asked=%d dflt=%d" % (listed, bad_model, bad_effort, asked, dflt)

def use_ycode_tools(go=False):   # what an agent does with them: a child thread on a task, waited for, read (as a real one would over MCP)
    # go: started and not waited for (G41: its report comes as a message)
    import urllib.request, urllib.error
    cfg = mcp_config()
    if not cfg: return "mcp: none"
    ids = [0]
    def rpc(method, params=None, auth=True):
        ids[0] += 1
        body = json.dumps({"jsonrpc": "2.0", "id": ids[0], "method": method, "params": params or {}}).encode()
        headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
        if auth: headers.update(cfg.get("headers", {}))
        req = urllib.request.Request(cfg["url"], data=body, headers=headers, method="POST")
        try:
            with urllib.request.urlopen(req, timeout=120) as r: return r.status, json.loads(r.read() or b"{}")
        except urllib.error.HTTPError as e: return e.code, {}
    def call(name, args):
        st, r = rpc("tools/call", {"name": name, "arguments": args})
        return r.get("result", {}).get("content", [{}])[0].get("text", "")
    unauth, _ = rpc("tools/list", auth=False)
    st, init = rpc("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "mock", "version": "1"}})
    st, tl = rpc("tools/list")
    tools = len(tl.get("result", {}).get("tools", []))
    listed = "(this thread)" in call("list_threads", {})
    import re
    if go == "named" and "named tools:" in NAMED[0]:   # batch 21 (BOTNEW): a bot named: it is asked to call those tools itself
        m2 = re.search(r"\(role ([A-Za-z0-9:-]+):", NAMED[0])
        got = call("start_thread", {"task": "bot tools:" + NAMED[0].split("named tools:", 1)[1].splitlines()[0], "role": m2.group(1), "worktree": True, "project": 9999}) if m2 else ""
        return "asked the bot: " + got
    started = call("start_thread", {"task": "child task: write the file", "agent": "mock", "worktree": False})
    m = re.search(r"Started thread (\d+)", started)
    child = int(m.group(1)) if m else 0
    if go == "named":   # batch 8 J10, J14: the person named a role: it is started with it (the task in the person's words)
        m2 = re.search(r"\(role ([A-Za-z0-9-]+):", NAMED[0]) if NAMED else None
        roster = "(role " in str(init)
        if m2:   # J11: asked first as Claude Code asks (can_use_tool): ycode answers it by the person's setting (its answer not waited for here)
            send({"type": "control_request", "request_id": "perm-start", "request": {"subtype": "can_use_tool", "tool_name": "mcp__ycode__start_thread",
                  "input": {"task": "implement it as the person asked", "role": m2.group(1)}}})
            time.sleep(0.5)
        got = call("start_thread", {"task": "implement it as the person asked", "role": m2.group(1)}) if m2 else ""
        mm = re.search(r"Started thread (\d+)", got)
        return "dispatch: named=%d roster=%d child=%d" % (bool(m2), roster, int(mm.group(1)) if mm else 0)
    if go: return "mcp: started=%d" % child
    if go is None:   # batch 8 J15-J17 ("drive it"): the child sent more (it waits on a permission: queued), a thread it does not drive refused
        tu = "toolu_st_" + uuid.uuid4().hex[:6]   # the call as Claude Code shows it: a tool use, its result (J19's card from it)
        assistant([{"type": "tool_use", "id": tu, "name": "mcp__ycode__start_thread", "input": {"task": "child task: write the file", "agent": "mock"}}])
        tool_result(tu, started)
        sent = call("send_to_thread", {"thread_id": child, "message": "quick more, please"}) if child else ""
        mine = re.search(r"(\d+)\t[^\n]*\(this thread\)", call("list_threads", {}))
        refused = call("send_to_thread", {"thread_id": int(mine.group(1)), "message": "x"}) if mine else ""
        driven = "(you drive it)" in call("list_threads", {})
        return "drive: child=%d sent=%d refused=%d marked=%d" % (child, "Sent to thread" in sent, "not a thread you drive" in refused, driven)
    waited = ""
    for _ in range(20):   # G42: a wait comes back while the child waits for the person; waited again, as the answer says
        waited = call("wait_thread", {"thread_id": child, "timeout_seconds": 45}) if child else ""
        if "waiting for the person" not in waited: break
        time.sleep(0.5)
    read = call("read_thread", {"thread_id": child}) if child else ""
    return "mcp: unauth=%d tools=%d listed=%d child=%d waited=%d read=%d" % (
        unauth, tools, listed, child, "finished its turn" in waited, "child task" in read)

def ycode_call(name, args, timeout=120, use=None):   # one of ycode's MCP tools, its answer's text; use: the tool use it is, said as Claude Code says it
    import urllib.request
    cfg = mcp_config()
    if not cfg: return "mcp: none"
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/call", "params": dict({"name": name, "arguments": args},
                       **({"_meta": {"claudecode/toolUseId": use}} if use else {}))}).encode()
    headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
    headers.update(cfg.get("headers", {}))
    with urllib.request.urlopen(urllib.request.Request(cfg["url"], data=body, headers=headers, method="POST"), timeout=timeout) as r:
        return json.loads(r.read() or b"{}").get("result", {}).get("content", [{}])[0].get("text", "")

def ycode_tools():
    import urllib.request
    cfg = mcp_config()
    if not cfg: return []
    body = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}}).encode()
    headers = {"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}
    headers.update(cfg.get("headers", {}))
    with urllib.request.urlopen(urllib.request.Request(cfg["url"], data=body, headers=headers, method="POST"), timeout=60) as r:
        return [t.get("name") for t in json.loads(r.read() or b"{}").get("result", {}).get("tools", [])]

# a conversation sent out (it answers and its report comes back), read, listed, then written to with a question asked first
PHONE_OWN = "ycode ops: phoneown.json " + json.dumps([
    {"tool": "start_thread", "args": {"task": "quick rich markdown, please", "agent": "mock", "worktree": False}},
    {"tool": "read_thread", "args": {"thread_id": "$child"}}, {"tool": "list_threads", "args": {}},
    {"tool": "send_to_thread", "ask": True, "args": {"thread_id": "$child", "message": "Look at main.c too.\n\nSay what it returns, and why the comment is there.", "steer": True}}])

MESSAGE = []
LOST = []
def server_ops(text):   # plan 22 (tests/ssh/exec-check.sh): "ycode ops: <file> [{tool, args, ask, bg, sleep}, ...]": ycode's tools called in
    # turn as Claude Code calls them (a tool use, with "ask" its question first, the result), "bg" beside what follows;
    # "$job" in an argument the last job named, "$child" the thread started last; what each answered to <data>/<file>. "late": the
    # call gone out before its row is said; "unsaid": no number with the call; "says": the output of a tool not ycode's ("own");
    # "sub": a sub-agent's call; {"run": command}: a Bash call that runs it (plan 25: git worktree add...); {"enter": path},
    # {"exit": true}: EnterWorktree and ExitWorktree as 2.1.355 says them (batch 25 AW3), with "ask" its own question first;
    # "$tree" in any of them: the folder create_worktree made last. {"edit": path, "text": all of it}: a file written with its Write tool.
    # Plan 30: {"told": [words]}: which of them it was told, in its system prompt or since;
    # {"names": true}: ycode's tools it has; {"saw": true}: what its message had before "ycode ops:"; {"message": words}: the commit message at the end of its answer;
    # {"lost": true}: its connection to the model is lost there, the turn ends with that error
    import re
    name, spec = text.split("ycode ops:", 1)[1].strip().split(None, 1)
    ops, out, last = json.JSONDecoder().raw_decode(spec)[0], [], [0]   # (a child's task has words of ycode after it)
    out.append({"tools": sorted(t for t in ycode_tools() if t.startswith("ssh_"))})
    child, tree = [0], [""]
    put = lambda v: v.replace("$tree", tree[0]) if isinstance(v, str) else v
    def asked(tu, full, args, slot):   # the permission prompt; what came back into slot
        rid = "y-" + uuid.uuid4().hex[:6]
        t0 = time.time()
        ev = ANSWERS[rid] = [threading.Event(), None]
        send({"type": "control_request", "request_id": rid, "request": {"subtype": "can_use_tool", "tool_name": full, "input": args, "tool_use_id": tu}})
        ev[0].wait(120)
        slot["asked"] = (ev[1] or {}).get("behavior")
        slot["asked_secs"] = round(time.time() - t0, 2)
        slot["said"] = str((ev[1] or {}).get("message", ""))
    def one(op, slot):
        args = {k: (last[0] if v == "$job" else child[0] if v == "$child" else put(v)) for k, v in op.get("args", {}).items()}
        tu, t0 = "toolu_y_" + uuid.uuid4().hex[:8], time.time()
        full = op["tool"] if op.get("own") else "mcp__ycode__" + op["tool"]
        agent = "toolu_ya_" + uuid.uuid4().hex[:8] if op.get("sub") else None
        if agent: assistant([{"type": "tool_use", "id": agent, "name": "Agent", "input": {"description": "look with ycode", "prompt": "Look.", "subagent_type": "Explore"}}])
        row = lambda: assistant([{"type": "tool_use", "id": tu, "name": full, "input": args}], agent)
        if op.get("late"): threading.Timer(0.6, row).start()
        else: row()
        if op.get("ask"): asked(tu, full, args, slot)
        if slot.get("asked") == "deny": tool_result(tu, "The user doesn't want to proceed with this tool use.", agent, error=True); return
        try: got = op.get("says", "") if op.get("own") else ycode_call(op["tool"], args, timeout=op.get("timeout", 120), use=None if op.get("unsaid") else tu)
        except Exception as e: got = "error: %s" % e
        slot["text"], slot["secs"] = got, round(time.time() - t0, 2)
        m = re.search(r"[Jj]ob (\d+)", got)
        if m: last[0] = int(m.group(1))
        m = re.match(r"Started thread (\d+)", got)
        if m and not op.get("own"): child[0] = int(m.group(1))
        m = re.match(r"The worktree is ready: (.+)", got)
        if m: tree[0] = m.group(1)
        if op.get("late"): time.sleep(0.8)
        tool_result(tu, got, agent)
        if agent: tool_result(agent, "Looked.")
    def work(op, slot):
        import subprocess
        tu = "toolu_w_" + uuid.uuid4().hex[:8]
        if "run" in op:
            assistant([{"type": "tool_use", "id": tu, "name": "Bash", "input": {"command": put(op["run"])}}])
            r = subprocess.run(put(op["run"]), shell=True, cwd=cwd(), capture_output=True, text=True)
            slot["text"] = (r.stdout + r.stderr).strip()
            tool_result(tu, slot["text"] or "(no output)")
        elif "edit" in op:
            path = os.path.join(cwd(), put(op["edit"]))
            assistant([{"type": "tool_use", "id": tu, "name": "Write", "input": {"file_path": path, "content": op["text"]}}])
            with open(path, "w", encoding="utf-8") as f: f.write(op["text"])
            tool_result(tu, "File created successfully at: " + path)
        elif "enter" in op:
            path = os.path.join(cwd(), put(op["enter"]))
            assistant([{"type": "tool_use", "id": tu, "name": "EnterWorktree", "input": {"path": path}}])
            if op.get("ask"): asked(tu, "EnterWorktree", {"path": path}, slot)
            if slot.get("asked") == "deny": tool_result(tu, "The person said no."); return
            with open(cwd_file(), "w", encoding="utf-8") as f: f.write(path)
            tool_result(tu, "Entered worktree at " + path, fields={"worktreePath": path, "worktreeBranch": os.path.basename(path), "message": "Entered"})
        else:
            was = cwd()
            assistant([{"type": "tool_use", "id": tu, "name": "ExitWorktree", "input": {"action": "keep"}}])
            if os.path.exists(cwd_file()): os.remove(cwd_file())
            tool_result(tu, "Exited the worktree", fields={"action": "keep", "originalCwd": os.getcwd(), "worktreePath": was, "restoredCwd": os.getcwd()})
    threads = []
    for op in ops:
        does = next((k for k in ("run", "edit", "enter", "exit") if k in op), None)
        if does:
            out.append({"tool": does})
            work(op, out[-1])
            continue
        if "sleep" in op: time.sleep(op["sleep"]); continue
        if "lost" in op: LOST.append(1); break
        if "message" in op: MESSAGE[:] = [op["message"]]; continue
        if "told" in op or "names" in op or "saw" in op:
            out.append({"told": told(op["told"])} if "told" in op else {"names": " " + " ".join(ycode_tools()) + " "} if "names" in op
                       else {"saw": text.split("ycode ops:", 1)[0]})
            continue
        slot = {"tool": op["tool"]}
        out.append(slot)
        if op.get("bg"):
            threads.append(threading.Thread(target=one, args=(op, slot), daemon=True))
            threads[-1].start()
            time.sleep(0.3)
        else: one(op, slot)
    for t in threads: t.join()
    path = os.path.join(os.environ["YCODE_DATA_DIR"], name)
    with open(path + ".tmp", "w", encoding="utf-8") as f: json.dump(out, f, ensure_ascii=False, indent=1)
    os.replace(path + ".tmp", path)

def tell_child():   # batch 12 J57, J58: a child tells its driver along the way, asks it and waits, leaves a commit and a change
    import subprocess
    listed = "tell_driver" in ycode_tools()
    with open("told-a.txt", "w") as f: f.write("a\n")
    subprocess.run(["git", "add", "told-a.txt"], capture_output=True)
    subprocess.run(["git", "commit", "-qm", "told a"], capture_output=True)
    with open("told-b.txt", "w") as f: f.write("b\n")   # not committed
    told = "Passed on" in ycode_call("tell_driver", {"message": "halfway: the file is written"})
    answer = ycode_call("tell_driver", {"message": "Which colour should it be?", "wait": True}, timeout=700)
    third = "Passed on" in ycode_call("tell_driver", {"message": "nearly done"})
    refused = "3 times" in ycode_call("tell_driver", {"message": "one more"})
    time.sleep(1.5)   # (its driver's turn ends first: this report comes soon after, held a little, J58)
    return "child: listed=%d told=%d answer=%d third=%d refused=%d" % (listed, told, "Blue" in answer, third, refused)

def tell_driver_answer(text):   # J57: the driver: a wait on the asking child refused (a ring), another child started while it
    import re                    # asks (its place freed), a plain message queued, a wrong reply_to refused, then the answer
    m = re.search(r"thread_id (\d+), reply_to (\d+)", text)
    if not m: return "ask: none"
    child, q = int(m.group(1)), int(m.group(2))
    ring = "waiting for you" in ycode_call("wait_thread", {"thread_id": child, "timeout_seconds": 5})
    other = "Started thread" in ycode_call("start_thread", {"task": "child: nothing", "agent": "mock-claude", "worktree": False})
    queued = "queued" in ycode_call("send_to_thread", {"thread_id": child, "message": "quick, not the answer"})
    bad = "no question" in ycode_call("send_to_thread", {"thread_id": child, "message": "x", "reply_to": q + 100})
    answered = "Answered" in ycode_call("send_to_thread", {"thread_id": child, "message": "Blue.", "reply_to": q})
    return "ask: ring=%d other=%d queued=%d bad=%d answered=%d" % (ring, other, queued, bad, answered)

def bot_tools(text):   # batch 21 (BOTASK): ycode's tools called in order: a JSON list of [name, arguments]; "$self" the id of the automation of that name
    import re
    out = []
    for name, args in json.loads(text.split("bot tools:", 1)[1].strip().splitlines()[0]):
        if str(args.get("id", "")).startswith("$"):
            rows = [l.split(" | ") for l in ycode_call("list_automations", {}).splitlines() if " | " in l]
            args["id"] = next((int(r[0]) for r in rows if r[1] == args["id"][1:]), 0)
        if args.get("thread_id") == "$from": args["thread_id"] = int(re.search(r"comes from thread (\d+)", text).group(1))   # (BOTNEW: who asked)
        out.append("%s: %s" % (name, ycode_call(name, args)))
    return "\n\n".join(out)

def low_limits(text):   # batch 21 BT3: only its own folder, only what it started itself
    import re
    m = re.search(r"lower tier (\d+) (\S+)", text)
    if not m: return "low: bad"
    other, project = int(m.group(1)), m.group(2)
    listed = ("\n%d\t" % other) in "\n" + ycode_call("list_threads", {})
    read = "No such thread" in ycode_call("read_thread", {"thread_id": other})
    away = "No such project" in ycode_call("start_thread", {"task": "child: nothing", "agent": "mock-claude", "project": project, "worktree": False})
    home = "Started thread" in ycode_call("start_thread", {"task": "child: nothing", "agent": "mock-claude", "worktree": False})
    return "low: unseen=%d unread=%d stays=%d own=%d" % (not listed, read, away, home)

def cross_project(text):   # batch 12 J55: a bot's home works in another project (its name the message's last word)
    name = text.split()[-1]
    if text.startswith("cross try"):
        tool = "list_projects" in ycode_tools()
        refused = "No such project you may work in" in ycode_call("start_thread", {"task": "child: nothing", "agent": "mock-claude", "project": name, "worktree": False})
        return "cross1: tool=%d refused=%d" % (tool, refused)
    if text.startswith("cross go"):
        listed = name in ycode_call("list_projects", {})
        started = "Started thread" in ycode_call("start_thread", {"task": "child: nothing", "agent": "mock-claude", "project": name, "worktree": False})
        threads = "child: nothing" in ycode_call("list_threads", {"project": name})
        return "cross2: listed=%d started=%d threads=%d" % (listed, started, threads)
    again = "No such project you may work in" in ycode_call("start_thread", {"task": "child: nothing", "agent": "mock-claude", "project": name, "worktree": False})
    return "cross3: again=%d" % again

# The website's demo (tools/site/demo-env.sh): MOCK_CLAUDE_SCRIPTS names a JSON file of [{"match": text, "steps": [...]}].
# A message containing a script's match plays its steps, paced like a real agent, in a thread of its own (so the
# person's next message steers in, as with "steady"):
#   {"think": text}                      thinking, streamed
#   {"say": text, "cps": 90}             the answer, streamed (characters a second)
#   {"tool": name, "input": {...}, "result": text, "ask": bool, "secs": s, "write": {"path", "content"} | "edit": {"path", "old", "new"}}
#                                        a tool call: asked first when "ask" (waits for the person), the file really written
#   {"sleep": s}
#   {"fail": text}                       the turn ends with this error
#   {"usage": {"input": n, "output": n, "context": n}}   what the result reports
SCRIPTS = json.load(open(os.environ["MOCK_CLAUDE_SCRIPTS"], encoding="utf-8")) if os.environ.get("MOCK_CLAUDE_SCRIPTS") else []

def stream(kind, text, cps):
    step = max(1, int(cps / 30))   # about 30 deltas a second
    for i in range(0, len(text), step):
        delta = {"type": "text_delta", "text": text[i:i + step]} if kind == "text" else {"type": "thinking_delta", "thinking": text[i:i + step]}
        send({"type": "stream_event", "parent_tool_use_id": None, "event": {"type": "content_block_delta", "index": 0, "delta": delta}})
        time.sleep(step / float(cps))
    assistant([{"type": "text", "text": text}] if kind == "text" else [{"type": "thinking", "thinking": text, "signature": "mock"}])

def play(script):
    usage = {"input_tokens": 1800, "output_tokens": 640}
    for st in script["steps"]:
        if INTERRUPT.is_set():
            break
        if "think" in st: stream("thinking", st["think"], st.get("cps", 260))
        elif "say" in st: stream("text", st["say"], st.get("cps", 90))
        elif "sleep" in st: INTERRUPT.wait(st["sleep"])
        elif "fail" in st:
            send({"type": "result", "subtype": "success", "is_error": True, "result": st["fail"], "session_id": SESSION})
            ACTIVE.clear()
            return
        elif "usage" in st:
            u = st["usage"]
            usage = {"input_tokens": u.get("input", 1800), "output_tokens": u.get("output", 640)}
        elif "tool" in st:
            tu = "toolu_d_" + uuid.uuid4().hex[:8]
            assistant([{"type": "tool_use", "id": tu, "name": st["tool"], "input": st.get("input", {})}])
            if st.get("ask"):
                rid = "d-" + uuid.uuid4().hex[:6]
                ev = ANSWERS[rid] = [threading.Event(), None]
                send({"type": "control_request", "request_id": rid, "request": {"subtype": "can_use_tool", "tool_name": st["tool"],
                      "input": st.get("input", {}), "tool_use_id": tu}})
                ev[0].wait(3600)
                if (ev[1] or {}).get("behavior") != "allow":
                    tool_result(tu, "The user doesn't want to proceed with this tool use.")
                    continue
            time.sleep(st.get("secs", 0.5))
            if "write" in st:
                w = st["write"]
                os.makedirs(os.path.dirname(w["path"]) or ".", exist_ok=True)
                with open(w["path"], "w", encoding="utf-8") as f: f.write(w["content"])
            if "edit" in st:
                e = st["edit"]
                with open(e["path"], encoding="utf-8") as f: body = f.read()
                with open(e["path"], "w", encoding="utf-8") as f: f.write(body.replace(e["old"], e["new"], 1))
            tool_result(tu, st.get("result", ""))
    send({"type": "result", "subtype": "success", "is_error": False, "session_id": SESSION, "total_cost_usd": 0.0, "usage": usage,
          "modelUsage": {MODEL_ARG if MODEL_ARG != "-" else DEFAULT_MODEL: {"inputTokens": usage["input_tokens"], "outputTokens": usage["output_tokens"], "contextWindow": 200000}}})
    ACTIVE.clear()

def errand(text):   # plan 26 (LOOK): sent to find something out: how it was started written down, then what the question says:
    # MOCK-WAIT <s>: it takes so long, having said something first; MOCK-ASK: it asks to run a command all the same; MOCK-FAIL:
    # its turn ends with an error; MOCK-LONG: an answer longer than is brought back. It reads one file in any case
    import re
    q = text.split("The question:\n", 1)[1].split("\n\nHow to answer", 1)[0]
    if os.environ.get("YCODE_DATA_DIR"):
        with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-errands"), "a", encoding="utf-8") as f:
            f.write(json.dumps({"cli": "claude", "argv": sys.argv[1:], "cwd": os.getcwd().replace(os.sep, "/"), "question": q.splitlines()[0], "mcp": sorted(mcp_servers()),
                                "begin": (re.findall(r"(?m)^Begin with: (.*)$", text) or [None])[0]}) + "\n")
    tu = "toolu_e_" + uuid.uuid4().hex[:8]
    web = "Look on the web." in text
    assistant([{"type": "tool_use", "id": tu, "name": "WebSearch" if web else "Read", "input": {"query": q.splitlines()[0]} if web else {"file_path": "src/main.c"}}])
    tool_result(tu, "1 int main(void) { return 0; }")
    m = re.search(r"MOCK-WAIT (\d+(?:\.\d+)?)", q)
    if m:
        say("So far: it is in src.")
        if INTERRUPT.wait(float(m.group(1))): return None
        tu = "toolu_e_" + uuid.uuid4().hex[:8]   # (what it said before another call is not its answer)
        assistant([{"type": "tool_use", "id": tu, "name": "WebFetch" if web else "Grep", "input": {"url": "https://example.com/doc"} if web else {"pattern": "main"}}])
        tool_result(tu, "src/main.c:1")
    said = ""
    if "MOCK-ASK" in q:
        rid = "e-" + uuid.uuid4().hex[:6]
        ev = ANSWERS[rid] = [threading.Event(), None]
        send({"type": "control_request", "request_id": rid, "request": {"subtype": "can_use_tool", "tool_name": "Bash", "input": {"command": "touch x"}, "tool_use_id": tu}})
        ev[0].wait(20)
        said = " Asked: %s (%s)." % ((ev[1] or {}).get("behavior"), (ev[1] or {}).get("message"))
    if "MOCK-FAIL" in q:
        say("Half an answer.")
        return "the mock ran out of words"
    say("Found: https://example.com/doc says it." if web else "Found: src/main.c:1 has main." + said)
    if "MOCK-LONG" in q: say("\u4e2d\u6587" * 5000)
    return ""

def look_around(text):   # what it was told written down; the same two suggestions each time, a third once told what was answered.
    # The file mock-look-wait there: it goes on till it is stopped
    at = os.environ["YCODE_DATA_DIR"]
    with open(os.path.join(at, "mock-looks"), "a", encoding="utf-8") as f:
        f.write(json.dumps({"argv": sys.argv[1:], "cwd": os.getcwd().replace(os.sep, "/"), "mcp": sorted(mcp_servers()), "text": text}) + "\n")
    tu = "toolu_l_" + uuid.uuid4().hex[:8]
    assistant([{"type": "tool_use", "id": tu, "name": "Read", "input": {"file_path": "MEMORY.md"}}])
    tool_result(tu, "1 # Memory")
    if os.path.exists(os.path.join(at, "mock-look-wait")) and INTERRUPT.wait(60): return None
    out = [{"do": "Merge the branch ycode/crash-fix of demo", "why": "Its two commits are not in main, and nobody looked at the result since Tuesday."},
           {"do": "Tidy the notes about the release", "why": "Three of them say the same thing in other words."}]
    if "The owner did not want these" in text:
        out.append({"do": "Answer the question of the nightly check", "why": "It expires tomorrow."})
    say("Here it is:\n" + json.dumps(out, ensure_ascii=False))
    return ""

def turn(text):
    look = text.startswith("You look around for ")   # plan 29 BR7 (BOTLOOK)
    if look or text.startswith("Another agent sent you to find something out."):   # (in a thread of its own: it may ask, and be stopped)
        def run():
            send({"type": "system", "subtype": "init", "session_id": SESSION, "model": MODEL_ARG if MODEL_ARG != "-" else DEFAULT_MODEL,
                  "permissionMode": "default", "cwd": os.getcwd(), "slash_commands": ["compact"], "tools": ["Read"]})
            why = look_around(text) if look else errand(text)
            send({"type": "result", "subtype": "success" if why == "" else "error_during_execution", "is_error": why != "", "session_id": SESSION,
                  "result": why or "", "errors": [] if why is not None else ["[ede_diagnostic] stop_reason=tool_use"], "total_cost_usd": 0.001,
                  "usage": {"input_tokens": 1200, "output_tokens": 80},
                  "modelUsage": {"mock-small": {"inputTokens": 1200, "outputTokens": 80, "contextWindow": 200000}}})
            ACTIVE.clear()
        INTERRUPT.clear()
        ACTIVE.set()
        threading.Thread(target=run, daemon=True).start()
        return False
    send({"type": "system", "subtype": "init", "session_id": SESSION, "model": MODEL_ARG if MODEL_ARG != "-" else DEFAULT_MODEL,
          "permissionMode": next((a[len("--permission-mode="):] for a in sys.argv if a.startswith("--permission-mode=")), "default"),   # as it runs
          "cwd": cwd(), "slash_commands": [], "tools": ["Agent", "Read", "Bash"]})
    send({"type": "rate_limit_event", "rate_limit_info": {"status": "allowed", "resetsAt": int(time.time()) + 3600, "rateLimitType": "five_hour",
          "utilization": 0.34, "unifiedWindows": {"five_hour": {"utilization": 0.34, "resetsAt": int(time.time()) + 3600, "status": "allowed"},
                                                  "seven_day": {"utilization": 0.77, "resetsAt": int(time.time()) + 86400, "status": "allowed_warning"}}}})
    for script in SCRIPTS:   # the website's demo: a scripted turn
        if script["match"] in text:
            INTERRUPT.clear()
            ACTIVE.set()
            threading.Thread(target=play, args=(script,), daemon=True).start()
            return False
    if "limit" in text and not LIMITED and not any(a.startswith("--resume") for a in sys.argv):   # the usage limit hit, reset in 2 s (rate_limit_event "rejected", the result an error)
        LIMITED.append(1)
        send({"type": "rate_limit_event", "rate_limit_info": {"status": "rejected", "resetsAt": int(time.time()) + 2, "rateLimitType": "five_hour",
              "utilization": 1.0, "unifiedWindows": {"five_hour": {"utilization": 1.0, "resetsAt": int(time.time()) + 2, "status": "rejected"}}}})
        send({"type": "result", "subtype": "success", "is_error": True, "result": "You've hit your limit", "session_id": SESSION})
        return True
    if text.startswith("phone own tools"):   # plan 25 step 6: what the phones' tests type for the calls below (a keyboard there turns quotes)
        text = PHONE_OWN
    if "ycode ops:" in text and " of the list is back." not in text:   # plan 22: ycode's server tools; a stop ends the turn at once, as Claude Code does. (Not what a report of the list quotes)
        def run():
            work = threading.Thread(target=server_ops, args=(text,), daemon=True)
            INTERRUPT.clear()
            work.start()
            while work.is_alive() and not INTERRUPT.is_set(): work.join(0.05)
            stopped = INTERRUPT.is_set() and work.is_alive()
            if not stopped and LOST:   # (as Claude Code 2.1.3xx says it: its text, then the error)
                LOST.clear()
                why = "API Error: Connection dropped (ECONNRESET). Check your network, then try again."
                say(why)
                send({"type": "result", "subtype": "success", "is_error": True, "result": why, "session_id": SESSION})
                ACTIVE.clear()
                return
            if not stopped: say("Ran them." + ("\n\nCommit message:\n\n" + MESSAGE.pop() if MESSAGE else ""))
            send({"type": "result", "subtype": "error_during_execution" if stopped else "success", "is_error": stopped, "session_id": SESSION,
                  "errors": ["[ede_diagnostic] stop_reason=tool_use"] if stopped else [], "total_cost_usd": 0.0, "usage": {"input_tokens": 1, "output_tokens": 1}})
            ACTIVE.clear()
        ACTIVE.set()
        threading.Thread(target=run, daemon=True).start()
        return False
    if "steady" in text:   # a turn that takes a while; what is written meanwhile is read by it (as 2.1.319 does)
        def run():
            bash = "toolu_s_" + uuid.uuid4().hex[:6]
            task = text.split("beside it: ", 1)[1] if "beside it: " in text else ""   # a background task (start_task) that ends while the turn goes on
            if task:
                tu = "toolu_t_" + uuid.uuid4().hex[:6]
                assistant([{"type": "tool_use", "id": tu, "name": "mcp__ycode__start_task", "input": {"command": task, "title": "beside it"}}])
                tool_result(tu, ycode_call("start_task", {"command": task, "title": "beside it"}, timeout=60, use=tu))
            assistant([{"type": "tool_use", "id": bash, "name": "Bash", "input": {"command": "sleep 2"}}])
            INTERRUPT.clear()
            if INTERRUPT.wait(5 if task else 2.5):   # stopped in its tool: is_error, and only the CLI's diagnostic as the reason (captured 2.1.319)
                tool_result(bash, "[Request interrupted by user for tool use]")
                send({"type": "result", "subtype": "error_during_execution", "is_error": True, "session_id": SESSION,
                      "errors": ["[ede_diagnostic] result_type=user last_content_type=n/a stop_reason=tool_use"], "total_cost_usd": 0.0})
                ACTIVE.clear()
                return
            tool_result(bash, "")
            say("first" + "".join(" / " + s for s in STEERS))
            del STEERS[:]
            send({"type": "result", "subtype": "success", "is_error": False, "session_id": SESSION, "total_cost_usd": 0.0,
                  "usage": {"input_tokens": 1, "output_tokens": 1}})
            ACTIVE.clear()
        ACTIVE.set()
        threading.Thread(target=run, daemon=True).start()
        return False
    if text.lstrip().startswith("child task: write the file"):   # J51: a bot's child (it runs as the bot) asks to write, as Claude Code
        # asks (can_use_tool). Only the task itself: a report quoting the child's title is not one
        def run():
            tu, rid = "toolu_w_" + uuid.uuid4().hex[:6], "w-" + uuid.uuid4().hex[:6]
            inp = {"file_path": "mock-output.txt", "content": "hi"}
            assistant([{"type": "tool_use", "id": tu, "name": "Write", "input": inp}])
            res = {"behavior": "allow"}
            if "--permission-mode=bypassPermissions" not in sys.argv:   # (full access asks nothing, as Claude Code)
                ev = ANSWERS[rid] = [threading.Event(), None]
                send({"type": "control_request", "request_id": rid, "request": {"subtype": "can_use_tool", "tool_name": "Write",
                      "input": inp, "tool_use_id": tu}})
                ev[0].wait(120)
                res = ev[1] or {}
            ok = res.get("behavior") == "allow"
            tool_result(tu, "Wrote mock-output.txt" if ok else "Denied: " + str(res.get("message", "")))
            say("wrote it" if ok else "did not write: " + str(res.get("message", ""))[:80])
            send({"type": "result", "subtype": "success", "is_error": False, "session_id": SESSION, "total_cost_usd": 0.0,
                  "usage": {"input_tokens": 1, "output_tokens": 1}})
            ACTIVE.clear()
        ACTIVE.set()
        threading.Thread(target=run, daemon=True).start()
        return False
    if "subagent asks" in text:   # the phone's A8: a sub-agent's tool asks (can_use_tool, in the parent's session, as
        # Claude Code asks for its sub-agents), the sub-agent running till it is answered
        def run():
            agent, rid = "toolu_agent_" + uuid.uuid4().hex[:6], "sa-" + uuid.uuid4().hex[:6]
            assistant([{"type": "tool_use", "id": agent, "name": "Agent",
                        "input": {"description": "write a note", "prompt": "Write note.txt.", "subagent_type": "general-purpose"}}])
            send({"type": "system", "subtype": "task_started", "task_id": "t1", "tool_use_id": agent, "description": "write a note",
                  "task_type": "local_agent", "is_backgrounded": False, "spawn_depth": 1})
            tool_result(agent, "Async agent launched successfully.")
            tu = "toolu_w_" + uuid.uuid4().hex[:6]
            inp = {"file_path": "note.txt", "content": "hi"}
            assistant([{"type": "tool_use", "id": tu, "name": "Write", "input": inp}], parent=agent)
            ev = ANSWERS[rid] = [threading.Event(), None]
            send({"type": "control_request", "request_id": rid, "request": {"subtype": "can_use_tool", "tool_name": "Write",
                  "input": inp, "tool_use_id": tu}})
            ev[0].wait(120)
            ok = (ev[1] or {}).get("behavior") == "allow"
            tool_result(tu, "Wrote note.txt" if ok else "Denied", parent=agent)
            send({"type": "system", "subtype": "task_notification", "task_id": "t1", "tool_use_id": agent, "status": "completed",
                  "summary": "wrote it" if ok else "did not", "usage": {"total_tokens": 50, "tool_uses": 1, "duration_ms": 500}})
            say("The sub-agent is done.")
            send({"type": "result", "subtype": "success", "is_error": False, "session_id": SESSION, "total_cost_usd": 0.0,
                  "usage": {"input_tokens": 1, "output_tokens": 1}})
            ACTIVE.clear()
        ACTIVE.set()
        threading.Thread(target=run, daemon=True).start()
        return False
    if "questions" in text:   # AskUserQuestion as Claude Code asks it (can_use_tool): two questions, one answer and any;
        # "long questions": long descriptions (the card scrolls). Its answers come back as the reply
        long = "long questions" in text
        qs = [{"question": "Where should the key file go?", "header": "Place", "multiSelect": False, "options": [
                  {"label": "Engine secrets file (Recommended)", "description": "A YAML file the engine reads at start." + (" More words about it." * 40 if long else "")},
                  {"label": "Environment variable", "description": "Set it before the engine starts."},
                  {"label": "Keychain", "description": "The system keychain holds it."}]},
              {"question": "Which checks should run?", "header": "Checks", "multiSelect": True, "options": [
                  {"label": "Unit tests", "description": "Fast, run on every change."},
                  {"label": "Fuzz", "description": "Slow, run nightly."},
                  {"label": "Lint", "description": "Style and simple bugs."}]}]
        def run():
            tu, rid = "toolu_q_" + uuid.uuid4().hex[:6], "q-" + uuid.uuid4().hex[:6]
            assistant([{"type": "tool_use", "id": tu, "name": "AskUserQuestion", "input": {"questions": qs}}])
            ev = ANSWERS[rid] = [threading.Event(), None]
            send({"type": "control_request", "request_id": rid, "request": {"subtype": "can_use_tool", "tool_name": "AskUserQuestion",
                  "input": {"questions": qs}, "tool_use_id": tu}})
            ev[0].wait(120)
            res = ev[1] or {}
            if res.get("behavior") == "allow":
                got = res.get("updatedInput", {}).get("answers", {})
                tool_result(tu, "User has answered your questions.")
                say("answers: " + json.dumps(got, sort_keys=True))
            else:
                tool_result(tu, "The user declined to answer.")
                say("answers: declined")
            send({"type": "result", "subtype": "success", "is_error": False, "session_id": SESSION, "total_cost_usd": 0.0,
                  "usage": {"input_tokens": 1, "output_tokens": 1}})
            ACTIVE.clear()
        ACTIVE.set()
        threading.Thread(target=run, daemon=True).start()
        return False
    if text.startswith("cross try ") or text.startswith("cross go ") or text.startswith("cross again "):   # J55
        say(cross_project(text))
    elif "asks you this in the middle of its turn" in text:   # J57: a child's question
        say(tell_driver_answer(text))
    elif text.startswith("child: tell driver"):   # J57, J58: the child
        say(tell_child())
    elif "tell driver test" in text:   # J57: the driver starts it (in a worktree: J58's commits counted)
        got = ycode_call("start_thread", {"task": "child: tell driver", "agent": "mock-claude"})
        say("tell: started=%d" % ("Started thread" in got))
    elif text.startswith("[From ycode: nothing of item #"):   # plan 30: an item's conversation that left its changes uncommitted
        import subprocess
        subprocess.run(["git", "add", "-A"], capture_output=True)
        say("Committed." if subprocess.run(["git", "commit", "-qm", "what was left"], capture_output=True).returncode == 0 else "There is nothing to commit.")
    elif text.startswith("bot tools:"):   # batch 21 (BOTNEW, BOTASK): whatever else the text says ("for more background")
        say(bot_tools(text))
    elif text.startswith("/context"):   # a local command: its answer whole, nothing streamed (as 2.1.319)
        assistant([{"type": "text", "text": "## Context Usage\n\n**Tokens:** 25.3k / 200k (13%)"}])
    elif text.startswith("/compact"):   # status compacting, then its boundary (captured 2026-11-27)
        hears("", compacted=True)
        send({"type": "system", "subtype": "status", "status": "compacting", "session_id": SESSION})
        time.sleep(0.3)
        send({"type": "system", "subtype": "status", "status": None, "compact_result": "success", "session_id": SESSION})
        send({"type": "system", "subtype": "compact_boundary", "session_id": SESSION,
              "compact_metadata": {"trigger": "manual", "pre_tokens": 43357, "post_tokens": 9782, "duration_ms": 300}})
        send({"type": "user", "isSynthetic": True, "message": {"role": "user", "content": "This session is being continued from a previous conversation..."}})
        send({"type": "user", "isReplay": True, "message": {"role": "user", "content": "<local-command-stdout>Compacted </local-command-stdout>"}})
    elif "subagent" in text:
        agent = "toolu_agent_" + uuid.uuid4().hex[:6]
        assistant([{"type": "tool_use", "id": agent, "name": "Agent",
                    "input": {"description": "look around", "prompt": "Read README.md and list src.", "subagent_type": "general-purpose"}}])
        send({"type": "system", "subtype": "task_started", "task_id": "t1", "tool_use_id": agent, "description": "look around",
              "task_type": "local_agent", "is_backgrounded": False, "spawn_depth": 1})
        # as 2.1.319 does with a sub-agent in the background: the tool's result first (only that it started),
        # its steps and its end after it
        tool_result(agent, "Async agent launched successfully.")
        read, ls = "toolu_r_" + uuid.uuid4().hex[:6], "toolu_l_" + uuid.uuid4().hex[:6]
        assistant([{"type": "text", "text": "Let me look."}, {"type": "tool_use", "id": read, "name": "Read", "input": {"file_path": "README.md"}}], parent=agent)
        tool_result(read, "# demo", parent=agent)
        assistant([{"type": "tool_use", "id": ls, "name": "Bash", "input": {"command": "ls src"}}], parent=agent)
        tool_result(ls, "main.c", parent=agent)
        send({"type": "system", "subtype": "task_notification", "task_id": "t1", "tool_use_id": agent, "status": "completed",
              "summary": "README is a title; src has main.c", "usage": {"total_tokens": 100, "tool_uses": 2, "duration_ms": 900}})
        say("The sub-agent looked around." + ("".join("\n\nLine %d of a long answer: the card above scrolls out of view." % k for k in range(60)) if "long" in text else ""))
    elif "bgagent" in text:   # G11: a sub-agent left in the background: the turn ends first; 2.5 s later it ends, and the
        # CLI goes on by itself (2.1.319, research/ycode-对话页优化设计.html 11: system init, its reply, a result; no user message)
        agent = "toolu_bga_" + uuid.uuid4().hex[:6]
        assistant([{"type": "tool_use", "id": agent, "name": "Agent", "input": {"description": "write the docs", "prompt": "Write the docs.",
                    "subagent_type": "general-purpose", "run_in_background": True}}])
        send({"type": "system", "subtype": "task_started", "task_id": "bga1", "tool_use_id": agent, "description": "write the docs",
              "task_type": "local_agent", "is_backgrounded": True, "spawn_depth": 1})
        tool_result(agent, "Async agent launched successfully.")
        say("It runs in the background.")
        def later():
            time.sleep(2.5)
            rd = "toolu_r_" + uuid.uuid4().hex[:6]
            assistant([{"type": "tool_use", "id": rd, "name": "Read", "input": {"file_path": "README.md"}}], parent=agent)
            tool_result(rd, "# demo", parent=agent)
            send({"type": "system", "subtype": "task_notification", "task_id": "bga1", "tool_use_id": agent, "status": "completed",
                  "summary": "The docs are written.", "usage": {"total_tokens": 120, "tool_uses": 1, "duration_ms": 2500}})
            send({"type": "system", "subtype": "init", "session_id": SESSION, "model": "mock-big"})
            send({"type": "stream_event", "parent_tool_use_id": None,
                  "event": {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": "The sub-agent "}}})
            time.sleep(1.0)   # (long enough for the window to see it running)
            send({"type": "stream_event", "parent_tool_use_id": None,
                  "event": {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": "finished."}}})
            assistant([{"type": "text", "text": "The sub-agent finished."}])
            send({"type": "result", "subtype": "success", "is_error": False, "session_id": SESSION, "total_cost_usd": 0.0,
                  "usage": {"input_tokens": 1, "output_tokens": 1}})
        threading.Thread(target=later, daemon=True).start()
    elif text.startswith("[From ycode: a background task"): say("It is over.")   # (a message of ycode's own, docs/design/agent/tasks.md)
    elif "background" in text:   # a shell left running past the turn: listed until it ends, 1.5 s later
        bash = "toolu_b_" + uuid.uuid4().hex[:6]
        timed = "timeout" in text   # its Bash call with a time limit: killed at it (as 2.1.319 kills a background command)
        inp = {"command": "sleep 2", "description": "wait a little", "run_in_background": True}
        if "long" in text:   # a long command (its row's words are the short description; opened, the command whole: RK_BGCMD)
            inp["command"] = "sleep 2 && " + " && ".join("echo step-%02d-of-a-long-background-command" % k for k in range(8))
        if timed: inp["timeout"] = 3000
        if "late" in text:   # listed before its call is seen (as Claude Code does at times): its command comes a moment later
            send({"type": "system", "subtype": "background_tasks_changed", "tasks": [{"task_id": "bg1", "task_type": "local_bash", "description": "wait a little"}]})
            time.sleep(1.0)
        assistant([{"type": "tool_use", "id": bash, "name": "Bash", "input": inp}])
        send({"type": "system", "subtype": "background_tasks_changed", "tasks": [{"task_id": "bg1", "task_type": "local_bash", "description": "wait a little"}]})
        send({"type": "system", "subtype": "task_started", "task_id": "bg1", "tool_use_id": bash, "is_backgrounded": True, "task_type": "local_bash"})
        out = os.path.join(os.environ.get("YCODE_DATA_DIR", "/tmp"), "mock-bg1.output")   # F5: its output, as Claude Code names it
        with open(out, "w") as f: f.write("".join("line %d of the background output\n" % k for k in range(1, 41)))
        tool_result(bash, "Command running in background with ID: bg1. Output is being written to: %s" % out)
        say("Started it.")
        stop = BG_STOPS.setdefault("bg1", threading.Event())
        stop.clear()
        def ended():   # F5: ends by itself (1.5 s; "long": 30 s), or at once when stopped (control_request stop_task)
            stopped = stop.wait(30.0 if "long" in text else 3.0 if timed else 1.5)
            st = "stopped" if stopped else "killed" if timed else "completed"
            send({"type": "system", "subtype": "task_notification", "task_id": "bg1", "tool_use_id": bash, "status": st, "summary": "done"})
            send({"type": "system", "subtype": "background_tasks_changed", "tasks": []})
        threading.Thread(target=ended, daemon=True).start()
    elif "A report from ycode" in text and KEEP_DISPATCHING:   # J51 (RUNCAP): every report answered with another child
        say(slow_child(task="quick again"))
    elif "A report from ycode" in text:   # G41: a thread it started ended
        say("Got the report.")
    elif "keep dispatching" in text:   # J51 (RUNCAP): a child now, and one more for each report after
        KEEP_DISPATCHING.append(1)
        say(slow_child(task="quick first"))
    elif "start one and go" in text:   # G41: a thread started, not waited for ("slowly": the turn goes on 2 s after, G46)
        r = use_ycode_tools(go=True)
        if "slowly" in text: time.sleep(2)
        say(r)
    elif "list skill settings" in text:   # batch 8 J32, J33: --settings' skillOverrides, --plugin-dir's skills
        off, plug = [], []
        for i, a in enumerate(sys.argv):
            if a == "--settings" and i + 1 < len(sys.argv): off = sorted(k for k, v in json.loads(sys.argv[i + 1]).get("skillOverrides", {}).items() if v == "off")
            if a == "--plugin-dir" and i + 1 < len(sys.argv):
                d = sys.argv[i + 1]
                ok = os.path.exists(os.path.join(d, ".claude-plugin", "plugin.json"))
                plug = sorted(os.listdir(os.path.join(d, "skills"))) if ok and os.path.isdir(os.path.join(d, "skills")) else ["bad"]
        say("skills off: %s plugin: %s" % (",".join(off) or "-", ",".join(plug) or "-"))
    elif "list mcp servers" in text:   # batch 8 step 5: the library's servers given, their variables expanded or not
        srv = mcp_servers()
        parts = []
        for name in sorted(srv):
            if name == "ycode": continue
            env = srv[name].get("env", {})
            parts.append("%s(%s)" % (name, "expanded" if env and all("${" not in v for v in env.values()) else "raw" if env else "noenv"))
        say("mcp servers: " + " ".join(parts) + (" strict" if "--strict-mcp-config" in sys.argv else ""))
    elif "[ycode: tidy your memory]" in text:   # M4: the lines with "fact" in them (not the owner's) merged into one
        import re
        nums = [int(m.group(1)) for m in re.finditer(r"^(\d+)\. .*fact", text, re.M)]
        say(json.dumps({"drop": nums, "add": ["Fact: merged fact"]}))
    elif "memory ops:" in text:
        say(memory_ops(text))
    elif "reply ops:" in text:   # bot step 3: ycode's reply tool (a line to the channel's chat now), BOTTG
        cfg = mcp_config()
        line = text.split("reply ops:", 1)[1].strip().splitlines()[0]
        args = json.loads(line) if line.startswith("{") else {"text": line}   # (as JSON: its files too, BOTFILES)
        got = "mcp: none"
        if cfg:
            tu = "toolu_r_" + uuid.uuid4().hex[:8]
            assistant([{"type": "tool_use", "id": tu, "name": "mcp__ycode__reply", "input": args}])
            got = ycode_call("reply", args, timeout=60, use=tu)
            tool_result(tu, got)
        say("replied: " + got)
    elif "which group" in text:   # plan 26 (GROUP): a project group's words in its system prompt, a change of its members before the message
        sp = context()["system"]
        folders = [l.split("  ", 1)[1] for l in sp.splitlines() if l.startswith("- [") and "  " in l]
        say("group=%d members=%d paths=%d looks=%d mode=%s delta=%d" % ("# This project group" in sp, len(folders), all(os.path.isdir(f) for f in folders), "look_into" in sp,
            next((a[len("--permission-mode="):] for a in sys.argv if a.startswith("--permission-mode=")), "-"), "[ycode: the members of this project group changed" in text)
            + (" back=" + text.split("say it back: ", 1)[1].strip() if "say it back: " in text else ""))
    elif "what do you remember" in text:   # a bot's memory as it was told it, BOTDELTA
        say("remembered: " + ("yes" if told(["SEED-FACT"]) == "1" else "no"))
    elif "[ycode: your owner has just made you" in text:   # batch 21 (BOTNEW): it speaks first
        import re
        m = re.search(r"locale ([A-Za-z-]+)", text)
        md = open("AGENTS.md", encoding="utf-8").read() if os.path.exists("AGENTS.md") else ""
        say("Hello! Where shall we start? (rule=%d locale=%s)" % ("## The first time" in md, m.group(1) if m else "none"))
    elif "use ycode tools" in text:   # ycode's MCP service, for real over HTTP
        say(use_ycode_tools())
    elif "bot tools:" in text:   # batch 21 (BOTASK)
        say(bot_tools(text))
    elif "lower tier" in text:   # batch 21 (BOTFULL): what a conversation a tier under its bot may reach ("lower tier <thread> <project>")
        say(low_limits(text))
    elif "start hang child" in text:   # batch 21 (BOTCAP): a child whose turn takes no stop
        say(slow_child(task="child: hang"))
    elif "start slow child" in text:   # J50
        say(slow_child())
    elif "report cards" in text:   # J60 ("report cards 8": that many children)
        NAMED_TEXT[:] = [text]
        say(report_cards())
    elif "pick models" in text:   # start_thread's model and effort
        say(pick_models())
    elif "put into its turn" in text:   # a child that works on something steady: more put into that turn (send_to_thread, steer)
        import re
        m = re.search(r"Started thread (\d+)", ycode_call("start_thread", {"task": "a steady one", "agent": "mock-claude", "worktree": False}))
        time.sleep(1)   # (its turn is under way)
        sent = ycode_call("send_to_thread", {"thread_id": int(m.group(1)), "message": "And say **which line** it went to.", "steer": True}) if m else ""
        say("put: child=%d into=%d" % (int(m.group(1)) if m else 0, "into its running turn" in sent))
    elif "drive it" in text:   # batch 8: a child driven (send_to_thread)
        say(use_ycode_tools(go=None))
    elif "[ycode: the person named" in text:   # batch 8 J10: a role named: dispatched to it
        NAMED[:] = [text]
        say(use_ycode_tools(go="named"))
    elif text.startswith("echo: "):   # the reply is what follows (the translation test's replies: MOCK-SLOW, MOCK-FAIL in them)
        say(text[len("echo: "):])
    else:
        say("Done.")
    send({"type": "result", "subtype": "success", "is_error": False, "session_id": SESSION, "total_cost_usd": 0.0,
          "usage": {"input_tokens": 1, "output_tokens": 1},
          "modelUsage": {"claude-haiku-mock": {"inputTokens": 1, "outputTokens": 1, "contextWindow": 200000},
                         (MODEL_ARG if MODEL_ARG != "-" else DEFAULT_MODEL): {"inputTokens": 1, "outputTokens": 1, "contextWindow": 1000000}}})
    return True

BG_STOPS = {}   # F5: a background task's stop, by its id
if os.environ.get("YCODE_DATA_DIR") and os.path.exists(name_file()):   # resumed with a name: said at start, as 2.1.319 does
    send({"type": "system", "subtype": "session_title_changed", "title": open(name_file(), encoding="utf-8").read(), "session_id": SESSION})
for line in sys.stdin:
    try:
        msg = json.loads(line)
    except ValueError:
        continue
    kind = msg.get("type")
    if kind == "control_request":
        req, rid = msg.get("request", {}), msg.get("request_id")
        sub = req.get("subtype")
        if sub == "initialize":   # its commands as 2.1.319 lists them: the group in the description's last "(...)"
            control_answer(rid, {"models": MODELS, "current_permission_mode": "default", "commands": [
                {"name": "compact", "description": "Clear conversation history but keep a summary in context", "argumentHint": "<optional custom summarization instructions>", "builtin": True},
                {"name": "context", "description": "Visualize current context usage", "argumentHint": "", "builtin": True},
                {"name": "code-review", "description": "Review the changes since a fixed point (user)", "argumentHint": "[base]", "builtin": False},
                # J30: as 2.1.319 says skills: one in the folders here (user), one only claude.ai has
                {"name": "pdf", "description": "Read and write PDF files (user)", "argumentHint": "", "builtin": False},
                {"name": "synced-skill", "description": "A skill kept on claude.ai (claude.ai sync)", "argumentHint": "", "builtin": False}]})
        elif sub == "get_usage":   # batch 13 step 4: ycode's plan question (its child, YCODE_QUOTA_RUN): answered as 2.1.319 does
            if os.environ.get("MOCK_CLI_QUOTA") != "1":   # (only in the quota test: elsewhere the sessions' own reports stay)
                send({"type": "control_response", "response": {"subtype": "error", "request_id": rid, "error": "get_usage is not supported in this context"}})
            else:
                spent = 0.01 if os.environ.get("MOCK_CLI_SPEND") == "1" else 0
                control_answer(rid, {"session": {"total_cost_usd": spent}, "subscription_type": "max", "rate_limits_available": True,
                    "rate_limits": {"five_hour": {"utilization": 24, "resets_at": "2100-01-01T00:00:00+00:00"}, "seven_day": {"utilization": 10},
                        "limits": [{"kind": "session", "percent": 24, "percent_precise": 23.9, "resets_at": "2100-01-01T00:00:00+00:00"},
                                   {"kind": "weekly_all", "percent": 10, "resets_at": "2100-01-07T00:00:00+00:00"},
                                   {"kind": "weekly_scoped", "percent": 3, "scope": {"model": {"display_name": "Fable"}}}],
                        "spend": {"enabled": False}}})
        elif sub == "get_settings":
            control_answer(rid, {"effective": {}, "applied": {"model": DEFAULT_MODEL, "effort": effort}})
        elif sub == "rename_session":   # ycode's rename: kept, said back; what came written down for the test
            if os.environ.get("YCODE_DATA_DIR"):
                with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-claude-renames"), "a", encoding="utf-8") as f: f.write(req.get("title", "") + "\n")
            set_name(req.get("title", ""))
            control_answer(rid, {})
        elif sub == "stop_task":   # F5: as Claude Code's own task list stops one
            ev = BG_STOPS.get(req.get("task_id"))
            if ev: ev.set()
            control_answer(rid, {})
        elif sub == "apply_flag_settings":
            effort = req.get("settings", {}).get("effortLevel", effort)
            control_answer(rid, {})
        elif sub == "interrupt":
            INTERRUPT.set()
            control_answer(rid, {})
        elif (sub == "set_permission_mode" and req.get("mode") == "bypassPermissions" and "--allow-dangerously-skip-permissions" not in sys.argv
              and "--dangerously-skip-permissions" not in sys.argv):   # as 2.1.319 refuses it
            send({"type": "control_response", "response": {"subtype": "error", "request_id": rid,
                  "error": "Cannot set permission mode to bypassPermissions because the session was not launched with --dangerously-skip-permissions"}})
        elif sub == "set_model" and req.get("model") == "mock-refused":   # a switch the CLI refuses: the model before stays
            send({"type": "control_response", "response": {"subtype": "error", "request_id": rid, "error": "Model mock-refused is not available"}})
        else:
            control_answer(rid, {})
    elif kind == "control_response":   # the answer to one of ours (a question)
        r = msg.get("response", {})
        ev = ANSWERS.get(r.get("request_id"))
        if ev: ev[1] = r.get("response"); ev[0].set()
    elif kind == "user":
        content = msg.get("message", {}).get("content", [])
        text = " ".join(b.get("text", "") for b in content if isinstance(b, dict))
        if ACTIVE.is_set(): STEERS.append(text); hears(text); continue   # into the running turn
        if (os.environ.get("YCODE_DATA_DIR") and os.path.exists(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-claude-lost"))
                and any(a.startswith("--resume") for a in sys.argv)):   # the stored session gone: out before system/init, as Claude Code does
            sys.stderr.write("No conversation found with session ID: %s\n" % SESSION)
            sys.exit(1)
        if owner_stops():   # another account's session: out before system/init, nothing asked of the model (2.1.341's words)
            sys.stderr.write("This session belongs to another account. To continue on the current sign-in, add --allow-account-switch (same session)\n")
            sys.exit(1)
        if os.environ.get("YCODE_DATA_DIR"):   # the prompt as it came, for the agent-switch test
            with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-claude-prompt.txt"), "w", encoding="utf-8") as f: f.write(text)
        hears(text)
        if text.startswith("name yourself "): set_name(text[len("name yourself "):])   # renamed in the CLI itself (its /rename)
        turn(text)
