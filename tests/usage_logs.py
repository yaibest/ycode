#!/usr/bin/env python3
"""Writes a home folder of agent CLI session files for the usage statistics' self test (USAGESTATS): Claude Code's
projects/*.jsonl (with the repeated content blocks it writes), Codex's rollout files (one compressed when zstd is
installed), omp's sessions; a year of days, a dozen models, forty projects, some of it today. Last calendar year has
all forty whatever today is (in January this year has next to none yet).

    tests/usage_logs.py <home>          prints the totals it wrote, "claude_requests=N codex_requests=N omp_requests=N"
"""
import json, os, random, subprocess, sys, time

home = sys.argv[1]
rnd = random.Random(7)
now = time.time()
MODELS = ["claude-opus-5-5", "claude-sonnet-5-5", "claude-haiku-5-5", "glm-4.6", "kimi-k2", "deepseek-v4", "MiniMax-M2",
          "qwen3-coder", "claude-fable-5-1", "model-with-a-very-long-name-that-has-to-be-cut-somewhere", "m10", "m11"]
CODEX_MODELS = ["gpt-6-sol", "gpt-5.5"]

def iso(t):
    return time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(t)) + ".000Z"

def when(day_back):
    return now - day_back * 86400 - rnd.randint(0, 3600 * 6)

counts = {"claude": 0, "codex": 0, "omp": 0}
# Claude: 60 sessions over the year, the last few today
for s in range(60):
    proj = f"/work/project-{s % 40:02d}"
    d = os.path.join(home, ".claude", "projects", proj.replace("/", "-"))
    os.makedirs(d, exist_ok=True)
    back = 0 if s < 4 else rnd.randint(0, 364)
    with open(os.path.join(d, f"session-{s}.jsonl"), "w") as f:
        for r in range(rnd.randint(3, 12)):
            t = when(back) + r * 60
            line = {"type": "assistant", "timestamp": iso(t), "sessionId": f"s{s}", "cwd": proj, "requestId": f"req_{s}_{r}",
                    "message": {"id": f"msg_{s}_{r}", "model": MODELS[(s + r) % len(MODELS)], "role": "assistant",
                                "content": [{"type": "text", "text": "..."}],
                                "usage": {"input_tokens": rnd.randint(5, 500), "output_tokens": rnd.randint(50, 5000),
                                          "cache_read_input_tokens": rnd.randint(10000, 900000), "cache_creation_input_tokens": rnd.randint(0, 20000)}}}
            f.write(json.dumps(line) + "\n")
            f.write(json.dumps(line) + "\n")   # its next content block: the same usage again
            counts["claude"] += 1
# Codex: 12 sessions, the newest today
for s in range(12):
    back = 0 if s == 0 else rnd.randint(1, 300)
    t0 = when(back)
    day = time.strftime("%Y/%m/%d", time.localtime(t0))
    d = os.path.join(home, ".codex", "sessions", day)
    os.makedirs(d, exist_ok=True)
    lines = [{"timestamp": iso(t0), "type": "session_meta", "payload": {"id": f"cx-{s}", "cwd": f"/work/project-{s:02d}", "model_provider": "openai"}},
             {"timestamp": iso(t0), "type": "turn_context", "payload": {"turn_id": f"t{s}", "model": CODEX_MODELS[s % 2]}}]
    tot = [0, 0, 0]
    for r in range(rnd.randint(2, 6)):
        last = [rnd.randint(10000, 90000), 0, rnd.randint(100, 3000)]
        last[1] = last[0] * 3 // 4
        tot = [a + b for a, b in zip(tot, last)]
        u = lambda v: {"input_tokens": v[0], "cached_input_tokens": v[1], "output_tokens": v[2], "reasoning_output_tokens": 0}
        lines.append({"timestamp": iso(t0 + r * 30), "type": "event_msg", "payload": {"type": "token_count", "info": {"total_token_usage": u(tot), "last_token_usage": u(last)}}})
        counts["codex"] += 1
    path = os.path.join(d, f"rollout-{s}.jsonl")
    with open(path, "w") as f:
        f.write("".join(json.dumps(l) + "\n" for l in lines))
    if s == 5 and subprocess.run(["sh", "-c", "command -v zstd"], capture_output=True).returncode == 0:
        subprocess.run(["zstd", "-q", "--rm", path])   # an old session compressed, as Codex does
# omp: one session today
d = os.path.join(home, ".omp", "agent", "sessions", "--work-omp--")
os.makedirs(d, exist_ok=True)
with open(os.path.join(d, "omp-1.jsonl"), "w") as f:
    f.write(json.dumps({"type": "session", "id": "omp1", "timestamp": iso(now), "cwd": "/work/omp"}) + "\n")
    for r in range(5):
        f.write(json.dumps({"type": "message", "id": f"e{r}", "timestamp": iso(now - 600 + r), "message": {"role": "assistant", "provider": "openai-codex",
                "model": "gpt-6.2-astra", "usage": {"input": 1000, "output": 200, "cacheRead": 50000, "cacheWrite": 0, "cost": {"total": 0.05}}}}) + "\n")
        counts["omp"] += 1
# last year, a session of each project: a week and more apart, the first in January and the last in December
year = time.localtime(now).tm_year - 1
for s in range(40):
    proj = f"/work/project-{s:02d}"
    t = time.mktime((year, 1, 5 + s * 9, 12, 0, 0, 0, 0, -1))
    with open(os.path.join(home, ".claude", "projects", proj.replace("/", "-"), f"session-last-{s}.jsonl"), "w") as f:
        f.write(json.dumps({"type": "assistant", "timestamp": iso(t), "sessionId": f"l{s}", "cwd": proj, "requestId": f"req_l{s}",
                            "message": {"id": f"msg_l{s}", "model": MODELS[s % len(MODELS)], "role": "assistant", "content": [{"type": "text", "text": "..."}],
                                        "usage": {"input_tokens": 300, "output_tokens": 2000, "cache_read_input_tokens": 200000, "cache_creation_input_tokens": 5000}}}) + "\n")
        counts["claude"] += 1
print(" ".join(f"{k}_requests={v}" for k, v in counts.items()))
