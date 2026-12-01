#!/usr/bin/env python3
# A minimal MCP server over stdio for the self tests (the MCP page's "Test connection", mcptest.c): answers initialize
# and tools/list (two tools), ignores notifications, ends at EOF.
import json, sys
for _s in (sys.stdin, sys.stdout):   # Windows: the console code page otherwise
    _s.reconfigure(encoding="utf-8")
for line in sys.stdin:
    try:
        msg = json.loads(line)
    except ValueError:
        continue
    if "id" not in msg:
        continue
    m = msg.get("method")
    if m == "initialize":
        result = {"protocolVersion": "2025-06-18", "capabilities": {"tools": {}}, "serverInfo": {"name": "mock-mcp", "version": "0"}}
    elif m == "tools/list":
        result = {"tools": [{"name": "add", "inputSchema": {"type": "object"}}, {"name": "echo", "inputSchema": {"type": "object"}}]}
    else:
        sys.stdout.write(json.dumps({"jsonrpc": "2.0", "id": msg["id"], "error": {"code": -32601, "message": "no such method"}}) + "\n")
        sys.stdout.flush()
        continue
    sys.stdout.write(json.dumps({"jsonrpc": "2.0", "id": msg["id"], "result": result}) + "\n")
    sys.stdout.flush()
