#!/usr/bin/env python3
"""A stand-in for a provider's API, for the provider test: GET /v1/models lists two models when the key is
"test-key" (as Bearer or x-api-key), 401 otherwise; anything else 404 (so ycode's guesses at where the list is
are tried in turn). Listens on 127.0.0.1, its port written to argv[1].

Batch 13 (the quota test, QUOTA): the providers' quota APIs (docs/design/product/usage.md Q8), by the key:
"test-key" answers, "bad-key" 401, "busy-key" 429, "sub-key" is a sub2api key (its /v1/usage a subscription; the
others' /v1/usage 404, so a relay's probe goes on to new-api's /api/usage/token/). /custom/balance wants the key in
X-Token (a profile's own mapping)."""
import http.server, json, os, sys

class H(http.server.BaseHTTPRequestHandler):
    def quota(self):   # (code, body), or None: not a quota path
        key = self.headers.get("Authorization", "").replace("Bearer ", "") or self.headers.get("x-api-key", "")
        path = self.path.split("?")[0]
        if path == "/api/user/self":   # new-api's user: its access token and id, not the key
            ok = self.headers.get("Authorization", "") == "Bearer user-token" and self.headers.get("New-Api-User", "") == "7"
            return (200, {"success": True, "data": {"quota": 10000000, "used_quota": 2500000}}) if ok else (401, {"message": "no user"})
        if path == "/" and "Action=" in self.path:   # Volcengine's control plane (YCODE_TEST_VOLC_URL): signed with the AK/SK
            auth = self.headers.get("Authorization", "")
            if not (auth.startswith("HMAC-SHA256 Credential=TESTAK/") and "SignedHeaders=content-type;host;x-content-sha256;x-date" in auth
                    and "Signature=" in auth and self.headers.get("X-Date")):
                return 200, {"ResponseMetadata": {"Error": {"Code": "InvalidAuthorization", "Message": "bad signature"}}}
            if "GetAFPUsage" in self.path:   # not on the Agent Plan: the Coding Plan's next
                return 200, {"ResponseMetadata": {"Error": {"Code": "NotSubscribed", "Message": "no agent plan"}}}
            return 200, {"ResponseMetadata": {}, "Result": {"QuotaUsage": [
                {"Level": "session", "Percent": 30, "ResetTime": 4102444800}, {"Level": "weekly", "Percent": 12}, {"Level": "monthly", "Percent": 5}]}}
        if path == "/custom/balance":
            ok = self.headers.get("X-Token", "") == "test-key"
            return (200, {"data": {"balance": "42.50"}}) if ok else (401, {"message": "no token"})
        paths = ["/api/monitor/usage/quota/limit", "/user/balance", "/v1/usage", "/api/usage/token/", "/api/usage/token",
                 "/v1/dashboard/billing/subscription", "/v1/dashboard/billing/usage"]
        if path not in paths:
            return None
        if key == "bad-key":
            return 401, {"error": {"message": "Authentication Fails (bad-key)"}}
        if key == "busy-key":
            return 429, {"error": {"message": "slow down"}}
        if path == "/v1/usage":
            if key != "sub-key":
                return 404, {"error": "not found"}
            return 200, {"isValid": True, "planName": "team", "remaining": 16.8,
                         "subscription": {"daily_usage_usd": 3.2, "daily_limit_usd": 20, "monthly_usage_usd": 41, "monthly_limit_usd": 200,
                                          "expires_at": "2027-01-31T00:00:00Z"}}
        if key not in ("test-key", "sub-key"):
            return 401, {"error": {"message": "bad key"}}
        if path == "/api/monitor/usage/quota/limit":
            return 200, {"success": True, "data": {"level": "pro", "limits": [
                {"type": "TOKENS_LIMIT", "unit": 3, "number": 5, "percentage": 20, "nextResetTime": 4102444800000},
                {"type": "TOKENS_LIMIT", "unit": 6, "number": 7, "percentage": 85},
                {"type": "TIME_LIMIT", "unit": 5, "number": 1, "usage": 1000, "currentValue": 112, "percentage": 11}]}}
        if path == "/user/balance":
            return 200, {"is_available": True, "balance_infos": [{"currency": "CNY", "total_balance": "110.00"}]}
        if path.startswith("/api/usage/token"):
            return 200, {"code": True, "data": {"name": "my-token", "total_granted": 5000000, "total_used": 1000000, "total_available": 4000000, "unlimited_quota": False}}
        if path.endswith("subscription"):
            return 200, {"object": "billing_subscription", "hard_limit_usd": 50}
        return 200, {"total_usage": 1250}

    def do_GET(self):
        q = self.quota()
        if q is not None:
            return self.answer(*q)
        auth = self.headers.get("Authorization", "") == "Bearer test-key" or self.headers.get("x-api-key", "") == "test-key"
        if self.path.rstrip("/") != "/v1/models":
            code, body = 404, {"error": "not found"}
        elif not auth:
            code, body = 401, {"error": "bad key"}
        else:
            extra = [{"id": "fake-extra-%d" % n} for n in range(int(os.environ.get("MOCK_API_EXTRA", "0")))]   # a long list, to look at
            code, body = 200, {"data": [{"id": "fake-pro", "display_name": "Fake Pro"}, {"id": "fake-mini"}, {"id": "fake-max"}] + extra}
        self.answer(code, body)

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0") or "0")
        if n: self.rfile.read(n)
        q = self.quota()
        self.answer(*(q if q is not None else (404, {"error": "not found"})))

    def answer(self, code, body):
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
