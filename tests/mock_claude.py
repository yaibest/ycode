#!/usr/bin/env python3
"""A scripted stand-in for Claude Code's stream-json control protocol (the flags drv_claude.c passes are
taken and ignored), so the Claude driver is tested without a model. Shapes follow Claude Code 2.1.319
as captured on 2026-11-27 (research/ycode-对话页优化设计.html 11).

A message with "subagent" in it: an Agent tool call whose sub-agent reads a file and runs a command
(its messages carry parent_tool_use_id), then hands its report back. Any other message: a short answer."""
import json, sys, threading, time, uuid

SESSION = "mock-claude-" + uuid.uuid4().hex[:8]
import os
if os.environ.get("YCODE_DATA_DIR"):   # each start counted, for the hibernation test
    with open(os.path.join(os.environ["YCODE_DATA_DIR"], "mock-claude-starts"), "a") as f: f.write(SESSION + (" resume" if any(a.startswith("--resume") for a in sys.argv) else "") + "\n")
MODELS = [
    {"value": "default", "resolvedModel": "mock-big", "displayName": "Default", "supportsEffort": True,
     "supportedEffortLevels": ["low", "medium", "high"]},
    {"value": "small", "resolvedModel": "mock-small", "displayName": "Small", "supportsEffort": False},
]
effort = "medium"

LOCK = threading.Lock()   # the background branch writes from a thread of its own
ACTIVE = threading.Event()   # a "steady" turn runs (in a thread): a user message now is steered into it
STEERS = []
LIMITED = []   # "limit" was refused once: the next time it goes through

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

def tool_result(tool_id, text, parent=None):
    send({"type": "user", "parent_tool_use_id": parent,
          "message": {"role": "user", "content": [{"type": "tool_result", "tool_use_id": tool_id, "content": text}]}})

def turn(text):
    send({"type": "system", "subtype": "init", "session_id": SESSION, "model": "mock-big", "permissionMode": "default",
          "slash_commands": [], "tools": ["Agent", "Read", "Bash"]})
    send({"type": "rate_limit_event", "rate_limit_info": {"status": "allowed", "resetsAt": int(time.time()) + 3600, "rateLimitType": "five_hour",
          "utilization": 0.34, "unifiedWindows": {"five_hour": {"utilization": 0.34, "resetsAt": int(time.time()) + 3600, "status": "allowed"},
                                                  "seven_day": {"utilization": 0.77, "resetsAt": int(time.time()) + 86400, "status": "allowed_warning"}}}})
    if "limit" in text and not LIMITED:   # the usage limit hit, reset in 2 s (rate_limit_event "rejected", the result an error)
        LIMITED.append(1)
        send({"type": "rate_limit_event", "rate_limit_info": {"status": "rejected", "resetsAt": int(time.time()) + 2, "rateLimitType": "five_hour",
              "utilization": 1.0, "unifiedWindows": {"five_hour": {"utilization": 1.0, "resetsAt": int(time.time()) + 2, "status": "rejected"}}}})
        send({"type": "result", "subtype": "success", "is_error": True, "result": "You've hit your limit", "session_id": SESSION})
        return True
    if "steady" in text:   # a turn that takes a while; what is written meanwhile is read by it (as 2.1.319 does)
        def run():
            bash = "toolu_s_" + uuid.uuid4().hex[:6]
            assistant([{"type": "tool_use", "id": bash, "name": "Bash", "input": {"command": "sleep 2"}}])
            time.sleep(2.5)
            tool_result(bash, "")
            say("first" + "".join(" / " + s for s in STEERS))
            del STEERS[:]
            send({"type": "result", "subtype": "success", "is_error": False, "session_id": SESSION, "total_cost_usd": 0.0,
                  "usage": {"input_tokens": 1, "output_tokens": 1}})
            ACTIVE.clear()
        ACTIVE.set()
        threading.Thread(target=run, daemon=True).start()
        return False
    if text.startswith("/context"):   # a local command: its answer whole, nothing streamed (as 2.1.319)
        assistant([{"type": "text", "text": "## Context Usage\n\n**Tokens:** 25.3k / 200k (13%)"}])
    elif text.startswith("/compact"):   # status compacting, then its boundary (captured 2026-11-27)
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
    elif "background" in text:   # a shell left running past the turn: listed until it ends, 1.5 s later
        bash = "toolu_b_" + uuid.uuid4().hex[:6]
        assistant([{"type": "tool_use", "id": bash, "name": "Bash", "input": {"command": "sleep 2", "description": "wait a little", "run_in_background": True}}])
        send({"type": "system", "subtype": "background_tasks_changed", "tasks": [{"task_id": "bg1", "task_type": "local_bash", "description": "wait a little"}]})
        send({"type": "system", "subtype": "task_started", "task_id": "bg1", "tool_use_id": bash, "is_backgrounded": True, "task_type": "local_bash"})
        tool_result(bash, "Command running in background with ID: bg1.")
        say("Started it.")
        def ended():
            time.sleep(1.5)
            send({"type": "system", "subtype": "task_notification", "task_id": "bg1", "tool_use_id": bash, "status": "completed", "summary": "done"})
            send({"type": "system", "subtype": "background_tasks_changed", "tasks": []})
        threading.Thread(target=ended, daemon=True).start()
    else:
        say("Done.")
    send({"type": "result", "subtype": "success", "is_error": False, "session_id": SESSION, "total_cost_usd": 0.0,
          "usage": {"input_tokens": 1, "output_tokens": 1}})
    return True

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
                {"name": "compact", "description": "Clear conversation history but keep a summary in context", "argumentHint": "<optional custom summarization instructions>"},
                {"name": "context", "description": "Visualize current context usage", "argumentHint": ""},
                {"name": "code-review", "description": "Review the changes since a fixed point (user)", "argumentHint": "[base]"}]})
        elif sub == "get_settings":
            control_answer(rid, {"effective": {}, "applied": {"model": "mock-big", "effort": effort}})
        elif sub == "apply_flag_settings":
            effort = req.get("settings", {}).get("effortLevel", effort)
            control_answer(rid, {})
        else:
            control_answer(rid, {})
    elif kind == "user":
        content = msg.get("message", {}).get("content", [])
        text = " ".join(b.get("text", "") for b in content if isinstance(b, dict))
        if ACTIVE.is_set(): STEERS.append(text); continue   # into the running turn
        turn(text)
