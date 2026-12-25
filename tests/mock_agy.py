#!/usr/bin/env python3
"""A stand-in for agy (Antigravity's CLI), as 1.6.4 is:

  -p /usage --output-format json, usage --json   its plan's groups, with no turn (with --spend: a turn and tokens, the
                                                 guard: ycode stops asking that way)
  login --status, login --no-browser             text; the login's code is read from stdin ("good-<name>" is <name>'s)
  acp [--gemini-dir=<dir>]                       a small ACP server: session/new needs a login; a prompt says whose it is

The login. Without AGY_CLI_FORCE_FILE_TOKEN_STORAGE it is the keychain's whatever the folder ("owner@example.com",
always there); with it, the file mock-login in the folder (--gemini-dir, else $HOME/.gemini). While mock-agy-leaks is in
YCODE_DATA_DIR the variable does nothing, as on the day agy drops it. Each run is a line in mock-agy-runs."""
import json, os, sys

args = sys.argv[1:]
data = os.environ.get("YCODE_DATA_DIR", "")
leaks = data and os.path.exists(os.path.join(data, "mock-agy-leaks"))
folder = next((a.split("=", 1)[1] for a in args if a.startswith("--gemini-dir=")), None)
if folder and "acp" not in args:
    sys.exit("error: unknown flag: --gemini-dir")
folder = folder or os.path.join(os.path.expanduser("~"), ".gemini")
own = os.environ.get("AGY_CLI_FORCE_FILE_TOKEN_STORAGE") == "1" and not leaks
token = os.path.join(folder, "mock-login")

def who():
    if not own: return "owner@example.com"
    try:
        with open(token) as f: return f.read().strip()
    except OSError: return None

def note(what):
    if data:
        with open(os.path.join(data, "mock-agy-runs"), "a") as f:
            f.write("%s %s %s key=%d\n" % (what, os.path.basename(os.path.dirname(folder)), who() or "-", bool(os.environ.get("GEMINI_API_KEY"))))

def usage():
    spend = "--spend" in args
    left = 0.25 if who() != "owner@example.com" else 0.86
    print(json.dumps({"conversation_id": "", "status": "SUCCESS", "response": "...", "duration_seconds": 0,
        "num_turns": 1 if spend else 0, "usage": {"input_tokens": 9 if spend else 0, "output_tokens": 0, "total_tokens": 9 if spend else 0},
        "command": {"name": "usage", "data": {"groups": [
            {"name": "Gemini Models", "buckets": [
                {"id": "gemini-weekly", "window": "weekly", "remaining_fraction": left, "reset_time": "2100-01-07T12:00:00Z"},
                {"id": "gemini-5h", "window": "5h", "remaining_fraction": 0.997, "reset_time": "2100-01-01T16:00:00Z"}]},
            {"name": "Claude and GPT models", "buckets": [
                {"id": "3p-weekly", "window": "weekly", "remaining_fraction": 1, "reset_time": "1970-01-01T00:00:00Z"}]}]}}}))

def send(o):
    sys.stdout.write(json.dumps(o) + "\n"); sys.stdout.flush()

def acp():
    n = 0
    for line in sys.stdin:
        m = json.loads(line)
        rid, method, p = m.get("id"), m.get("method"), m.get("params") or {}
        if method == "initialize":
            send({"jsonrpc": "2.0", "id": rid, "result": {"protocolVersion": 1, "agentInfo": {"name": "agy", "version": "1.6.4"},
                  "authMethods": [{"id": "google", "name": "Google"}], "agentCapabilities": {"loadSession": True}}})
        elif method in ("session/new", "session/load"):
            note(method)
            if not who():
                send({"jsonrpc": "2.0", "id": rid, "error": {"code": -32000, "message": "Authentication required"}})
                continue
            n += 1
            send({"jsonrpc": "2.0", "id": rid, "result": {"sessionId": p.get("sessionId") or "agy-%d-%d" % (os.getpid(), n)}})
        elif method == "session/prompt":
            send({"jsonrpc": "2.0", "method": "session/update", "params": {"sessionId": p["sessionId"], "update": {
                "sessionUpdate": "agent_message_chunk", "messageId": "m1", "content": {"type": "text", "text": "agy account: " + (who() or "nobody")}}}})
            send({"jsonrpc": "2.0", "id": rid, "result": {"stopReason": "end_turn"}})
        elif rid is not None:
            send({"jsonrpc": "2.0", "id": rid, "error": {"code": -32601, "message": "unknown method " + str(method)}})

if "-p" in args and "/usage" in args: usage()
elif "usage" in args:
    if not who(): sys.exit("Please sign in to view account usage")
    usage()
elif "login" in args and "--status" in args:
    note("status")
    if who(): print("Signed in as %s (Google OAuth)." % who())
    else: sys.exit("Error: not signed in; run 'agy login' to sign in")
elif "login" in args:
    print("Open this URL in a browser to sign in with Google:\n\n  https://accounts.example.test/o/oauth2/auth?state=mock&code_challenge=x\n\n"
          "Paste the authorization code (or full callback URL) and press Enter:", flush=True)
    code = sys.stdin.readline().strip()
    if not code.startswith("good-"): sys.exit("Error: login failed: the authorization code was not accepted")
    os.makedirs(folder, exist_ok=True)
    with open(token, "w") as f: f.write(code[5:] + "@example.com")
elif "acp" in args: acp()
