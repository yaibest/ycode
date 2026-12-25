"""A pretend Telegram Bot API for the self test BOTTG (no network): getMe, getUpdates (long polling, held at most a
second), sendMessage and answerCallbackQuery, for the token 123:TEST only (any other: 401). Updates to give come from
<dir>/tg-inbox.jsonl (a JSON update a line, update_id included); what ycode sends goes to <dir>/tg-sent.jsonl. It
listens on 127.0.0.1, a free port written to <dir>/tg-port. Files (BOTFILES): a file_id is "<any>-<size>", its bytes made
up; the ones downloaded are named in <dir>/tg-fetched.txt; sendPhoto and sendDocument say in tg-sent.jsonl what came (its
name, size, SHA-256); a photo named narrow* is refused as one, and the file named in <dir>/tg-remove goes with it. Usage: python3 -I tests/mock_telegram.py <dir> [port]"""
import hashlib, json, os, re, sys, threading, time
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
        if len(parts) > 3 and parts[1] == "file" and parts[2] == "bot" + TOKEN: return self.download(parts[-1])
        if len(parts) < 3 or not parts[1].startswith("bot"): return self.answer(404, {"ok": False, "description": "Not Found"})
        if parts[1][3:] != TOKEN: return self.answer(401, {"ok": False, "error_code": 401, "description": "Unauthorized"})
        name = parts[2]
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n) if n else b""
        if name in ("sendPhoto", "sendDocument"): return self.upload(name, raw)
        body = json.loads(raw or b"{}")
        if name == "getFile":
            fid = body.get("file_id", "")
            if fid.startswith("gone"): return self.answer(400, {"ok": False, "description": "Bad Request: wrong file_id"})
            return self.answer(200, {"ok": True, "result": {"file_id": fid, "file_path": "documents/" + fid}})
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
    def download(self, fid):
        with LOCK, open(os.path.join(D, "tg-fetched.txt"), "a") as f: f.write(fid + "\n")
        size = int(fid.rsplit("-", 1)[1])
        self.send_response(200)
        self.send_header("Content-Length", str(size))
        self.end_headers()
        self.wfile.write((b"0123456789abcdef" * (size // 16 + 1))[:size])
    def upload(self, method, raw):
        b = re.search(r"boundary=(\S+)", self.headers.get("Content-Type", "")).group(1).encode()
        got = {"method": method}
        for part in raw.split(b"--" + b)[1:-1]:
            head, data = part[2:-2].split(b"\r\n\r\n", 1)
            key = re.search(rb'name="([^"]*)"', head).group(1).decode()
            fn = re.search(rb'filename="([^"]*)"', head)
            if fn: got.update(field=key, name=fn.group(1).decode(), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
            else: got[key] = data.decode()
        with LOCK, open(os.path.join(D, "tg-sent.jsonl"), "a", encoding="utf-8") as f: f.write(json.dumps(got, ensure_ascii=False) + "\n")
        if method == "sendPhoto" and got.get("name", "").startswith("narrow"):
            try:
                os.remove(open(os.path.join(D, "tg-remove"), encoding="utf-8").read().strip())
            except OSError: pass
            return self.answer(400, {"ok": False, "description": "Bad Request: PHOTO_INVALID_DIMENSIONS"})
        SENT[0] += 1
        return self.answer(200, {"ok": True, "result": {"message_id": 5000 + SENT[0], "chat": {"id": int(got["chat_id"])}}})
    def do_GET(self): self.route("GET")
    def do_POST(self): self.route("POST")

srv = ThreadingHTTPServer(("127.0.0.1", int(sys.argv[2]) if len(sys.argv) > 2 else 0), H)
with open(os.path.join(D, "tg-port"), "w") as f: f.write(str(srv.server_address[1]))
srv.serve_forever()
