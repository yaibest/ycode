"""A pretend Feishu for the self tests BOTFS and BOTFSCARD (no network): an app made by scanning (/oauth/v1/app/registration: agreed to once
<dir>/fs-scan is there), its token, who it is, the long connection (a WebSocket of Protocol Buffers frames) and messages.
Events come from <dir>/fs-inbox.jsonl, one JSON a line: {"event": the event's body, "parts": into how many frames, "twice":
sent again though answered}, or {"drop": true}, the connection ended without a word. What came back goes to
<dir>/fs-acks.jsonl, what ycode sends to <dir>/fs-sent.jsonl {to, type, text, content, uuid, msg}, each request's path to
<dir>/fs-asked. The app "cli_mock" has the secret 'fs-"secret\\1'. A message with BUSY in it is refused the first time (too
many now), one with STALE as if the token had ended, a card with NOCARD in it always. A card is noted with its text and its
buttons' values, a picture or a file with what was uploaded for it (name, bytes, SHA-256); a picture named narrow* is refused as
one. A file somebody sent has a key "<any>-<size>", its bytes made up; each fetched noted in <dir>/fs-fetched. It listens on 127.0.0.1, a free port written to <dir>/fs-port.
Usage: python3 -I tests/mock_feishu.py <dir>"""
import base64, hashlib, json, os, re, struct, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

D = sys.argv[1]
APP, SECRET, ME = "cli_mock", 'fs-"secret\\1', "ou_the_bot"
LOCK = threading.Lock()
S = {"token": 0, "sent": 0, "tickets": set(), "next": 0, "refused": set(), "uuid": {}, "up": {}}

def path(n): return os.path.join(D, n)
def note(name, obj):
    with LOCK, open(path(name), "a", encoding="utf-8") as f: f.write((obj if isinstance(obj, str) else json.dumps(obj, ensure_ascii=False)) + "\n")

def varint(v):
    out = b""
    while v >= 0x80: out += bytes([v & 0x7F | 0x80]); v >>= 7
    return out + bytes([v])
def field(n, v): return varint(n << 3) + varint(v) if isinstance(v, int) else varint(n << 3 | 2) + varint(len(v)) + v
def frame(method, headers, payload):
    hs = b"".join(field(5, field(1, k.encode()) + field(2, v.encode())) for k, v in headers.items())
    return field(1, 9) + field(2, 1 << 40) + field(3, 77) + field(4, method) + hs + field(6, b"") + field(8, payload) + field(9, b"log-new")
def fields(b):
    i, out = 0, []
    def num():
        nonlocal i
        v = s = 0
        while True:
            c = b[i]; i += 1; v |= (c & 0x7F) << s; s += 7
            if c < 0x80: return v
    while i < len(b):
        t = num()
        if t & 7 == 0: out.append((t >> 3, num()))
        else: n = num(); out.append((t >> 3, b[i:i + n])); i += n
    return out
def parse(b):
    f = fields(b)
    hs = [dict(fields(v)) for k, v in f if k == 5]
    return dict((k, v) for k, v in f if k != 5), {h[1].decode(): h[2].decode() for h in hs}

class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def answer(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def ws_frame(self, op, data):
        n = len(data)
        head = bytes([0x80 | op]) + (bytes([n]) if n < 126 else bytes([126]) + struct.pack(">H", n) if n < 65536 else bytes([127]) + struct.pack(">Q", n))
        with self.wlock: self.wfile.write(head + data); self.wfile.flush()
    def ws_read(self):
        h = self.rfile.read(2)
        if len(h) < 2: return None
        n = h[1] & 0x7F
        if n == 126: n = struct.unpack(">H", self.rfile.read(2))[0]
        elif n == 127: n = struct.unpack(">Q", self.rfile.read(8))[0]
        mask = self.rfile.read(4)
        data = self.rfile.read(n)
        return h[0] & 0x0F, bytes(c ^ mask[i % 4] for i, c in enumerate(data))
    def events(self):
        while not self.over:
            time.sleep(0.05)
            try:
                with open(path("fs-inbox.jsonl"), encoding="utf-8") as f: lines = [l for l in f if l.endswith("\n")]
            except FileNotFoundError: continue
            with LOCK:
                if S["next"] >= len(lines): continue
                x = json.loads(lines[S["next"]]); S["next"] += 1
                k = S["next"]
            if x.get("drop"):
                self.over = True
                self.connection.shutdown(2)
                return
            body = json.dumps(x["event"], ensure_ascii=False).encode()
            n = x.get("parts", 1)
            for turn in range(2 if x.get("twice") else 1):
                cut = [body[len(body) * i // n:len(body) * (i + 1) // n] for i in range(n)]
                for i in reversed(range(n)):   # (the last piece first: they need not come in order)
                    self.ws_frame(2, frame(1, {"type": "event", "message_id": "f-%d" % k, "sum": str(n), "seq": str(i), "trace_id": "t"}, cut[i]))
    def ws(self, u):
        t = parse_qs(u.query).get("ticket", [""])[0]
        with LOCK:
            good = t in S["tickets"]
            S["tickets"].discard(t)
        if not good:
            self.send_response(400); self.send_header("Handshake-Status", "514"); self.send_header("Content-Length", "0"); self.end_headers(); return
        accept = base64.b64encode(hashlib.sha1((self.headers["Sec-WebSocket-Key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        self.send_response(101)
        self.send_header("Upgrade", "websocket"); self.send_header("Connection", "Upgrade"); self.send_header("Sec-WebSocket-Accept", accept)
        self.end_headers(); self.wfile.flush()
        self.close_connection, self.wlock, self.over = True, threading.Lock(), False
        threading.Thread(target=self.events, daemon=True).start()
        while True:
            try: f = self.ws_read()
            except OSError: f = None
            if f is None or f[0] == 8: self.over = True; return
            if f[0] == 9: self.ws_frame(10, f[1]); continue
            if f[0] != 2: continue
            v, hs = parse(f[1])
            if v.get(4) == 0 and hs.get("type") == "ping":
                note("fs-acks.jsonl", {"ping": v.get(3)})
                self.ws_frame(2, frame(0, {"type": "pong"}, b'{"PingInterval":10}'))
            else: note("fs-acks.jsonl", {"id": hs.get("message_id"), "seq": hs.get("seq"), "code": json.loads(v[8])["code"], "same": v.get(1) == 9 and v.get(2) == 1 << 40 and v.get(9) == b"log-new" and "biz_rt" in hs, "toast": json.loads(base64.b64decode(json.loads(v[8])["data"] or "e30=")).get("toast", {}).get("content")})

    def register(self, q):
        if q.get("action") == ["begin"]:
            return self.answer(200, {"device_code": "dev&1", "user_code": "AB-CD", "verification_uri": "https://open.feishu.cn/page/launcher",
                                     "verification_uri_complete": "https://open.feishu.cn/page/launcher?user_code=AB-CD", "expires_in": 3600, "interval": 1})
        if q.get("device_code") != ["dev&1"]: return self.answer(400, {"error": "invalid_grant"})
        if not os.path.exists(path("fs-scan")): return self.answer(400, {"error": "authorization_pending"})
        return self.answer(200, {"client_id": APP, "client_secret": SECRET, "user_info": {"open_id": "ou_owner", "tenant_brand": "feishu"}})

    def upload(self, raw):   # /images and /files: multipart/form-data
        b = re.search(r"boundary=(\S+)", self.headers.get("Content-Type", "")).group(1).encode()
        got = {}
        for part in raw.split(b"--" + b)[1:-1]:
            head, data = part[2:-2].split(b"\r\n\r\n", 1)
            key = re.search(rb'name="([^"]*)"', head).group(1).decode()
            fn = re.search(rb'filename="([^"]*)"', head)
            if fn: got.update(field=key, name=fn.group(1).decode(), bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
            else: got[key] = data.decode()
        picture = self.path.endswith("/images")
        if got.get("field") != ("image" if picture else "file") or (got.get("image_type") if picture else got.get("file_type")) != ("message" if picture else "stream"):
            return self.answer(400, {"code": 234001, "msg": "Invalid request param."})
        if picture and got["name"].startswith("narrow"): return self.answer(400, {"code": 234011, "msg": "Can't recognize the image format."})
        S["sent"] += 1
        key = ("img_up_%d" if picture else "file_up_%d") % S["sent"]
        S["up"][key] = got
        return self.answer(200, {"code": 0, "msg": "success", "data": {"image_key" if picture else "file_key": key}})
    def download(self, mid, key, kind):
        note("fs-fetched", "%s %s %s" % (mid, key, kind))
        if key.startswith("gone"): return self.answer(400, {"code": 234003, "msg": "File not in message."})
        size = int(key.rsplit("-", 1)[1])
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(size))
        self.end_headers()
        self.wfile.write((b"0123456789abcdef" * (size // 16 + 1))[:size])

    def route(self):
        u = urlparse(self.path)
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n) if n else b""
        note("fs-asked", u.path)
        if u.path == "/ws": return self.ws(u)
        if u.path == "/oauth/v1/app/registration": return self.register(parse_qs(raw.decode()))
        up = u.path in ("/open-apis/im/v1/images", "/open-apis/im/v1/files")
        try: b = json.loads(raw or b"{}") if not up else {}
        except ValueError: return self.answer(400, {"code": 9499, "msg": "bad body"})
        if u.path == "/open-apis/auth/v3/tenant_access_token/internal":
            if (b.get("app_id"), b.get("app_secret")) != (APP, SECRET): return self.answer(200, {"code": 10014, "msg": "app secret invalid"})
            S["token"] += 1
            return self.answer(200, {"code": 0, "msg": "ok", "tenant_access_token": "t-%d" % S["token"], "expire": 7200})
        if u.path == "/callback/ws/endpoint":
            if (b.get("AppID"), b.get("AppSecret")) != (APP, SECRET): return self.answer(200, {"code": 1000040346, "msg": ""})
            t = os.urandom(8).hex()
            S["tickets"].add(t)
            return self.answer(200, {"code": 0, "msg": "", "data": {"URL": "wss://ws.feishu.test/ws?device_id=1&service_id=77&ticket=" + t, "ClientConfig": {"PingInterval": 120}}})
        if self.headers.get("Authorization") != "Bearer t-%d" % S["token"]: return self.answer(400, {"code": 99991663, "msg": "Invalid access token"})
        if u.path == "/open-apis/bot/v3/info": return self.answer(200, {"code": 0, "msg": "ok", "bot": {"app_name": "mock", "open_id": ME}})
        if up: return self.upload(raw)
        p = u.path.split("/")
        if len(p) == 8 and p[6] == "resources": return self.download(p[5], p[7], parse_qs(u.query)["type"][0])
        to = "m:" + p[5] if u.path.startswith("/open-apis/im/v1/messages/") and p[-1] == "reply" else "u:" + b.get("receive_id", "") if u.path == "/open-apis/im/v1/messages" and u.query == "receive_id_type=open_id" else None
        if not to: return self.answer(404, {"code": 404, "msg": "no such thing"})
        content = json.loads(b["content"])
        text = b["content"]
        for word, code in (("BUSY", 230020), ("STALE", 99991663)):
            if word in text and word not in S["refused"]:
                S["refused"].add(word)
                if word == "STALE": S["token"] += 1000   # (its token no longer is one: a new one has to be asked for)
                return self.answer(400, {"code": code, "msg": word.lower()})
        if b["msg_type"] == "interactive" and "NOCARD" in text:
            note("fs-asked", "NOCARD")
            return self.answer(400, {"code": 230099, "msg": "Failed to create card content, ext=ErrCode: 11310"})
        if b.get("uuid") in S["uuid"]: return self.answer(200, {"code": 0, "msg": "success", "data": {"message_id": S["uuid"][b["uuid"]]}})
        S["sent"] += 1
        msg = "om_sent_%d" % S["sent"]
        if b.get("uuid"): S["uuid"][b["uuid"]] = msg
        els = content.get("body", {}).get("elements", [])
        said = "".join(e.get("content", "") or (e["text"]["content"] if e["tag"] == "div" else "") for e in els)
        note("fs-sent.jsonl", {"to": to, "type": b["msg_type"], "text": content.get("text", "") or said, "buttons": [[e["text"]["content"], e["behaviors"][0]["value"]] for e in els if e["tag"] == "button"],
                               "up": S["up"].get(content.get("image_key") or content.get("file_key")), "uuid": b.get("uuid"), "msg": msg})
        return self.answer(200, {"code": 0, "msg": "success", "data": {"message_id": msg}})
    def do_GET(self): self.route()
    def do_POST(self): self.route()

srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
srv.daemon_threads = True
with open(path("fs-port"), "w") as f: f.write(str(srv.server_address[1]))
srv.serve_forever()
