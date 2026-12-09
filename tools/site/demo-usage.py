#!/usr/bin/env python3
"""Writes the demo home's agent session logs, for the website's usage page shots (tools/site/demo-env.sh): 90 days of
Claude Code and Codex sessions on the demo's projects, weekdays busier than weekends, a few today. Formats as in
tests/usage_logs.py (which tests the parser on stranger data); here the names and amounts read like a person's.

    tools/site/demo-usage.py <home> <projects folder>
"""
import json, os, random, sys, time

home, code = sys.argv[1], sys.argv[2]
rnd = random.Random(2026)
now = time.time()
PROJECTS = ["ycode", "ycode", "ycode", "acme-shop", "acme-shop", "tern", "atlas-api", "quill", "pixel-notes", "lumen-docs"]
CLAUDE = [("claude-opus-5-5", 5), ("claude-sonnet-5-5", 3), ("claude-haiku-5-5", 2)]
CODEX = ["gpt-6.2-sol", "gpt-6.2-sol", "gpt-6-sol"]


def iso(t):
    return time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(t)) + ".000Z"


def pick(weighted):
    total = sum(w for _, w in weighted)
    r = rnd.uniform(0, total)
    for v, w in weighted:
        r -= w
        if r <= 0:
            return v
    return weighted[-1][0]


def day_start(back):
    t = time.localtime(now - back * 86400)
    return time.mktime((t.tm_year, t.tm_mon, t.tm_mday, 9, 0, 0, 0, 0, -1))


n = 0
for back in range(90):
    weekday = time.localtime(now - back * 86400).tm_wday < 5
    sessions = rnd.randint(3, 9) if weekday else rnd.randint(0, 3)
    if back == 0:
        sessions = 4
    for s in range(sessions):
        proj = os.path.join(code, rnd.choice(PROJECTS))
        start = day_start(back) + rnd.randint(0, 9 * 3600)
        if back == 0:
            start = min(start, now - 600 * (s + 1))
        if rnd.random() < 0.8:   # Claude Code
            d = os.path.join(home, ".claude", "projects", proj.replace("/", "-"))
            os.makedirs(d, exist_ok=True)
            model = pick(CLAUDE)
            with open(os.path.join(d, "%08x.jsonl" % rnd.getrandbits(32)), "a") as f:
                for r in range(rnd.randint(6, 40)):
                    t = start + r * rnd.randint(20, 90)
                    line = {"type": "assistant", "timestamp": iso(t), "sessionId": "s%d-%d" % (back, s), "cwd": proj,
                            "requestId": "req_%d_%d_%d" % (back, s, r),
                            "message": {"id": "msg_%d_%d_%d" % (back, s, r), "model": model, "role": "assistant",
                                        "content": [{"type": "text", "text": "..."}],
                                        "usage": {"input_tokens": rnd.randint(4, 300), "output_tokens": rnd.randint(80, 2400),
                                                  "cache_read_input_tokens": rnd.randint(20000, 160000),
                                                  "cache_creation_input_tokens": rnd.randint(0, 8000)}}}
                    f.write(json.dumps(line) + "\n")
                    n += 1
        else:   # Codex
            day = time.strftime("%Y/%m/%d", time.localtime(start))
            d = os.path.join(home, ".codex", "sessions", day)
            os.makedirs(d, exist_ok=True)
            sid = "cx-%d-%d" % (back, s)
            lines = [{"timestamp": iso(start), "type": "session_meta", "payload": {"id": sid, "cwd": proj, "model_provider": "openai"}},
                     {"timestamp": iso(start), "type": "turn_context", "payload": {"turn_id": "t" + sid, "model": rnd.choice(CODEX)}}]
            tot = [0, 0, 0]
            for r in range(rnd.randint(3, 14)):
                last = [rnd.randint(12000, 70000), 0, rnd.randint(150, 2500)]
                last[1] = last[0] * 4 // 5
                tot = [a + b for a, b in zip(tot, last)]
                u = lambda v: {"input_tokens": v[0], "cached_input_tokens": v[1], "output_tokens": v[2], "reasoning_output_tokens": v[2] // 3}
                lines.append({"timestamp": iso(start + r * 45), "type": "event_msg",
                              "payload": {"type": "token_count", "info": {"total_token_usage": u(tot), "last_token_usage": u(last)}}})
                n += 1
            with open(os.path.join(d, "rollout-%s.jsonl" % sid), "w") as f:
                f.write("".join(json.dumps(x) + "\n" for x in lines))
print("demo-usage: %d requests" % n)
