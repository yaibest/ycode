#!/usr/bin/env python3
"""A scripted stand-in for `pi --mode rpc` (JSON lines: {id, type} commands, {type: "response"} answers, events with no
id), so the pi driver (core/agent/drv_pi.c) is tested without a model. Shapes follow pi 1.9.0 as run on 2026-12-11
(docs/design/agent/pi.md, "实测"): a bash tool's updates carry all its output so far; a steer comes as a user message
after the running reply's tools; an error is the assistant's message_end with stopReason "error"; a turn ends with
agent_settled.

What a message says picks what it does:
  "stream output"  a bash tool printing 30 lines, one each 0.1 s, then a short answer
  "ask me"         an extension's select ("Pick a colour", Red / Blue), the answer said back
  "confirm me"     an extension's confirm with a 1.5 s timeout: unanswered, pi gives up by itself (says nothing)
  "steady"         text every 0.2 s for 8 s; a steer during it is answered after it; abort stops it
  "fail"           the model's error
  anything else    a thought and a short answer
--session <path> reopens a session file this mock wrote (else: "No session found" on stderr, exit 1)."""
import json, os, sys, tempfile, threading, time, uuid
for _s in (sys.stdin, sys.stdout, sys.stderr):
    _s.reconfigure(encoding="utf-8")

LOCK = threading.Lock()
MODELS = [
    {"id": "mock-small", "name": "Mock Small", "provider": "mockai", "reasoning": False, "input": ["text"], "contextWindow": 100000,
     "cost": {"input": 0, "output": 0, "cacheRead": 0, "cacheWrite": 0}},
    {"id": "mock-big", "name": "Mock Big", "provider": "mockai", "reasoning": True, "input": ["text", "image"], "contextWindow": 200000,
     "cost": {"input": 1, "output": 2, "cacheRead": 0, "cacheWrite": 0}},
]
LEVELS = {"mock-small": ["off"], "mock-big": ["minimal", "low", "medium", "high"]}
STATE = {"model": MODELS[1], "level": "low", "name": None, "messages": [], "file": None, "id": None, "busy": False}
ABORT = threading.Event()
STEERS = []
WAITING = {}   # extension dialogs: id -> (event, [answer])

def send(obj):
    with LOCK:
        sys.stdout.write(json.dumps(obj) + "\n")
        sys.stdout.flush()

def respond(cmd, ok=True, data=None, error=None):
    r = {"type": "response", "command": cmd.get("type")}
    if "id" in cmd: r["id"] = cmd["id"]
    r["success"] = ok
    if data is not None: r["data"] = data
    if error: r["error"] = error
    send(r)

def save():
    with open(STATE["file"], "w") as f:
        json.dump({"id": STATE["id"], "name": STATE["name"], "messages": STATE["messages"]}, f)

def open_session(arg):
    path = arg if arg and os.path.sep in arg else None
    if arg and not (path and os.path.exists(path)):
        sys.stderr.write("No session found matching '%s'\n" % arg)
        sys.exit(1)
    if path:
        with open(path) as f: d = json.load(f)
        STATE.update(file=path, id=d["id"], name=d.get("name"), messages=d["messages"])
    else:
        new_session()

def new_session(messages=None):
    sid = str(uuid.uuid4())
    STATE.update(id=sid, messages=messages or [], file=os.path.join(tempfile.gettempdir(), "mock-pi-%s.json" % sid))
    save()

def usage(i, o):
    return {"input": i, "output": o, "cacheRead": 0, "cacheWrite": 0, "totalTokens": i + o,
            "cost": {"input": 0, "output": 0, "cacheRead": 0, "cacheWrite": 0, "total": 0.01 if STATE["model"]["id"] == "mock-big" else 0}}

def stream_text(text, thought=None):
    send({"type": "message_start", "message": {"role": "assistant", "content": []}})
    ci = 0
    if thought:
        send({"type": "message_update", "assistantMessageEvent": {"type": "thinking_start", "contentIndex": 0}})
        send({"type": "message_update", "assistantMessageEvent": {"type": "thinking_delta", "contentIndex": 0, "delta": thought}})
        send({"type": "message_update", "assistantMessageEvent": {"type": "thinking_end", "contentIndex": 0, "content": thought}})
        ci = 1
    for k in range(0, len(text), 8):
        send({"type": "message_update", "usage": usage(100, k), "assistantMessageEvent": {"type": "text_delta", "contentIndex": ci, "delta": text[k:k + 8]}})
    send({"type": "message_end", "message": {"role": "assistant", "content": [{"type": "text", "text": text}], "stopReason": "stop", "usage": usage(100, len(text))}})

def user_msg(text):
    STATE["messages"].append({"role": "user", "text": text, "entryId": uuid.uuid4().hex[:8]})
    save()
    m = {"role": "user", "content": [{"type": "text", "text": text}]}
    send({"type": "message_start", "message": m})
    send({"type": "message_end", "message": m})

def deliver_steers():
    while STEERS:
        text = STEERS.pop(0)
        send({"type": "queue_update", "steering": list(STEERS), "followUp": []})
        user_msg(text)
        stream_text("steered: " + text)

def dialog(method, **fields):
    rid = str(uuid.uuid4())
    ev, box = threading.Event(), []
    WAITING[rid] = (ev, box)
    send(dict({"type": "extension_ui_request", "id": rid, "method": method}, **fields))
    t = fields.get("timeout")
    got = ev.wait(t / 1000.0 if t else 120)
    WAITING.pop(rid, None)
    return box[0] if got and box else None

def run(text):
    ABORT.clear()
    send({"type": "agent_start"})
    send({"type": "turn_start"})
    user_msg(text)
    aborted = False
    try:
        if "stream output" in text:
            send({"type": "message_start", "message": {"role": "assistant", "content": []}})
            send({"type": "message_end", "message": {"role": "assistant", "content": [{"type": "toolCall", "id": "call_1", "name": "bash"}], "stopReason": "toolUse", "usage": usage(50, 10)}})
            args = {"command": "make check"}
            send({"type": "tool_execution_start", "toolCallId": "call_1", "toolName": "bash", "args": args})
            out = ""
            send({"type": "tool_execution_update", "toolCallId": "call_1", "toolName": "bash", "args": args, "partialResult": {"content": []}})
            for i in range(1, 31):
                if ABORT.is_set(): break
                out += "step %02d of 30\n" % i
                send({"type": "tool_execution_update", "toolCallId": "call_1", "toolName": "bash", "args": args,
                      "partialResult": {"content": [{"type": "text", "text": out}], "details": {}}})
                time.sleep(0.1)
            send({"type": "tool_execution_end", "toolCallId": "call_1", "toolName": "bash", "durationMs": 3000, "isError": False,
                  "result": {"content": [{"type": "text", "text": out}], "structuredContent": {"output": out, "exit_code": 0, "truncated": False}}})
            send({"type": "turn_end", "toolResults": []})
            deliver_steers()
            send({"type": "turn_start"})
            stream_text("All 30 steps passed.")
        elif "ask me" in text:
            v = dialog("select", title="Pick a colour", options=["Red", "Blue"])
            stream_text("you picked %s" % v.get("value") if v and "value" in v else "you declined")
        elif "confirm me" in text:
            v = dialog("confirm", title="Write the file?", message="notes.txt", timeout=1500)
            stream_text("confirmed=%s" % (v.get("confirmed") if v else False))   # (pi 1.9.0: past its timeout the extension gets false)
        elif "steady" in text:
            send({"type": "message_start", "message": {"role": "assistant", "content": []}})
            for k in range(40):
                if ABORT.is_set(): aborted = True; break
                send({"type": "message_update", "assistantMessageEvent": {"type": "text_delta", "contentIndex": 0, "delta": "tick %d. " % k}})
                time.sleep(0.2)
                if STEERS and k >= 5: break
            send({"type": "message_end", "message": {"role": "assistant", "content": [], "stopReason": "aborted" if aborted else "stop",
                                                     "errorMessage": "Request was aborted" if aborted else None, "usage": usage(10, 10)}})
            if not aborted:
                send({"type": "turn_end", "toolResults": []})
                deliver_steers()
        elif "fail" in text:
            send({"type": "message_start", "message": {"role": "assistant", "content": []}})
            send({"type": "message_end", "message": {"role": "assistant", "content": [], "stopReason": "error", "errorMessage": "400: mock model refused", "usage": usage(0, 0)}})
        else:
            stream_text("Hello from mock pi: " + text, thought="Thinking about it.")
        send({"type": "turn_end", "toolResults": []})
    finally:
        send({"type": "agent_end", "messages": []})
        send({"type": "agent_settled", "aborted": aborted or ABORT.is_set()})
        STATE["busy"] = False

def handle(cmd):
    t = cmd.get("type")
    if t == "get_state":
        respond(cmd, data={"model": STATE["model"], "thinkingLevel": STATE["level"], "isStreaming": STATE["busy"], "sessionFile": STATE["file"],
                           "sessionId": STATE["id"], "sessionName": STATE["name"], "messageCount": len(STATE["messages"])})
    elif t == "get_available_models":
        respond(cmd, data={"models": MODELS})
    elif t == "get_available_thinking_levels":
        respond(cmd, data={"levels": LEVELS[STATE["model"]["id"]]})
    elif t == "get_commands":
        respond(cmd, data={"commands": [{"name": "review", "description": "Review the changes", "source": "prompt"},
                                        {"name": "skill:tidy", "description": "Tidy the code", "source": "skill"}]})
    elif t == "get_session_stats":
        n = len(STATE["messages"])
        respond(cmd, data={"sessionId": STATE["id"], "tokens": {"input": 100 * n, "output": 20 * n, "total": 120 * n}, "cost": 0.02 * n,
                           "contextUsage": {"tokens": 1200 * n, "contextWindow": STATE["model"]["contextWindow"], "percent": 1}})
    elif t == "set_model":
        m = [x for x in MODELS if x["id"] == cmd.get("modelId") and x["provider"] == cmd.get("provider")]
        if not m: respond(cmd, False, error="Model not found: %s/%s" % (cmd.get("provider"), cmd.get("modelId"))); return
        STATE["model"] = m[0]
        if STATE["level"] not in LEVELS[m[0]["id"]]: STATE["level"] = LEVELS[m[0]["id"]][0]
        respond(cmd, data=m[0])
    elif t == "set_thinking_level":
        if cmd.get("level") not in LEVELS[STATE["model"]["id"]]: respond(cmd, False, error="Unsupported level"); return
        STATE["level"] = cmd["level"]
        respond(cmd)
    elif t == "set_session_name":
        STATE["name"] = cmd.get("name"); save()
        respond(cmd)
        send({"type": "session_info_changed", "name": STATE["name"]})
    elif t == "prompt":
        if STATE["busy"]:
            respond(cmd, False, error="Agent is already processing. Specify streamingBehavior ('steer' or 'followUp') to queue the message."); return
        STATE["busy"] = True
        respond(cmd, data={"disposition": "started"})
        threading.Thread(target=run, args=(cmd.get("message", ""),), daemon=True).start()
    elif t == "steer":
        if not STATE["busy"]: respond(cmd, False, error="Agent is not running"); return
        STEERS.append(cmd.get("message", ""))
        respond(cmd, data={"disposition": "queued"})
        send({"type": "queue_update", "steering": list(STEERS), "followUp": []})
    elif t == "clear_queue":
        q = list(STEERS); STEERS.clear()
        respond(cmd, data={"steering": q, "followUp": []})
    elif t == "abort":
        ABORT.set()
        for ev, box in list(WAITING.values()): ev.set()
        while STATE["busy"]: time.sleep(0.02)
        respond(cmd)
    elif t == "compact":
        send({"type": "compaction_start", "reason": "manual"})
        res = {"summary": "summary", "firstKeptEntryId": "x", "tokensBefore": 5000, "estimatedTokensAfter": 800}
        send({"type": "compaction_end", "reason": "manual", "result": res, "aborted": False, "willRetry": False})
        respond(cmd, data=res)
    elif t == "get_fork_messages":
        respond(cmd, data={"messages": [{"entryId": m["entryId"], "text": m["text"]} for m in STATE["messages"]]})
    elif t == "fork":
        at = [i for i, m in enumerate(STATE["messages"]) if m["entryId"] == cmd.get("entryId")]
        if not at: respond(cmd, False, error="Entry not found"); return
        text = STATE["messages"][at[0]]["text"]
        new_session(STATE["messages"][:at[0]])
        respond(cmd, data={"text": text, "cancelled": False})
    elif t == "extension_ui_response":
        w = WAITING.get(cmd.get("id"))
        if w: w[1].append(cmd); w[0].set()
    else:
        respond(cmd, False, error="Unknown command: %s" % t)

def main():
    args = sys.argv[1:]
    sess = args[args.index("--session") + 1] if "--session" in args else None
    if "--model" in args:
        want = args[args.index("--model") + 1]
        STATE["model"] = next((m for m in MODELS if "%s/%s" % (m["provider"], m["id"]) == want or m["id"] == want), STATE["model"])
    if "--thinking" in args and args[args.index("--thinking") + 1] in LEVELS[STATE["model"]["id"]]:
        STATE["level"] = args[args.index("--thinking") + 1]
    if STATE["level"] not in LEVELS[STATE["model"]["id"]]: STATE["level"] = LEVELS[STATE["model"]["id"]][0]
    open_session(sess)
    if os.environ.get("YCODE_DATA_DIR"):   # each start's arguments, for the test to look at
        with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-pi-starts"), "a") as f: f.write(" ".join(args) + "\n")
    sys.stderr.write("[Providers] mock pi started\n")
    send({"type": "extension_ui_request", "id": str(uuid.uuid4()), "method": "setStatus", "statusKey": "x", "statusText": "\u001b[38;5;102mready\u001b[39m"})
    for line in sys.stdin:
        line = line.strip()
        if not line: continue
        try: cmd = json.loads(line)
        except ValueError: send({"type": "response", "command": "parse", "success": False, "error": "Failed to parse command"}); continue
        threading.Thread(target=handle, args=(cmd,), daemon=True).start() if cmd.get("type") == "abort" else handle(cmd)

main()
