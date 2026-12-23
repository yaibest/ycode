"""A pretend service for the self tests' own channel (src/core/bot/ch_test.c; the self test BOTCHAN; no network): POST
/login (the id "the-app", the secret 'pa"ss\\word{}', else 401) gives a session; GET /events (held at most a second) and
POST /send want it in the Authorization header. Events to give come from <dir>/ct-inbox.jsonl (JSON a line, n its
number); what ycode sends goes to <dir>/ct-sent.jsonl, each with the msg it became. It listens on 127.0.0.1, a free port
written to <dir>/ct-port. Usage: python3 -I tests/mock_channel.py <dir>"""
import json, os, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

D = sys.argv[1]
SECRET = 'pa"ss\\word{}'
LOCK = threading.Lock()
SENT = [0]

def inbox():
    try:
        with open(os.path.join(D, "ct-inbox.jsonl"), encoding="utf-8") as f:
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
    def route(self):
        u = urlparse(self.path)
        n = int(self.headers.get("Content-Length") or 0)
        try: body = json.loads(self.rfile.read(n) or b"{}") if n else {}
        except ValueError: return self.answer(400, {})
        if u.path == "/login":
            if body != {"id": "the-app", "secret": SECRET}: return self.answer(401, {})
            return self.answer(200, {"session": "s-1"})
        if self.headers.get("Authorization") != "Bearer s-1": return self.answer(401, {})
        if u.path == "/events":
            after = int(parse_qs(u.query).get("after", ["0"])[0])
            end = time.time() + 1.0
            while True:
                got = [x for x in inbox() if x.get("n", 0) > after]
                if got or time.time() > end: return self.answer(200, {"events": got})
                time.sleep(0.1)
        if u.path == "/send":
            with LOCK, open(os.path.join(D, "ct-sent.jsonl"), "a", encoding="utf-8") as f:
                SENT[0] += 1
                msg = "%d-%d" % (os.getpid(), SENT[0])
                f.write(json.dumps({"msg": msg, **body}, ensure_ascii=False) + "\n")
            return self.answer(200, {"msg": msg})
        return self.answer(404, {})
    def do_GET(self): self.route()
    def do_POST(self): self.route()

srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
with open(os.path.join(D, "ct-port"), "w") as f: f.write(str(srv.server_address[1]))
srv.serve_forever()
