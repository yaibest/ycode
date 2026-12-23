"""A pretend Telegram Bot API for the self test BOTTG (no network): getMe, getUpdates (long polling, held at most a
second), sendMessage and answerCallbackQuery, for the token 123:TEST only (any other: 401). Updates to give come from
<dir>/tg-inbox.jsonl (a JSON update a line, update_id included); what ycode sends goes to <dir>/tg-sent.jsonl. It
listens on 127.0.0.1, a free port written to <dir>/tg-port. Usage: python3 -I tests/mock_telegram.py <dir>"""
import json, os, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

D = sys.argv[1]
TOKEN = "123:TEST"
LOCK = threading.Lock()
SENT = [0]

def inbox():
    try:
        with open(os.path.join(D, "tg-inbox.jsonl"), encoding="utf-8") as f:
            return [json.loads(l) for l in f if l.strip()]
    except FileNotFoundError:
        return []

class H(BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def answer(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def route(self, method):
        u = urlparse(self.path)
        parts = u.path.split("/")   # ["", "bot<token>", "<method>"]
        if len(parts) < 3 or not parts[1].startswith("bot"): return self.answer(404, {"ok": False, "description": "Not Found"})
        if parts[1][3:] != TOKEN: return self.answer(401, {"ok": False, "error_code": 401, "description": "Unauthorized"})
        name = parts[2]
        n = int(self.headers.get("Content-Length") or 0)
        body = json.loads(self.rfile.read(n) or b"{}") if n else {}
        if name == "getMe": return self.answer(200, {"ok": True, "result": {"id": 900, "is_bot": True, "first_name": "Pager", "username": "PagerBot"}})
        if name == "getUpdates":
            q = parse_qs(u.query)
            off = int(q.get("offset", ["0"])[0])
            end = time.time() + 1.0
            while True:
                got = [x for x in inbox() if x.get("update_id", 0) >= off]
                if got or time.time() > end: return self.answer(200, {"ok": True, "result": got})
                time.sleep(0.1)
        if name in ("sendMessage", "answerCallbackQuery"):
            with LOCK, open(os.path.join(D, "tg-sent.jsonl"), "a", encoding="utf-8") as f: f.write(json.dumps({"method": name, **body}, ensure_ascii=False) + "\n")
            SENT[0] += 1
            return self.answer(200, {"ok": True, "result": {"message_id": 5000 + SENT[0], "chat": {"id": body.get("chat_id")}} if name == "sendMessage" else True})
        return self.answer(404, {"ok": False, "description": "Not Found"})
    def do_GET(self): self.route("GET")
    def do_POST(self): self.route("POST")

srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
with open(os.path.join(D, "tg-port"), "w") as f: f.write(str(srv.server_address[1]))
srv.serve_forever()
