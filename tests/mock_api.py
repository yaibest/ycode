#!/usr/bin/env python3
"""A stand-in for a provider's API, for the provider test: GET /v1/models lists two models when the key is
"test-key" (as Bearer or x-api-key), 401 otherwise; anything else 404 (so ycode's guesses at where the list is
are tried in turn). Listens on 127.0.0.1, its port written to argv[1]."""
import http.server, json, os, sys

class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        auth = self.headers.get("Authorization", "") == "Bearer test-key" or self.headers.get("x-api-key", "") == "test-key"
        if self.path.rstrip("/") != "/v1/models":
            code, body = 404, {"error": "not found"}
        elif not auth:
            code, body = 401, {"error": "bad key"}
        else:
            extra = [{"id": "fake-extra-%d" % n} for n in range(int(os.environ.get("MOCK_API_EXTRA", "0")))]   # a long list, to look at
            code, body = 200, {"data": [{"id": "fake-pro", "display_name": "Fake Pro"}, {"id": "fake-mini"}, {"id": "fake-max"}] + extra}
        out = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)
    def log_message(self, *a): pass

srv = http.server.HTTPServer(("127.0.0.1", 0), H)
with open(sys.argv[1], "w") as f: f.write(str(srv.server_address[1]))
srv.serve_forever()
