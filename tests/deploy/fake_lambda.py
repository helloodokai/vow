# a stand-in for the Lambda Runtime API on 127.0.0.1:9001: hands out two events, records the answers, then stops
import http.server, json, sys, threading
events = [("r1", b'{"name": "Ada"}'), ("r2", b'{}')]
got = {}
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if events:
            rid, body = events.pop(0)
            self.send_response(200); self.send_header("Lambda-Runtime-Aws-Request-Id", rid)
            self.send_header("Content-Length", str(len(body))); self.end_headers(); self.wfile.write(body)
        else:
            self.send_response(200); self.send_header("Content-Length", "0"); self.end_headers()
            threading.Thread(target=self.server.shutdown).start()
    def do_POST(self):
        n = int(self.headers.get("Content-Length") or 0)
        got[self.path] = self.rfile.read(n).decode()
        self.send_response(202); self.send_header("Content-Length", "0"); self.end_headers()
    def log_message(self, *a): pass
s = http.server.ThreadingHTTPServer(("127.0.0.1", 9001), H)
s.serve_forever()
print(json.dumps(got))
