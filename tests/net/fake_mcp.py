"""A stand-in MCP server for the tests, in the older (initialize) or the 2026-07-28 (stateless) style.

    fake_mcp.py stdio-legacy          answers server/discover with "method not found", then speaks 2025-06-18
    fake_mcp.py stdio-silent          ignores everything until initialize (like some older servers)
    fake_mcp.py http PORT LOG         2026-07-28 on /modern (answers in JSON) and 2025-11-25 on /legacy
                                      (sessions, answers as an event stream); every request is logged to LOG

Tools: echo(text) and a.b/add(a, b), whose name a model API would refuse, and fail(), which reports an error.
"""
import json
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

TOOLS = [
    {"name": "echo", "description": "Says the text back.",
     "inputSchema": {"type": "object", "properties": {"text": {"type": "string"}}, "required": ["text"]}},
    {"name": "a.b/add", "description": "Adds.",
     "inputSchema": {"type": "object", "properties": {"a": {"type": "integer"}, "b": {"type": "integer"}}}},
    {"name": "fail", "description": "Always fails.", "inputSchema": {"type": "object"}},
]


def call(name, args):
    if name == "echo":
        return {"content": [{"type": "text", "text": args.get("text", "")}], "isError": False}
    if name == "a.b/add":
        n = args.get("a", 0) + args.get("b", 0)
        return {"content": [{"type": "text", "text": str(n)}, {"type": "image", "data": "", "mimeType": "image/png"}],
                "structuredContent": {"sum": n}}
    if name == "fail":
        return {"content": [{"type": "text", "text": "it broke"}], "isError": True}
    return None


def answer(msg, modern):
    """The reply to one message, or None for a notification."""
    if "id" not in msg:
        return None
    m, p, rid = msg.get("method"), msg.get("params") or {}, msg["id"]
    err = lambda code, text: {"jsonrpc": "2.0", "id": rid, "error": {"code": code, "message": text}}
    ok = lambda r: {"jsonrpc": "2.0", "id": rid, "result": r}
    if m == "server/discover":
        if not modern:
            return err(-32601, "Method not found")
        return ok({"resultType": "complete", "supportedVersions": ["2026-07-28"], "capabilities": {"tools": {}},
                   "_meta": {"io.modelcontextprotocol/serverInfo": {"name": "fake-modern", "version": "1"}}})
    if m == "initialize":
        if modern:
            return err(-32601, "Method not found")
        return ok({"protocolVersion": "2025-06-18", "capabilities": {"tools": {}}, "serverInfo": {"name": "fake-legacy", "version": "1"}})
    if modern and p.get("_meta", {}).get("io.modelcontextprotocol/protocolVersion") != "2026-07-28":
        return err(-32602, "_meta.io.modelcontextprotocol/protocolVersion is required")
    if m == "tools/list":
        if p.get("cursor") == "2":
            return ok({"tools": TOOLS[2:]})
        return ok({"tools": TOOLS[:2], "nextCursor": "2"})
    if m == "tools/call":
        r = call(p.get("name"), p.get("arguments") or {})
        return ok(r) if r else err(-32602, f"Unknown tool: {p.get('name')}")
    return err(-32601, "Method not found")


def stdio(silent):
    ready = False
    for line in sys.stdin:
        msg = json.loads(line)
        if msg.get("method") == "initialize":
            ready = True
        if silent and not ready:
            continue
        if msg.get("method") == "tools/call" and not silent:
            # a server may ask the client something while a call runs; the client must answer and carry on
            print(json.dumps({"jsonrpc": "2.0", "id": "srv-1", "method": "ping"}), flush=True)
            print(json.dumps({"jsonrpc": "2.0", "method": "notifications/progress", "params": {"progress": 1}}), flush=True)
            reply = json.loads(sys.stdin.readline())
            if reply.get("id") != "srv-1" or "result" not in reply:
                sys.exit(3)
        r = answer(msg, modern=False)
        if r:
            print(json.dumps(r), flush=True)


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        msg = json.loads(body)
        with open(LOG, "a") as f:
            f.write(json.dumps({"path": self.path, "version": self.headers.get("MCP-Protocol-Version"),
                                "method_header": self.headers.get("Mcp-Method"), "name_header": self.headers.get("Mcp-Name"),
                                "session": self.headers.get("Mcp-Session-Id"), "accept": self.headers.get("Accept"),
                                "body": msg}) + "\n")
        modern = self.path == "/modern"
        if not modern and msg.get("method") != "initialize" and self.headers.get("Mcp-Session-Id") != "sess-1":
            return self.reply(400, "text/plain", b"Bad Request: no session")
        r = answer(msg, modern)
        if r is None:
            return self.reply(202, "text/plain", b"")
        status = 404 if r.get("error", {}).get("code") == -32601 and modern else 200
        if modern:
            return self.reply(status, "application/json", json.dumps(r).encode())
        events = 'event: message\ndata: {"jsonrpc":"2.0","method":"notifications/progress","params":{}}\n\n'
        events += "event: message\ndata: " + json.dumps(r) + "\n\n"
        extra = {"Mcp-Session-Id": "sess-1"} if msg.get("method") == "initialize" else {}
        self.reply(200, "text/event-stream", events.encode(), extra)

    def reply(self, status, ctype, data, extra=None):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)


if __name__ == "__main__":
    mode = sys.argv[1]
    if mode == "http":
        LOG = sys.argv[3]
        ThreadingHTTPServer(("127.0.0.1", int(sys.argv[2])), H).serve_forever()
    else:
        stdio(silent=mode == "stdio-silent")
