#!/usr/bin/env python3
"""A stand-in server for the network layer's tests (tests/unit/test_net.c; docs/design/os/network.md N11). Three
listeners on ::1 (127.0.0.1 when there is no IPv6), their ports written as JSON to argv[1]:
  http   the cases below
  proxy  an HTTP proxy that refuses every CONNECT (403) and remembers what was asked: GET /seen on it says
  tls    https with a self-signed certificate (made with openssl; 0 when there is none): every client must refuse it
The http cases:
  /echo                 method, path, headers (lower case), body as JSON
  /sse?n=&ms=           n server-sent events, ms apart (chunked)
  /big?n=               n bytes of "x"
  /slowhead?ms=         the head after ms
  /idle?ms=             the head and "a", then ms of silence, then "b"
  /drop                 Content-Length 1000, 10 bytes, the connection closed
  /status/NNN           that status, a JSON error body
  /redirect?to=&code=   a redirect (302 unless code)
  /loop                 a redirect to itself
  /gzip                 "hello " * 200, gzip'd when the client takes gzip
  /hugehead             a 70 KB header
  /<anything>.png       the picture at $YCODE_FAKE_PNG (404 when "missing" is in the path): the self test's network picture
  /ws                   a WebSocket: each message echoed, except "frag" ("abc" in three fragments), "ping" (a ping
                        "p1", then "pong:p1" once its pong came), "big:N" (N bytes of "x"), "close" (a close 4000
                        "bye"), "drop" (the connection cut), "hdr" (the handshake's X-Key back); a close answered"""
import base64, gzip, hashlib, http.server, json, os, socket, socketserver, ssl, struct, subprocess, sys, tempfile, threading, time
from urllib.parse import urlparse, parse_qs


class H(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def body(self):
        n = int(self.headers.get("Content-Length") or 0)
        return self.rfile.read(n) if n else b""

    def send(self, code, data, ctype="application/json", extra=()):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        for k, v in extra:
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)

    def chunk(self, data):
        self.wfile.write(b"%x\r\n%s\r\n" % (len(data), data))
        self.wfile.flush()

    # ---- WebSocket (RFC 6455), the server's side ----
    def ws_frame(self, op, data, fin=True):
        n = len(data)
        head = bytes([(0x80 if fin else 0) | op])
        if n < 126:
            head += bytes([n])
        elif n < 65536:
            head += bytes([126]) + struct.pack(">H", n)
        else:
            head += bytes([127]) + struct.pack(">Q", n)
        self.wfile.write(head + data)
        self.wfile.flush()

    def ws_read(self):
        h = self.rfile.read(2)
        if len(h) < 2:
            return None
        fin, op, masked, n = h[0] & 0x80, h[0] & 0x0F, h[1] & 0x80, h[1] & 0x7F
        if n == 126:
            n = struct.unpack(">H", self.rfile.read(2))[0]
        elif n == 127:
            n = struct.unpack(">Q", self.rfile.read(8))[0]
        mask = self.rfile.read(4) if masked else b""
        data = self.rfile.read(n)
        if masked:
            m = int.from_bytes((mask * (n // 4 + 1))[:n], "big")
            data = (int.from_bytes(data, "big") ^ m).to_bytes(n, "big") if n else b""
        return fin, op, data

    def ws(self):
        key = self.headers.get("Sec-WebSocket-Key", "")
        accept = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        self.send_response(101)
        self.send_header("Upgrade", "websocket")
        self.send_header("Connection", "Upgrade")
        self.send_header("Sec-WebSocket-Accept", accept)
        self.end_headers()
        self.wfile.flush()
        xkey = self.headers.get("X-Key", "")
        msg, mop, want_pong = b"", 0, None
        while True:
            f = self.ws_read()
            if f is None:
                return
            fin, op, data = f
            if op == 8:   # their close: answered, ended
                self.ws_frame(8, data[:2] if len(data) >= 2 else b"")
                return
            if op == 9:
                self.ws_frame(10, data)
                continue
            if op == 10:
                if want_pong is not None and data == want_pong:
                    self.ws_frame(1, b"pong:" + data)
                    want_pong = None
                continue
            if op in (1, 2):
                msg, mop = data, op
            else:
                msg += data
            if not fin:
                continue
            if mop == 1 and msg == b"frag":
                self.ws_frame(1, b"a", fin=False)
                self.ws_frame(0, b"b", fin=False)
                self.ws_frame(0, b"c")
            elif mop == 1 and msg == b"ping":
                want_pong = b"p1"
                self.ws_frame(9, b"p1")
            elif mop == 1 and msg.startswith(b"big:"):
                self.ws_frame(1, b"x" * int(msg[4:]))
            elif mop == 1 and msg == b"close":
                self.ws_frame(8, struct.pack(">H", 4000) + b"bye")
            elif mop == 1 and msg == b"drop":
                self.close_connection = True
                self.connection.shutdown(2)
                return
            elif mop == 1 and msg == b"hdr":
                self.ws_frame(1, xkey.encode())
            else:
                self.ws_frame(mop, msg)

    def handle_any(self):
        u = urlparse(self.path)
        if u.path == "/ws" and "websocket" in (self.headers.get("Upgrade") or "").lower():
            self.close_connection = True
            return self.ws()
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        body = self.body()
        p = u.path
        if p == "/echo":
            out = {"method": self.command, "path": self.path, "headers": {k.lower(): v for k, v in self.headers.items()},
                   "body": body.decode("utf-8", "replace")}
            return self.send(200, json.dumps(out).encode())
        if p == "/sse":
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for i in range(int(q.get("n", 3))):
                self.chunk(b"event: tick\ndata: %d\n\n" % i)
                time.sleep(int(q.get("ms", 0)) / 1000)
            self.wfile.write(b"0\r\n\r\n")
            return
        if p == "/big":
            n = int(q.get("n", 0))
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(n))
            self.end_headers()
            block = b"x" * 65536
            while n > 0:
                k = min(n, len(block))
                self.wfile.write(block[:k])
                n -= k
            return
        if p == "/slowhead":
            time.sleep(int(q.get("ms", 0)) / 1000)
            return self.send(200, b"ok", "text/plain")
        if p == "/idle":
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            self.chunk(b"a")
            time.sleep(int(q.get("ms", 0)) / 1000)
            self.chunk(b"b")
            self.wfile.write(b"0\r\n\r\n")
            return
        if p == "/drop":
            self.send_response(200)
            self.send_header("Content-Length", "1000")
            self.end_headers()
            self.wfile.write(b"0123456789")
            self.wfile.flush()
            self.close_connection = True
            self.connection.shutdown(2)
            return
        if p.startswith("/status/"):
            code = int(p[8:])
            return self.send(code, json.dumps({"error": {"message": "status %d" % code}}).encode())
        if p == "/redirect":
            self.send_response(int(q.get("code", 302)))
            self.send_header("Location", q.get("to", "/echo"))
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if p == "/loop":
            self.send_response(302)
            self.send_header("Location", "/loop")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if p == "/gzip":
            data = b"hello " * 200
            if "gzip" in (self.headers.get("Accept-Encoding") or ""):
                return self.send(200, gzip.compress(data), "text/plain", [("Content-Encoding", "gzip")])
            return self.send(200, data, "text/plain")
        if p.endswith(".png"):   # F10's picture (YCODE_FAKE_PNG); "missing" in it: 404
            if "missing" in p or not os.environ.get("YCODE_FAKE_PNG"):
                return self.send(404, b"{}")
            with open(os.environ["YCODE_FAKE_PNG"], "rb") as f:
                return self.send(200, f.read(), "image/png")
        if p == "/hugehead":
            return self.send(200, b"x", "text/plain", [("X-Huge", "y" * 70000)])
        return self.send(404, b"{}")

    do_GET = do_POST = do_PUT = do_DELETE = handle_any


SEEN = []


class Proxy(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def do_CONNECT(self):
        SEEN.append(self.path)
        self.send_response(403)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_GET(self):
        data = json.dumps(SEEN).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


class Server(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


class Server6(Server):
    address_family = socket.AF_INET6


def make(handler):
    """::1 when there is one (its own ephemeral ports: a computer whose 127.0.0.1 ones are used up still tests), else
    127.0.0.1"""
    try:
        return Server6(("::1", 0), handler), "::1"
    except OSError:
        return Server(("127.0.0.1", 0), handler), "127.0.0.1"


def serve(s):
    threading.Thread(target=s.serve_forever, daemon=True).start()


def main():
    http_s, host = make(H)
    proxy_s, _ = make(Proxy)
    serve(http_s)
    serve(proxy_s)
    tls_port = 0
    d = tempfile.mkdtemp(prefix="ycode-mocknet-")
    key, crt = os.path.join(d, "k.pem"), os.path.join(d, "c.pem")
    try:
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", key, "-out", crt, "-days", "1",
                        "-subj", "/CN=127.0.0.1"], check=True, capture_output=True, timeout=30)
        tls_s, _ = make(H)
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(crt, key)
        tls_s.socket = ctx.wrap_socket(tls_s.socket, server_side=True)
        serve(tls_s)
        tls_port = tls_s.server_address[1]
    except Exception:
        pass
    tmp = sys.argv[1] + ".tmp"
    with open(tmp, "w") as f:
        json.dump({"host": host, "http": http_s.server_address[1], "proxy": proxy_s.server_address[1], "tls": tls_port}, f)
    os.replace(tmp, sys.argv[1])
    if "--stdin" in sys.argv:   # (test_net: its parent gone, stdin closed, it ends too)
        while sys.stdin.read(1):
            pass
        os._exit(0)
    while True:   # until killed
        time.sleep(3600)


main()
