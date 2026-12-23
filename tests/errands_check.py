"""errands_check.py <file> claude|codex: every agent sent to find something out (tests/mock_*.py wrote how each was started)
was started able to look only, with nothing of the person's: no settings, instructions, MCP servers, no session kept."""
import json, sys

bad, n, kinds = [], 0, set()
try:
    lines = open(sys.argv[1], encoding="utf-8").read().splitlines()
except OSError as e:
    sys.exit("errands_check: %s" % e)
for line in lines:
    e = json.loads(line)
    n += 1
    def want(ok, what):
        if not ok: bad.append("%s: %s" % (e["question"][:40], what))
    want(e["cli"] == sys.argv[2], "is " + e["cli"])
    if e["cli"] == "claude":
        a = e["argv"]
        web = "--tools=WebSearch,WebFetch" in a
        kinds.add(web)
        want(web or "--tools=Read,Grep,Glob" in a, "tools")
        for f in ("--setting-sources=", "--strict-mcp-config", "--no-session-persistence", "--permission-mode=default"): want(f in a, "no " + f)
        want(not any("bypass" in x or "dangerously" in x or x.startswith("--mcp-config") or x.startswith("--resume") for x in a), "too much")
        want(e["mcp"] == [], "servers %s" % e["mcp"])
        want(e["cwd"].endswith("/agents/errand") == web, "in " + e["cwd"])   # (on the web: not in the project)
    else:
        s = e["start"]
        c = s.get("config") or {}
        kinds.add(c.get("web_search") != "disabled")
        want(s.get("sandbox") == "read-only" and s.get("approvalPolicy") == "never" and s.get("ephemeral") is True, "start %s" % s)
        want(c.get("project_doc_max_bytes") == 0 and "web_search" in c, "config %s" % c)
        want("features.apps=false" in e["argv"] and "features.plugins=false" in e["argv"], "the connectors, the plugins")
        want(all(v.get("enabled") is False for v in (c.get("mcp_servers") or {}).values()), "servers on")
if not n: bad.append("nobody was sent")
if sys.argv[2] == "claude" and kinds != {True, False}: bad.append("not both kinds")
for b in bad[:8]: print("errands_check: " + b, file=sys.stderr)
sys.exit(1 if bad else 0)
