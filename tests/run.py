"""Run the Vow test suite: tests/ok (expected output), tests/err (expected error code), bench examples."""
import base64, glob, json, platform, plistlib, re, shlex, time
import os
import shutil
import subprocess
import signal
import sys
import tempfile
from pathlib import Path

# Test files and program output are UTF-8. Windows defaults to its code page for both, so run in UTF-8 mode there.
if os.name == "nt" and not sys.flags.utf8_mode:
    sys.exit(subprocess.run([sys.executable, "-X", "utf8"] + sys.argv).returncode)

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
os.environ["VOW_MODEL_CASSETTE"] = str(ROOT / "tests/ok/model.cassette")
os.environ.pop("VOW_MODEL_MODE", None)
os.environ["PYTHONPATH"] = str(ROOT) + os.pathsep + os.environ.get("PYTHONPATH", "")
VOWC = [sys.executable, "-m", "vowc"]

_run = subprocess.run
def _timed_run(*a, **k):
    """subprocess.run with a time limit: a hung test fails with TIMEOUT instead of stalling the suite."""
    k.setdefault("timeout", 180)
    if "input" not in k:
        k.setdefault("stdin", subprocess.DEVNULL)     # never wait on the terminal
    try:
        return _run(*a, **k)
    except subprocess.TimeoutExpired as e:
        text = k.get("text")
        def keep(b):
            return b.decode(errors="replace") if isinstance(b, bytes) and text else (b or ("" if text else b""))
        out, err = keep(e.stdout), keep(e.stderr)
        print(f"TIMEOUT after {k['timeout']}s: {' '.join(map(str, e.cmd))[-200:]}", flush=True)
        return subprocess.CompletedProcess(e.cmd, 124, out, err + "TIMEOUT" if text else err + b"TIMEOUT")
subprocess.run = _timed_run
WINDOWS = os.name == "nt"
passed = failed = 0


def wait_port(port, seconds=20):
    """True once something accepts connections on 127.0.0.1:port; slow CI machines can take seconds to start Python."""
    import socket
    for _ in range(int(seconds * 10)):
        try: socket.create_connection(("127.0.0.1", port), timeout=0.2).close(); return True
        except OSError: time.sleep(0.1)
    return False
import threading
from concurrent.futures import ThreadPoolExecutor
_lock, _mine = threading.Lock(), threading.local()
POOL = ThreadPoolExecutor(max_workers=max(4, os.cpu_count() or 4))   # tests are subprocesses: threads are enough


def result(ok, name, detail=""):
    global passed, failed
    if isinstance(detail, bytes):
        detail = detail.decode(errors="replace")
    line = f"{'PASS' if ok else 'FAIL'}  {name}{('  ' + detail) if detail and not ok else ''}"
    with _lock:
        passed += ok
        failed += not ok
    held = getattr(_mine, "lines", None)
    if held is not None:                                    # a check group running alongside: print its lines together
        held.append(line)
        return
    enc = sys.stdout.encoding or "utf-8"                    # a Windows console may not print every character
    print(line.encode(enc, "backslashreplace").decode(enc), flush=True)


def each(fn, items):
    """fn(item) for every item at once, in order of the items: fn returns [(ok, name, detail)]."""
    for found in list(POOL.map(fn, items)):
        for r in found:
            result(*r)


_groups = []
def alongside(fn):
    """Run a group of checks (with its own ports and folders) while the rest go on; its lines print as one block."""
    def go():
        _mine.lines = []
        try:
            fn()
        except Exception as e:                              # a crash in one group is a failure, not a lost suite
            result(False, fn.__name__, repr(e))
        return _mine.lines
    _groups.append(POOL.submit(go))


def finish(*alone):
    """Print the groups' lines, then run the checks that need the machine to themselves (the iOS Simulator)."""
    for g in _groups:
        for line in g.result():
            enc = sys.stdout.encoding or "utf-8"
            print(line.encode(enc, "backslashreplace").decode(enc))
    for fn in alone:
        fn()
    print(f"\n{passed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


def _ok(f):                                     # debug then release, one after the other: some use a fixed port
    if WINDOWS and "not run on Windows" in f.read_text(encoding="utf-8").splitlines()[0]:
        print(f"SKIP  ok/{f.name} (POSIX shell)")
        return []
    want, out = f.with_suffix(".out").read_text(encoding="utf-8"), []
    for mode in ([], ["--release"]):
        r = subprocess.run(VOWC + ["run", str(f)] + mode, capture_output=True, text=True, encoding="utf-8", errors="replace")
        out.append((r.returncode == 0 and r.stdout == want, f"ok/{f.name} {' '.join(mode)}".strip(), r.stderr[-500:] or repr(r.stdout[:200])))
    return out
each(_ok, sorted((ROOT / "tests/ok").glob("*.vow")))


def _err(f):                                    # first line: `// expect CODE` or `// expect CODE "words the message must contain"`
    code, _, words = f.read_text(encoding="utf-8").splitlines()[0].split("expect")[1].strip().partition(" ")
    words = words.strip().strip('"')
    r = subprocess.run(VOWC + ["check", str(f)], capture_output=True, text=True)
    diags = [json.loads(line) for line in r.stderr.splitlines() if line.startswith("{")]
    return [(any(d["code"] == code and words in d["msg"] for d in diags), f"err/{f.name} -> {code}",
             f"got {[(d['code'], d['msg']) for d in diags]}")]
each(_err, sorted((ROOT / "tests/err").glob("*.vow")))


def _examples(f):
    r = subprocess.run(VOWC + ["test", str(f)], capture_output=True, text=True)
    return [(r.returncode == 0, f"examples in {f.relative_to(ROOT)}", r.stdout[-300:] + r.stderr[-300:])]
each(_examples, [f for f in sorted((ROOT / "tests/ok").glob("*.vow")) + sorted((ROOT / "bench").glob("*.vow"))
                 if "example" in f.read_text(encoding="utf-8")])


def _example_program(f):                        # examples/: every example must type-check and pass its worked examples
    own = f.with_suffix(".cassette").exists()      # its own recorded model answers, found by vowc test
    r = subprocess.run(VOWC + ["test", str(f)], capture_output=True, text=True,
                       env={k: v for k, v in os.environ.items() if not (own and k == "VOW_MODEL_CASSETTE")})
    return [(r.returncode == 0, f"examples/{f.parent.name}", (r.stdout + r.stderr)[-400:])]
each(_example_program, sorted([*(ROOT / "examples").glob("*/main.vow"), *(ROOT / "apps").glob("*/main.vow")]))

# scenarios in two modules on the same line both run
r = subprocess.run(VOWC + ["test", str(ROOT / "tests/scenarios/main.vow")], capture_output=True, text=True)
result(r.returncode == 0 and '"doubles in main"' in r.stdout and '"doubles in twin"' in r.stdout and "2 of 2" in r.stdout,
       "scenarios on the same line in two modules", r.stdout[-300:] + r.stderr[-300:])

# vowc map: a system of services, from their policies
_shop = ROOT / "examples/shop"
_html = Path(tempfile.mkdtemp()) / "map.html"
r = subprocess.run(VOWC + ["map", "orders", "billing", "reports", "-o", str(_html)], cwd=_shop, capture_output=True, text=True)
result(r.returncode == 0 and "billing -> orders/v1/orders" in r.stdout and "table payments          billing (read/write)" in r.stdout
       and "AI model                reports (sends data)" in r.stdout and "<svg" in _html.read_text(encoding="utf-8"),
       "vowc map", r.stdout + r.stderr[-300:])
r = subprocess.run(VOWC + ["map", str(_shop / "orders"), str(ROOT / "examples/wordcount")], capture_output=True, text=True)
result(r.returncode == 1 and "wordcount: no vow.policy: it may do anything" in r.stdout, "vowc map flags a service without a policy",
       r.stdout + r.stderr[-300:])
for _svc in ("orders", "billing", "reports"):
    r = subprocess.run(VOWC + ["test", "main.vow"], cwd=_shop / _svc, capture_output=True, text=True)
    result(r.returncode == 0, f"examples/shop/{_svc}", (r.stdout + r.stderr)[-300:])

# generated inputs and the strength check
_gaps = ROOT / "tests/strength/gaps.vow"
r = subprocess.run(VOWC + ["test", str(_gaps)], capture_output=True, text=True)
result(r.returncode == 0 and "WARN" in r.stdout and "total: 100 generated inputs" in r.stdout
       and "with generated input total(xs=[" in r.stderr and "0 of 1 functions held up" in r.stdout,
       "generated inputs find a broken ensures", r.stdout[-400:] + r.stderr[-300:])
r = subprocess.run(VOWC + ["test", str(_gaps), "--strength"], capture_output=True, text=True, cwd=_gaps.parent)
result(r.returncode == 0 and "missed gaps.vow:18  `>=` became `>`" in r.stdout
       and "missed gaps.vow:17" not in r.stdout and "2 of 4 caught  fn grade" in r.stdout,
       "vowc test --strength", r.stdout[-600:] + r.stderr[-300:])
r = subprocess.run(VOWC + ["test", str(_gaps)], capture_output=True, text=True, cwd=_gaps.parent)
_w = [json.loads(l) for l in r.stderr.splitlines() if l.startswith('{"severity": "warning", "code": "W0610"')]
result(r.returncode == 0 and any(w["line"] == 18 and w["msg"] == "fn grade line 18: changing `>=` to `>` kept every test passing; "
                                 "add an example or an ensures that tells them apart" for w in _w)
       and not any(w["line"] == 17 for w in _w) and "3 of 5 deliberate changes to function bodies caught by tests" in r.stdout,
       "vowc test warns (W0610) on each change no test notices", r.stdout[-400:] + r.stderr[-600:])
r = subprocess.run(VOWC + ["test", str(_gaps), "--quick"], capture_output=True, text=True, cwd=_gaps.parent)
result(r.returncode == 0 and "W0610" not in r.stderr and "deliberate changes" not in r.stdout and "PASS" in r.stdout,
       "vowc test --quick: pass or fail without the deliberate changes", r.stdout[-400:] + r.stderr[-300:])
r = subprocess.run(VOWC + ["review", str(_gaps), "--strength"], capture_output=True, text=True)
result(r.returncode == 0 and "tests catch" in r.stdout, "vowc review --strength", r.stdout[-400:] + r.stderr[-300:])

# a module that uses names from the rest of its program: vowc check and vowc test take it on its own,
# inside the program that imports it, and report and run only that file
with tempfile.TemporaryDirectory() as _tmp:
    _d = Path(_tmp)
    (_d / "main.vow").write_text('import "a";\nimport "b";\nfn main() uses Io, Alloc { println(shout("hi")); }\n')
    (_d / "a.vow").write_text('pub fn shout(s: str) -> str uses Alloc\n  example shout("a") == "A!"\n'
                              '{ return f"{s.to_upper()}{bang()}"; }\n')
    (_d / "b.vow").write_text('pub fn bang() -> str uses Alloc\n  example bang() == "!"\n  example bang() == "?"\n'
                              '{ return "!"; }\n')
    r = subprocess.run(VOWC + ["check", "a.vow"], cwd=_d, capture_output=True, text=True)
    result(r.returncode == 0 and r.stderr == "", "vowc check a module that uses names from its program", r.stderr[-400:])
    r = subprocess.run(VOWC + ["test", "a.vow"], cwd=_d, capture_output=True, text=True)
    _rec = json.loads((_d / "a.tested.json").read_text()) if (_d / "a.tested.json").exists() else {}
    result(r.returncode == 0 and "1 of 1 examples passed" in r.stdout and "bang" not in r.stdout
           and list(_rec.get("fns", {})) == ["shout"] and not (_d / "main.tested.json").exists(),
           "vowc test a module runs only its own examples and keeps its own record", (r.stdout + r.stderr)[-500:])
    (_d / "a.vow").write_text('pub fn shout(s: str) -> str uses Alloc\n{ return f"{s.to_upper()}{nope()}"; }\n')
    (_d / "b.vow").write_text('pub fn bang() -> str { return 1; }\n')
    r = subprocess.run(VOWC + ["check", "a.vow"], cwd=_d, capture_output=True, text=True)
    _ds = [json.loads(l) for l in r.stderr.splitlines() if l.startswith("{")]
    result(r.returncode == 1 and all(x["file"].endswith("a.vow") for x in _ds) and any("nope" in x["msg"] for x in _ds)
           and any("1 error(s) in other files" in x["msg"] for x in _ds),
           "vowc check a module reports its own errors and counts the others", r.stderr[-500:])

# ask_secret: with no terminal to ask at (a service, an app, input from a pipe) it answers false and keeps nothing
with tempfile.TemporaryDirectory() as td:
    Path(td, "ask.vow").write_text('fn main() uses Io, Secret {\n'
                                   '    println(f"{ask_secret(\\"VOW_TEST_ASK_KEY\\", \\"key: \\")} {has_secret(\\"VOW_TEST_ASK_KEY\\")}");\n}\n')
    exe = Path(td, "ask" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(Path(td, "ask.vow")), "-o", str(exe)], capture_output=True, text=True)
    detach = {"creationflags": subprocess.DETACHED_PROCESS} if WINDOWS else {"start_new_session": True}
    r = subprocess.run([str(exe)], capture_output=True, text=True, stdin=subprocess.DEVNULL, timeout=30, **detach) \
        if b.returncode == 0 else b
    result(r.stdout.strip() == "false false", "ask_secret with no terminal answers false and keeps nothing",
           b.stderr[-400:] + r.stdout + r.stderr[-400:])

# contracts: enforced in every build; vowc test fails on unreached and weak ones; review says which
with tempfile.TemporaryDirectory() as _tmp:
    _c = Path(_tmp) / "c.vow"
    _src = """fn clip(x: i64, lo: i64, hi: i64) -> i64
  requires lo <= hi
  ensures result >= lo and result <= hi
  ensures x < lo or x > hi or result == x
  example clip(5, 0, 10) == 5
{
    if x < lo { return lo; }
    if x > hi { return hi; }
    return x;
}
fn floor0(n: i64) -> i64
  ensures at least result >= 0
  example floor0(-3) == 0
{ if n < 0 { return 0; } return n; }
fn ping(host: str) -> i64 uses Net
  requires host.len > 0
{ return http_request("GET", f"https://{host}/", list(str), "").status; }
fn main() uses Io, Net {
    println(f"{clip(5, 10, 0)}");
}
"""
    _c.write_text(_src)
    r = subprocess.run(VOWC + ["test", str(_c)], capture_output=True, text=True)
    result(r.returncode == 0 and "4 of 4 contract clauses reached by tests (1 more in functions tests may not reach)" in r.stdout,
           "vowc test counts the contract clauses tests reached", r.stdout[-500:] + r.stderr[-300:])
    r = subprocess.run(VOWC + ["review", str(_c)], capture_output=True, text=True)
    _cards = r.stdout
    result("| tested: " in _cards.split("\n")[0] and "calls (examples, generated)" in _cards
           and "| bound on purpose: ensures #1" in _cards and "ping(host) -> i64 | network access (any host) | 1 requires | untestable: uses Net |" in _cards,
           "review cards say which contracts tests reached", _cards)
    _rec = json.loads((Path(_tmp) / "c.tested.json").read_text())
    result(_rec["passed"] and _rec["fns"]["clip"]["requires"][0][0] == 1 and _rec["fns"]["clip"]["requires"][0][2] > 0,
           "NAME.tested.json counts each clause by examples, scenarios and generated inputs", json.dumps(_rec)[:400])
    # a release build stops on a broken requires (main calls clip with lo > hi); --unchecked does not
    _exe = Path(_tmp) / "c"
    subprocess.run(VOWC + ["build", str(_c), "-o", str(_exe), "--release"], capture_output=True)
    r = subprocess.run([str(_exe)], capture_output=True, text=True)
    result(r.returncode == 101 and "contract violated: requires #1 of fn clip" in r.stderr,
           "release builds enforce contracts", r.stdout + r.stderr[-300:])
    subprocess.run(VOWC + ["build", str(_c), "-o", str(_exe), "--release", "--unchecked"], capture_output=True)
    r = subprocess.run([str(_exe)], capture_output=True, text=True)
    result("contract violated" not in r.stderr, "--release --unchecked drops contract checks", r.stdout + r.stderr[-300:])
    # an edit makes the record stale
    _c.write_text(_src + "// edited\n")
    r = subprocess.run(VOWC + ["review", str(_c)], capture_output=True, text=True)
    result("untested: changed since the last vowc test" in r.stdout, "review cards notice an edit since vowc test", r.stdout)
    # a weak ensures and a contract no test reaches both fail vowc test
    _c.write_text(_src.replace("  ensures x < lo or x > hi or result == x\n", "")      # no test reaches twice
                  + "fn twice(mut xs: List[i64], n: i64) -> i64\n  requires n < 1000\n  ensures result == n * 2\n"
                    "{ xs.push(n); return n * 2; }\n")
    r = subprocess.run(VOWC + ["test", str(_c)], capture_output=True, text=True)
    result(r.returncode == 1 and "fn clip: its ensures only bound the result" in r.stdout
           and "fn twice: requires #1 (n < 1000) was never reached by a test" in r.stdout
           and "fn floor0" not in r.stdout and "fn ping" not in r.stdout,
           "vowc test fails on weak and unreached contracts", r.stdout[-700:] + r.stderr[-300:])
    r = subprocess.run(VOWC + ["review", str(_c)], capture_output=True, text=True)
    result("| untested: requires #1, ensures #1 |" in r.stdout and "| weak: its ensures only bound the result |" in r.stdout,
           "review cards flag untested and weak contracts", r.stdout)

# timeout and retries, against a slow and a flaky server on this machine
import http.server, threading
class _Limits(http.server.BaseHTTPRequestHandler):
    hits = 0
    def do_GET(self):
        if self.path == "/slow":
            import time; time.sleep(3)
        if self.path == "/flaky":
            _Limits.hits += 1
            if _Limits.hits < 3:
                self.send_response(503); self.end_headers(); return
        self.send_response(200); self.end_headers(); self.wfile.write(b"ok")
    def log_message(self, *a): pass
_srv = http.server.ThreadingHTTPServer(("127.0.0.1", 8799), _Limits)
threading.Thread(target=_srv.serve_forever, daemon=True).start()
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/limits.vow")], capture_output=True, text=True, timeout=60)
result(r.returncode == 0 and "slow gave up: true in 1s" in r.stdout and "flaky: ok" in r.stdout,
       "timeout and retries", r.stdout + r.stderr[-300:])
_srv.shutdown()
r = subprocess.run(VOWC + ["review", str(ROOT / "tests/net/limits.vow")], capture_output=True, text=True)
result("gives up after 5s; retries reads 3 times" in r.stdout and "pure_one() -> i64 | pure |" in r.stdout,
       "review shows timeouts and retries", r.stdout + r.stderr[-300:])

# the HTTP client: statuses, headers, bodies, redirects checked against Net(...), gzip
import gzip as _gzip
class _Http(http.server.BaseHTTPRequestHandler):
    def _send(self, code, body, ctype="text/plain", extra=()):
        self.send_response(code)
        self.send_header("Content-Type", ctype); self.send_header("Content-Length", str(len(body)))
        for k, v in extra: self.send_header(k, v)
        self.end_headers(); self.wfile.write(body)
    def _echo(self):
        n = int(self.headers.get("Content-Length") or 0)
        raw = self.rfile.read(n).decode() if n else ""
        try: parsed = json.loads(raw) if raw else None
        except ValueError: parsed = None
        self._send(200, json.dumps({"method": self.command, "auth": self.headers.get("Authorization") or "",
                                    "body": parsed, "raw": raw}).encode(), "application/json")
    def do_GET(self):
        p = self.path
        if p == "/hello": self._send(200, b"hi", "text/plain; charset=utf-8")
        elif p == "/redirect-here": self._send(302, b"", extra=[("Location", "/hello")])
        elif p == "/redirect-localhost": self._send(302, b"", extra=[("Location", "http://localhost:8798/echo")])
        elif p == "/gzip": self._send(200, _gzip.compress(b"unzipped"), extra=[("Content-Encoding", "gzip")])
        elif p == "/echo": self._echo()
        elif p.startswith("/slow/"): time.sleep(0.3); self._send(200, p[6:].encode())   # for requests run side by side
        else: self._send(404, b"no such page")
    def do_POST(self):
        if self.path == "/v1/chat/completions":      # a model provider that answers with the prompt it was sent
            n = int(self.headers.get("Content-Length") or 0)
            got = json.loads(self.rfile.read(n))["messages"][-1]["content"]
            self._send(200, json.dumps({"choices": [{"message": {"content": got}}]}).encode(), "application/json")
        elif self.path == "/redirect-away": self._send(307, b"", extra=[("Location", "http://localhost:8798/echo")])
        elif self.path == "/see-other":
            n = int(self.headers.get("Content-Length") or 0); self.rfile.read(n)
            self._send(303, b"", extra=[("Location", "/echo")])
        else: self._echo()
    do_PUT = _echo
    def log_message(self, *a): pass
_hs = http.server.ThreadingHTTPServer(("127.0.0.1", 8798), _Http)
threading.Thread(target=_hs.serve_forever, daemon=True).start()
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/http_client.vow")], capture_output=True, text=True, timeout=60)
_want = ["hello: 200 true hi type=text/plain; charset=utf-8", "missing: 404 false error=[]",
         "echo: 200 7 auth=Bearer secret method=POST", "put: PUT", "redirect same host: 200 hi",
         "redirect to another host: 0 false refused=true", "303 after post: GET body=", "gzip: unzipped",
         "no server: 0 false true", "old form: hi"]
result(r.returncode == 0 and r.stdout.splitlines() == _want, "HTTP client", r.stdout + r.stderr[-400:])
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/http_all.vow")], capture_output=True, text=True, timeout=60)
result(r.returncode == 0 and r.stdout.splitlines() == [
    "20 slow pages: 20 ok=true order=0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19, overlapped=true",
    "mixed: 200 hi | 200 Bearer k 1 | 404 | 0 true", "none: 0"], "http_all: side by side, answers in order", r.stdout + r.stderr[-400:])
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/http_all_refused.vow")], capture_output=True, text=True, timeout=60)
result(r.returncode == 101 and "allow-list" in r.stderr and "not reached" not in r.stdout,
       "http_all: a refused host stops the batch before anything is sent", r.stdout + r.stderr[-400:])
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/port_taken.vow")], capture_output=True, text=True, timeout=60)
result(r.stdout.strip() == "first 18471, second 18472" and "18471 is in use" in r.stderr,
       "a debug build whose port is taken listens on the next one and says so", r.stdout + r.stderr[-400:])
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/port_taken.vow"), "--release"], capture_output=True, text=True, timeout=60)
result(r.stdout.strip() == "first 18471, second -1", "a release build keeps the port it asked for", r.stdout + r.stderr[-400:])
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/http_open.vow")], capture_output=True, text=True, timeout=60)
result(r.stdout.strip() == "followed to localhost: 200 auth=[]", "HTTP client drops headers on a cross-host redirect", r.stdout + r.stderr[-400:])
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/http_scheme.vow")], capture_output=True, text=True, timeout=60)
result(r.returncode == 101 and "http:// or https://" in r.stderr, "HTTP client refuses file URLs", r.stdout + r.stderr[-400:])
_senv = {k: v for k, v in os.environ.items() if k not in ("VOW_MODEL_CASSETTE", "ANTHROPIC_API_KEY")}
_senv.update(VOW_TEST_SECRET="s3/+&", OPENAI_API_KEY="test", VOW_MODEL_URL="http://127.0.0.1:8798/v1/chat/completions")
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/secrets.vow")], capture_output=True, text=True, timeout=60, env=_senv)
_want = ["stand-in: true env=[]", "sent: Bearer s3/+& raw=body s3/+&", "basic: Basic YWRhOnMzLysm",
         "redirect away: 0 true", "hmac: true true true", "model saw: true"]
result(r.returncode == 0 and r.stdout.splitlines() == _want, "secrets: sent only to their host, never printed or given to a model",
       r.stdout + r.stderr[-400:])
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/secret_wrong_host.vow")], capture_output=True, text=True, timeout=60, env=_senv)
result(r.returncode == 101 and "may only be sent to api.example.com" in r.stderr and "s3/" not in r.stdout + r.stderr,
       "secrets: a request to another host stops the program", r.stdout + r.stderr[-400:])
_renv = dict(_senv, PICK_NAME="VOW_TEST_RUNTIME", PICK_HOST="127.0.0.1", VOW_TEST_RUNTIME='ab"cd\\ef9', VOW_TEST_RAW='ab"cd\\ef9')
r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/secret_run_time.vow")], capture_output=True, text=True, timeout=60, env=_renv)
result(r.returncode == 101 and r.stdout.splitlines() == ["stand-in: true", "sent: true", "model saw raw: false stand-in: true"]
       and "already bound to host \"127.0.0.1\"" in r.stderr,
       "secrets named at run time: a stand-in bound to one host; raw values are scrubbed from model calls", r.stdout + r.stderr[-400:])
r = subprocess.run(VOWC + ["review", str(ROOT / "tests/net/secret_run_time.vow")], capture_output=True, text=True)
result("secrets named at run time, each only to the host it was first used with" in r.stdout,
       "review cards say when a secret is named at run time", r.stdout + r.stderr[-300:])
_hs.shutdown()

# data rules across the map: without the assume line, card data could reach the model through orders
_tmp = Path(tempfile.mkdtemp())
shutil.copytree(ROOT / "examples/shop", _tmp / "shop")
(_tmp / "shop/system.policy").write_text('never table "cards" -> Model;\n')
r = subprocess.run(VOWC + ["map", "orders", "billing", "reports"], cwd=_tmp / "shop", capture_output=True, text=True)
result(r.returncode == 1 and "BROKEN  never table cards -> Model: billing reads it, passes it to orders, passes it to reports"
       in r.stdout and "[typed: NewOrder, Order; gives up after 5s]" in r.stdout, "vowc map data rules", r.stdout + r.stderr[-300:])
(_tmp / "shop/system.policy").write_text('never table cards -> Model;\n')
r = subprocess.run(VOWC + ["map", "orders", "billing"], cwd=_tmp / "shop", capture_output=True, text=True)
result(r.returncode == 1 and "system.policy:1: rules look like" in r.stdout, "vowc map rejects a bad rule", r.stdout[-300:])
shutil.rmtree(_tmp, ignore_errors=True)

# agent commands
r = subprocess.run(VOWC + ["doc", "json_str"], capture_output=True, text=True)
result(r.returncode == 0 and "json_str(doc: str, path: str, default: str) -> str" in r.stdout and "e.g." in r.stdout,
       "vowc doc", r.stdout[-200:])
sys.path.insert(0, str(ROOT))
from vowc.stdlib_docs import missing, example_program
result(not missing(), "every library function is documented", ", ".join(missing()))
_ex = Path(tempfile.mkdtemp()) / "doc_examples.vow"
_ex.write_text(example_program())
r = subprocess.run(VOWC + ["run", str(_ex)], capture_output=True, text=True)
result(r.returncode == 0 and r.stdout.strip() == "ok", "every documented example holds", r.stdout[-500:] + r.stderr[-300:])
r = subprocess.run([sys.executable, str(ROOT / "tools/site_pages.py"), "--check"], capture_output=True, text=True)
result(r.returncode == 0, "docs/ pages are up to date (run tools/site_pages.py)", r.stdout)


def _site_checks():
    import html as _H
    from vowc.errors_docs import BY_CODE
    raised = set(re.findall(r'"([EW]\d{4})"', "".join(p.read_text(encoding="utf-8") for p in (ROOT / "vowc").glob("*.py") if p.name != "errors_docs.py")))
    result(raised <= set(BY_CODE), "every diagnostic is in vowc/errors_docs.py", ", ".join(sorted(raised - set(BY_CODE))))
    r = subprocess.run(VOWC + ["doc", "E0501"], capture_output=True, text=True)
    result(r.returncode == 0 and "Effect not declared" in r.stdout and "uses Io" in r.stdout, "vowc doc E0501 explains the code", r.stdout)
    r = subprocess.run(VOWC + ["explain", "E0501"], capture_output=True, text=True)
    result(r.returncode == 0 and "Effect not declared" in r.stdout, "vowc explain E0501 is vowc doc E0501", r.stdout)
    r = subprocess.run(VOWC + ["chek", "x.vow"], capture_output=True, text=True)
    r2 = subprocess.run(VOWC + ["compile", "x.vow"], capture_output=True, text=True)
    result(r.returncode == 2 and "did you mean 'vowc check'" in r.stderr and "did you mean 'vowc build'" in r2.stderr,
           "an unknown command says so and names the nearest one", r.stderr + r2.stderr)
    pages = {p.name: p.read_text(encoding="utf-8") for p in (ROOT / "docs").glob("*.html")}
    ids = {n: set(re.findall(r'\sid="([^"]+)"', t)) for n, t in pages.items()}
    bad = []
    for n, t in pages.items():
        for href in re.findall(r'href="([^"#:]*)(?:#([^"]*))?"', t):
            target = href[0].removeprefix("./") or n
            if target.endswith(".html") and (target not in pages or (href[1] and href[1] not in ids[target])):
                bad.append(f"{n} -> {href[0]}#{href[1]}")
    result(not bad, "docs links and anchors resolve", ", ".join(bad[:10]))
    tmp = Path(tempfile.mkdtemp())
    (tmp / "ui").mkdir()
    (tmp / "ui" / "index.html").write_text("<p>page</p>")       # for data-app samples
    failed = []
    for n in sorted(pages):
        for attrs, body in re.findall(r'<pre class="vow" (data-file="[^"]+"[^>]*)>(.*?)</pre>', pages[n], re.S):
            name = re.search(r'data-file="([^"]+)"', attrs).group(1)
            code = _H.unescape(re.sub(r'<span class="codelabel">.*?</span>', "", body))
            (tmp / name).write_text(code + "\n")
            mode = ["--mcp"] if "data-mcp" in attrs else ["--app"] if "data-app" in attrs else []
            r = subprocess.run(VOWC + ["check", str(tmp / name)] + mode, capture_output=True, text=True)
            t = subprocess.run(VOWC + ["test", str(tmp / name)], capture_output=True, text=True)
            if r.returncode or r.stderr.strip() or t.returncode:
                failed.append(f"{n} {name}: {r.stderr[:200]}{t.stdout[-200:]}")
    result(not failed, "every whole program on the docs pages checks and passes its examples", "; ".join(failed))


alongside(_site_checks)


def _doc_snippet_checks():
    """tools/doc_check.py: the docs call only functions that exist, name only effects and codes that exist, and
    use Vow syntax. Then proof it catches each kind of drift, on a made-up file."""
    r = subprocess.run([sys.executable, str(ROOT / "tools/doc_check.py")], capture_output=True, text=True)
    result(r.returncode == 0, "every Vow snippet in README, AGENTS.md, the spec and docs/ matches the compiler",
           r.stdout[-1500:] + r.stderr[-500:])
    sys.path.insert(0, str(ROOT / "tools"))
    import doc_check
    tmp = Path(tempfile.mkdtemp())
    (tmp / "AGENTS.md").write_text("""Calls:

```
fn ok(n: i64, f: fn(i64) -> i64) -> i64 { return f(n) + abs(n); }
let s = read_file_fast("a.txt");
fn bad() uses Io, Teleport { if a && b { println("x"); } }
```

See E9999, not E0501; E0001–E0099 is a range.

```
// defined elsewhere: helper
let x = helper(2);
```

```
unclosed
""", encoding="utf-8")
    got = sorted(m for _, _, m in doc_check.problems(tmp))
    want = sorted(["calls read_file_fast(), which is not a library function and is not defined here",
                   "names the effect Teleport, which does not exist", "'&&' is not Vow syntax: write 'and'",
                   "mentions E9999, which is not a diagnostic vowc has"])
    odd = [m for m in got if "odd number" in m]
    result([m for m in got if "odd number" not in m] == want and len(odd) == 1,
           "tools/doc_check.py catches a missing function, a made-up effect, non-Vow syntax, a made-up code and a broken fence",
           "\n".join(got))
    shutil.rmtree(tmp, ignore_errors=True)


alongside(_doc_snippet_checks)


def _wrapper_checks():
    """The vowc commands run Vow's own compiler from any folder, even one holding a folder called vowc."""
    tmp = Path(tempfile.mkdtemp())
    (tmp / "vowc").mkdir()
    (tmp / "vowc" / "__init__.py").write_text("")
    (tmp / "vowc" / "__main__.py").write_text("print('the wrong vowc'); raise SystemExit(3)\n")
    (tmp / "ok.vow").write_text("fn main() uses Io { println(\"hi\"); }\n")
    env = {k: v for k, v in os.environ.items() if k != "PYTHONPATH"}
    if WINDOWS:
        wrappers = {"vowc.cmd": ["cmd", "/c", str(ROOT / "vowc.cmd")], "bin\\vowc.cmd": ["cmd", "/c", str(ROOT / "bin" / "vowc.cmd")]}
    else:
        wrappers = {"vowc.sh": ["sh", str(ROOT / "vowc.sh")], "bin/vowc": ["sh", str(ROOT / "bin" / "vowc")]}
    for name, cmd in wrappers.items():
        r = subprocess.run(cmd + ["check", "ok.vow"], cwd=tmp, env=env, capture_output=True, text=True)
        result(r.returncode == 0 and "wrong vowc" not in r.stdout, f"{name} runs Vow's compiler from a folder that has a vowc folder",
               (r.stdout + r.stderr)[-300:])


alongside(_wrapper_checks)
r = subprocess.run(VOWC + ["review", str(ROOT / "examples/viewer/main.vow")], capture_output=True, text=True)
result("main() | reads files; terminal input and output; network only to 127.0.0.1 |" in r.stdout, "vowc review main", r.stdout[-300:])

# vowc fix: each fixture has errors the compiler knows how to fix; fixing must leave a clean file,
# and, where a NAME.fixed file exists, exactly that text.
import tempfile, shutil
_fixdir = os.path.join(ROOT, "tests", "fix")
if os.path.isdir(_fixdir):
    _tmp = tempfile.mkdtemp()
    try:
        for _name in sorted(os.listdir(_fixdir)):
            if not _name.endswith(".vow"):
                continue
            _work = os.path.join(_tmp, _name)
            shutil.copy(os.path.join(_fixdir, _name), _work)
            _r1 = subprocess.run(VOWC + ["fix", _work], capture_output=True, text=True, env=dict(os.environ, PYTHONPATH=str(ROOT)))
            _r2 = subprocess.run(VOWC + ["check", _work], capture_output=True, text=True, env=dict(os.environ, PYTHONPATH=str(ROOT)))
            _ok = _r1.returncode == 0 and _r2.returncode == 0 and "fixed" in _r1.stdout
            _want = os.path.join(_fixdir, _name[:-4] + ".fixed")
            if _ok and os.path.exists(_want) and open(_work).read() != open(_want).read():
                _ok, _r1.stdout = False, "fixed text differs from " + _want + ":\n" + open(_work).read()
            result(_ok, f"vowc fix {_name}", (_r1.stdout + _r1.stderr + _r2.stderr)[-300:])
    finally:
        shutil.rmtree(_tmp, ignore_errors=True)

# vowc fix across files: E0208's `pub` goes into the file that declares the name, whether fix is given the
# program's entry or a module of it (which, like check, it fixes inside its program, not on its own)
def _fix_cross_file():
    env = dict(os.environ, PYTHONPATH=str(ROOT))
    for given in ("main.vow", "util.vow"):
        with tempfile.TemporaryDirectory() as td:
            t = Path(td)
            (t / "main.vow").write_text('import "util";\nimport "more";\nfn main() uses Io {\n    println(f"{other()}");\n}\n')
            (t / "util.vow").write_text("pub fn other() -> i64 {\n    return helper();\n}\n")
            (t / "more.vow").write_text("fn helper() -> i64 {\n    return 3;\n}\n")
            r1 = subprocess.run(VOWC + ["fix", str(t / given)], capture_output=True, text=True, env=env)
            r2 = subprocess.run(VOWC + ["check", str(t / "main.vow")], capture_output=True, text=True, env=env)
            ok = (r1.returncode == 0 and r2.returncode == 0 and "applied 1 fix(es)" in r1.stderr
                  and (t / "more.vow").read_text().startswith("pub fn helper")
                  and "return helper();" in (t / "util.vow").read_text())
            result(ok, f"vowc fix {given}: E0208 adds pub in the other file", (r1.stdout + r1.stderr + r2.stderr)[-300:])
_fix_cross_file()

# the HTTP server: methods, pipelining, chunked bodies, refusals, header injection, SSE, WebSockets, clean shutdown
def _ws_header_checks():
    """ws_connect_with: the headers and a secret in the URL arrive, a redirect is not followed, and what could break the
    handshake is refused; webhook_ok: genuine, second of two signatures, forged and old."""
    import base64, hashlib, hmac, socket
    d = Path(tempfile.mkdtemp())
    exe = d / ("ws" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/ws_headers.vow"), "-o", str(exe)], capture_output=True, text=True)
    if b.returncode:
        return result(False, "ws_connect_with builds", b.stderr[-800:])
    srv, seen = socket.create_server(("127.0.0.1", 0)), []
    port = srv.getsockname()[1]
    def serve():
        while True:
            try: c, _ = srv.accept()
            except OSError: return
            r = b""
            while b"\r\n\r\n" not in r:
                got = c.recv(4096)
                if not got: break
                r += got
            seen.append(r.decode())
            if "/moved" in seen[-1]:
                c.sendall(f"HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:{port}/v1/live\r\nContent-Length: 0\r\n\r\n".encode()); c.close(); continue
            key = next((x.split(": ")[1] for x in seen[-1].split("\r\n") if x.lower().startswith("sec-websocket-key")), "")
            acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
            c.sendall(f"HTTP/1.1 101 x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {acc}\r\n\r\n".encode() + b"\x81\x02hi")
    threading.Thread(target=serve, daemon=True).start()
    raw, body = os.urandom(24), '{"type":"live.transport.connected"}'
    env = dict(os.environ, TEST_WS_KEY="sk&1", TEST_HOOK="whsec_" + base64.b64encode(raw).decode())
    def sign(ts): return "v1," + base64.b64encode(hmac.new(raw, f"wh_1.{ts}.{body}".encode(), hashlib.sha256).digest()).decode()
    def go(*args):
        p = subprocess.run([str(exe), *args], env=env, capture_output=True, text=True, timeout=30)
        return p.stdout + p.stderr
    out = go("connect", f"ws://127.0.0.1:{port}/v1/live")
    req = seen[0] if seen else ""
    result(out.strip() == "hi" and "/v1/live?tag=sk%261" in req and "Authorization: Bearer sk&1\r\n" in req and "X-Id: a1\r\n" in req,
           "ws_connect_with: the headers and the secret reach the service", out + req)
    out, n = go("connect", f"ws://127.0.0.1:{port}/moved"), len(seen)
    result(out.strip() == "no connection" and n == 2, "ws_connect_with: a redirect is not followed, so the key stays with its host", out + repr(seen[2:]))
    for h, why in (("A: b\r\nC: d", "line break"), ("host: evil", "Host belongs to the WebSocket handshake"), ("nocolon", "Name: value")):
        out = go("header", f"ws://127.0.0.1:{port}/x", h)
        result(why in out, f"ws_connect_with: refuses the header {h!r}", out)
    out = go("header", f"ws://127.0.0.1:{port}/x HTTP/1.1\r\nEvil: 1", "A: b")
    result("spaces or line breaks" in out and len(seen) == 2, "ws_connect: a URL cannot add to the request", out)
    srv.close()
    now, old = str(int(time.time())), str(int(time.time()) - 900)
    got = [go("hook", "wh_1", *a).strip() for a in ((now, sign(now), body), (now, "v1,AAAA " + sign(now), body), (now, sign(now), body + " "),
                                                    (now, "v1a," + sign(now)[3:], body), (old, sign(old), body), ("", sign(now), body))]
    result(got == ["true", "true", "false", "false", "false", "false"], "webhook_ok: genuine and rotated signatures pass; forged, old and malformed ones do not", repr(got))


def _server_checks():
    import socket, base64, hashlib, struct
    port = 8797
    exe = os.path.join(tempfile.mkdtemp(), "srv" + (".exe" if os.name == "nt" else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/server.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "http server builds", b.stderr[-800:])
    p = subprocess.Popen([exe, str(port)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    def raw(data, wait=2.0):
        for _ in range(50):
            try: s = socket.create_connection(("127.0.0.1", port)); break
            except OSError: time.sleep(0.1)
        s.sendall(data); s.settimeout(wait); out = b""
        try:
            while True:
                d = s.recv(65536)
                if not d: break
                out += d
        except OSError: pass
        s.close(); return out
    try:
        r = raw(b"QUERY /search?q=1 HTTP/1.1\r\nHost: a\r\nUser-Agent: t\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello")
        result(b'"method": "QUERY", "query": "q=1", "bytes": 5, "agent": "t"' in r and b"Content-Length:" in r, "server: any method, query, body, headers", r[:400])
        r = raw(b"GET /a HTTP/1.1\r\nHost: a\r\n\r\nPOST /b HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n3\r\nabc\r\n2;x=y\r\nde\r\n0\r\n\r\n")
        result(r.count(b"HTTP/1.1 200") == 2 and b'"bytes": 5' in r, "server: pipelining and chunked bodies", r[:600])
        bad = {b"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 3\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n": b"400",
               b"GET / HTTP/1.1\r\n\r\n": b"400", b"GET / HTTP/1.1\r\nHost: a\r\nX: 1\r\n 2\r\n\r\n": b"400",
               b"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\nab": b"400",
               b"POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 99999999999\r\n\r\n": b"413",
               b"GET / HTTP/1.1\r\nHost: a\r\nX: " + b"a" * 20000 + b"\r\n\r\n": b"431", b"GET / HTTP/2.0\r\nHost: a\r\n\r\n": b"505"}
        got = {k: raw(k)[9:12] for k in bad}
        result(got == bad, "server: refuses smuggling, folding, oversize and bad versions", repr([(k[:40], v) for k, v in got.items()]))
        r = raw(b"GET /redirect HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n")
        result(r.startswith(b"HTTP/1.1 302") and b"Location: /x" in r and b"evil" not in r, "server: redirect; a header with a line break is dropped", r[:400])
        r = raw(b"GET /stream HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n")
        result(b"Transfer-Encoding: chunked" in r and r.count(b"data: tick") == 3 and r.endswith(b"0\r\n\r\n"), "server: streamed server-sent events", r[-300:])
        s = socket.create_connection(("127.0.0.1", port)); key = base64.b64encode(os.urandom(16)).decode()
        s.sendall(f"GET /ws HTTP/1.1\r\nHost: a\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n".encode())
        s.settimeout(3); hs = s.recv(4096)
        want = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest())
        def frame(op, pl, fin=True):
            m = os.urandom(4); return bytes([(0x80 if fin else 0) | op, 0x80 | len(pl)]) + m + bytes(c ^ m[i % 4] for i, c in enumerate(pl))
        s.sendall(frame(1, b"hel", False) + frame(0, b"lo") + frame(9, b"p")); time.sleep(0.3); got = s.recv(4096)
        s.sendall(frame(1, b"\xff")); time.sleep(0.2); closed = s.recv(4096)
        result(hs.startswith(b"HTTP/1.1 101") and want in hs and b"echo hello" in got and b"\x8a\x01p" in got and closed[:4] == b"\x88\x02\x03\xef",
               "server: WebSocket handshake, fragments, ping, bad UTF-8 closes 1007", repr(hs[:60]) + repr(got) + repr(closed))
        s.close()
        wexe = os.path.join(tempfile.mkdtemp(), "wsc" + (".exe" if os.name == "nt" else ""))
        wb = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/ws_client.vow"), "-o", wexe], capture_output=True, text=True)
        # run the program itself, not vowc run: on Windows a timeout cannot stop the child of a child
        wp = subprocess.Popen([wexe, str(port)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8")
        try: wout, werr = wp.communicate(timeout=30)
        except subprocess.TimeoutExpired: wp.kill(); wout, werr = wp.communicate(); werr += "\n(stopped after 30 s)"
        result(wb.returncode == 0 and wout == "echo one\necho two ✓\ntimeout\n", "ws_connect, ws_send, ws_next",
               wb.stderr[-300:] + wout + werr[-400:])
        _ws_header_checks()
        if os.name != "nt":                      # SIGTERM mid-request: that request is still answered
            s = socket.create_connection(("127.0.0.1", port))
            s.sendall(b"POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: 10\r\n\r\nhalf")
            time.sleep(0.3); p.send_signal(signal.SIGTERM); time.sleep(0.3)
            s.sendall(b"-done!"); s.settimeout(3)
            try: late = s.recv(4096)
            except OSError: late = b""
            s.close()
            result(late.startswith(b"HTTP/1.1 200") and b'"bytes": 10' in late and b"Connection: close" in late,
                   "server: a request in flight at SIGTERM is answered", repr(late[:200]))
    finally:
        if os.name == "nt": p.kill()
        else: p.send_signal(signal.SIGTERM)
        try: out, _ = p.communicate(timeout=10)
        except subprocess.TimeoutExpired: p.kill(); out = ""
    if os.name != "nt":
        result(p.returncode == 0 and "clean exit" in out, "server: SIGTERM ends with a shutdown event", f"{p.returncode} {out}")
alongside(_server_checks)


def _ai_checks():
    """The AI library against a stand-in model server, in Claude's and OpenAI's formats, then replayed."""
    port, tmp = 8796, tempfile.mkdtemp()
    log, exe, png = os.path.join(tmp, "log.jsonl"), os.path.join(tmp, "ai" + (".exe" if WINDOWS else "")), os.path.join(tmp, "red.png")
    import zlib, struct
    def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    with open(png, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 2, 2, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(b"\x00" + b"\xff\x00\x00" * 2 + b"\x00" + b"\xff\x00\x00" * 2)) + chunk(b"IEND", b""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/ai.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "ai: builds", b.stderr[-800:])
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), str(port), log])
    base = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "ANTHROPIC_", "OPENAI_", "VOW_EMBED"))}
    base.update(VOW_EMBED_URL=f"http://127.0.0.1:{port}/v1/embeddings", VOW_EMBED_MODEL="openai:e")
    want = ("{p}:hello\nAda 36\ntool_use {n}\nend_turn {last}\n{p}:What is this?\n1.00 0.00\ntry_embed 0 3\n"
            "error: model: model call failed with HTTP 500: the model is down\n[{p}:stream me]\ncalls 11\n")
    try:
        wait_port(port)
        claude = dict(base, ANTHROPIC_API_KEY="k", VOW_MODEL="claude-test", VOW_MODEL_URL=f"http://127.0.0.1:{port}/v1/messages")
        r = subprocess.run([exe, png], capture_output=True, text=True, env=claude)
        result(r.stdout == want.format(p="anth", n=2, last="anth:"), "ai: Claude format: text, JSON, parallel tools, vision, embeddings, stream", r.stdout + r.stderr[-300:])
        reqs = [json.loads(l) for l in open(log)]
        msgs = [q["body"] for q in reqs if q["path"].endswith("/messages")]
        follow = msgs[3]["messages"]
        result(all(q["version"] == "2026-10-21" and q["key"] for q in reqs if q["path"].endswith("/messages"))
               and follow[1]["content"][0] == {"type": "thinking", "thinking": "", "signature": "sig-1"}
               and [x["tool_use_id"] for x in follow[2]["content"]] == ["toolu_1", "toolu_2"]
               and msgs[1]["output_config"]["format"]["schema"]["required"] == ["name", "age"]
               and "fallbacks" not in msgs[0],
               "ai: Claude requests: API version, thinking kept verbatim, tool results together, structured output", json.dumps(msgs[3])[:400])
        open(log, "w").close()
        oai = dict(base, VOW_MODEL="openai:gpt-test", VOW_MODEL_URL=f"http://127.0.0.1:{port}/v1/chat/completions")
        r = subprocess.run([exe, png], capture_output=True, text=True, env=oai)
        result(r.stdout == want.format(p="oai", n=1, last="oai:Paris: 14C"), "ai: OpenAI format, no key for a local server", r.stdout + r.stderr[-300:])
        reqs = [json.loads(l)["body"] for l in open(log) if "/chat/" in l]
        m3, m4 = reqs[3]["messages"], reqs[4]["messages"]
        result(m3[2]["tool_calls"][0]["function"]["arguments"] == '{"city": "Paris"}' and m3[3] == {"role": "tool", "tool_call_id": "call_1", "content": "Paris: 14C"}
               and m4[-1]["content"][0]["image_url"]["url"].startswith("data:image/png;base64,iVBOR")
               and reqs[1]["response_format"]["json_schema"]["strict"] is True,
               "ai: OpenAI requests: tool calls, tool role, image data URL, strict schema", json.dumps(m3)[:400])
        cas = os.path.join(tmp, "ai.cassette")
        rec = subprocess.run([exe, png], capture_output=True, text=True, env=dict(claude, VOW_MODEL_CASSETTE=cas, VOW_MODEL_MODE="record"))
    finally:
        srv.kill()
    rep = subprocess.run([exe, png], capture_output=True, text=True, env=dict(base, VOW_MODEL_CASSETTE=cas))
    keep = lambda out: [l for l in out.splitlines() if not l.startswith(("error:", "calls"))]
    result(rec.returncode == 0 and keep(rep.stdout) == keep(rec.stdout) and len(keep(rep.stdout)) > 5,
           "ai: a recorded cassette replays every call with no server or key", rep.stdout + rep.stderr[-300:])


alongside(_ai_checks)


def _ai_more_checks():
    """chat_think, chat_search, chat_stream_poll and chat_stream_stop, and a model named NAME@URL."""
    port, tmp = 8795, tempfile.mkdtemp()
    log, exe = os.path.join(tmp, "log.jsonl"), os.path.join(tmp, "ai_more" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/ai_more.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "ai: chat_think, chat_search and chat_stream_poll build", b.stderr[-800:])
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), str(port), log])
    env = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "ANTHROPIC_", "OPENAI_"))}
    env.update(ANTHROPIC_API_KEY="k", VOW_MODEL="claude-test", VOW_MODEL_URL=f"http://127.0.0.1:{port}/v1/messages")
    try:
        wait_port(port)
        r = subprocess.run([exe, str(port)], capture_output=True, text=True, env=env, timeout=60)
    finally:
        srv.kill()
    result(r.returncode == 0 and r.stdout == "oai:plain\nanth:polled|\nanth:first|\ntrue ||true\nanth:second|\nanth:search|\n",
           "ai: chat_stream_poll reads a stream without waiting, and says one that has ended is over; a stopped stream is let go", r.stdout + r.stderr[-300:])
    reqs = [json.loads(l) for l in open(log)]
    named = reqs[0]   # the stopped stream may land at any point, so find the search request by what it says
    search = next((q["body"] for q in reqs if "search" in json.dumps(q["body"].get("messages", ""))), {})
    result(named["path"] == "/v1/chat/completions" and not named["key"] and named["body"]["model"] == "m"
           and named["body"].get("reasoning_effort") == "none",
           "ai: NAME@URL goes to that server with no key; chat_think(false) asks for no thinking", json.dumps(named)[:300])
    result(search.get("tools", [{}])[0].get("type") == "web_search_20260318",
           "ai: chat_search gives Claude its web search tool", json.dumps(search)[:300])


alongside(_ai_more_checks)


def _ai_cloud_checks():
    """ollama-cloud:NAME goes to ollama.com's OpenAI-compatible API with OLLAMA_API_KEY, and says so when it is missing."""
    port, tmp = 8792, tempfile.mkdtemp()
    log, exe = os.path.join(tmp, "log.jsonl"), os.path.join(tmp, "ai_cloud" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/ai_cloud.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "ai: ollama-cloud test builds", b.stderr[-800:])
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), str(port), log])
    env = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "ANTHROPIC_", "OPENAI_", "OLLAMA_"))}
    env.update(VOW_MODEL="ollama-cloud:gpt-oss:120b", OLLAMA_CLOUD_URL=f"http://127.0.0.1:{port}/v1/")
    try:
        wait_port(port)
        keyed = subprocess.run([exe], capture_output=True, text=True, env=dict(env, OLLAMA_API_KEY="k"), timeout=60)
        bare = subprocess.run([exe], capture_output=True, text=True, env=env, timeout=60)
        reqs = [json.loads(l) for l in open(log)]
        t0 = time.time()
        slow = subprocess.run([exe, "slow"], capture_output=True, text=True, env=dict(env, OLLAMA_API_KEY="k", VOW_MODEL_TIMEOUT="30"), timeout=60)
        took = time.time() - t0
    finally:
        srv.kill()
    result(keyed.stdout == "oai:hi\n" and len(reqs) == 1 and reqs[0]["path"] == "/v1/chat/completions" and reqs[0]["key"]
           and reqs[0]["body"]["model"] == "gpt-oss:120b" and bare.stdout == "no answer\n",
           "ai: ollama-cloud:NAME sends OLLAMA_API_KEY to Ollama's cloud; no key, no request",
           keyed.stdout + keyed.stderr[-300:] + bare.stdout + json.dumps(reqs)[:300])
    result(slow.stdout.endswith("error\n") and took < 2.8,
           "ai: a function's timeout clause bounds chat_turn too", f"{took:.1f}s " + slow.stdout + slow.stderr[-300:])


alongside(_ai_cloud_checks)


def _ai_google_checks():
    """google:NAME: Google's address and key, and what differs from OpenAI's shapes: signed tool calls, no "none", errors."""
    port, tmp = 8815, tempfile.mkdtemp()
    log, exe = os.path.join(tmp, "log.jsonl"), os.path.join(tmp, "ai_google" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/ai_google.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "ai: google test builds", b.stderr[-800:])
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), str(port), log])
    at = f"http://127.0.0.1:{port}"
    env = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "ANTHROPIC_", "OPENAI_", "OLLAMA_", "GEMINI_", "SUBQ_"))}
    env.update(VOW_MODEL="google:gemini-test", OPENAI_API_KEY="oai", ANTHROPIC_API_KEY="ant")
    here = dict(env, VOW_MODEL_URL=at + "/v1/chat/completions")
    try:
        wait_port(port)
        r = subprocess.run([exe, at], capture_output=True, text=True, env=dict(here, GEMINI_API_KEY="gem"), timeout=60)
        reqs = [json.loads(l) for l in open(log)]
        open(log, "w").close()
        both = dict(here, GEMINI_API_KEY="gem", SUBQ_API_KEY="sub", VOW_MODEL="subq:subq-savant-1.4")
        sq = subprocess.run([exe], capture_output=True, text=True, env=both, timeout=60)
        sqs = [json.loads(l) for l in open(log)]
        result(sq.stdout == "oai:hi\n" and [(q["subq"], q["path"], q["body"]["model"]) for q in sqs] == [(True, "/v1/chat/completions", "subq-savant-1.4")],
               "ai: subq:NAME sends SUBQ_API_KEY and no other service's key", sq.stdout + sq.stderr[-300:] + json.dumps(sqs)[:300])
        seen = []
        for model, path, extra in (("claude-test", "messages", '{ "output_config": {"effort": "high", "format": {}}, "top_k": 3 }'),
                                   ("claude-test", "messages", '{"output_config":{}}'), ("openai:x", "chat/completions", '{"reasoning_effort":"low","seed":7}')):
            open(log, "w").close()
            subprocess.run([exe, "typed"], capture_output=True, timeout=60, env=dict(env, VOW_MODEL=model, VOW_MODEL_URL=f"{at}/v1/{path}", VOW_MODEL_EXTRA=extra))
            seen.append([json.loads(l) for l in open(log)])
        (cj, ct), (ej, _), (oj, _) = seen
        conf = cj["body"]["output_config"]
        result(not any(q["twice"] for s in seen for q in s) and conf["effort"] == "high" and conf["format"]["type"] == "json_schema" and cj["body"]["top_k"] == 3
               and ct["body"]["output_config"] == {"effort": "high", "format": {}} and list(ej["body"]["output_config"]) == ["format"]
               and oj["body"]["reasoning_effort"] == "low" and oj["body"]["seed"] == 7 and "response_format" in oj["body"],
               "ai: an effort in the extra fields joins a typed answer's output_config, and no key is sent twice", json.dumps(seen)[:900])
        open(log, "w").close()
        bare = subprocess.run([exe], capture_output=True, text=True, env=here, timeout=60)
        unkeyed = [json.loads(l)["key"] for l in open(log)]
        if platform.system() != "Darwin" or os.environ.get("CI"):    # someone's own keychain may hold the key: that would be a real call
            none = subprocess.run([exe, "nokey"], capture_output=True, text=True, env=env, timeout=60)
            sqn = subprocess.run([exe, "nokey"], capture_output=True, text=True, env=dict(env, VOW_MODEL="subq:x"), timeout=60)
            result("set GEMINI_API_KEY" in none.stdout and "set SUBQ_API_KEY" in sqn.stdout, "ai: google: and subq: with no key name the one they need",
                   none.stdout + sqn.stdout + none.stderr[-300:])
    finally:
        srv.kill()
    lines = r.stdout.splitlines()
    result(lines[:1] == ["oai:hi"] and reqs[0]["google"] and reqs[0]["body"]["model"] == "gemini-test" and bare.stdout == "oai:hi\n" and unkeyed == [False],
           "ai: google:NAME sends GEMINI_API_KEY and never the OpenAI key", r.stdout + r.stderr[-300:] + json.dumps(unkeyed))
    sent = [[c for m in q["body"]["messages"] for c in (m.get("tool_calls") or [])] for q in reqs]
    result(lines[1:3] == ["tool_use oai:14C", "oai:14C"] and sent[2][0].get("extra_content") == {"google": {"thought_signature": "sig/A+b=="}}
           and sent[3] and "extra_content" not in json.dumps(reqs[3]) and lines[-1:] == ["anth:"] and "toolu" not in json.dumps(reqs[-1])
           and reqs[-1]["path"] == "/v1/messages" and "call_1" in json.dumps(reqs[-1]) and "extra_content" not in json.dumps(reqs[-1]),
           "ai: a Google tool call's signature goes back to Google, and to no other model the conversation moves to",
           r.stdout + r.stderr[-300:] + json.dumps(sent)[:500] + json.dumps(reqs[-1])[:400])
    result(reqs[4]["body"].get("reasoning_effort") == "low" and "HTTP 400: Thinking level MINIMAL is not supported" in lines[4],
           "ai: chat_think(false) asks Google for low thinking, and its errors read plainly", r.stdout + json.dumps(reqs[4])[:300])

alongside(_ai_google_checks)


def _ai_set_checks():
    """model_set: a program sets the model, its address and extra fields itself, over the environment's."""
    port, tmp = 8781, tempfile.mkdtemp()
    log, exe = os.path.join(tmp, "log.jsonl"), os.path.join(tmp, "ai_set" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/ai_set.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "ai: model_set test builds", b.stderr[-800:])
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), str(port), log])
    env = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "ANTHROPIC_", "OPENAI_", "OLLAMA_"))}
    # what the environment says loses to what the program set
    env.update(VOW_MODEL="openai:gpt-4o-mini", VOW_MODEL_URL="http://127.0.0.1:9/v1/chat/completions", OLLAMA_API_KEY="k")
    try:
        wait_port(port)
        r = subprocess.run([exe, f"http://127.0.0.1:{port}/v1/"], capture_output=True, text=True, env=env, timeout=60)
        reqs = [json.loads(l) for l in open(log)]
    finally:
        srv.kill()
    result(r.stdout == "true ollama-cloud:gpt-oss:120b 30 false\noai:hi\n" and len(reqs) == 1 and reqs[0]["path"] == "/v1/chat/completions"
           and reqs[0]["key"] and reqs[0]["body"]["model"] == "gpt-oss:120b" and reqs[0]["body"].get("reasoning_effort") == "low",
           "ai: model_set sets the model, its address and extra fields over the environment's",
           r.stdout + r.stderr[-300:] + json.dumps(reqs)[:300])


alongside(_ai_set_checks)


def _ai_limit_checks():
    """How long a model call may take: fixed as it begins, and shorter for a quick question if the program says so."""
    port, tmp = 8790, tempfile.mkdtemp()
    log, exe = os.path.join(tmp, "log.jsonl"), os.path.join(tmp, "ai_limit" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/ai_limit.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "ai: the time limit test builds", b.stderr[-800:])
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), str(port), log], stderr=subprocess.DEVNULL)   # it finds callers gone
    url = f"http://127.0.0.1:{port}"
    env = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "VOW_DECIDE", "VOW_EMBED", "ANTHROPIC_", "OPENAI_", "SUBQ_"))}
    env.update(VOW_MODEL=f"m@{url}", VOW_DECIDE_MODEL=f"snap-1.3@{url}/v1/systemone", VOW_EMBED_URL=f"{url}/v1/embeddings", VOW_EMBED_MODEL="openai:e")
    try:
        wait_port(port)
        begun = subprocess.run([exe, "begun"], capture_output=True, text=True, env=env, timeout=60)
        before = len(open(log).readlines())
        quick = subprocess.run([exe, "quick"], capture_output=True, text=True, env=env, timeout=60)
        asked = [json.loads(l)["path"] for l in open(log)][before:]
        down = subprocess.run([exe, "one"], capture_output=True, text=True, env=dict(env, VOW_DECIDE_TIMEOUT="1", VOW_DECIDE_MODEL=f"broken@{url}/v1/systemone"), timeout=60)
    finally:
        srv.kill()
    result(begun.stdout == "start -1.0\nall -1.0 -1.0\nstream true true\n",
           "ai: a call's time limit is the one there was as it began, whatever thread it runs on", begun.stdout + begun.stderr[-300:])
    took = re.search(r"took (\d+) ms", quick.stderr)
    result(quick.stdout == "true 0.0 -1.0 0\n-1.0 -1 0\noai:slow me: an answer\n" and took and int(took.group(1)) < 5500,
           "ai: decide_timeout gives up on a quick question sooner, and leaves an answer its time", quick.stdout + quick.stderr[-500:])
    result(asked.count("/v1/chat/completions") == 1,
           "ai: a question that has had its time is not asked again of the chat model", " ".join(asked))
    result(down.stdout == "0.7\n", "ai: one the decision model failed at once still goes to the chat model", down.stdout + down.stderr[-300:])


alongside(_ai_limit_checks)


def _classify_checks():
    """classify, classify_p, decide and choose: a decision model (SubQ Snap and Jev's API), a chat model (Claude, or
    OpenAI-compatible with log probabilities), presets that name their key, and examples replayed by vowc test."""
    port, tmp = 8793, tempfile.mkdtemp()
    log, exe = os.path.join(tmp, "log.jsonl"), os.path.join(tmp, "classify" + (".exe" if WINDOWS else ""))
    src = os.path.join(tmp, "classify.vow")
    shutil.copy(ROOT / "tests/net/classify.vow", src)
    b = subprocess.run(VOWC + ["build", src, "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "classify: the test program builds", b.stderr[-800:])
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), str(port), log])
    base = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "VOW_DECIDE", "ANTHROPIC_", "OPENAI_", "SUBQ_", "TYPESAFE_", "AIML_"))}
    url = f"http://127.0.0.1:{port}"
    runs = {"api": dict(VOW_DECIDE_MODEL=f"snap-1.3@{url}/v1/systemone"),
            "claude": dict(ANTHROPIC_API_KEY="k", VOW_MODEL="claude-test", VOW_MODEL_URL=f"{url}/v1/messages"),
            "openai": dict(VOW_MODEL=f"m@{url}", VOW_MODEL_EXTRA='{"logprobs":true}'),
            "prose": dict(VOW_MODEL=f"prose@{url}"),
            "down": dict(VOW_DECIDE_MODEL=f"broken@{url}/v1/systemone", VOW_MODEL=f"broken@{url}"),   # the chat model down too
            "refused": dict(VOW_DECIDE_MODEL=f"unknown@{url}/v1/systemone", VOW_MODEL=f"prose@{url}"),
            "nokey": dict(VOW_DECIDE_MODEL="subq-snap-1.3"),
            "jev": dict(VOW_DECIDE_MODEL="jev-1.14")}
    out = {}
    try:
        wait_port(port)
        for name, extra in runs.items():
            open(log, "w").close()
            r = subprocess.run([exe, "so happy today"], capture_output=True, text=True, env=dict(base, **extra), timeout=60)
            out[name] = (r.returncode, r.stdout, r.stderr, [json.loads(l) for l in open(log)])
        rec = subprocess.run(VOWC + ["test", src], capture_output=True, text=True, timeout=300,
                             env=dict(base, VOW_MODEL_MODE="record", VOW_DECIDE_MODEL=f"snap-1.3@{url}/v1/systemone"))
    finally:
        srv.kill()
    rep = subprocess.run(VOWC + ["test", src], capture_output=True, text=True, timeout=300, env=base)
    code, text, err, reqs = out["api"]
    q = reqs[0]["body"] if reqs else {}
    qq = q.get("questions", {}).get("q", {})
    mine = next((x["body"] for x in reqs if x["body"].get("state") == "so happy today"), {})
    result(code == 0 and text == "Happy Sad 0.90\n0.80 1\n" and reqs and reqs[0]["path"] == "/v1/systemone" and not reqs[0]["key"],
           "classify: a decision model picks a variant, with its probability; decide and choose too", text + err[-300:])
    result(qq.get("type") == "choice" and qq.get("criteria") == {"o0": "Happy: pleased or glad", "o1": "Sad: down or upset", "o2": "Neutral"}
           and "so happy today\n=> Happy" in qq.get("instructions", "") and "what sad news\n=> Sad" in qq.get("instructions", ""),
           "classify: each variant's note describes it; the function's examples are worked examples", json.dumps(q)[:500])
    result(mine and "so happy today" not in mine["questions"]["q"]["instructions"]
           and any(x["body"]["questions"]["q"]["type"] == "noul" for x in reqs),
           "classify: an example is left out of its own worked examples; decide asks a yes/no question", json.dumps(mine)[:400])
    code, text, err, reqs = out["claude"]
    sch = reqs[0]["body"].get("output_config", {}).get("format", {}).get("schema", {}) if reqs else {}
    result(code == 0 and text == "Happy Sad 0.70\n0.70 1\n" and sch.get("properties", {}).get("label", {}).get("enum") == ["Happy", "Sad", "Neutral"],
           "classify: a chat model may answer with one of the labels only", text + err[-300:] + json.dumps(sch)[:200])
    code, text, err, reqs = out["openai"]
    result(code == 0 and text == "Happy Sad 0.61\n0.61 1\n",
           "classify: where the model gives log probabilities, the probability is the label's", text + err[-300:])
    code, text, err, reqs = out["prose"]
    result(code == 0 and text == "Happy Sad 0.80\n0.80 1\n",
           "classify: a model that ignores the schema and answers in prose still gives a label", text + err[-300:])
    code, text, err, reqs = out["down"]
    result(code == 0 and text == "Neutral Neutral 0.00\n-1.00 -1\n" and "the decision model failed with HTTP 500" in err
           and "the chat model answers instead" in err and "classify Mood:" in err,
           "classify: a failed call says why, tries the chat model, and with none gives the default; decide and choose give -1", text + err[-300:])
    code, text, err, reqs = out["refused"]
    result(code == 0 and text == "Happy Sad 0.80\n0.80 1\n" and "Unknown model" in err
           and sum(1 for x in reqs if x["path"].endswith("/systemone")) == 1,
           "classify: a decision model that refuses (HTTP 4xx) hands its questions to the chat model, and is not asked again",
           text + err[-300:] + json.dumps([x["path"] for x in reqs]))
    def stored(name):     # a key kept in this machine's keychain is found like one in the environment
        return sys.platform == "darwin" and subprocess.run(["/usr/bin/security", "find-generic-password", "-s", "vow", "-a", name],
                                                           capture_output=True).returncode == 0
    if stored("SUBQ_API_KEY") or stored("TYPESAFE_API_KEY"):
        print("SKIP  classify: no-key runs (this Mac's keychain holds a SubQ or TypeSafe key)")
    else:
        result(out["nokey"][0] == 0 and "set SUBQ_API_KEY for subq-snap-1.3" in out["nokey"][2]
               and "set TYPESAFE_API_KEY for jev-1.14" in out["jev"][2] and not out["nokey"][3] and not out["jev"][3],
               "classify: SubQ Snap and Jev are named by model, each with its own key, never sent without one", out["nokey"][2][-300:])
    cas = os.path.join(tmp, "classify.cassette")
    result(rec.returncode == 0 and rep.returncode == 0 and "2 of 2 examples passed" in rep.stdout and os.path.exists(cas),
           "classify: examples record once, then vowc test replays them from NAME.cassette with no model",
           rec.stdout[-300:] + rep.stdout[-300:] + rep.stderr[-300:])


alongside(_classify_checks)


def _decide_all_checks():
    """decide_all: questions asked side by side, answers in order, recordings shared with decide."""
    port, tmp = 8811, tempfile.mkdtemp()
    exe = os.path.join(tmp, "decide_all" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/decide_all.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "decide_all: the test program builds", b.stderr[-800:])
    base = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "VOW_DECIDE", "ANTHROPIC_", "OPENAI_", "SUBQ_", "TYPESAFE_", "AIML_"))}
    cas = os.path.join(tmp, "d.cassette")
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), str(port), os.devnull])
    try:
        wait_port(port)
        live = dict(base, VOW_DECIDE_MODEL=f"snap-1.3@http://127.0.0.1:{port}/v1/systemone")
        t0 = time.time()
        r = subprocess.run([exe], capture_output=True, text=True, env=dict(live, VOW_MODEL_MODE="record", VOW_MODEL_CASSETTE=cas), timeout=60)
        took = time.time() - t0
    finally:
        srv.kill()
    result(r.returncode == 0 and r.stdout == "3 0.80 0.10 0.80\n0\n" and took < 7,
           "decide_all: three questions that take the model 3 s each are answered side by side, in order",
           f"{took:.1f} s: " + r.stdout + r.stderr[-300:])
    rep = subprocess.run([exe, "one-by-one"], capture_output=True, text=True, env=dict(base, VOW_MODEL_CASSETTE=cas), timeout=60)
    result(rep.returncode == 0 and rep.stdout == "3 0.80 0.10 0.80\n0.80\n0.10\n0.80\n0\n",
           "decide_all: what it recorded replays with no model, for decide_all and for decide one at a time",
           rep.stdout + rep.stderr[-300:])
    down = subprocess.run([exe], capture_output=True, text=True, timeout=60,
                          env=dict(base, VOW_DECIDE_MODEL=f"snap-1.3@http://127.0.0.1:{port}/v1/systemone", VOW_MODEL=f"m@http://127.0.0.1:{port}"))
    result(down.returncode == 0 and down.stdout.startswith("3 -1.00 -1.00 -1.00") and down.stderr.count("decide:") == 3,
           "decide_all: with no model each question is -1, and each says why", down.stdout + down.stderr[-300:])


alongside(_decide_all_checks)


def _start_take_checks():
    """classify_start, decide_start and embed_start on the go at once, each taken by its own take; same recordings."""
    port, tmp = 8812, tempfile.mkdtemp()
    exe = os.path.join(tmp, "start_take" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/start_take.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "start/take: the test program builds", b.stderr[-800:])
    base = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "VOW_DECIDE", "VOW_EMBED", "ANTHROPIC_", "OPENAI_", "SUBQ_", "TYPESAFE_", "AIML_"))}
    cas, want = os.path.join(tmp, "s.cassette"), "Happy 0.80 3 Sad 0.90\nHappy 0.80 3 0.90\n"
    url = f"http://127.0.0.1:{port}"
    live = dict(base, VOW_DECIDE_MODEL=f"snap-1.3@{url}/v1/systemone", VOW_EMBED_URL=f"{url}/v1/embeddings", VOW_EMBED_MODEL="openai:e")
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), str(port), os.devnull])
    try:
        wait_port(port)
        r = subprocess.run([exe], capture_output=True, text=True, env=dict(live, VOW_MODEL_MODE="record", VOW_MODEL_CASSETTE=cas), timeout=120)
        bad = subprocess.run([exe, "misuse"], capture_output=True, text=True, env=live, timeout=60)
    finally:
        srv.kill()
    took = re.search(r"took (\d+) ms", r.stderr)
    result(r.returncode == 0 and r.stdout == want and took and int(took.group(1)) < 7000,
           "start/take: a classify, a decide, an embed and a classify_p that take 3 s each are answered side by side",
           r.stdout + r.stderr[-300:])
    keys = {l.split("\t")[0] for l in open(cas)} if os.path.exists(cas) else set()
    rep = subprocess.run([exe], capture_output=True, text=True, env=dict(base, VOW_MODEL_CASSETTE=cas), timeout=60)
    result(len(keys) == 4 and rep.returncode == 0 and rep.stdout == want,
           "start/take: each is asked as the plain call asks it, so one recording replays both with no model",
           f"{len(keys)} keys; " + rep.stdout + rep.stderr[-300:])
    result(bad.returncode == 101 and "decide_take: 1 was not started by decide_start" in bad.stderr,
           "start/take: a result taken with the wrong take stops the program and says so", bad.stderr[-300:])


alongside(_start_take_checks)


def _jobs_checks():
    """Start now, answer later: ask_start, decide_start, ask_json_start, http_start, redirect_wait and timer_at, each
    result an event matched by id, from next_event and from a server's http_next. Model answers replay from a cassette."""
    import socket
    tmp = tempfile.mkdtemp()

    def port():
        with socket.socket() as k:
            k.bind(("127.0.0.1", 0))
            return str(k.getsockname()[1])

    def build(name):
        exe = os.path.join(tmp, name + (".exe" if WINDOWS else ""))
        b = subprocess.run(VOWC + ["build", str(ROOT / f"tests/jobs/{name}.vow"), "-o", exe], capture_output=True, text=True)
        result(b.returncode == 0, f"jobs: {name}.vow builds", b.stderr[-800:])
        return exe if b.returncode == 0 else None

    def fnv(b, h):
        for c in b:
            h = ((h ^ c) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
        return h
    o = 1469598103934665603
    ask = fnv(b"hello", fnv(b"\x1f", fnv(b"Reply with one word.", o)))
    dec = o
    for part in (b"Y", b"Is this a greeting?", b"hello there", b"yes", b"", b"no", b"", b""):
        dec = fnv(b"\x1f", fnv(part, dec))
    cas = os.path.join(tmp, "answers.cassette")
    with open(cas, "w") as fh:
        fh.write(f"{ask:016x}\thi\n{dec:016x}\tyes 0.9\n")
    env = {k: v for k, v in os.environ.items() if k not in ("OPENAI_API_KEY", "ANTHROPIC_API_KEY", "ANTHROPIC_BASE_URL")}
    env["VOW_MODEL_CASSETTE"] = cas
    exe = build("jobs")
    if exe:
        r = subprocess.run([exe, port()], capture_output=True, text=True, timeout=60, env=env)
        got = sorted(r.stdout.splitlines())
        want = ["ask answer true hi", "at timer", "back http true 200 <p>signed in</p>", "decide answer true 0.9000",
                "favicon http 404", "json answer false", "redirect redirect true /cb?code=4%2F0A&state=s1"]
        result(got == want, "jobs: model, web, sign-in redirect and timer results arrive as events, each with its own id; "
               "a job that fails says why and the program goes on", r.stdout + r.stderr[-600:])
    exe = build("server")
    if exe:
        r = subprocess.run([exe, port()], capture_output=True, text=True, timeout=60)
        result(r.stdout.split("\n")[:2] == ["timer true", "http true true 200 you asked /hi"],
               "jobs: a server's http_next gives timers and job results alongside requests", r.stdout + r.stderr[-600:])
    exe = build("body")
    if exe:
        r = subprocess.run([exe, port()], capture_output=True, text=True, timeout=60)
        result(r.stdout == "24 of 24 whole\n", "jobs: http_start sends the body it was given, though the arena it was written in "
               "has ended and been written over", r.stdout + r.stderr[-600:])
    exe = build("memory") if not WINDOWS else None         # ps says how much a program holds
    if exe:
        at, log = port(), os.path.join(tmp, "log.jsonl")
        srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), at, log])
        try:
            wait_port(int(at))
            p = subprocess.Popen([exe], stdout=subprocess.PIPE, text=True,
                                 env=dict(env, VOW_MODEL_CASSETTE="", VOW_MODEL=f"m@http://127.0.0.1:{at}"))
            said, held = [], []
            for _ in range(2):
                said.append(p.stdout.readline())
                time.sleep(0.5)
                held.append(int(subprocess.run(["ps", "-o", "rss=", "-p", str(p.pid)], capture_output=True, text=True).stdout or 0) // 1024)
            p.wait(timeout=60)
        finally:
            srv.kill()
        result(said == ["before\n", "after 5\n"] and held[1] - held[0] < 330,
               "jobs: the memory a big job worked in is given back once it is done", f"{said} {held} MB")
    exe = build("refused")
    if exe:
        h = subprocess.run([exe, "host"], capture_output=True, text=True, timeout=60)
        p = subprocess.run([exe, "reply"], capture_output=True, text=True, timeout=60)
        q = subprocess.run([exe, "port"], capture_output=True, text=True, timeout=60)
        result(h.returncode == 101 and "allow-list" in h.stderr and "started" not in h.stdout
               and p.returncode == 101 and "only an app" in p.stderr and q.returncode == 101 and "1024" in q.stderr,
               "jobs: a host outside the function's Net is refused when the job starts; reply needs an app; a redirect "
               "port is 1024 or above", h.stderr[-300:] + p.stderr[-300:] + q.stderr[-300:])


alongside(_jobs_checks)


def _pim_checks():
    """Calendar, reminders and contacts in folders of .ics and .vcf files, the same on every system: reading
    (folded lines, escapes, all-day events, durations, a calendar per subfolder, vCard 3 and 4), adding, ticking off,
    the VOW_CONFIRM and VOW_AUDIT gate, and the checks that stop a bad call."""
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "pim" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/pim/files.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "pim: the test program builds", b.stderr[-800:])
    shutil.copytree(ROOT / "tests/pim/cal", os.path.join(tmp, "cal"))
    shutil.copytree(ROOT / "tests/pim/cards", os.path.join(tmp, "cards"))
    audit = os.path.join(tmp, "audit.jsonl")
    folders = dict(VOW_CALENDAR_DIR=os.path.join(tmp, "cal"), VOW_CONTACTS_DIR=os.path.join(tmp, "cards"), TZ="UTC0")

    def go(*args, env=None, **kw):
        e = {k: v for k, v in os.environ.items() if k not in ("VOW_CALENDAR_DIR", "VOW_REMINDERS_DIR", "VOW_CONTACTS_DIR", "VOW_CONFIRM")}
        return subprocess.run([exe, *args], capture_output=True, text=True, timeout=60, cwd=tmp, env=dict(e, **(env or {})), **kw)
    r = go("store", env=dict(folders, VOW_AUDIT=audit))
    want = ["Stand-up, daily,Review,Floating,Christmas", "2026-12-18 09:00 Room 4 true work",
            "2026-12-25 2026-12-25 true a long note that is folded across two lines", "2026-12-20 08:00", "Review",
            "Buy milk Buy milk,Old thing 2026-12-17", "Ada Lovelace ada@example.com +44 20 7946 0000 Analytical", "2 Alan Turing",
            "true Lunch; with, Bo true", "2026-12-28 2026-12-29 true true", "Buy milk,Call the bank true true 0 3", "false",
            "Grace Brewster Hopper true"]
    result(r.returncode == 0 and r.stdout.splitlines() == want and "reminder_done: no reminder has that id" in r.stderr,
           "pim: events, reminders and contacts read from, added to and ticked off in folders of .ics and .vcf files", r.stdout + r.stderr[-400:])
    lines = [json.loads(l) for l in open(audit, encoding="utf-8")] if os.path.exists(audit) else []
    acts = [l["action"] for l in lines]
    result({"calendar_add", "reminder_add", "reminder_done", "contact_add", "calendar_events", "contacts_find"} <= set(acts)
           and not any("@example.com" in json.dumps(l) for l in lines),
           "pim: VOW_AUDIT logs every read and change, and never an email address", json.dumps(lines)[:600])
    with open(os.path.join(tmp, "cal", "home.ics"), encoding="utf-8") as fh:
        ics = fh.read()
    added = [f for f in os.listdir(os.path.join(tmp, "cal")) if f.endswith(".ics") and f != "home.ics"]
    result("STATUS:COMPLETED" in ics and "UID:a3" in ics and len(added) == 3 and all(len(f) == 36 for f in added),
           "pim: a reminder is ticked off in place, and each new item is its own file", ics[-300:] + str(added))
    alone = dict(creationflags=0x00000008) if WINDOWS else dict(start_new_session=True)
    g = go("gated", env=dict(folders, VOW_CONFIRM="1"), **alone)
    result(g.stdout == "gated true true false true\n" and len(os.listdir(os.path.join(tmp, "cal"))) == 5,
           "pim: with VOW_CONFIRM and no terminal nothing is added or changed", g.stdout + g.stderr[-300:])
    for mode, words in (("badtime", "give times as"), ("newline", "the title has a line break"),
                        ("mixed", "both start and end as dates"), ("email", "the email address has no @")):
        r = go(mode, env=folders)
        result(r.returncode == 101 and words in r.stderr, f"pim: {mode} is stopped with a clear message", r.stdout + r.stderr[-300:])
    if sys.platform != "darwin":       # on a Mac, no folder means the system's own stores (tested on iOS)
        r = go("none")
        result(r.stdout == "none [] []\n" and "set VOW_CALENDAR_DIR" in r.stderr and "set VOW_CONTACTS_DIR" in r.stderr,
               "pim: with no folder set the answer is empty and says which folder to set", r.stdout + r.stderr[-300:])
alongside(_pim_checks)


def _control_checks():
    """Seeing the screen and controlling the computer. Everywhere: named apps are enforced at run time and bad keys
    stop the program. Under X11 (Xvfb in CI): windows, screenshots, typing into an xterm, the Escape stop key and
    waiting while the person uses the mouse. On Windows: Notepad, typed into, copied back out, and its File menu found
    by name. On a Mac only with VOW_TEST_CONTROL=1, since macOS asks the person for each permission."""
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "ctl" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/control/ctl.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "control: the test program builds", b.stderr[-1500:])

    def go(*args, **kw):
        return subprocess.run([exe, *args], capture_output=True, text=True, timeout=60, cwd=tmp, **kw)
    r = go("outside")
    result(r.returncode == 101 and "Screen effect names only Notes" in r.stderr, "control: a function scoped to one app cannot see the whole screen", r.stderr[-300:])
    r = go("badkey")
    result(r.returncode == 101 and "is not a key" in r.stderr, "control: a key that does not exist stops the program", r.stderr[-300:])
    for mode, words in (("placeother", "window_place: app Mail is not allowed: this function's Control effect names only Notes"),
                        ("roomother", "screen_room: app Mail is not allowed: this function's Screen effect names only Notes"),
                        ("badsize", "width and height are 1 to 100000")):
        r = go(mode)
        result(r.returncode == 101 and words in r.stderr, f"control: {mode} is stopped with a clear message", r.stderr[-300:])
    if sys.platform == "darwin" and shutil.which("xcrun"):
        d = Path(tempfile.mkdtemp())
        (d / "ui").mkdir()
        (d / "ui" / "index.html").write_text("<p>x</p>")
        (d / "main.vow").write_text("pub fn size() -> str uses Screen, Alloc { return screen_size(); }\nfn main() uses Ui { }\n")
        r = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "--target", "ios", "--simulator", "-o", str(d / "x.app")],
                           capture_output=True, text=True)
        result(r.returncode != 0 and "E0593" in r.stderr, "control: an iOS app cannot see or control the screen (E0593)", r.stderr[-300:])
        (d / "main.vow").write_text("pub fn later() -> bool uses Schedule, Alloc { return schedule_remove(\"x\"); }\nfn main() uses Ui { }\n")
        r = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "--target", "ios", "--simulator", "-o", str(d / "x.app")],
                           capture_output=True, text=True)
        result(r.returncode != 0 and "E0594" in r.stderr, "schedule: an iOS app cannot schedule itself (E0594)", r.stderr[-300:])
        (d / "main.vow").write_text("pub fn show() -> bool uses Overlay { return overlay_clear(); }\nfn main() uses Ui { }\n")
        r = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "--target", "ios", "--simulator", "-o", str(d / "x.app")],
                           capture_output=True, text=True)
        result(r.returncode != 0 and "E0595" in r.stderr, "overlay: an iOS app cannot draw over others (E0595)", r.stderr[-300:])
        (d / "main.vow").write_text("pub fn talk() -> i64 uses Model, Speech { return realtime_open(\"hi\"); }\nfn main() uses Ui { }\n")
        r = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "--target", "ios", "--simulator", "-o", str(d / "x.app")],
                           capture_output=True, text=True)
        result(r.returncode != 0 and "E0597" in r.stderr, "realtime: an iOS app says it cannot hold a realtime conversation yet (E0597)", r.stderr[-300:])
        (d / "main.vow").write_text("pub fn hear(w: str) -> str uses Speech, Alloc { return transcribe(w); }\n"
                                    "pub fn rec() -> str uses Microphone, Alloc { return record_audio(2); }\nfn main() uses Ui { }\n")
        r = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "--target", "ios-simulator", "-o", str(d / "v.app")],
                           capture_output=True, text=True)
        info = (d / "v.app" / "Info.plist").read_bytes() if (d / "v.app" / "Info.plist").exists() else b""
        result(r.returncode == 0 and b"NSMicrophoneUsageDescription" in info and b"NSSpeechRecognitionUsageDescription" in info,
               "voice: an iOS app can speak, listen and record, and says why it asks", r.stderr[-300:])
    # which of an app's windows is its front one: the first with room to work in, never a badge floating over it
    src = (ROOT / "runtime/vow_control.h").read_text(encoding="utf-8")
    cut = lambda a, b: src[src.index(a):src.index(b)]
    if shutil.which("cc"):
        (Path(tmp) / "front.c").write_text(
            "#include <stdbool.h>\n#include <stdio.h>\ntypedef struct { char app[64]; int w, h; } VowCtlWin;\n"
            + cut("static bool vow_ctl_app_is(", "static bool vow_ctl_in(")
            + cut("#define VOW_CTL_SMALL", "static const VowCtlWin *vow_ctl_focused(")
            + 'int main(void) { VowCtlWin w[] = {{"Notes", 72, 72}, {"Mail", 800, 600}, {"Notes", 900, 700}, {"Badge", 40, 40}};\n'
              'const VowCtlWin *a = vow_ctl_front_of(w, 4, "notes"), *b = vow_ctl_front_of(w, 4, "Badge"), *c = vow_ctl_front_of(w, 4, "Maps");\n'
              'printf("%d %d %d\\n", a ? a->w : -1, b ? b->w : -1, c ? c->w : -1); return 0; }\n')
        b = subprocess.run(["cc", "-std=c11", str(Path(tmp) / "front.c"), "-o", str(Path(tmp) / "front")], capture_output=True, text=True)
        r = subprocess.run([str(Path(tmp) / "front")], capture_output=True, text=True) if b.returncode == 0 else b
        result(b.returncode == 0 and r.stdout == "900 40 -1\n", "control: an app's front window is one with room to work in, not a badge floating over it", r.stdout + b.stderr[-300:])
    x11 = sys.platform.startswith("linux") and os.environ.get("DISPLAY")
    mac = sys.platform == "darwin" and os.environ.get("VOW_TEST_CONTROL") == "1"
    if not (x11 or WINDOWS or mac):
        print("SKIP  control: the screen (Linux needs a display; on a Mac set VOW_TEST_CONTROL=1)")
        return
    audit = os.path.join(tmp, "audit.jsonl")
    r = go("scoped", env=dict(os.environ, VOW_AUDIT=audit))
    lines = [json.loads(l) for l in open(audit, encoding="utf-8")] if os.path.exists(audit) else []
    result(r.stdout == "scoped 0 true false false false\n" and r.stderr.count("refused") == 3
           and [l["outcome"] for l in lines if l["action"] not in ("windows", "front_app")] == ["refused"] * 3,
           "control: with Control(\"app\"), nothing is typed or clicked while another app is in front", r.stdout + r.stderr[-400:])
    r = go("nowindow")
    result(r.stdout == "nowindow false true\n" and r.stderr.count("nothing-here has no window") == 2,
           "control: an app with no window is not placed and has no room", r.stdout + r.stderr[-400:])
    r = go("see")
    result(r.stdout == "see true true true\n", "control: the screen's size, a PNG of it at that size, and a smaller one", r.stdout + r.stderr[-400:])
    if x11 and shutil.which("xterm"):
        out = os.path.join(tmp, "typed.txt")
        xt = subprocess.Popen(["xterm", "-e", "sh", "-c", f"cat > {shlex.quote(out)}"])
        time.sleep(2)
        r = go("drive", "xterm", "hello, wörld")
        try: xt.wait(10)
        except subprocess.TimeoutExpired: xt.kill()
        typed = open(out, encoding="utf-8").read() if os.path.exists(out) else ""
        result(r.stdout == "window true true\nfocus true\nfront true\ntype true\nkeys true true\n" and typed == "hello, wörld\n",
               "control: under X11 a window is found, pictured, brought forward, named by front_app and typed into",
               r.stdout + r.stderr[-400:] + repr(typed))
    placed = "room true true\nplace true true\nagain true true true\n"
    if x11 and shutil.which("xterm") and shutil.which("xvfb-run"):      # a display of its own: the overlay checks look at this one
        r = subprocess.run(["xvfb-run", "-a", "sh", "-c", 'xterm -e cat & sleep 2; "$0" place xterm; kill $!', exe],
                           capture_output=True, text=True, timeout=60, cwd=tmp)
        result(r.stdout == placed, "control: under X11 a window is moved and sized inside its screen's room", r.stdout + r.stderr[-400:])
    if x11 and shutil.which("xdotool"):
        p = subprocess.Popen([exe, "hold"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, cwd=tmp)
        time.sleep(1)
        subprocess.run(["xdotool", "keydown", "Escape"]); time.sleep(0.3); subprocess.run(["xdotool", "keyup", "Escape"])
        try: o, e = p.communicate(timeout=10)
        except subprocess.TimeoutExpired: p.kill(); o, e = p.communicate()
        result(p.returncode == 130 and "stopped: Escape" in e and "not stopped" not in o, "control: pressing Escape stops the program", o + e[-300:])
        p = subprocess.Popen([exe, "live"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, cwd=tmp)
        time.sleep(1)
        subprocess.run(["xdotool", "keydown", "Escape"]); time.sleep(0.3); subprocess.run(["xdotool", "keyup", "Escape"])
        try: o, e = p.communicate(timeout=20)
        except subprocess.TimeoutExpired: p.kill(); o, e = p.communicate()
        result(p.returncode == 0 and o == "live true stop false true\n", "control: with stop_events, Escape stops the work and not the program", o + e[-300:])
        p = subprocess.Popen([exe, "yield"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, cwd=tmp)
        for i in range(16):
            subprocess.run(["xdotool", "mousemove", str(100 + i * 10), "200"]); time.sleep(0.06)
        o, e = p.communicate(timeout=20)
        result(o == "waited true\n" and "you are using the computer" in e, "control: while the person moves the mouse, the program waits", o + e[-300:])
    if WINDOWS:
        pad = subprocess.Popen(["notepad.exe"])
        time.sleep(6)
        r = go("place", "notepad")
        result(r.stdout == placed, "control: on Windows Notepad is moved and sized inside its screen's room", r.stdout + r.stderr[-400:])
        r = go("copy", "notepad", "hello from vow")
        result(r.stdout.endswith("copied true\n") and r.stdout.startswith("focus true true true true true"),
               "control: on Windows Notepad is brought forward, typed into, and the text copied back out", r.stdout + r.stderr[-400:])
        r = go("read", "notepad", "hello from vow")
        result(r.stdout == "read true true\n", "control: on Windows ui_text reads Notepad's text (UI Automation)", r.stdout + r.stderr[-400:])
        r = go("scroll", "notepad")
        result(r.stdout == "scroll true true true true true\n",
               "control: on Windows ui_scroll moves Notepad's text a page at a time (ScrollPattern)", r.stdout + r.stderr[-400:])
        r = go("find", "notepad", "File")
        result(r.stdout == "found true true true\n", "control: on Windows a menu is found and pressed by name (UI Automation)", r.stdout + r.stderr[-400:])
        subprocess.run(["taskkill", "/F", "/IM", "notepad.exe"], capture_output=True)
    if mac:
        d = Path(tempfile.mkdtemp())
        shutil.copytree(ROOT / "tests/control/own", d / "own")
        out = d / "own.txt"
        r = subprocess.run(VOWC + ["run", str(d / "own" / "main.vow"), "--app"], capture_output=True, text=True, timeout=180,
                           env=dict(os.environ, VOW_TEST_OUT=str(out)))
        got = out.read_text() if out.exists() else ""
        result(got == placed + "small true true\n", "control: an app places its own window, down to its smallest size", got + r.stderr[-400:])
alongside(_control_checks)


def _schedule_checks():
    """Running later. Everywhere: bad times and names stop the program, a time that has passed is refused, and the
    marker a scheduled run starts with is taken off its arguments (a stray run on another day does nothing). With
    VOW_TEST_SCHEDULE=1 (CI), a real launchd agent, systemd user timer or Task Scheduler task is added, listed, run
    through the system's own tool and removed; never on a developer's machine unasked."""
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "sched" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/schedule/sched.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "schedule: the test program builds", b.stderr[-1500:])

    def go(*args):
        return subprocess.run([exe, *args], capture_output=True, text=True, timeout=120, cwd=tmp)
    r = go("badwhen")
    result(r.returncode == 101 and "is not a time" in r.stderr, "schedule: a time it cannot read stops the program", r.stderr[-300:])
    r = go("badname")
    result(r.returncode == 101 and "a-z, 0-9" in r.stderr, "schedule: names are a-z, 0-9 and -", r.stderr[-300:])
    r = go("past")
    result(r.stdout == "past false\n" and "already passed" in r.stderr, "schedule: a time that has passed is refused", r.stdout + r.stderr[-300:])
    out = os.path.join(tmp, "out.txt")
    r = go("--vow-scheduled=nightly|daily 09:00", "ran", out)
    got = open(out, encoding="utf-8").read() if os.path.exists(out) else ""
    result(got == "nightly ran 3\n", "schedule: a scheduled run knows its name, and its own arguments are unchanged", got + r.stderr[-300:])
    for f in (out, os.path.join(tmp, "here.txt")):
        os.path.exists(f) and os.remove(f)
    r = go("--vow-scheduled=once|2001-01-01 09:00", "ran", out)
    result(r.returncode == 0 and not os.path.exists(out), "schedule: a dated run on another day does nothing", r.stderr[-300:])
    if os.environ.get("VOW_TEST_SCHEDULE") != "1":
        print("SKIP  schedule: a real schedule (set VOW_TEST_SCHEDULE=1; CI does)")
        return
    r = go("add", "vowtest", "daily 03:00", out)
    lst = go("list")
    result(r.stdout == "add true\n" and lst.stdout == f"vowtest | daily 03:00 | {out} | {os.path.realpath(tmp)}\ncount 1\n",
           "schedule: a daily schedule is added and listed with its arguments and folder", r.stdout + r.stderr[-400:] + lst.stdout + lst.stderr[-300:])
    if sys.platform == "darwin":
        run = ["launchctl", "kickstart", f"gui/{os.getuid()}/dev.vow.sched.vowtest"]
    elif WINDOWS:
        run = ["schtasks", "/Run", "/TN", "\\Vow\\sched\\vowtest"]
    else:
        run = ["systemctl", "--user", "start", "vow.sched.vowtest.service"]
    k = subprocess.run(run, capture_output=True, text=True)
    for _ in range(60):
        if os.path.exists(out) and open(out, encoding="utf-8").read():
            break
        time.sleep(0.5)
    got = open(out, encoding="utf-8").read() if os.path.exists(out) else ""
    result(got == "vowtest ran 3\n", "schedule: the system runs it, and the run knows its name", got + k.stdout[-200:] + k.stderr[-300:])
    here = os.path.join(tmp, "here.txt")
    result(os.path.exists(here) and open(here, encoding="utf-8").read() == "vowtest",
           "schedule: the run starts in the folder it was scheduled from", here)
    r = go("remove", "vowtest")
    lst = go("list")
    result(r.stdout == "remove true false\n" and lst.stdout == "count 0\n", "schedule: removing it leaves none", r.stdout + r.stderr[-300:] + lst.stdout)
    r = go("add", "atlogin", "login", out)
    r2 = go("add", "often", "every 15m", out)
    r3 = go("add", "weekly", "weekly mon 08:30", out)
    lst = go("list")
    for n in ("atlogin", "often", "weekly"):
        go("remove", n)
    result(r.stdout == r2.stdout == r3.stdout == "add true\n" and "atlogin | login" in lst.stdout and "often | every 15m" in lst.stdout
           and "weekly | weekly mon 08:30" in lst.stdout and go("list").stdout == "count 0\n",
           "schedule: login, every 15m and weekly schedules are added, listed and removed",
           r.stdout + r.stderr[-200:] + r2.stdout + r2.stderr[-200:] + r3.stdout + r3.stderr[-200:] + lst.stdout)
alongside(_schedule_checks)


def _net_read_checks():
    """Net(read) may only read: a method computed at run time is refused unless it is GET or HEAD, and review cards
    say "(reading only)". The literal cases are tests/err/net_read_*.vow."""
    src = ROOT / "tests/net/read_only.vow"
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "readonly" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(src), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "net: the Net(read) test program builds", b.stderr[-1500:])
    class _Say(http.server.BaseHTTPRequestHandler):      # answers with the method it was sent
        def _say(self):
            n = int(self.headers.get("Content-Length") or 0); self.rfile.read(n)
            body = self.command.encode()
            self.send_response(200); self.send_header("Content-Length", str(len(body))); self.end_headers()
            self.wfile.write(body)
        do_GET = do_POST = _say
        def log_message(self, *a): pass
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), _Say)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{srv.server_address[1]}/x"
    try:
        go = lambda *a: subprocess.run([exe, *a], capture_output=True, text=True, timeout=60)
        g, p, w = go("GET", url), go("POST", url), go("post", url)
    finally:
        srv.shutdown()
    result(g.returncode == 0 and "GET" in g.stdout, "net: Net(read) can GET", g.stdout[-200:] + g.stderr[-300:])
    result(p.returncode == 101 and "may only read" in p.stderr and "POST" not in g.stderr,
           "net: Net(read) refuses a computed POST at run time", p.stdout[-200:] + p.stderr[-300:])
    result(w.returncode == 0 and "POST" in w.stdout, "net: Net(write) can POST", w.stdout[-200:] + w.stderr[-300:])
    r = subprocess.run(VOWC + ["review", str(src)], capture_output=True, text=True)
    result("fetch(u) -> str | network only to example.com, api.example.com (reading only) |" in r.stdout
           and "post(u) -> str | network only to 127.0.0.1 |" in r.stdout,
           "net: review cards say (reading only)", r.stdout[-600:] + r.stderr[-300:])
alongside(_net_read_checks)


def _zone_checks():
    """local_time and utc_time follow the zone's rules for the date, not today's offset: with TZ=Europe/London, a
    summer and a winter date and both clock-change days. Windows reads its own zone setting, not TZ, so there the
    shape checks in tests/ok/now_local.vow are what runs."""
    if WINDOWS:
        print("SKIP  time: TZ=Europe/London conversions (Windows uses its own zone setting)")
        return
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "zones")
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/time/zones.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "time: the zone test program builds", b.stderr[-1500:])
    r = subprocess.run([exe], capture_output=True, text=True, timeout=60, env={**os.environ, "TZ": "Europe/London"})
    want = ("local 2026-07-01 08:00 -> 2026-07-01 09:00\nlocal 2026-01-15 08:00:30 -> 2026-01-15 08:00:30\n"
            "local 2026-03-29 00:59 -> 2026-03-29 00:59\nlocal 2026-03-29 01:00 -> 2026-03-29 02:00\n"
            "local 2026-10-25 00:30 -> 2026-10-25 01:30\nlocal 2026-10-25 01:30 -> 2026-10-25 01:30\n"
            "local 2026-07-01 -> 2026-07-01\n"
            "utc 2026-07-01 09:00 -> 2026-07-01 08:00\nutc 2026-01-15 09:00:30 -> 2026-01-15 09:00:30\n"
            "utc 2026-03-29 00:59 -> 2026-03-29 00:59\nutc 2026-03-29 03:00 -> 2026-03-29 02:00\n"
            "utc 2026-10-25 00:30 -> 2026-10-24 23:30\nutc 2026-10-25 02:00 -> 2026-10-25 02:00\n"
            "utc 2026-01-15 -> 2026-01-15\n")
    lines = r.stdout[len(want):].splitlines()
    result(r.returncode == 0 and r.stdout.startswith(want), "time: local_time and utc_time follow London's clock changes",
           r.stdout + r.stderr[-300:])
    # the system picks for a time the clock skips or passes twice; either reading is an answer
    result(lines[:1] in (["skipped 2026-03-29 00:30"], ["skipped 2026-03-29 01:30"])
           and lines[1:] in (["twice 2026-10-25 00:30"], ["twice 2026-10-25 01:30"]),
           "time: a skipped or repeated local time gets one of its two readings", r.stdout)
alongside(_zone_checks)


def _png_pixels(path):
    """Width, height and RGBA rows of a PNG written by screen_shot (8-bit RGBA, rows filtered with Sub)."""
    import struct, zlib
    data = open(path, "rb").read()
    w, h = struct.unpack(">II", data[16:24])
    at, idat = 8, b""
    while at < len(data):
        n = struct.unpack(">I", data[at:at + 4])[0]
        if data[at + 4:at + 8] == b"IDAT":
            idat += data[at + 8:at + 8 + n]
        at += 12 + n
    raw, rows, stride = zlib.decompress(idat), [], w * 4 + 1
    for y in range(h):
        line = bytearray(raw[y * stride + 1:(y + 1) * stride])
        for i in range(4, len(line)):
            line[i] = (line[i] + line[i - 4]) & 255
        rows.append(line)
    return w, h, rows


def _overlay_checks():
    """The overlay and the pickers. Everywhere: Fs(read, picked) reaches nothing until the person picks, and long
    overlay text stops the program. Under X11 (Xvfb) and on Windows: a box and a note are drawn on top of the screen,
    seen in a screenshot, and gone after overlay_clear; a file is picked and read, and a save is picked and written,
    with the dialog driven as a person would (xdotool, or SendKeys). The Mac draws only in CI."""
    tmp = os.path.realpath(tempfile.mkdtemp())      # Windows: the long path, not RUNNER~1
    exe = os.path.join(tmp, "ov" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/overlay/ov.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "overlay: the test program builds", b.stderr[-1500:])

    def go(*args, **kw):
        return subprocess.run([exe, *args], capture_output=True, text=True, timeout=120, cwd=tmp, **kw)
    secret = os.path.join(tmp, "secret.txt")
    open(secret, "w").write("no\n")
    r = go("outside", secret)
    result(r.returncode == 101 and "outside the declared Fs folders" in r.stderr, "pick: Fs(read, picked) reaches no file the person did not pick", r.stderr[-300:])
    r = go("badtext")
    result(r.returncode == 101 and "at most 200 bytes" in r.stderr, "overlay: text over 200 bytes stops the program", r.stderr[-300:])
    if sys.platform == "darwin" and os.environ.get("CI"):
        r = go("drawonly")
        result(r.stdout == "draw true true true\n", "overlay: on macOS the overlay starts, draws and clears", r.stdout + r.stderr[-300:])
    x11 = sys.platform.startswith("linux") and os.environ.get("DISPLAY")
    if not (x11 or WINDOWS):
        print("SKIP  overlay: drawing and dialogs (Linux needs a display, Windows a desktop)")
        return
    shot = os.path.join(tmp, "shot.png")
    r = go("draw", shot)
    seen = gone = False
    if os.path.exists(shot) and os.path.exists(shot + ".clear.png"):
        def red(rows, x, y):
            p = rows[y][x * 4:x * 4 + 3]
            return p[0] > 180 and p[1] < 90 and p[2] < 90
        _, _, rows = _png_pixels(shot)
        _, _, after = _png_pixels(shot + ".clear.png")
        seen = red(rows, 100, 160) and red(rows, 339, 160) and red(rows, 200, 100)
        gone = not red(after, 100, 160)
    result(r.stdout == "draw true true\nclear true\n" and seen and gone,
           "overlay: a box is drawn on top of the screen and overlay_clear takes it away", r.stdout + r.stderr[-400:] + f" seen={seen} gone={gone}")
    pick_in = os.path.join(tmp, "in.txt")
    open(pick_in, "w").write("chosen\n")
    save_to = os.path.join(tmp, "zq-saved.txt")       # no other file starts zq, so autocomplete offers nothing

    def drive(title, text, select_all, enter_only=False):
        """Do what a person would: wait for the dialog, type the path, press Return. Says what it saw."""
        if WINDOWS:
            keys = "{ENTER}" if enter_only else "%n^a" + "".join("{" + c + "}" if c in "+^%~(){}[]" else c for c in text) + "{ENTER}"
            ps = (f"$w = New-Object -ComObject WScript.Shell; $ok = $false; for ($i = 0; $i -lt 120; $i++) {{ "
                  f"if ($w.AppActivate('{title}')) {{ $ok = $true; break }}; Start-Sleep -Milliseconds 250 }}; "
                  f"if (-not $ok) {{ 'no dialog'; exit }}; Start-Sleep -Milliseconds 800; $w.SendKeys('{keys}'); 'sent'")
            r = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True, timeout=90)
            return (r.stdout + r.stderr).strip()
        try:
            r = subprocess.run(["xdotool", "search", "--sync", "--name", title], capture_output=True, text=True, timeout=40)
        except subprocess.TimeoutExpired:
            return "no dialog"
        win = r.stdout.split()
        if not win:
            return "no dialog " + r.stderr.strip()
        if enter_only:
            subprocess.run(["xdotool", "key", "Return"])
            return "Return"
        time.sleep(1.5)
        subprocess.run(["xdotool", "windowactivate", "--sync", win[0]], capture_output=True, timeout=10)
        subprocess.run(["xdotool", "windowfocus", "--sync", win[0]], capture_output=True, timeout=10)
        # paste the path in one go: typed key by key, GTK's autocomplete races the keys
        subprocess.run(["xclip", "-selection", "clipboard"], input=text, text=True, timeout=10)
        subprocess.run(["xdotool", "key", "ctrl+l"] if not select_all else ["true"])
        time.sleep(0.5)
        subprocess.run(["xdotool", "key", "ctrl+a", "ctrl+v"])
        time.sleep(1)
        subprocess.run(["xdotool", "key", "Delete"])       # drop any completion GTK filled in after the cursor
        subprocess.run(["xdotool", "key", "Return"])
        return "sent to " + win[0]

    def pick(mode, title, path, select_all):
        env = dict(os.environ, GDK_DEBUG="no-portals", GTK_USE_PORTAL="0")   # zenity's own dialog, not the desktop portal
        p = subprocess.Popen([exe, mode], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, cwd=tmp, env=env)
        saw = []
        for attempt in range(3):            # Enter may only close the name box's suggestions: press it again, as a person would
            saw.append(drive(title, path, select_all, enter_only=attempt > 0))
            try:
                o, e = p.communicate(timeout=20)
                return o, e, "; ".join(saw)
            except subprocess.TimeoutExpired:
                pass
        if WINDOWS:                         # what is on screen for this program, to say why
            ps = ("Add-Type -AssemblyName UIAutomationClient; $A = [System.Windows.Automation.AutomationElement]; "
                  f"$c = New-Object System.Windows.Automation.PropertyCondition($A::ProcessIdProperty, {p.pid}); "
                  "$A::RootElement.FindAll('Descendants', $c) | Select-Object -First 30 | "
                  "% { $_.Current.ControlType.ProgrammaticName + ' ' + $_.Current.Name }")
            r = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True, timeout=60)
            saw.append(" | ".join(r.stdout.split("\n")))
        p.kill()
        o, e = p.communicate()
        return o, e, "; ".join(saw)
    if WINDOWS or shutil.which("zenity"):
        o, e, saw = pick("pick", "Choose a file", pick_in, False)
        result(o == "picked true\nread chosen\n", "pick: the person picks a file and Fs(read, picked) reads it", f"{o}{e[-400:]} [{saw}]")
        o, e, saw = pick("save", "Save it", save_to, True)
        got = open(save_to, encoding="utf-8").read() if os.path.exists(save_to) else ""
        result(o == "saved true\n" and got == "written\n", "pick: the person picks where to save and Fs(write, picked) writes it", f"{o}{e[-400:]}{got!r} [{saw}]")
alongside(_overlay_checks)


def _voice_checks():
    """Speech and the microphone. Everywhere: bad input stops the program. Where the system has a voice (macOS
    say, Windows System.Speech, Linux espeak-ng): text becomes a 16 kHz WAV. Where it can also listen (Linux
    pocketsphinx, Windows with a recognizer): that WAV turns back into words. With no microphone (CI), record_audio
    gives "" and says why, without hanging. macOS can't grant speech recognition in CI, so there it must say so."""
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "voice" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/voice/voice.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "voice: the test program builds", b.stderr[-1500:])

    def go(*args):
        return subprocess.run([exe, *args], capture_output=True, text=True, timeout=600, cwd=tmp)
    for mode, words in (("notwav", "not a PCM WAV"), ("long", "at most 10000 bytes"), ("seconds", "seconds is 1 to 600")):
        r = go(mode)
        result(r.returncode == 101 and words in r.stderr, f"voice: {mode} stops the program", r.stderr[-300:])
    if not (sys.platform == "darwin" or WINDOWS or shutil.which("espeak-ng")):
        print("SKIP  voice: speaking and listening (needs espeak-ng)")
        return
    r = go("wav")
    result(r.stdout == "wav true true true\n", "voice: speech_wav makes a 16 kHz WAV of the words", r.stdout + r.stderr[-400:])
    if not os.environ.get("CI"):
        print("SKIP  voice: listening and recording (CI only: it asks for the microphone and speech recognition)")
        return
    r = go("roundtrip")
    heard = r.stdout.split("heard ", 1)[-1] if "heard " in r.stdout else ""
    if sys.platform == "darwin":
        result(r.returncode == 0 and "transcribe:" in r.stderr, "voice: macOS says why it can't listen when speech recognition isn't allowed",
               r.stdout + r.stderr[-400:])
    elif WINDOWS and "no speech recognizer" in r.stderr:
        print("SKIP  voice: this Windows has no speech recognizer installed")
    else:
        got = [w for w, d in (("one", "1"), ("two", "2"), ("three", "3"), ("four", "4"), ("five", "5")) if w in heard or d in heard]
        result(r.returncode == 0 and len(got) >= 2, "voice: transcribe turns the spoken WAV back into its words", r.stdout + r.stderr[-400:])
    r = go("record")
    result(r.returncode == 0 and (r.stdout == "recorded 0\n" and "record_audio:" in r.stderr or r.stdout.startswith("recorded ") and r.stdout != "recorded 0\n"),
           "voice: record_audio records, or says why it can't, without hanging", r.stdout + r.stderr[-400:])
alongside(_voice_checks)


def _voice_chat_checks():
    """examples/voice_chat: a streamed reply is spoken a sentence at a time, as each sentence completes, and on
    Linux and Windows CI the whole loop runs: speech to text, the model, and the reply spoken."""
    port, tmp = 8797, tempfile.mkdtemp()
    log, audit = os.path.join(tmp, "log.jsonl"), os.path.join(tmp, "audit.jsonl")
    exe = os.path.join(tmp, "converse" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/voice/converse.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "voice chat: the test program builds", b.stderr[-1500:])
    t = subprocess.run(VOWC + ["test", str(ROOT / "examples/voice_chat/talk.vow")], capture_output=True, text=True)
    result(t.returncode == 0, "voice chat: sentence_end's examples hold", t.stdout[-300:] + t.stderr[-300:])
    if not os.environ.get("CI"):
        print("SKIP  voice chat: speaking (CI only: it would talk out loud)")
        return
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_model.py"), str(port), log])
    env = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "ANTHROPIC_", "OPENAI_"))}
    env.update(ANTHROPIC_API_KEY="k", VOW_MODEL="claude-test", VOW_MODEL_URL=f"http://127.0.0.1:{port}/v1/messages", VOW_AUDIT=audit)
    try:
        wait_port(port)
        r = subprocess.run([exe], capture_output=True, text=True, env=env, timeout=120)
        said = [json.loads(l)["detail"] for l in open(audit) if '"speak"' in l] if os.path.exists(audit) else []
        result(r.stdout == "anth:First one. Second one! Third\n" and said == ["anth:First one.", "Second one!", "Third"],
               "voice chat: the reply is spoken sentence by sentence as it streams", r.stdout + r.stderr[-300:] + repr(said))
        if os.environ.get("CI") and (WINDOWS or shutil.which("pocketsphinx")):
            r = subprocess.run([exe, "spoken"], capture_output=True, text=True, env=env, timeout=300)
            heard = r.stdout.lower()
            result(r.returncode == 0 and heard.startswith("anth:") and any(w in heard for w in ("one", "two", "three", "1", "2", "3")),
                   "voice chat: speech becomes text, goes to the model, and the reply is spoken", r.stdout + r.stderr[-300:])
    finally:
        srv.kill()
alongside(_voice_chat_checks)


def _realtime_checks():
    """Realtime voice conversations. Everywhere: a recorded conversation replays with no network, microphone or
    speakers, waits for the program to type what was typed, and bad input stops the program. Live against
    tests/net/fake_realtime.py: the key, the instructions and the typed text arrive, the reply's words stream back,
    and recording it replays the same. In CI also with sound and the microphone, which must not hang or change the words."""
    port, tmp = 8802, tempfile.mkdtemp()
    log = os.path.join(tmp, "log.jsonl")
    exe = os.path.join(tmp, "realtime" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/voice/realtime.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "realtime: the test program builds", b.stderr[-1500:])
    env0 = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "VOW_REALTIME", "OPENAI_", "ANTHROPIC_"))}

    def go(*args, **env):
        return subprocess.run([exe, *args], capture_output=True, text=True, timeout=120, cwd=tmp, env={**env0, **env})
    cas = str(ROOT / "tests/voice/realtime.cassette")
    want = "said true\nreply Hello there!\nheard How are you?\nreply Fine.\nclosed \nafter false\n"
    r = go(VOW_MODEL_CASSETTE=cas)
    result(r.stdout == want, "realtime: a recorded conversation replays with no network, microphone or speakers", r.stdout + r.stderr[-400:])
    r = go("listen", VOW_MODEL_CASSETTE=cas)
    result(r.stdout == "listen true\n" + want, "realtime: listening in a replay uses no microphone", r.stdout + r.stderr[-400:])
    r = go("wrong", VOW_MODEL_CASSETTE=cas)
    result(r.stdout == 'said true\nclosed realtime_say: the recording said "Say hello" here, not "Say goodbye"\nafter false\n',
           "realtime: a replay stops where the program types something other than the recording", r.stdout + r.stderr[-400:])
    r = go("long")
    result(r.returncode == 101 and "at most 100000 bytes" in r.stderr, "realtime: instructions too long stop the program", r.stderr[-300:])
    r = go(VOW_REALTIME_URL="wss://api.example.invalid/v1/realtime")
    result("closed set OPENAI_API_KEY" in r.stdout, "realtime: with no key it says how to get one, and does not connect", r.stdout + r.stderr[-300:])
    ci = bool(os.environ.get("CI"))
    srv = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_realtime.py"), str(port), log] + (["sound"] if ci else []))
    live = {"OPENAI_API_KEY": "k", "VOW_REALTIME_URL": f"ws://127.0.0.1:{port}/v1/realtime?model=test"}
    want_live = want.replace("closed \n", "closed the connection to the model ended\n")
    try:
        wait_port(port)
        r = go(**live)
        logged = [json.loads(l) for l in open(log)] if os.path.exists(log) else []
        result(r.stdout == want_live and {"path": "/v1/realtime?model=test", "auth": "Bearer k"} in logged
               and {"instructions": "You are brief. Answer in a few words.", "rate": 24000} in logged and {"said": "Say hello"} in logged,
               "realtime: live, the key, instructions and typed text reach the model and its reply streams back"
               + (" (with sound)" if ci else ""), r.stdout + r.stderr[-400:] + repr(logged))
        rec = os.path.join(tmp, "rec.cassette")
        go(VOW_MODEL_CASSETTE=rec, VOW_MODEL_MODE="record", **live)
        r = go(VOW_MODEL_CASSETTE=rec)
        result(r.stdout == want, "realtime: a recorded live conversation replays the same", r.stdout + r.stderr[-400:])
        # the Live protocol (gpt-live models): the URL's path picks it
        lv = {"OPENAI_API_KEY": "k", "VOW_REALTIME_URL": f"ws://127.0.0.1:{port}/v1/live/sessions", "VOW_REALTIME_MODEL": "gpt-live-test"}
        want_lv = "said false\nreply Hello there!\nheard How are you?\nreply Fine.\nclosed \nafter false\n"
        def since(n): return [json.loads(l) for l in open(log)][n:]
        rec, n = os.path.join(tmp, "live.cassette"), len(since(0))
        r = go(VOW_MODEL_CASSETTE=rec, VOW_MODEL_MODE="record", **lv)
        logged = since(n)
        result(r.stdout == want_lv and "takes speech only" in r.stderr and "VOW_REALTIME_EXTRA" in r.stderr
               and logged == [{"path": "/v1/live/sessions", "auth": "Bearer k"}, {"start": {"type": "session.start", "session": {
                   "model": "gpt-live-test", "instructions": "You are brief. Answer in a few words.", "audio": {"format": {"type": "audio/pcm", "rate": 24000}}}}}],
               "realtime: a gpt-live model starts a session, its pieces of words become whole turns, and it says what it cannot do",
               r.stdout + r.stderr[-600:] + repr(logged))
        r = go(VOW_MODEL_CASSETTE=rec)
        result(r.stdout == want_lv, "realtime: a recorded gpt-live conversation replays the same", r.stdout + r.stderr[-400:])
        n = len(since(0))
        r = go("bye", VOW_REALTIME_EXTRA=' {"delegation": {"type": "responses", "responses": {"model": "b"}}, "audio": {"output": {"voice": "marin"}}} ', **lv)
        logged = since(n)
        ses = next((x["start"]["session"] for x in logged if "start" in x), {})
        result(r.stdout == "said false\nreply Hello there!\nafter false\n" and logged[-1] == {"asked": "to close"}
               and ses.get("delegation", {}).get("responses") == {"model": "b"} and ses.get("audio") == {"output": {"voice": "marin"}},
               "realtime: VOW_REALTIME_EXTRA adds session fields, and closing a gpt-live conversation says goodbye", r.stdout + r.stderr[-400:] + repr(logged))
        r = go(**{**lv, "VOW_REALTIME_MODEL": ""})
        result("closed set VOW_REALTIME_MODEL" in r.stdout, "realtime: a live URL needs a model's name", r.stdout + r.stderr[-300:])
        for bad, why in (("[1]", "JSON object"), ('{"model": "x"}', "VOW_REALTIME_MODEL")):
            r = go(VOW_REALTIME_EXTRA=bad, **lv)
            result(r.returncode == 101 and why in r.stderr, f"realtime: VOW_REALTIME_EXTRA={bad} stops the program", r.stderr[-300:])
        if sys.platform.startswith("linux"):     # stand-in arecord and aplay: a steady tone in, and the reply thrown away
            fakes, port2, log2 = os.path.join(tmp, "bin"), 8813, os.path.join(tmp, "log2.jsonl")
            os.mkdir(fakes)
            for name, sh in (("arecord", "while :; do yes A | head -c 4800; sleep 0.1; done"), ("aplay", "exec cat > /dev/null")):
                Path(fakes, name).write_text(f"#!/bin/sh\n{sh}\n"); os.chmod(os.path.join(fakes, name), 0o755)
            srv2 = subprocess.Popen([sys.executable, str(ROOT / "tests/net/fake_realtime.py"), str(port2), log2, "sound"])
            try:
                wait_port(port2)
                lv2 = {**lv, "VOW_REALTIME_URL": f"ws://127.0.0.1:{port2}/v1/live/sessions", "PATH": fakes + ":" + os.environ["PATH"]}
                got = []
                for more in ({}, {"VOW_REALTIME_HEADPHONES": "1"}):
                    if os.path.exists(log2): os.remove(log2)
                    r = go("listen", **lv2, **more)
                    got.append((r.stdout, {json.loads(l).get("microphone") for l in open(log2)} - {None}))
                want2 = "listen true\n" + want_lv
                result(got == [(want2, {"sound", "silence"}), (want2, {"sound"})],
                       "realtime: a gpt-live model hears silence while its reply plays, and everything with headphones", repr(got) + r.stderr[-300:])
            finally:
                srv2.kill()
        if not ci:
            print("SKIP  realtime: with the microphone (CI only: it would listen)")
            return
        r = go("listen", **live)
        first, _, rest = r.stdout.partition("\n")
        result(r.returncode == 0 and first in ("listen true", "listen false") and rest == want_live,
               "realtime: with the microphone streaming it does not hang, and the words still come", r.stdout + r.stderr[-400:])
    finally:
        srv.kill()
alongside(_realtime_checks)


def _media_checks():
    """Location and Photos. Everywhere: VOW_LOCATION fixes the answer, a bad one says why, a bad limit stops the
    program. Linux (under a HOME of its own) and Windows CI: photos() lists the Pictures folder's images newest
    first, photo_data reads each, and refuses anything outside it. macOS CI: without permission both say why."""
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "media" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/media/media.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "media: the test program builds", b.stderr[-1500:])

    def go(*args, **env):
        return subprocess.run([exe, *args], capture_output=True, text=True, timeout=180, cwd=tmp, env=dict(os.environ, **env))
    r = go("where", VOW_LOCATION="51.5072,-0.1276,30")
    result(r.stdout == "where true 51.507 -0.128 30\n", "location: VOW_LOCATION fixes where the device is", r.stdout + r.stderr[-300:])
    r = go("where", VOW_LOCATION="999,0")
    result(r.stdout == "where false 0.000 0.000 0\n" and "VOW_LOCATION" in r.stderr, "location: a bad VOW_LOCATION says why", r.stdout + r.stderr[-300:])
    r = go("limit")
    result(r.returncode == 101 and "limit is 1 to 10000" in r.stderr, "photos: a bad limit stops the program", r.stderr[-300:])
    png = bytes.fromhex("89504e470d0a1a0a0000000d4948445200000001000000010806000000"
                        "1f15c4890000000d49444154789c6360000002000001e221bc330000000049454e44ae426082")
    pics, home, extra = None, None, {}
    if sys.platform.startswith("linux"):
        home = os.path.join(tmp, "home")
        pics = os.path.join(home, "Pictures")
        extra = dict(HOME=home, XDG_CONFIG_HOME=os.path.join(home, ".config"))
    elif WINDOWS and os.environ.get("CI"):
        pics = os.path.join(os.path.expanduser("~"), "Pictures", "vow-test-" + str(os.getpid()))
    if pics:
        os.makedirs(os.path.join(pics, "trip"), exist_ok=True)
        old, new = os.path.join(pics, "old.png"), os.path.join(pics, "trip", "new.png")
        open(old, "wb").write(png); open(new, "wb").write(png + b"x")
        open(os.path.join(pics, "notes.txt"), "w").write("not a photo")
        os.utime(old, (1_700_000_000, 1_700_000_000)); os.utime(new, (1_800_000_000, 1_800_000_000))
        outside = os.path.join(tmp, "secret.png")
        open(outside, "wb").write(png)
        try:
            r = go("list", **extra)
            lines = r.stdout.splitlines()
            mine = [l for l in lines[1:] if l.split(" ")[0] in ("new.png", "old.png")]
            result(r.returncode == 0 and mine == [f"new.png {len(png) + 1} 20", f"old.png {len(png)} 20"],
                   "photos: the Pictures folder's images, newest first, and photo_data reads each", r.stdout + r.stderr[-300:])
            for bad in (outside, os.path.join(pics, "..", "secret.png"), os.path.join(pics, "notes.txt")):
                r = go("data", bad, **extra)
                result(r.stdout == "data 0\n" and "not a photo that photos() gives" in r.stderr,
                       f"photos: photo_data refuses {os.path.basename(bad)} outside what photos() gives", r.stdout + r.stderr[-300:])
        finally:
            if WINDOWS:
                shutil.rmtree(pics, ignore_errors=True)
    if not os.environ.get("CI"):
        print("SKIP  media: the real location and Photos library (CI only: they ask for permission)")
        return
    r = go("where")
    result(r.returncode == 0 and (r.stdout.startswith("where true") or "location:" in r.stderr),
           "location: finds the device, or says why it can't, without hanging", r.stdout + r.stderr[-300:])
    if sys.platform == "darwin":
        r = go("list")
        result(r.returncode == 0 and r.stdout == "photos 0\n" and "photos:" in r.stderr,
               "photos: macOS says why when the Photos library isn't allowed", r.stdout + r.stderr[-300:])
alongside(_media_checks)


def _presence_checks():
    """Presence: verify_user never shows a real prompt here. In a debug build VOW_PRESENCE answers; a bad reason or a
    bad VOW_PRESENCE is false with why, and VOW_AUDIT logs each call. vow.policy must allow Presence, which then runs
    without the OS sandbox. A release build ignores VOW_PRESENCE: on Linux CI (no fprintd) and Windows CI (no Hello
    set up) it asks the real system, which says no and why. macOS CI is not asked: it could put up a password sheet."""
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "presence" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/presence/presence.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "presence: the test program builds", b.stderr[-1500:])
    audit = os.path.join(tmp, "audit.jsonl")

    def go(exe, reason, **env):
        return subprocess.run([exe, reason], capture_output=True, text=True, timeout=180, cwd=tmp,
                              env=dict(os.environ, VOW_AUDIT=audit, **env))
    r = go(exe, "Unlock your notes", VOW_PRESENCE="yes")
    result(r.returncode == 0 and r.stdout == "open\n" and r.stderr == "", "verify_user: VOW_PRESENCE=yes passes", r.stdout + r.stderr[-300:])
    r = go(exe, "Unlock your notes", VOW_PRESENCE="no")
    result(r.returncode == 0 and r.stdout == "shut\n" and "verify_user: VOW_PRESENCE=no" in r.stderr,
           "verify_user: VOW_PRESENCE=no fails, without stopping the program", r.stdout + r.stderr[-300:])
    r = go(exe, "Unlock your notes", VOW_PRESENCE="sure")
    result(r.stdout == "shut\n" and "VOW_PRESENCE is not yes or no" in r.stderr, "verify_user: a bad VOW_PRESENCE is no", r.stdout + r.stderr[-300:])
    for bad, name in (("", "an empty reason"), ("x" * 501, "a reason over 500 bytes")):
        r = go(exe, bad, VOW_PRESENCE="yes")
        result(r.returncode == 0 and r.stdout == "shut\n" and "1 to 500 bytes" in r.stderr,
               f"verify_user: {name} is false with why, even under VOW_PRESENCE=yes", r.stdout + r.stderr[-300:])
    lines = [json.loads(l) for l in open(audit, encoding="utf-8")]
    result([(l["action"], l["detail"], l["outcome"]) for l in lines[:3]] ==
           [("verify_user", "Unlock your notes", "ok"), ("verify_user", "Unlock your notes", "failed"), ("verify_user", "Unlock your notes", "failed")],
           "verify_user: VOW_AUDIT logs each check with its reason", json.dumps(lines[:3]))
    proj = os.path.join(tmp, "proj")
    os.makedirs(proj)
    shutil.copy(ROOT / "tests/presence/presence.vow", os.path.join(proj, "main.vow"))
    open(os.path.join(proj, "vow.policy"), "w").write("allow Io;\nallow Presence;\n")
    r = subprocess.run(VOWC + ["review", "main.vow"], cwd=proj, capture_output=True, text=True)
    result(r.returncode == 0 and "asks you to prove you're there (fingerprint, face or password)" in r.stdout
           and "runs without the OS sandbox, since vow.policy allows Presence" in r.stdout,
           "verify_user: vow.policy allows Presence, and the review card says it runs without the OS sandbox", r.stdout + r.stderr[-300:])
    rel = os.path.join(tmp, "presence-release" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/presence/presence.vow"), "-o", rel, "--release"], capture_output=True, text=True)
    result(b.returncode == 0, "presence: the release build builds", b.stderr[-1500:])
    if not os.environ.get("CI") or sys.platform == "darwin" or (not WINDOWS and shutil.which("fprintd-verify")):
        print("SKIP  verify_user: the real check (CI only, not macOS, and not where fprintd could ask)")
        return
    r = go(rel, "Unlock your notes", VOW_PRESENCE="yes")
    want = "Windows Hello" if WINDOWS else "no fingerprint check here"
    result(r.returncode == 0 and r.stdout == "shut\n" and "VOW_PRESENCE is ignored in a release build" in r.stderr and want in r.stderr,
           "verify_user: a release build ignores VOW_PRESENCE, and with no check set up says no and why", r.stdout + r.stderr[-400:])
alongside(_presence_checks)


def _desktop_checks():
    """The clipboard, notifications, opening links, files and apps, the VOW_CONFIRM and VOW_AUDIT gate, and the event
    queue (timers, clipboard changes, Ctrl-C), on every system. Nothing is ever really opened: links, files and apps
    either stop at the gate or, on Linux, reach stand-in helpers that record exactly what they were given."""
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "desk" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/desktop/desk.vow"), "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "desktop: the test program builds", b.stderr[-800:])
    prog = os.path.join(tmp, "tool.sh")
    with open(prog, "w") as fh:
        fh.write("#!/bin/sh\n")
    os.chmod(prog, 0o755)
    doc = os.path.join(tmp, "notes.txt")
    with open(doc, "w") as fh:
        fh.write("notes")
    # no terminal: VOW_CONFIRM has nobody to ask, so the answer is no
    alone = dict(creationflags=0x00000008) if WINDOWS else dict(start_new_session=True)   # DETACHED_PROCESS: no console

    def go(*args, env=None, **kw):
        return subprocess.run([exe, *args], capture_output=True, text=True, timeout=60, cwd=tmp, env=dict(os.environ, **(env or {})), **kw)
    audit = os.path.join(tmp, "audit.jsonl")
    g = go("gated", env=dict(VOW_CONFIRM="1", VOW_AUDIT=audit), **alone)
    lines = [json.loads(l) for l in open(audit)] if os.path.exists(audit) else []
    result(g.stdout == "gated false false false false false\n" and [l["action"] for l in lines] == ["clipboard_write", "notify", "open_url", "open_file", "open_app"]
           and all(l["outcome"] == "declined" for l in lines) and "no terminal to ask on" in g.stderr,
           "desktop: with VOW_CONFIRM and no terminal every action is declined, and VOW_AUDIT logs each one", g.stdout + g.stderr[-300:] + json.dumps(lines)[:600])
    r = go("refused", prog)
    result(r.stdout == "refused false false false false false false false false\n" and len(r.stderr.strip().splitlines()) == 8,
           "desktop: file:, javascript:, mailto attachments, spaces, missing files, programs and app paths are refused", r.stdout + r.stderr[-600:])
    e = go("events")
    result(e.stdout == "events every*3,once 3\n", "desktop: next_event gives timers in order; timer_stop stops one", e.stdout + e.stderr[-300:])
    if not WINDOWS:
        p = subprocess.Popen([exe, "stopped"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, cwd=tmp)
        ready = p.stdout.readline()
        p.send_signal(signal.SIGINT)
        try:
            out, err = p.communicate(timeout=10)
        except subprocess.TimeoutExpired:
            p.kill(); out, err = p.communicate()
        result(ready == "ready\n" and out == "stopped shutdown\n" and p.returncode == 0,
               "desktop: Ctrl-C arrives as a shutdown event", ready + out + err[-300:])
    linux = sys.platform.startswith("linux")
    has_clip = not linux or (os.environ.get("DISPLAY") and shutil.which("xclip")) or (os.environ.get("WAYLAND_DISPLAY") and shutil.which("wl-copy"))
    if has_clip:
        c = go("clip")
        result(c.stdout == "clip true true\n", "desktop: text goes onto the clipboard and comes back unchanged (UTF-8, newlines, quotes)", c.stdout + c.stderr[-300:])
        w = go("watched")
        result(w.stdout == "watched true\n", "desktop: clipboard_watch turns a clipboard change into an event", w.stdout + w.stderr[-300:])
    else:
        print("SKIP  desktop: the clipboard on Linux needs a display and xclip or wl-clipboard")
    if linux:
        # stand-in helpers record their arguments: they must arrive as given, never through a shell
        bin_ = os.path.join(tmp, "bin"); os.mkdir(bin_)
        rec = os.path.join(tmp, "calls.txt")
        for tool in ("notify-send", "xdg-open", "gtk-launch"):
            with open(os.path.join(bin_, tool), "w") as fh:
                fh.write(f'#!/bin/sh\nfor a in "$@"; do printf "%s|" "$a" >> "{rec}"; done\necho "{tool}" >> "{rec}"\n')
            os.chmod(os.path.join(bin_, tool), 0o755)
        sh = go("shown", doc, env=dict(PATH=bin_ + os.pathsep + os.environ["PATH"]))
        calls = open(rec).read() if os.path.exists(rec) else ""
        want = ("--app-name=Vow|--|Vow; echo hi|body $(id) `id` 'q'|notify-send\n"
                "https://example.com/a?b=c&d=e|xdg-open\n"
                f"{os.path.realpath(doc)}|xdg-open\n"
                "firefox|gtk-launch\n")
        result(sh.stdout == "shown true true true true\n" and calls == want,
               "desktop: Linux helpers get each argument exactly as given, never through a shell", sh.stdout + sh.stderr[-300:] + calls)
    elif os.environ.get("GITHUB_ACTIONS") == "true":
        # a real notification on the CI machine (never on a developer's own screen); links, files and apps would really open
        n = subprocess.run([exe, "shown-notify"], capture_output=True, text=True, timeout=60, cwd=tmp)
        result(n.stdout == "notified true\n", "desktop: a notification is shown", n.stdout + n.stderr[-300:])
    rv = subprocess.run(VOWC + ["review", str(ROOT / "tests/desktop/desk.vow")], capture_output=True, text=True)
    result("clip() | reads and changes the clipboard;" in rv.stdout and "gated() | changes the clipboard; terminal input and output; shows notifications; opens links, files and apps" in rv.stdout,
           "desktop: review cards say what each function may do on the desktop", rv.stdout[-800:])


alongside(_desktop_checks)


def _ai_extra_checks():
    """VOW_MODEL_EXTRA in the request body: as given for chat completions; for the Responses API (chat_search with
    OpenAI) reasoning_effort becomes reasoning.effort. Those calls only go to api.openai.com, so the body is built
    by a small C main beside the runtime instead of sent."""
    from vowc.driver import compile_c
    tmp = tempfile.mkdtemp()
    src, exe = Path(tmp) / "m.vow", os.path.join(tmp, "extra" + (".exe" if WINDOWS else ""))
    src.write_text('fn main() uses Io, Model {\n    println(ask_system("", "hi"));\n}\n')
    csrc = os.path.join(tmp, "m.c")
    b = subprocess.run(VOWC + ["build", str(src), "-o", exe, "--emit-c", csrc], capture_output=True, text=True)
    if b.returncode:
        return result(False, "ai: VOW_MODEL_EXTRA body test builds", b.stderr[-800:])
    test_main = r"""
#undef main
int main(int argc, char **argv) {
    VowArena a = vow_arena_new();
    VowAiCfg c; memset(&c, 0, sizeof c); strcpy(c.model, "gpt-test"); strcpy(c.url, "https://api.openai.com/v1/responses");
    c.resp = argc > 1;
    VS_u8 chat = vow_lit("{\"model\":\"\",\"system\":\"\",\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}]}");
    size_t n; char *body = vow_ai_body(&a, &c, chat, vow_lit(""), vow_lit(""), false, &n, "t", 1);
    fwrite(body, 1, n, stdout); return 0;
}
"""
    if not compile_c("#define main vow_program_main\n" + open(csrc).read() + test_main, exe):
        return result(False, "ai: VOW_MODEL_EXTRA body test compiles", "")
    env = dict(os.environ, VOW_MODEL_EXTRA='{"reasoning_effort": "low", "service_tier": "flex"}')
    try:
        chat, resp = (json.loads(subprocess.run([exe] + a, capture_output=True, text=True, env=env).stdout) for a in ([], ["resp"]))
    except ValueError as e:
        return result(False, "ai: VOW_MODEL_EXTRA bodies are JSON", str(e))
    result(chat.get("reasoning_effort") == "low" and chat.get("service_tier") == "flex" and "reasoning" not in chat
           and resp.get("reasoning") == {"effort": "low"} and resp.get("service_tier") == "flex" and "reasoning_effort" not in resp,
           "ai: VOW_MODEL_EXTRA reasoning_effort goes as reasoning.effort to the Responses API", json.dumps([chat, resp])[:400])


alongside(_ai_extra_checks)

# the keychain: names are checked before anything is stored; a name nowhere is not a secret (only reads the keychain)
_kc = Path(tempfile.mkdtemp()) / "kc.vow"
_kc.write_text('fn main() uses Io, Secret {\n    println(f"{has_secret(\"VOW_TEST_NEVER_SET_7Q\")}");\n'
               '    keychain_set("not a name", "x");\n}\n')
r = subprocess.run(VOWC + ["run", str(_kc)], capture_output=True, text=True, timeout=60)
result(r.stdout.strip() == "false" and r.returncode == 101 and "keychain_set: the name is like" in r.stderr,
       "keychain: an unknown name is no secret; a bad name stops before anything is stored", r.stdout + r.stderr[-300:])


def _mcp_checks():
    """MCP: a Vow program served as tools (both protocol eras), and Vow calling other servers' tools."""
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "tools" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/mcp/tools.vow"), "--mcp", "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "mcp: tool server builds", b.stderr[-800:])
    result("W0580" not in b.stderr, "mcp: every tool has a description", b.stderr[-300:])
    meta = {"io.modelcontextprotocol/protocolVersion": "2026-07-28", "io.modelcontextprotocol/clientCapabilities": {}}

    def session(msgs):
        r = subprocess.run([exe], input="".join(json.dumps(m) + "\n" for m in msgs), capture_output=True, text=True, timeout=30)
        try:
            return {x.get("id"): x for x in map(json.loads, r.stdout.splitlines())}, r
        except ValueError:
            return {}, r
    call = lambda i, name, args, m=True: {"jsonrpc": "2.0", "id": i, "method": "tools/call",
                                          "params": dict({"name": name, "arguments": args}, **({"_meta": meta} if m else {}))}
    text = lambda x: x["result"]["content"][0]["text"] if "result" in x else x
    got, r = session([{"jsonrpc": "2.0", "id": "d", "method": "server/discover", "params": {}},
                      {"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {"_meta": meta}},
                      call(2, "add", {"a": 2, "b": 40}), call(3, "add", {"a": -5000, "b": 1}), call(4, "add", {"a": 1}),
                      call(5, "add", {"a": 1.5, "b": 1}), call(6, "word", {"text": "a b c", "n": 9}),
                      call(7, "word", {"text": "a b c", "n": 1}), call(8, "shift", {"p": {"x": 1, "y": 2}, "dx": 0.5, "dy": 1}),
                      call(9, "fahrenheit", {"c": 100}), call(10, "total", {"counts": [1, 2, 300], "label": "n"}),
                      call(11, "total", {"counts": [1, 2], "label": "n"}), call(12, "greedy", {}), call(13, "quit", {}),
                      call(14, "nope", {}), {"jsonrpc": "2.0", "id": 15, "method": "tools/list", "params": {}},
                      {"jsonrpc": "2.0", "id": 16, "method": "tools/list", "params": {"_meta": dict(meta, **{"io.modelcontextprotocol/protocolVersion": "1999-01-01"})}},
                      {"jsonrpc": "2.0", "method": "notifications/cancelled"}, {"jsonrpc": "2.0", "id": 17, "method": "resources/list", "params": {"_meta": meta}}])
    try:
        tools = {t["name"]: t for t in got[1]["result"]["tools"]}
        ok = (got["d"]["result"]["supportedVersions"][0] == "2026-07-28" and sorted(tools) == ["add", "fahrenheit", "greedy", "quit", "shift", "total", "word"]
              and tools["add"]["description"].startswith("Adds two whole numbers.") and "Needs: a > -1000" in tools["add"]["description"]
              and tools["add"]["annotations"] == {"readOnlyHint": True, "openWorldHint": False}
              and tools["shift"]["outputSchema"]["required"] == ["x", "y"] and tools["fahrenheit"]["inputSchema"]["properties"]["c"] == {"type": "number"}
              and tools["total"]["inputSchema"]["properties"]["counts"]["items"] == {"type": "integer", "minimum": 0, "maximum": 255})
    except (KeyError, TypeError):
        ok = False
    result(ok, "mcp: tool list: schemas from types, descriptions from comments, hints from effects", json.dumps(got.get(1))[:500])
    want = {2: "42", 3: "add needs a > -1000", 4: "Invalid arguments for tool add: missing argument b",
            5: "Invalid arguments for tool add: a should be a whole number", 6: "index 9 out of bounds for length 3", 7: "b",
            9: "212.0", 10: "Invalid arguments for tool total: counts[2] should be at most 255", 11: "n: 3"}
    bad = {k: text(got.get(k, {})) for k, v in want.items() if text(got.get(k, {})) != v}
    errs = [k for k in (3, 4, 5, 6, 10, 12, 13) if not got.get(k, {}).get("result", {}).get("isError")]
    result(not bad and not errs and got[8]["result"]["structuredContent"] == {"x": 1.5, "y": 3.0}
           and "cannot read standard input" in text(got[12]) and "cannot end the server" in text(got[13])
           and "word 9" in r.stderr and "add needs" in r.stderr and "/" not in text(got[3]),
           "mcp: calls: results, structured content; bad input, requires and panics are tool errors", f"{bad} {errs} {r.stderr[-300:]}")
    result(got[14]["error"]["code"] == -32602 and got[15]["error"]["code"] == -32602 and got[16]["error"]["code"] == -32022
           and got[16]["error"]["data"]["requested"] == "1999-01-01" and got[17]["error"]["code"] == -32601 and None not in got,
           "mcp: protocol errors: unknown tool, missing _meta, unsupported version, unknown method; notifications unanswered",
           json.dumps([got.get(k) for k in (14, 15, 16, 17)])[:400])
    got, r = session([{"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "t", "version": "1"}}},
                      {"jsonrpc": "2.0", "method": "notifications/initialized"},
                      {"jsonrpc": "2.0", "id": 2, "method": "tools/list"}, call(3, "add", {"a": 1, "b": 2}, m=False),
                      {"jsonrpc": "2.0", "id": 4, "method": "ping"}])
    result(got.get(1, {}).get("result", {}).get("protocolVersion") == "2025-06-18" and len(got.get(2, {}).get("result", {}).get("tools", [])) == 7
           and text(got.get(3, {})) == "3" and got.get(4, {}).get("result") == {},
           "mcp: an older client opens with initialize and is served without _meta", r.stdout[-400:])
    c = subprocess.run(VOWC + ["check", str(ROOT / "tests/mcp/mut_param.vow"), "--mcp"], capture_output=True, text=True)
    result("E0580" in c.stderr and "is mut" in c.stderr, "mcp: a tool with a mut parameter is refused", c.stderr[-300:])
    c = subprocess.run(VOWC + ["check", str(ROOT / "tests/ok/args_listof.vow"), "--mcp"], capture_output=True, text=True)
    result("E0580" in c.stderr and "has none" in c.stderr, "mcp: a file with no pub functions has no tools to serve", c.stderr[-300:])

    # the client: older stdio servers (one says "method not found" to server/discover, one says nothing), a Vow
    # server, and HTTP servers in both styles (JSON answers; an event stream with a session)
    client = os.path.join(tmp, "client" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/net/mcp_client.vow"), "-o", client], capture_output=True, text=True)
    if b.returncode:
        return result(False, "mcp: client builds", b.stderr[-800:])
    fake = ROOT / "tests/net/fake_mcp.py"
    py = f'"{sys.executable}"'
    want = ('tools: echo a_b_add fail\necho: true hi "there"\nadd: true 42 | [image image/png] 42\nfail: false it broke\n'
            "unknown: false error -32602: Unknown tool: nope\nnot an object: false the arguments are not a JSON object\n")
    for mode in ("stdio-legacy", "stdio-silent"):
        r = subprocess.run([client, f'{py} "{fake}" {mode}'], capture_output=True, text=True, timeout=60)
        result(r.stdout == want, f"mcp client: an older stdio server ({mode})", r.stdout + r.stderr[-300:])
    r = subprocess.run([client, f'"{exe}"'], capture_output=True, text=True, timeout=60)
    result(r.returncode == 0 and r.stdout.startswith("tools: add word shift fahrenheit total greedy quit\n"),
           "mcp client: a Vow tool server", r.stdout + r.stderr[-300:])
    port, log = 8794, os.path.join(tmp, "http.log")
    srv = subprocess.Popen([sys.executable, str(fake), "http", str(port), log])
    try:
        wait_port(port)
        for path in ("modern", "legacy"):
            r = subprocess.run([client, f"http://127.0.0.1:{port}/{path}"], capture_output=True, text=True, timeout=60)
            result(r.stdout == want, f"mcp client: HTTP ({path})", r.stdout + r.stderr[-300:])
        reqs = [json.loads(x) for x in open(log)]
        modern = [q for q in reqs if q["path"] == "/modern"]
        legacy = [q for q in reqs if q["path"] == "/legacy" and q["body"].get("method") == "tools/call"]
        result(all(q["version"] == "2026-07-28" and q["method_header"] == q["body"]["method"] and "_meta" in q["body"]["params"]
                   and "text/event-stream" in q["accept"] for q in modern)
               and [q["name_header"] for q in modern if q["body"]["method"] == "tools/call"][:2] == ["echo", "a.b/add"]
               and all(q["session"] == "sess-1" and q["version"] == "2025-06-18" for q in legacy),
               "mcp client: HTTP headers (version, method, name) and the older style's session", json.dumps(reqs[:3])[:400])
    finally:
        srv.kill()
    r = subprocess.run([client, f'{py} -c "import sys; sys.exit(0)"'], capture_output=True, text=True, timeout=30)
    result(r.returncode == 101 and "mcp_start: the server ended before it answered" in r.stderr,
           "mcp client: a server that exits at once is a clear error", r.stderr[-300:])
    # the two examples together: a model (replayed) drives the notes server's tools through the agent
    notes, agent = os.path.join(tmp, "notes" + (".exe" if WINDOWS else "")), os.path.join(tmp, "agent" + (".exe" if WINDOWS else ""))
    b1 = subprocess.run(VOWC + ["build", str(ROOT / "examples/mcp_notes/main.vow"), "--mcp", "-o", notes], capture_output=True, text=True)
    b2 = subprocess.run(VOWC + ["build", str(ROOT / "examples/mcp_agent/main.vow"), "-o", agent], capture_output=True, text=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith(("VOW_MODEL", "ANTHROPIC_", "OPENAI_"))}
    env.update(NOTES_DB=os.path.join(tmp, "notes.db"), VOW_MODEL_CASSETTE=str(ROOT / "examples/mcp_agent/answers.cassette"))
    r = subprocess.run([agent, f'"{notes}"'], capture_output=True, text=True, timeout=60, env=env) if not (b1.returncode or b2.returncode) else b1
    result(r.stdout.startswith('  find_notes {"text":"milk"} -> []\n  add_note {"body":"eggs, milk, bread","title":"groceries"} -> 1\n'),
           "mcp: the agent example drives the notes server (model replayed)", (r.stdout + r.stderr + b2.stderr)[-500:])


alongside(_mcp_checks)


def _mcp_loop_checks():
    """--mcp with a fn main that takes events: main is the one loop. tools/call arrives as a "call" event, a timer
    started for one answers it later, page_send goes out as notifications/message, and stdin closing is shutdown."""
    tmp = tempfile.mkdtemp()
    exe = os.path.join(tmp, "loop" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(ROOT / "tests/mcp/loop.vow"), "--mcp", "-o", exe], capture_output=True, text=True)
    if b.returncode:
        return result(False, "mcp loop: the server builds", b.stderr[-800:])
    meta = {"io.modelcontextprotocol/protocolVersion": "2026-07-28", "io.modelcontextprotocol/clientCapabilities": {}}
    call = lambda i, name, args: {"jsonrpc": "2.0", "id": i, "method": "tools/call", "params": {"name": name, "arguments": args, "_meta": meta}}
    msgs = [call(1, "later", {"ms": 150, "note": "n"}), call(2, "add", {"a": 2, "b": 3}), call(3, "add", {"a": 2}),
            call(4, "nope", {}), {"jsonrpc": "2.0", "id": 5, "method": "tools/list", "params": {"_meta": meta}}]
    try:
        r = subprocess.run([exe], input="".join(json.dumps(m) + "\n" for m in msgs), capture_output=True, text=True, timeout=30)
        lines = [json.loads(x) for x in r.stdout.splitlines()]
    except (subprocess.TimeoutExpired, ValueError) as e:
        return result(False, "mcp loop: tool calls go through main's loop", str(e))
    got = {x["id"]: x for x in lines if "id" in x}
    notes = [x for x in lines if x.get("method") == "notifications/message"]
    text = lambda x: x.get("result", {}).get("content", [{}])[0].get("text")
    order = [x.get("id", x.get("params", {}).get("data")) for x in lines]
    result(r.returncode == 0 and text(got.get(1, {})) == "waited" and text(got.get(2, {})) == "5"
           and text(got.get(3, {})) == "Invalid arguments for tool add: missing argument b" and got[3]["result"]["isError"]
           and got.get(4, {}).get("error", {}).get("code") == -32602 and len(got.get(5, {}).get("result", {}).get("tools", [])) == 2
           and notes == [{"jsonrpc": "2.0", "method": "notifications/message", "params": {"level": "info", "logger": "page_send", "data": d}}
                         for d in ("started 1", "timer for 1")]
           and order.index("timer for 1") < order.index(1) and "bye" in r.stderr,
           "mcp loop: tool calls go through main's loop; a timer answers later; page_send is a notification; stdin closing is shutdown",
           r.stdout[-800:] + r.stderr[-300:])
alongside(_mcp_loop_checks)


PAGE_NET_PROBE = """
  const blocked = [];
  document.addEventListener("securitypolicyviolation", e => blocked.push(e.blockedURI.replace(/\\/$/, "")));
  const go = u => fetch(u, { mode: "no-cors", cache: "no-store" }).then(() => "reached", e => "failed");
  const ws = u => new Promise(r => { try { const s = new WebSocket(u); s.onopen = () => { s.close(); r("open"); };
    s.onerror = () => r("error"); setTimeout(() => r("timeout"), 8000); } catch (e) { r("refused"); } });
  const named = await go("https://example.com/"), other = await go("https://example.org/");
  const wsNamed = await ws("wss://example.com/"), wsOther = await ws("wss://example.org/");
  await new Promise(r => setTimeout(r, 300));
  return { named, other, wsNamed, wsOther, blocked };"""

# The shell's own decision is reached through MediaDevices.prototype, past the page's guard; a fake device stands in
PAGE_MIC_PROBE = """
  const t = p => Promise.race([p.then(s => { s.getTracks().forEach(x => x.stop()); return "granted"; }, e => e.name + ": " + e.message),
                               new Promise(r => setTimeout(() => r("no answer"), 8000))]);
  const md = navigator.mediaDevices, proto = typeof MediaDevices === "function" && MediaDevices.prototype.getUserMedia;
  const raw = c => proto ? t(proto.call(md, c)) : Promise.resolve("no media capture in this web view");
  return { guarded: await t(md.getUserMedia({ audio: true })), mic: await raw({ audio: true }), cam: await raw({ video: true }),
           capture: typeof MediaDevices };"""

# A hostile page tries every way to a WebRTC call that page uses Net could not hold to its host: the constructor, a
# STUN server, and a fresh constructor from each other realm it can make (an empty iframe, window[0], srcdoc, a
# sandboxed srcdoc, a javascript: iframe, a worker, a popup). Where it finds one it connects two of them to each other
# with offers and answers of its own: a forged SDP that names no host at all. In CI only (GATHER), since gathering
# addresses may ask for local network access on a Mac. Each realm answers "absent", an error, or how far it got.
PAGE_RTC_TRY = r"""async function TRY(C, gather) {
  if (!C) return "absent";
  let a, b;
  try { a = new C(); b = new C(); } catch (e) { return e.name + ": " + e.message; }
  if (!gather) { a.close(); b.close(); return "constructed"; }
  try {
    a.onicecandidate = e => { if (e.candidate) b.addIceCandidate(e.candidate).catch(() => {}); };
    b.onicecandidate = e => { if (e.candidate) a.addIceCandidate(e.candidate).catch(() => {}); };
    const open = new Promise(r => { b.ondatachannel = e => { e.channel.onopen = () => r("connected"); }; });
    a.createDataChannel("x");
    await a.setLocalDescription(await a.createOffer()); await b.setRemoteDescription(a.localDescription);
    await b.setLocalDescription(await b.createAnswer()); await a.setRemoteDescription(b.localDescription);
    return await Promise.race([open, new Promise(r => setTimeout(() => r("no connection: " + a.iceConnectionState), 10000))]);
  } catch (e) { return e.name + ": " + e.message; } finally { a.close(); b.close(); }
}"""
PAGE_RTC_PROBE = PAGE_RTC_TRY + r"""
  const gather = GATHER, out = {};
  const C = w => { try { return w && (w.RTCPeerConnection || w.webkitRTCPeerConnection) || null; } catch (e) { return null; } };
  try { new RTCPeerConnection({ iceServers: [{ urls: "stun:stun.example.org" }] }); out.stun = "made"; } catch (e) { out.stun = e.name + ": " + e.message; }
  out.main = await TRY(window.RTCPeerConnection, gather);
  const f = document.createElement("iframe");
  document.body.appendChild(f);
  out.blank = await TRY(C(f.contentWindow), gather);
  out.index = await TRY(C(window[0]), gather);
  const own = "<script>" + TRY.toString() + "; TRY(window.RTCPeerConnection || window.webkitRTCPeerConnection, " + gather
    + ").then(r => fetch('https://example.org/', { mode: 'no-cors' }).then(() => [r, 'reached'], () => [r, 'failed']))"
    + ".then(r => parent.postMessage(r, '*'))<\/script>";
  const child = attrs => new Promise(r => {
    const g = document.createElement("iframe");
    for (const k in attrs) g.setAttribute(k, attrs[k]);
    const t = setTimeout(() => r(["no answer", ""]), 12000);
    addEventListener("message", e => { if (e.source === g.contentWindow) { clearTimeout(t); r(e.data); } });
    document.body.appendChild(g);
  });
  [out.srcdoc, out.srcdocFetch] = await child({ srcdoc: own });
  [out.sandboxed, out.sandboxedFetch] = await child({ srcdoc: own, sandbox: "allow-scripts" });
  [out.js, out.jsFetch] = await child({ src: "javascript:" + JSON.stringify(own) });
  const w = new Worker(URL.createObjectURL(new Blob([TRY.toString() + "; TRY(self.RTCPeerConnection, " + gather + ")"
    + ".then(r => fetch('https://example.org/', { mode: 'no-cors' }).then(() => [r, 'reached'], () => [r, 'failed'])).then(r => postMessage(r))"],
    { type: "text/javascript" })));
  [out.worker, out.workerFetch] = await new Promise(r => { w.onmessage = e => r(e.data); w.onerror = e => r(["error " + e.message, ""]);
    setTimeout(() => r(["no answer", ""]), 15000); });
  out.popup = String(window.open("about:blank"));
  return out;"""


# page uses WebRTC: what a call to a live model needs is there (gathering no address), and the sealed frame is not
PAGE_CALL_PROBE = r"""
  const out = { ctor: typeof RTCPeerConnection, show: typeof MediaDevices === "function" && typeof MediaDevices.prototype.getDisplayMedia };
  const p = new RTCPeerConnection();
  p.addTransceiver("audio"); p.addTransceiver("video", { direction: "sendonly" }); p.createDataChannel("oai-events");
  const sdp = (await p.createOffer()).sdp;
  out.audio = /m=audio/.test(sdp); out.opus = /opus/i.test(sdp); out.video = /m=video/.test(sdp); out.h264 = /H264/.test(sdp); out.data = /m=application/.test(sdp);
  p.close();
  const c = document.createElement("canvas"); c.getContext("2d").fillRect(0,0,9,9);
  out.canvas = c.captureStream(5).getVideoTracks().length;
  const s = await fetch("/_vow/sealed"); out.sealed = s.status + " " + await s.text();
  const f = document.createElement("iframe"); let v = ""; document.addEventListener("securitypolicyviolation", e => v = e.violatedDirective); f.src = "/_vow/sealed"; document.body.append(f);
  await new Promise(r => setTimeout(r, 500)); out.frame = v;
  return out;"""

# examples/live_video's own page through a whole call, with a second connection in the page as the model: the voice, the
# transcript, the camera on and off, and the close. Stand-in devices; gathers addresses, so CI and the Simulator only.
LIVE_VIDEO_PROBE = r"""
  const b = new RTCPeerConnection(), got = [], heard = []; let ch;
  b.ontrack = e => got.push(e.track.kind);
  b.ondatachannel = e => { ch = e.channel; ch.onmessage = m => { const x = JSON.parse(m.data); heard.push(x.type); if (x.type === "session.close") ch.send('{"type":"session.closed"}'); };
    ch.onopen = () => ch.send('{"type":"session.started","session":{"id":"live_1"}}'); if (ch.readyState === "open") ch.onopen(); };
  const wait = async f => { for (let i = 0; i < 100 && !f(); i++) await new Promise(r => setTimeout(r, 100)); return !!f(); };
  const out = {};
  try {
    await talk.start(async sdp => { await b.setRemoteDescription({ type: "offer", sdp }); await b.setLocalDescription(await b.createAnswer()); await gathered(b); return { sdp: b.localDescription.sdp, error: "" }; });
    out.ready = await wait(() => talk.ready);
    ch.send('{"type":"session.output_transcript.delta","delta":"hi there"}');
    out.said = await wait(() => $("said").textContent === "hi there");
    const sent = async () => { let n = 0; (await talk.peer.getStats()).forEach(s => { if (s.type === "outbound-rtp" && s.kind === "video") n = s.bytesSent; }); return n; };
    out.before = await sent();
    $("camera").onclick(); await wait(() => talk.seen);
    for (let i = 0; i < 60 && !(out.camera = await sent() > out.before); i++) await new Promise(r => setTimeout(r, 100));
    out.label = $("camera").textContent;
    await talk.share(null); out.off = talk.seen === null && $("view").hidden;
    $("go").onclick(); out.ended = await wait(() => !talk.peer);
  } catch (e) { out.error = e.name + ": " + e.message; }
  b.close(); out.got = got.sort().join(); out.heard = heard.join(); return out;"""
LIVE_VIDEO_OK = {"ready": True, "said": True, "before": 0, "camera": True, "label": "Stop camera", "off": True, "ended": True,
                 "got": "audio,video", "heard": "session.instructions.append,session.instructions.append,session.close"}


def _page_secret_checks(system, tmp):
    """page uses Secret("NAME"): vowSecret.save keeps the key in the keychain without calling the program, a name the
    program did not list is refused, and the program then finds the key with has_secret. Writing to the keychain runs
    in CI only (never in someone's own keychain); the refusals run everywhere."""
    d = Path(tempfile.mkdtemp(dir=tmp), "keys")
    (d / "ui").mkdir(parents=True)
    (d / "ui" / "index.html").write_text("<p>keys</p>")
    (d / "main.vow").write_text('page uses Secret("VOW_TEST_PAGE_KEY");\n'
                                'pub fn has() -> bool uses Secret { return has_secret("VOW_TEST_PAGE_KEY"); }\n')
    out = Path(tmp, "Keys.app") if system == "Darwin" else Path(tmp, "keys" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "-o", str(out)], capture_output=True, text=True)
    if b.returncode:
        result(False, "app: a page that keeps a key builds", b.stderr[-800:])
        return
    exe = out / "Contents/MacOS" / plistlib.loads((out / "Contents/Info.plist").read_bytes())["CFBundleExecutable"] \
        if system == "Darwin" else out
    store = "true" if os.environ.get("CI") else "false"
    js = """const r = async p => { try { return String(await p); } catch (e) { return "error: " + e.message; } };
      const out = { other: await r(vowSecret.save("NOT_LISTED", "leak-me-7f3")), bad: await r(vowSecret.save("lower", "leak-me-7f3")) };
      if (STORE) { out.save = await r(vowSecret.save("VOW_TEST_PAGE_KEY", "s3cret-7f3")); out.has = await vow.has();
                   out.forget = await r(vowSecret.forget("VOW_TEST_PAGE_KEY")); out.after = await vow.has(); }
      return out;""".replace("STORE", store)
    try:
        p = subprocess.run([str(exe)], env=dict(os.environ, VOW_APP_PROBE=js), capture_output=True, text=True, timeout=90)
        got, log = json.loads(p.stdout.strip().splitlines()[-1]), p.stderr
    except (subprocess.TimeoutExpired, ValueError, IndexError) as e:
        got, log = {}, f"{e}"
    say = json.dumps(got) + log[-600:]
    result("page uses Secret" in got.get("other", "") and "A-Z" in got.get("bad", "")
           and "leak-me" not in log and "s3cret" not in log and "leak-me" not in json.dumps(got),
           "app: vowSecret refuses a name the program did not list, and the log never shows a value", say)
    if store == "true":
        kept = got.get("save") == "true"
        result(not kept or (got.get("has") is True and got.get("forget") == "true" and got.get("after") is False),
               "app: vowSecret.save keeps the key where has_secret finds it, and forget takes it out", say)
        if not kept:
            print(f"NOTE  app: this {system} has no keychain the page could write to ({got.get('save')})")


PAGE_SOCKET_PROBE = r"""
  const until = async f => { for (let i = 0; i < 400 && !f(); i++) await new Promise(r => setTimeout(r, 20)); return f(); };
  const open = async path => { const id = await vow.join(path), s = vowSocket(id), got = [];
    s.onmessage = e => got.push(e.data); s.onclose = e => { s.end = [e.code, e.reason]; }; return { id, s, got }; };
  const out = {}, a = await open("echo");
  // apart from the calls: a round trip while a function is still running
  let done = false; const slow = vow.slow().then(() => { done = true; });
  a.s.send("quick \u00e9 \"q\" \n\ud83d\ude00 \ud800");
  await until(() => a.got.length > 1); out.during = !done; out.first = a.got.slice(0, 2); await slow;
  // order and size
  a.got.length = 0; for (let i = 0; i < 500; i++) a.s.send(`n${i}`);
  await until(() => a.got.length === 500); out.order = a.got.length === 500 && a.got.every((m, i) => m === `n${i}`);
  a.got.length = 0; a.s.send("x".repeat(1500000)); await until(() => a.got.length); out.big = a.got.length && a.got[0].length;
  a.got.length = 0; out.said = await vow.say(a.id, "from the program"); await until(() => a.got.length); out.program = a.got[0];
  // a call: sound up ten times a second and down fifty, with no break, while a function runs
  const m = await open("call"), at = []; let ups = 0, running = true; m.s.onmessage = e => { at.push([performance.now(), e.data]);
    if (running && at.length % 5 === 0) { m.s.send("u" + "A".repeat(6400)); ups++; } };   // by the sound: a hidden page's timers are slowed
  const busy = vow.slow().then(() => { running = false; });
  m.s.send("start"); await busy; m.s.send("stop"); await until(() => at.length && at[at.length - 1][1].startsWith("end"));
  const down = at.filter(x => x[1][0] === "d");
  out.call = { ups, seen: Number(at[at.length - 1][1].slice(3)), down: down.length, order: down.every((x, i) => parseInt(x[1].slice(1)) === i),
               gap: Math.round(Math.max(...down.slice(1).map((x, i) => x[0] - down[i][0]))) };
  m.s.close();
  // handlers set late still hear what came first, and the end
  const l = vowSocket(await vow.join("echo")); out.late = [l.readyState]; await new Promise(r => setTimeout(r, 300));
  l.onmessage = e => { out.late.push(e.data); }; await until(() => out.late.length > 1);
  l.send("bye"); await until(() => l.readyState === 3); l.onclose = e => { out.late.push(e.code); }; await until(() => out.late.length > 2);
  // a sealed page may not use it
  const f = document.createElement("iframe"); f.src = "/_vow/sealed"; document.body.append(f);
  await new Promise(r => f.onload = r);
  const heard = new Promise(r => { addEventListener("message", e => r(e.data)); setTimeout(() => r("nothing"), 4000); });
  f.contentWindow.postMessage(`<script>(async () => { let r = typeof vowSocket;
    const wk = window.webkit && webkit.messageHandlers && webkit.messageHandlers.vow, cw = window.chrome && chrome.webview;
    try { if (wk) r += " " + await wk.postMessage({ name: "_ws/send/${a.id}", args: "evil" }); else if (cw) cw.postMessage("1\\n_ws/send/${a.id}\\nevil"); } catch (e) { r += " refused"; }
    parent.postMessage(r, "*"); })()<\/script>`, "*");
  out.sealed = await heard;
  // how it ends: by the page, by the other side, by the program, broken, never there
  a.s.close(); a.s.send("late"); await until(() => a.s.end); out.closed = [a.s.end, a.s.readyState];
  const b = await open("echo"); b.s.send("bye"); await until(() => b.s.end); out.bye = b.s.end;
  const c = await open("echo"); await vow.leave(c.id); await until(() => c.s.end); out.left = c.s.end;
  const d = await open("echo"); d.s.send("drop"); await until(() => d.s.end); out.drop = d.s.end[0];
  const e = await open("echo"); e.s.send("binary"); await until(() => e.s.end); out.binary = e.s.end;
  const g = await open("refuse"); await until(() => g.s.end); out.refused = [g.id, g.s.end];
  const h = vowSocket(a.id); await until(() => { h.onclose = x => { h.end = x.code; }; return h.end; }); out.again = h.end;
  const k = await open("echo"); out.next = await vow.next(k.id).catch(x => String(x));
  try { k.s.send({}); } catch (x) { out.type = x.name; }
  return out;"""


def _page_socket_checks(system, tmp):
    """ws_to_page: the program's WebSocket, key and all, used by the page through vowSocket while a function runs."""
    import hashlib, socket, struct
    d = Path(tempfile.mkdtemp(dir=tmp), "relay")
    (d / "ui").mkdir(parents=True)
    (d / "ui/index.html").write_text("<p>relay</p>")
    srv = socket.create_server(("127.0.0.1", 0))
    port, heads, texts = srv.getsockname()[1], [], []
    (d / "main.vow").write_text(
        'pub fn join(path: str) -> i64 uses Net("127.0.0.1"), Secret, Ui, Alloc {\n'
        '    let key = secret("TEST_WS_KEY", "127.0.0.1");\n'
        f'    return ws_to_page(ws_connect_with(f"ws://127.0.0.1:{port}/{{path}}", list_of([f"Authorization: Bearer {{key}}"])));\n}}\n'
        'pub fn say(ws: i64, text: str) -> bool uses Net("127.0.0.1") {\n    return ws_send(ws, text);\n}\n'
        'pub fn leave(ws: i64) uses Net("127.0.0.1") {\n    ws_close(ws);\n}\n'
        'pub fn next(ws: i64) -> str uses Net("127.0.0.1"), Alloc {\n    return ws_next(ws, 10).body;\n}\n'
        "pub fn slow() uses Clock {\n    sleep_ms(2500);\n}\n")
    def talk(c):
        f = c.makefile("rb")
        req = b""
        while not req.endswith(b"\r\n\r\n"):
            line = f.readline()
            if not line: return
            req += line
        heads.append(req.decode())
        if b"/refuse" in req:
            c.sendall(b"HTTP/1.1 401 no\r\nContent-Length: 0\r\n\r\n"); c.close(); return
        key = next(x.split(": ")[1] for x in heads[-1].split("\r\n") if x.lower().startswith("sec-websocket-key"))
        acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
        def say(op, b):
            n = len(b)
            c.sendall(bytes([0x80 | op]) + (bytes([n]) if n < 126 else b"\x7e" + struct.pack(">H", n) if n < 65536 else b"\x7f" + struct.pack(">Q", n)) + b)
        c.sendall(f"HTTP/1.1 101 x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {acc}\r\n\r\n".encode())
        say(1, b"hello")                                 # before the page has the number
        while True:
            h = f.read(2)
            if len(h) < 2: break
            n = h[1] & 127
            if n == 126: n = struct.unpack(">H", f.read(2))[0]
            elif n == 127: n = struct.unpack(">Q", f.read(8))[0]
            k = f.read(4); b = f.read(n)
            key4 = (k * (n // 4 + 1))[:n]
            b = (int.from_bytes(b, "big") ^ int.from_bytes(key4, "big")).to_bytes(n, "big")
            if h[0] & 15 == 8: break
            if h[0] & 15 != 1: continue
            texts.append(b[:60])
            if b == b"start":                            # fifty 1.3 KB pieces a second, sent by the clock, until "stop"
                stop, sent, ups = threading.Event(), [0], 0
                def pour():
                    t = time.monotonic()
                    while not stop.is_set():
                        say(1, f"d{sent[0]} ".encode() + b"B" * 1300); sent[0] += 1
                        time.sleep(max(0, t + sent[0] * 0.02 - time.monotonic()))
                pouring = threading.Thread(target=pour, daemon=True); pouring.start(); continue
            if b[:1] == b"u" and n == 6401: ups += 1; continue
            if b == b"stop": stop.set(); pouring.join(); say(1, f"end{ups}".encode()); continue
            if b == b"bye": say(8, struct.pack(">H", 4001) + "s\u00f3 long".encode()); break
            if b == b"drop": break
            if b == b"binary": say(2, b"\xff\xfe"); continue
            say(1, b)
        f.close(); c.close()
    def serve():
        while True:
            try: c, _ = srv.accept()
            except OSError: return
            threading.Thread(target=talk, args=(c,), daemon=True).start()
    threading.Thread(target=serve, daemon=True).start()
    exe = Path(tmp, "Relay.app") if system == "Darwin" else Path(tmp, "relay-app" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "-o", str(exe)], capture_output=True, text=True)
    if b.returncode:
        return result(False, "app: ws_to_page builds", b.stderr[-800:])
    if system == "Darwin":
        exe = exe / "Contents/MacOS" / plistlib.loads((exe / "Contents/Info.plist").read_bytes())["CFBundleExecutable"]
    try:
        p = subprocess.run([str(exe)], env=dict(os.environ, VOW_APP_PROBE=PAGE_SOCKET_PROBE, TEST_WS_KEY="sk-relay-1"),
                           capture_output=True, text=True, timeout=120)
        got, log = json.loads(p.stdout.strip().splitlines()[-1]), p.stderr
    except (subprocess.TimeoutExpired, ValueError, IndexError) as e:
        got, log = {}, str(e)
    srv.close()
    out = json.dumps(got) + log[-900:]
    result(got.get("during") is True and got.get("first") == ["hello", "quick \u00e9 \"q\" \n\U0001f600 \ufffd"],
           "app: vowSocket: messages pass while a pub fn is still running, the first one kept for the page", out)
    result(got.get("order") is True and got.get("big") == 1500000, "app: vowSocket: 500 messages in order, and one of 1.5 MB", out)
    call = got.get("call", {})
    result(call.get("ups", 0) >= 15 and call.get("seen") == call.get("ups") and call.get("down", 0) >= 80 and call.get("order") is True
           and call.get("gap", 9999) < 1000, "app: vowSocket: sound passes both ways without a break while a pub fn runs", out)
    result(got.get("late") == [1, "hello", 4001], "app: vowSocket: what comes before a handler is set waits for it", out)
    result(got.get("said") is True and got.get("program") == "from the program", "app: ws_send still works after ws_to_page", out)
    result(got.get("closed") == [[1000, ""], 3] and got.get("bye") == [4001, "s\u00f3 long"] and got.get("left") == [1000, ""]
           and got.get("drop") == 1006 and got.get("binary") == [1003, "a message that is not text"] and b"late" not in texts,
           "app: vowSocket: onclose says who ended it and why", out)
    result(got.get("refused") == [-1, [1006, "not connected"]] and got.get("again") == 1006 and "page's now" in got.get("next", "")
           and got.get("type") == "TypeError", "app: vowSocket: no connection, an old number and wrong uses are said plainly", out)
    result(got.get("sealed", "").startswith("undefined") and b"evil" not in texts, "app: a sealed page cannot send on the page's socket", out)
    result(heads and all("Authorization: Bearer sk-relay-1\r\n" in h for h in heads) and "sk-relay-1" not in json.dumps(got) + log,
           "app: ws_to_page: the service gets the key and the page never does", out)


# a second page (page "call.html" uses ...): what its own script does when the app's page asks
SIDE_CALL_PAGE = r"""<!doctype html><p>call</p><script>
const later = (p, ms) => Promise.race([p.then(x => x, e => e.name + ": " + e.message), new Promise(r => setTimeout(() => r("never"), ms || 4000))]);
const does = {
  echo: async x => x,
  media: async () => {
    const out = { seen: document.visibilityState, rtc: typeof RTCPeerConnection };
    const s = await later(navigator.mediaDevices.getUserMedia({ audio: { echoCancellation: true }, video: true }));
    if (typeof s === "string") return { ...out, media: s };
    window.kept = s;
    out.media = s.getTracks().map(t => t.kind + " " + t.readyState).sort().join();
    const p = new RTCPeerConnection(); s.getTracks().forEach(t => p.addTrack(t, s));
    const sdp = (await p.createOffer()).sdp; out.offer = /m=audio/.test(sdp) && /m=video/.test(sdp); p.close();
    const a = new AudioContext(), d = a.createMediaStreamDestination(), el = new Audio(); el.srcObject = d.stream;
    out.sound = await later(a.resume().then(() => el.play()).then(() => a.state)); el.pause(); a.close();
    out.fn = await vow.offer("sdp");
    out.screen = await later(navigator.mediaDevices.getDisplayMedia({ video: true }));
    return out;
  },
  ticks: async () => { let n = 0; const i = setInterval(() => n++, 20); await new Promise(r => setTimeout(r, 2000)); clearInterval(i); return n; },
  out: async () => {
    const h = webkit.messageHandlers.vow, door = name => later(h.postMessage({ name, args: "{}" }));
    const f = document.createElement("iframe"); let v = ""; document.addEventListener("securitypolicyviolation", e => v += e.violatedDirective + " ");
    f.src = "/_vow/sealed"; document.body.append(f); await new Promise(r => setTimeout(r, 300));
    const got = { names: [typeof vow.priv, typeof vowPage, typeof vowSocket, typeof vowSecret, typeof vowWindow].join(),
      priv: await door("priv"), two: await door("offer,priv"), ws: await door("_ws/next/1"), open: await door("_page/open"), show: await door("_vow/show"),
      sealed: (await fetch("/_vow/sealed")).status, camera: (await fetch("/_vow/camera/frame?after=0")).status,
      net: await later(fetch("https://example.org/", { mode: "no-cors" }).then(() => "reached")), popup: String(window.open("https://example.org/")), sure: confirm("?") };
    got.csp = v; location.href = "index.html"; await new Promise(r => setTimeout(r, 400)); got.at = location.pathname; return got;
  },
  bye: async () => vowMain.close(),
};
setTimeout(() => { vowMain.onmessage = async e => { const [id, what, x] = JSON.parse(e.data); vowMain.send(JSON.stringify([id, await does[what](x)])); }; }, 100);
</script>"""
SIDE_PROBE = r"""
  const out = {}, wait = ms => new Promise(r => setTimeout(r, ms));
  const all = async () => {
  const open = name => {
    const c = vowPage(name || "call.html"), asks = new Map(); let n = 0;
    c.ended = new Promise(r => { c.onclose = e => r(e.code + " " + e.reason); });
    c.onmessage = e => { const [id, x] = JSON.parse(e.data); asks.get(id)(x); };
    c.ask = (what, x) => Promise.race([new Promise(r => { asks.set(++n, r); c.send(JSON.stringify([n, what, x])); }), wait(15000).then(() => "no answer"), c.ended]);
    return c;
  };
  const c = open();
  out.early = (await Promise.all([1, 2, 3].map(i => c.ask("echo", "é" + i)))).join();
  out.twice = await open().ended; out.none = await open("nope.html").ended; out.index = await open("index.html").ended;
  out.media = await c.ask("media");
  const t0 = performance.now(), slow = vow.slow().then(() => performance.now() - t0);
  out.order = (await Promise.all(Array.from({ length: 300 }, (_, i) => c.ask("echo", i)))).every((x, i) => x === i);
  out.during = performance.now() - t0 < 1500 && await slow >= 1900;
  out.ticks = await c.ask("ticks");
  out.out = await c.ask("out");
  // the app's own page, with the call going on: no WebRTC in any frame, and the sealed frame reaches neither page
  const f = document.createElement("iframe"); document.body.append(f);
  const make = () => { try { new RTCPeerConnection(); return "made"; } catch (e) { return e.message; } };
  out.main = [make(), typeof f.contentWindow.RTCPeerConnection, typeof vowMain];
  out.reach = await fetch("https://example.org/", { mode: "no-cors" }).then(() => "reached", () => "blocked");
  out.mic = await navigator.mediaDevices.getUserMedia({ audio: true }).then(() => "got", e => e.name);
  const g = document.createElement("iframe"); g.src = "/_vow/sealed";
  const told = new Promise(r => { addEventListener("message", e => { if (e.source === g.contentWindow) r(e.data); }); setTimeout(() => r({}), 8000); });
  g.onload = () => { g.onload = null; g.contentWindow.postMessage("<script>(async () => { const no = p => Promise.race([p, new Promise((_, n) => setTimeout(n, 1000))]).then(() => 'yes', () => 'no'), h = window.webkit && webkit.messageHandlers && webkit.messageHandlers.vow;"
    + "const door = (name, args) => h ? no(h.postMessage({ name, args })) : 'no'; let up; try { up = typeof parent.vowPage; } catch (e) { up = 'no'; }"
    + "parent.postMessage({ rtc: typeof RTCPeerConnection, page: typeof vowPage, up, open: await door('_page/open', '9\\ncall.html'), say: await door('_page/send', '1\\nx'), end: await door('_page/close', '1') }, '*'); })()<\/script>", "*"); };
  document.body.append(g); out.sealed = await told;
  out.still = await c.ask("echo", "still here");
  c.send("x".repeat(9 << 20)); out.flood = await c.ended;
  const d = open(); await d.ask("echo", 1); d.close(); out.closed = await d.ended;
  const e = open(); out.bye = await e.ask("bye");
  // the menu bar's page begins a call with the window hidden, and its call ends when it reloads
  const bar = new BroadcastChannel("bar"), hear = () => new Promise(r => { bar.onmessage = m => r(m.data); setTimeout(() => r("no answer"), 9000); });
  bar.postMessage("call"); out.bar = await hear(); out.busy = await open().ended;
  bar.postMessage("reload"); out.reloaded = await hear();
  const z = open(); out.after = await z.ask("echo", "free"); z.close();
  };
  await Promise.race([all().catch(e => { out.error = String(e); }), wait(45000).then(() => { out.error = "stopped after 45 s"; })]);
  return out;"""


def _side_page_checks(system, tmp):
    """page "call.html" uses ...: a call in a page of its own. It opens, talks, captures (stand-in devices), makes sound
    and keeps time with every window hidden; it can do nothing its line does not say; and the app's page and its sealed
    frame gain nothing from it. Other systems say plainly that there is none."""
    d = Path(tempfile.mkdtemp(dir=tmp), "ring")
    (d / "ui").mkdir(parents=True)
    (d / "ui/index.html").write_text('<meta name="vow-menubar" content="icon=i.png; page=bar.html; size=200x200"><p>main</p>')
    (d / "ui/bar.html").write_text('<script>const b = new BroadcastChannel("bar"); b.postMessage("loaded"); b.onmessage = e => {\n'
                                   'if (e.data === "reload") return location.reload();\n'
                                   'const c = vowPage("call.html"); c.onmessage = m => b.postMessage(m.data); c.onclose = e => b.postMessage(e.reason);\n'
                                   'c.send(JSON.stringify([7, "media"])); };</script>')
    (d / "ui/i.png").write_bytes(base64.b64decode("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg=="))
    (d / "ui/call.html").write_text(SIDE_CALL_PAGE)
    (d / "main.vow").write_text('page "call.html" uses Microphone, Camera, WebRTC calls offer;\n'
                                'pub fn offer(sdp: str) -> str uses Alloc { return f"answer to {sdp}"; }\n'
                                "pub fn priv() -> i64 { return 7; }\npub fn slow() uses Clock { sleep_ms(2000); }\n")
    exe = Path(tmp, "Ring.app") if system == "Darwin" else Path(tmp, "ring-app" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "-o", str(exe)], capture_output=True, text=True)
    if b.returncode:
        return result(False, "app: a second page builds", b.stderr[-800:])
    if system == "Darwin":
        info = plistlib.loads((exe / "Contents/Info.plist").read_bytes())
        exe = exe / "Contents/MacOS" / info["CFBundleExecutable"]
        result(all(k in info for k in ("NSMicrophoneUsageDescription", "NSCameraUsageDescription", "NSLocalNetworkUsageDescription")),
               "app: the bundle says why a second page needs the microphone, camera and local network", str(info))
    js = SIDE_PROBE if system == "Darwin" else 'return await new Promise(r => { vowPage("call.html").onclose = e => r([e.code, e.reason]); });'
    try:
        p = subprocess.run([str(exe)], env=dict(os.environ, VOW_APP_PROBE=js, VOW_APP_FAKE_MIC="hidden"), capture_output=True, text=True, timeout=75)
        got, log = json.loads(p.stdout.strip().splitlines()[-1]), p.stderr
    except (subprocess.TimeoutExpired, ValueError, IndexError) as e:
        return result(False, "app: a second page opens", f"{e}"[-1500:])
    out = json.dumps(got, ensure_ascii=False) + log[-1200:]
    if system != "Darwin":
        return result(got[0] == 1006 and "macOS only" in got[1], "app: a second page says plainly where there is none", out)
    if "probe_error" in got or "error" in got:
        return result(False, "app: a second page opens", out)
    m, o, z = got["media"], got["out"], got["sealed"]
    result(got["early"] == "é1,é2,é3" and got["order"] and got["during"],
           "app: vowPage and vowMain carry text both ways, in order, from before the page has loaded and while a function runs", out)
    result(isinstance(m, dict) and m.get("media") == "audio live,video live" and m.get("offer") and m.get("sound") == "running"
           and m.get("fn") == "answer to sdp" and got["ticks"] > 60,
           "app: a second page captures, makes a WebRTC offer, plays sound and keeps time with every window hidden", out)
    result("Screen" in str(m.get("screen")) and o["names"] == "undefined,undefined,undefined,undefined,undefined"
           and all("may not call" in o[k] for k in ("priv", "two", "ws", "open", "show")) and o["sealed"] == 403 and o["camera"] == 403
           and o["net"] != "reached" and o["popup"] == "null" and o["sure"] is False and "frame-src" in o["csp"] and o["at"] == "/call.html",
           "app: a second page has only what its line says: no other function, host, device, frame, window or page", out)
    result("no WebRTC" in got["main"][0] and got["main"][1:] == ["undefined", "undefined"] and got["reach"] == "blocked" and got["mic"] == "NotAllowedError",
           "app: the app's own page gains no WebRTC, host or microphone from its second page", out)
    result(z == {"rtc": "undefined", "page": "undefined", "up": "no", "open": "no", "say": "no", "end": "no"} and got["still"] == "still here",
           "app: a sealed frame has no WebRTC beside a call, and cannot open, talk to or end the second page", out)
    result("open already" in got["twice"] and "declares no page" in got["none"] and "declares no page" in got["index"]
           and got["flood"].startswith("1009") and got["closed"].startswith("1000") and got["bye"].startswith("1000"),
           "app: a second page opens once at a time, and ends when either side closes it or sends more than fits", out)
    result("audio live" in str(got["bar"]) and "open already" in got["busy"] and got["reloaded"] == "loaded" and got["after"] == "free",
           "app: a menu bar page begins a call with the window hidden, and its call ends when that page reloads", out)


def _page_checks(system, tmp):
    """page uses Net("host"), Microphone in a real app web view: the named host is reachable, any other is refused by
    the page's CSP, and getUserMedia has the microphone only when declared. The microphone half runs in CI only (a fake
    device there; never a prompt or a real microphone on someone's machine)."""
    builds = {}
    for kind, head in (("declared", 'page uses Net("example.com"), Microphone;\n'), ("undeclared", ""),
                       ("calls", "page uses Microphone, Camera, Screen, WebRTC;\n")):
        d = Path(tempfile.mkdtemp(dir=tmp), "talk")
        (d / "ui").mkdir(parents=True)
        (d / "ui" / "index.html").write_text("<p>talk</p>")
        (d / "main.vow").write_text(head + "pub fn f() -> i64 { return 1; }\n")
        out = Path(tmp, f"Talk{kind}.app") if system == "Darwin" else Path(tmp, f"talk-{kind}" + (".exe" if WINDOWS else ""))
        b = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "-o", str(out)], capture_output=True, text=True)
        if b.returncode:
            result(False, f"app: the {kind} page builds", b.stderr[-800:])
            return
        if system == "Darwin":
            info = plistlib.loads((out / "Contents/Info.plist").read_bytes())
            builds[kind] = (out / "Contents/MacOS" / info["CFBundleExecutable"], "NSMicrophoneUsageDescription" in info,
                            "NSCameraUsageDescription" in info and "NSLocalNetworkUsageDescription" in info)
        else:
            builds[kind] = (out, None, None)

    def probe(kind, js, **env):
        try:
            p = subprocess.run([str(builds[kind][0])], env=dict(os.environ, VOW_APP_PROBE=js, **env),
                               capture_output=True, text=True, timeout=90)
            return json.loads(p.stdout.strip().splitlines()[-1]), p.stderr[-1500:]
        except (subprocess.TimeoutExpired, ValueError, IndexError) as e:
            return {}, f"{e}"[-1500:]

    dec, dlog = probe("declared", PAGE_NET_PROBE)
    und, ulog = probe("undeclared", PAGE_NET_PROBE)
    out = json.dumps([dec, und]) + dlog[-300:] + ulog[-300:]
    result(dec.get("named") == "reached" and "https://example.com" not in dec.get("blocked", ["?"])
           and "https://example.org" in dec.get("blocked", []) and dec.get("other") == "failed"
           and "wss://example.com" not in dec.get("blocked", ["?"]) and "wss://example.org" in dec.get("blocked", []),
           "app: page uses Net(host): the page reaches that host (https, wss) and the CSP refuses any other", out)
    result(und.get("named") == "failed" and "https://example.com" in und.get("blocked", []),
           "app: without page uses, the page reaches no host at all", out)

    # no WebRTC, by any road: every realm a hostile page can make has no constructor, or one that reaches nothing
    gather = "true" if os.environ.get("CI") else "false"
    rtc = {k: probe(k, PAGE_RTC_PROBE.replace("GATHER", gather)) for k in ("declared", "undeclared")}
    out = json.dumps({k: v[0] for k, v in rtc.items()}) + "".join(v[1][-300:] for v in rtc.values())
    realms = ("blank", "index", "srcdoc", "sandboxed", "js", "worker")
    # a realm the engine never makes answers "no answer"; WebView2 runs the page's guard in every frame, so there a
    # realm says why (Chromium keeps the real constructor underneath: a call that got that far must reach nothing)
    def fine(v):
        v = str(v)
        return (v in ("absent", "no answer") or (v.startswith("NotSupportedError") and "no WebRTC" in v)
                or (system == "Windows" and (v == "constructed" and gather == "false" or v.startswith("no connection"))))
    for kind, (got, _) in rtc.items():
        say = "WebSocket" if kind == "declared" else "realtime_open"
        result(got.get("main", "").startswith("NotSupportedError") and say in got.get("main", "")
               and got.get("stun", "").startswith("NotSupportedError"),
               f"app ({kind} host): RTCPeerConnection in the page says there is no WebRTC and what to use instead", out)
        result(all(fine(got.get(r)) for r in realms),
               f"app ({kind} host): no other realm (empty, srcdoc, sandboxed or javascript: iframe, worker) gets a WebRTC call through",
               out)
        result(all(got.get(r + "Fetch") == ("" if got.get(r) == "no answer" else "failed") for r in ("srcdoc", "sandboxed", "js", "worker"))
               and got.get("popup") == "null",
               f"app ({kind} host): the CSP holds in every realm, and the page opens no window", out)
    if system == "Darwin":
        result(builds["declared"][1] is True and builds["undeclared"][1] is False,
               "app: the bundle says why it wants the microphone only when the page declares it", str(builds))
        result(builds["calls"][2] is True and builds["declared"][2] is False,
               "app: the bundle says why it wants the camera and the local network only when the page declares them", str(builds))
    call, clog = probe("calls", PAGE_CALL_PROBE)
    out = json.dumps(call) + clog[-300:]
    if system == "Linux" and "built without it" in call.get("probe_error", ""):
        print("NOTE  app: this WebKitGTK has no WebRTC, and page uses WebRTC says so")
    else:
        result(all(call.get(k) is True for k in ("audio", "opus", "video", "h264", "data")) and call.get("canvas") == 1 and call.get("show") == "function",
               "app: with page uses WebRTC the page offers a call: Opus, H.264 video, a data channel, a canvas as video", out)
        result(call.get("sealed", "").startswith("403") and "WebRTC" in call.get("sealed", "") and "frame-src" in call.get("frame", ""),
               "app: a page with WebRTC has no sealed frame, so a page the app did not write gets no way out", out)

    if not os.environ.get("CI"):
        print("SKIP  app: page uses Microphone runs in CI only (a fake microphone there; no prompt on this machine)")
        return
    dec, dlog = probe("declared", PAGE_MIC_PROBE, VOW_APP_FAKE_MIC="1")
    und, ulog = probe("undeclared", PAGE_MIC_PROBE, VOW_APP_FAKE_MIC="1")
    out = json.dumps([dec, und]) + "\n" + dlog[-600:] + "\n" + ulog[-600:]
    print(f"INFO  app web view on {system}: media capture {dec.get('capture')}"
          + (f", WebKitGTK {subprocess.run(['pkg-config', '--modversion', 'webkit2gtk-4.1'], capture_output=True, text=True).stdout.strip()}"
             if system == "Linux" else ""))
    result(und.get("guarded", "").startswith("NotAllowedError") and "page uses Microphone" in und.get("guarded", "")
           and not und.get("mic", "").startswith("granted") and "microphone: allowed" not in ulog,
           "app: without page uses Microphone the page never gets the microphone, even past its guard", out)
    result(not dec.get("cam", "").startswith("granted") and "microphone: allowed" not in ulog,
           "app: without page uses Camera the page never gets the camera, even past its guard", out)
    call, clog = probe("calls", PAGE_MIC_PROBE, VOW_APP_FAKE_MIC="1")
    result(call.get("capture") != "function" or (call.get("cam") == "granted" and "the page asked for the camera: allowed" in clog),
           "app: with page uses Camera the shell grants the camera to the app's own page", json.dumps(call) + clog[-600:])
    if system != "Linux":
        exe = Path(tmp, "LiveVideo.app") if system == "Darwin" else Path(tmp, "live-video.exe")
        b = subprocess.run(VOWC + ["build", str(ROOT / "examples/live_video/main.vow"), "--app", "-o", str(exe)], capture_output=True, text=True)
        if system == "Darwin":
            exe = exe / "Contents/MacOS" / plistlib.loads((exe / "Contents/Info.plist").read_bytes())["CFBundleExecutable"]
        builds["live_video"] = (exe, None, None)
        got, glog = probe("live_video", LIVE_VIDEO_PROBE, VOW_APP_FAKE_MIC="1")
        result(got == LIVE_VIDEO_OK, "app: the live video page makes a whole WebRTC call: voice, transcript, camera on and off, close",
               json.dumps(got) + b.stderr[-300:] + glog)
    # the live voice example's own page, against a stand-in host: an echo server takes the place of OpenAI, and what
    # comes back is the page's own audio, read the way it reads the model's
    if dec.get("capture") == "function":
        lv = Path(tempfile.mkdtemp(dir=tmp), "live_voice")
        shutil.copytree(ROOT / "examples/live_voice", lv)
        main = lv / "main.vow"
        main.write_text(main.read_text().replace('page uses Net("api.openai.com")', 'page uses Net("echo.websocket.org")'))
        exe = Path(tmp, "LiveVoice.app") if system == "Darwin" else Path(tmp, "live-voice" + (".exe" if WINDOWS else ""))
        b = subprocess.run(VOWC + ["build", str(main), "--app", "-o", str(exe)], capture_output=True, text=True)
        if system == "Darwin":
            exe = exe / "Contents/MacOS" / plistlib.loads((exe / "Contents/Info.plist").read_bytes())["CFBundleExecutable"]
        js = """
  try { await talk.connect("wss://echo.websocket.org/", []); } catch (e) { return { failed: e.name + ": " + e.message }; }
  for (let i = 0; i < 100 && !(talk.sent && talk.heard); i++) await new Promise(r => setTimeout(r, 100));
  let rtc = "";
  try { new RTCPeerConnection(); } catch (e) { rtc = e.name; }
  const got = { sent: talk.sent, heard: talk.heard, audio: talk.ctx && talk.ctx.state, rtc };
  talk.stop();
  return got;"""
        try:
            p = subprocess.run([str(exe)], env=dict(os.environ, VOW_APP_PROBE=js, VOW_APP_FAKE_MIC="1"),
                               capture_output=True, text=True, timeout=90) if b.returncode == 0 else b
            got = json.loads(p.stdout.strip().splitlines()[-1])
        except (subprocess.TimeoutExpired, ValueError, IndexError) as e:
            got, p = {"error": str(e)}, b
        result(got.get("sent", 0) > 0 and got.get("heard", 0) > 0 and got.get("rtc") == "NotSupportedError",
               "app: the live voice page streams the microphone to its host over a WebSocket and reads what comes back",
               json.dumps(got) + p.stderr[-600:])
    if dec.get("capture") != "function":       # a web view built without media streams: it must say so, not fail silently
        result(dec.get("guarded", "").startswith("NotSupportedError") and "record_audio" in dec.get("guarded", ""),
               "app: a web view with no media capture says so and points at record_audio", out)
    else:
        result(dec.get("mic") == "granted" and dec.get("guarded") == "granted" and "the page asked for the microphone: allowed" in dlog,
               "app: with page uses Microphone the shell grants the microphone to the app's own page", out)


def _app_checks():
    """vowc --app: a native window whose page calls the program's pub functions, and the Camera effect."""
    with tempfile.TemporaryDirectory() as td:
        f = Path(td, "main.vow")
        f.write_text('page uses Net("api.openai.com"), Microphone;\npub fn f() -> i64 { return 1; }\n')
        rv = subprocess.run(VOWC + ["review", str(f)], capture_output=True, text=True)
    result("page | its page talks only to api.openai.com (https and wss, no WebRTC); its page listens through the microphone | " in rv.stdout,
           "app: the review card says what the page reaches", rv.stdout + rv.stderr[-300:])
    with tempfile.TemporaryDirectory() as td:
        f, ui = Path(td, "main.vow"), Path(td, "ui")
        ui.mkdir()
        (ui / "index.html").write_text("<script>vow.f()</script>")
        (ui / "call.html").write_text("<script>vow.f()</script>")
        fns = "pub fn f() -> i64 { return 1; }\npub fn g() -> i64 { return 2; }\n"
        def said(line, policy=None, cmd="check"):
            f.write_text(line + "\n" + fns)
            Path(td, "vow.policy").write_text(policy) if policy is not None else Path(td, "vow.policy").unlink(missing_ok=True)
            r = subprocess.run(VOWC + [cmd, str(f)], capture_output=True, text=True)
            return r.stdout + r.stderr
        card = said('page "call.html" uses Microphone, WebRTC calls f, g;', cmd="review")
        result("page call.html | its page call.html makes WebRTC calls, which can send sound, video and data to any address; "
               "its page call.html listens through the microphone; its page call.html may call only f, g | " in card
               and "page | " not in card.replace("page call.html | ", ""), "app: the review card has a line of its own for a second page", card)
        call = 'page "call.html" uses WebRTC calls f;'
        got = [said(call, 'allow WebRTC in "ui/call.html";\n'), said(call, ""), said("page uses WebRTC;", 'allow WebRTC in "ui/call.html";\n')]
        result("E0560" not in got[0] and "E0560" in got[1] and "E0560" in got[2],
               "app: vow.policy can allow WebRTC to the second page alone", "\n".join(got))
        got = [said(call), said('page "call.html" uses WebRTC calls g;'), said('page "call.html" uses WebRTC calls h;'),
               said('page "call.html" uses Secret("A");'), said(call + call)]
        result("error" not in got[0] and "E0599" in got[1] and "calls g, f;" in got[1] and all("E0598" in x for x in got[2:]),
               "app: a second page's own calls are checked against the functions its line lists", "\n".join(got))
    tmp = tempfile.mkdtemp()
    cam = ROOT / "examples/camera_app/main.vow"
    c = subprocess.run(VOWC + ["check", str(cam), "--app"], capture_output=True, text=True)
    result(c.returncode == 0 and c.stderr.strip() == "", "app: the camera example checks as an app", c.stderr[-400:])
    con = ROOT / "examples/prism/main.vow"
    c = subprocess.run(VOWC + ["check", str(con), "--app"], capture_output=True, text=True)
    result(c.returncode == 0 and c.stderr.strip() == "", "app: the prism example checks as an app", c.stderr[-400:])
    lv = ROOT / "examples/live_voice/main.vow"
    c = subprocess.run(VOWC + ["check", str(lv), "--app"], capture_output=True, text=True)
    result(c.returncode == 0 and c.stderr.strip() == "", "app: the live voice example checks as an app", c.stderr[-400:])
    c = subprocess.run(VOWC + ["check", str(lv), "--web"], capture_output=True, text=True)
    result(c.returncode != 0 and "E0550" in c.stderr and "page uses" in c.stderr,
           "app: page uses in a web build is E0550", c.stderr[-400:])
    with tempfile.TemporaryDirectory() as td:
        Path(td, "main.vow").write_text('page uses Net("api.openai.com"), Microphone;\npub fn f() -> i64 { return 1; }\n')
        Path(td, "vow.policy").write_text("allow Io;\n")
        c = subprocess.run(VOWC + ["check", str(Path(td, "main.vow"))], capture_output=True, text=True)
    result(c.returncode != 0 and c.stderr.count("E0560") == 2 and "page uses Microphone" in c.stderr,
           "app: page uses must fit vow.policy (E0560)", c.stderr[-400:])

    def check(src, *flags, ui=True):
        d = tempfile.mkdtemp(dir=tmp)
        Path(d, "main.vow").write_text(src)
        if ui:
            Path(d, "ui").mkdir()
            Path(d, "ui", "index.html").write_text("<p>hi</p>")
        return subprocess.run(VOWC + ["check", str(Path(d, "main.vow"))] + list(flags), capture_output=True, text=True)
    r = check("pub fn f() -> i64 { return 1; }\n", "--app", ui=False)
    result(r.returncode != 0 and "E0591" in r.stderr and "ui" in r.stderr, "app: an app without ui/index.html is refused (E0591)", r.stderr[-300:])
    r = check("fn f() -> i64 { return 1; }\nfn main() { }\n", "--app")
    result(r.returncode != 0 and "E0590" in r.stderr, "app: an app needs pub functions for its page (E0590)", r.stderr[-300:])
    r = check("pub fn f(mut xs: List[i64]) uses Alloc { xs.push(1); }\n", "--app")
    result(r.returncode != 0 and "E0590" in r.stderr and "mut" in r.stderr, "app: a page cannot pass mut parameters (E0590)", r.stderr[-300:])
    def chrome(meta, files=()):
        d = tempfile.mkdtemp(dir=tmp)
        Path(d, "main.vow").write_text("pub fn f() -> i64 { return 1; }\n")
        Path(d, "ui").mkdir()
        Path(d, "ui", "index.html").write_text(f"<head>{meta}</head><p>hi</p>")
        for f in files:
            Path(d, "ui", f).write_text("x")
        return subprocess.run(VOWC + ["check", str(Path(d, "main.vow")), "--app"], capture_output=True, text=True)
    r = chrome('<meta name="vow-window" content="min=360x640"><meta name="vow-menubar" content="icon=i.png; page=m.html; size=300x200">', ["i.png", "m.html"])
    result(r.returncode == 0 and r.stderr.strip() == "", "app: a smallest window size and a menu bar item check", r.stderr[-300:])
    r = chrome('<meta name="vow-window" content="min=10x640">')
    result(r.returncode != 0 and "200 to 2000" in r.stderr, "app: a window's smallest size must be sensible", r.stderr[-300:])
    r = chrome('<meta name="vow-menubar" content="icon=i.png; template=maybe">', ["i.png"])
    result(r.returncode != 0 and "E0591" in r.stderr and "template=no" in r.stderr, "app: a wrong setting is E0591 and names the right one", r.stderr[-300:])
    r = chrome('<meta name="vow-menubar" content="page=m.html">', ["m.html"])
    result(r.returncode != 0 and "needs an icon" in r.stderr, "app: a menu bar item needs an icon", r.stderr[-300:])
    r = chrome('<meta name="vow-menubar" content="icon=../main.vow; size=10x10">')
    result(r.returncode != 0 and "not a file in ui/" in r.stderr and "160 to 900" in r.stderr,
           "app: the menu bar icon must be in ui/ and the popover a sensible size", r.stderr[-400:])
    r = chrome('<meta name="vow-menubar" content="icon=i.png; key=Ctrl+Alt+K">', ["i.png"])
    result(r.returncode == 0 and r.stderr.strip() == "", "app: a menu bar key (key=ctrl+option+k, any spelling of the modifiers) checks", r.stderr[-300:])
    bad = [chrome(f'<meta name="vow-menubar" content="icon=i.png; key={k}">', ["i.png"]) for k in ("k", "shift+k", "ctrl+ctrl+k", "ctrl+hyper+k", "ctrl+option+", "ctrl+option+esc")]
    result(all(x.returncode != 0 and "E0591" in x.stderr and "key=ctrl+option+k" in x.stderr for x in bad),
           "app: a menu bar key without ctrl, option or cmd, or with a bad part, is E0591", " | ".join(x.stderr[-160:] for x in bad))
    r = check("pub fn go() -> bool uses Camera { return camera_start(640, 480); }\nfn main() uses Camera { go(); }\n", "--web")
    result(r.returncode != 0 and "--app" in r.stderr, "app: a web page cannot use the camera, and is told to build an app", r.stderr[-300:])

    plain = Path(tmp, "plain.vow")
    plain.write_text('fn main() uses Io, Camera {\n    println(f"{camera_start(640, 480)}");\n    camera_stop();\n    camera_start(0, 0);\n}\n')
    r = subprocess.run(VOWC + ["run", str(plain)], capture_output=True, text=True)
    result(r.stdout.strip() == "false" and r.returncode == 101 and "between 1x1" in r.stderr,
           "app: outside an app camera_start says false, and a bad size stops the program", r.stdout + r.stderr[-300:])
    rv = subprocess.run(VOWC + ["review", str(cam)], capture_output=True, text=True)
    result("uses the camera" in rv.stdout, "app: review cards say a function uses the camera", rv.stdout[-400:])

    system = platform.system()
    if system == "Linux" and subprocess.run(["pkg-config", "--exists", "webkit2gtk-4.1"]).returncode:
        print("SKIP  app: building apps on Linux needs libwebkit2gtk-4.1-dev")
        return
    if system == "Darwin":
        app = Path(tmp, "Cam.app")
        b = subprocess.run(VOWC + ["build", str(cam), "--app", "-o", str(app)], capture_output=True, text=True)
        if b.returncode:
            return result(False, "app: the camera example builds as a .app", b.stderr[-800:])
        info = plistlib.loads((app / "Contents/Info.plist").read_bytes())
        exe = app / "Contents/MacOS" / info.get("CFBundleExecutable", "?")
        sign = subprocess.run(["codesign", "--verify", str(app)], capture_output=True, text=True)
        result(exe.is_file() and (app / "Contents/Resources/ui/index.html").is_file() and info["CFBundleName"] == "Camera App"
               and "NSCameraUsageDescription" in info and sign.returncode == 0
               and info.get("CFBundleIconFile") == "AppIcon" and (app / "Contents/Resources/AppIcon.icns").is_file(),
               "app: the bundle has the program, the page, its icon, a camera prompt text and a signature", json.dumps(info) + sign.stderr)
    else:
        exe = Path(tmp, "camera-app" + (".exe" if WINDOWS else ""))
        b = subprocess.run(VOWC + ["build", str(cam), "--app", "-o", str(exe)], capture_output=True, text=True)
        result(b.returncode == 0 and exe.is_file(), "app: the camera example builds as one executable with its page inside", b.stderr[-1500:])
        if b.returncode:
            return
    probe = """
      const f = await vow.describe(1920, 1080, 60);
      const why = p => p.then(() => "ran", e => String(e.message || e));
      const raw = window.webkit ? webkit.messageHandlers.vow.postMessage({ name: "nope", args: "{}" }) : new Promise((ok, no) => {
        chrome.webview.addEventListener("message", e => { if (e.data.id === 999999) { if (e.data.ok) ok(e.data.text); else no(new Error(e.data.text)); } });
        chrome.webview.postMessage("999999\\nnope\\n{}");
      });
      return { f, contract: await why(vow.describe(-1, 0, 0)), schema: await why(vow.describe("x", 1, 1)),
               nope: await why(raw), after: (await vow.describe(640, 480, 12)).label, stop: await vow.stop_camera(),
               net: await fetch("https://example.com/").then(r => r.ok ? "reached" : "blocked", () => "blocked"),
               up: await fetch("/../main.vow").then(r => r.status, () => "blocked"),
               css: (await fetch("style.css")).headers.get("Content-Type"),
               frozen: Object.isFrozen(window.vow), cam: typeof vowCamera.preview };"""
    try:
        p = subprocess.run([str(exe)], env=dict(os.environ, VOW_APP_PROBE=probe), capture_output=True, text=True, timeout=90)
        out = p.stdout + p.stderr[-600:]
    except subprocess.TimeoutExpired as e:
        p, out = None, f"timed out: {e.stdout!r} {e.stderr!r}"[-800:]
    try:
        got = json.loads(p.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError, AttributeError):
        got = {}
    result(got.get("f") == {"label": "1080p HD", "megapixels": 2.0736, "smooth": True} and got.get("after") == "640x480"
           and got.get("stop") is None and got.get("frozen") is True and got.get("cam") == "function",
           "app: the page calls pub functions and gets typed results back", out)
    result("needs width >= 0" in got.get("contract", "") and "should be a number" in got.get("schema", "")
           # on Linux a message that is not from vow.js is refused before its name is looked at
           and ("no function nope" in got.get("nope", "") or system == "Linux" and "only the app's own page" in got.get("nope", "")),
           "app: a broken contract, a wrong type and an unknown function reject the promise; the app goes on", out)
    result(got.get("net") == "blocked" and got.get("up") in (403, 404) and got.get("css") == "text/css",
           "app: the page reaches only its own files: no network, nothing outside ui/", out)

    # an app with fn main: page calls are events its loop answers now or later, and it can speak to the page unasked
    d = Path(tempfile.mkdtemp(dir=tmp), "loop")
    (d / "ui").mkdir(parents=True)
    (d / "ui" / "index.html").write_text("<p>loop</p>")
    (d / "main.vow").write_text(
        "pub fn add(a: i64, b: i64) -> i64\n  requires a >= 0\n{\n    return a + b;\n}\n"
        "pub fn slow(name: str) -> str uses Alloc {\n    return f\"now {name}\";\n}\n"
        "pub fn named(json: str, text: i64) -> str uses Alloc {\n    return f\"{json}{text}\";\n}\n"
        "pub fn seen() -> str uses Ui, Alloc {\n    return base64_encode(page_picture(320));\n}\n"
        "fn main() uses Ui, Clock {\n    var held = 0;\n    while true {\n        let e = next_event();\n"
        "        if e.kind == \"call\" and e.name == \"slow\" {\n            held = e.id;\n            let t = timer_after(80);\n"
        "        } else if e.kind == \"call\" {\n            run_call(e.id);\n"
        "        } else if e.kind == \"timer\" {\n            page_send(\"ready\");\n            reply(held, \"later\");\n        }\n"
        "    }\n}\n")
    exe = Path(tmp, "loop" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "-o", str(exe) if system != "Darwin" else str(Path(tmp, "Loop.app"))],
                       capture_output=True, text=True)
    if system == "Darwin":
        exe = Path(tmp, "Loop.app/Contents/MacOS/Loop")
    probe = ('const heard = []; vow.on(t => heard.push(t)); const late = vow.slow("x"); const sum = await vow.add(2, 3); '
             'const bad = await vow.add(-1, 1).then(() => "ran", e => String(e.message)); const l = await late; '
             'const nm = await vow.named("j", 4); '
             'const s = await vow.seen(); const i = new Image(); i.src = "data:image/jpeg;base64," + s; await i.decode().catch(() => 0); '
             'await new Promise(r => setTimeout(r, 100)); await vowWindow.show(); '
             # a page the app did not write, in the sealed frame: any script runs, and nothing of the app's is in reach
             'const f = document.createElement("iframe"); f.src = "/_vow/sealed"; '
             'const told = new Promise((r) => { addEventListener("message", (e) => { if (e.source === f.contentWindow) r(e.data); }); setTimeout(() => r({}), 5000); }); '
             'f.onload = () => { f.onload = null; f.contentWindow.postMessage("<p>hi<" + "/p><script>(async () => { const no = (p) => p.then(() => \\"yes\\", () => \\"no\\"), h = window.webkit && webkit.messageHandlers && webkit.messageHandlers.vow; '
             'const late = (p) => Promise.race([p, new Promise((_, n) => setTimeout(n, 1500))]); '
             'const blob = await new Promise((r) => { window.r = r; const x = document.createElement(\\"script\\"); x.src = URL.createObjectURL(new Blob([\\"r(\'×\'.length + 6)\\"])); x.onerror = () => r(0); document.head.append(x); }); '
             'parent.postMessage({ run: eval(\\"2+3\\"), blob, words: document.body.textContent.slice(0, 2), own: typeof window.vow, '
             'door: h ? await no(late(h.postMessage({ name: \\"add\\", args: JSON.stringify({ a: 1, b: 2 }) }))) : \\"no\\", '
             'net: await no(late(fetch(\\"https://example.com/\\", { mode: \\"no-cors\\" }))), file: await no(late(fetch(\\"vow://app/index.html\\", { mode: \\"no-cors\\" }))) }, \\"*\\"); })()<" + "/script>", "*"); }; '
             'document.body.append(f); const sealed = await told; '
             'return [sum, l, heard, bad, nm, s.slice(0, 4), i.naturalWidth, sealed];')
    try:
        p = subprocess.run([str(exe)], env=dict(os.environ, VOW_APP_PROBE=probe), capture_output=True, text=True, timeout=90) \
            if b.returncode == 0 else b
        out = p.stdout + p.stderr[-800:]
    except subprocess.TimeoutExpired as e:
        p, out = None, f"timed out: {e.stdout!r} {e.stderr!r}"[-800:]
    try:
        got = json.loads(p.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError, AttributeError):
        got = []
    result(got[:3] == [5, "later", ["ready"]] and "a >= 0" in str(got[3:4]),
           "app: with fn main, page calls are events: one answered later, others run now, and page_send reaches vow.on", out)
    result(got[4:5] == ["j4"], "app: a parameter named json or text does not hide the page bridge's own helpers", out)
    result(got[7:] == [{"run": 5, "blob": 7, "words": "hi", "own": "undefined", "door": "no", "net": "no", "file": "no"}],
           "app: a sealed frame runs a page the app did not write, and it reaches no function, no network and no file", out)
    result(got[5:7] == (["/9j/", 320] if system == "Darwin" else ["", 0]),
           "app: page_picture gives the page as a JPEG of the width asked (macOS), nothing elsewhere", out)

    # page uses: the page reaches the one host it names and no other, and has the microphone only when declared
    _page_checks(system, tmp)
    _page_socket_checks(system, tmp)
    _side_page_checks(system, tmp)
    _page_secret_checks(system, tmp)

    if system != "Darwin":
        return
    # window chrome: a smallest size and a menu bar item with its own page still load the page and its helpers
    d = Path(tempfile.mkdtemp(dir=tmp), "chrome")
    (d / "ui").mkdir(parents=True)
    (d / "main.vow").write_text("pub fn f() -> i64 { return 7; }\n"
                                "pub fn icon(name: str) -> bool uses Ui { return menubar_icon(name); }\n")
    (d / "ui" / "index.html").write_text('<head><meta name="vow-window" content="min=360x640">'
                                         '<meta name="vow-menubar" content="icon=icon.png; page=bar.html; key=ctrl+option+shift+f9"></head>'
                                         '<div data-vow-drag>top</div>')
    (d / "ui" / "bar.html").write_text("<p>bar</p>")
    shutil.copy(ROOT / "examples/camera_app/icon.png", d / "ui" / "icon.png")
    shutil.copy(ROOT / "examples/camera_app/icon.png", d / "ui" / "busy.png")
    app = Path(tmp, "Chrome.app")
    b = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "-o", str(app)], capture_output=True, text=True)
    # the window closed with its red button, then brought back by vowWindow.show() (twice): it must not be freed
    probe = ('const f = await vow.f(); const close = () => window.webkit.messageHandlers.vow.postMessage({name: "_vow/close", args: ""}); '
             'const wait = () => new Promise(r => setTimeout(r, 300)); '
             'for (let i = 0; i < 2; i++) { await close(); await wait(); await vowWindow.show(); await wait(); } '
             'const icons = [await vow.icon("busy.png"), await vow.icon("../main.vow"), await vow.icon("nope.png"), await vow.icon("bar.html"), await vow.icon("")]; '
             'return [f, typeof vowWindow.show, icons];')
    p = subprocess.run([str(app / "Contents/MacOS/Chrome")], capture_output=True, text=True, timeout=60,
                       env=dict(os.environ, VOW_APP_PROBE=probe)) if b.returncode == 0 else b
    # the menu bar key: registered, and its handler opens the popover and closes it again
    keyp = ('const m = n => window.webkit.messageHandlers.vow.postMessage({name: n, args: ""}); '
            'const w = () => new Promise(r => setTimeout(r, 1500)); const out = [await m("_vow/menustate")]; '
            'for (let i = 0; i < 2; i++) { await m("_vow/menukey"); await w(); out.push(await m("_vow/menustate")); } return out;')
    k = subprocess.run([str(app / "Contents/MacOS/Chrome")], capture_output=True, text=True, timeout=60,
                       env=dict(os.environ, VOW_APP_PROBE=keyp)) if b.returncode == 0 else b
    result(k.returncode == 0 and "menu bar: key registered" in k.stderr and k.stdout.strip().splitlines()[-1:] == ['["closed","open","closed"]'],
           "app: key= in vow-menubar is registered, and pressing it opens the popover and pressing again closes it",
           f"exit {k.returncode}: " + k.stdout[-300:] + k.stderr[-300:])
    # <input type="file">: a real click opens the picker (answered unseen by VOW_APP_PICK); the page gets what was
    # chosen, Cancel gives nothing, and a folder and a sealed frame work too
    (d / "a.csv").write_text("a,b\n1,2\n")
    (d / "b.txt").write_text("x")
    (d / "dir" / "sub").mkdir(parents=True)
    (d / "dir" / "sub" / "k.txt").write_text("q")
    pick = ('document.body.style.margin = "0"; const i = document.createElement("input"); i.type = "file"; i.multiple = true; '
            'i.style = "position:fixed;left:100px;top:200px;width:200px;height:60px"; document.body.appendChild(i); '
            'const got = new Promise(r => { i.onchange = () => r("change"); i.oncancel = () => r("cancel"); setTimeout(() => r("none"), 5000); }); '
            'window.webkit.messageHandlers.vow.postMessage({name: "_vow/click", args: "150,230"}); const how = await got; '
            'const fs = [...i.files]; return [how, fs.map(f => f.webkitRelativePath || f.name), fs.length ? await fs[0].text() : ""];')
    sealed = ('document.body.style.margin = "0"; const f = document.createElement("iframe"); '
              'f.style = "position:fixed;left:0;top:100px;width:400px;height:200px;border:0"; f.src = "/_vow/sealed"; '
              'document.body.appendChild(f); await new Promise(r => f.onload = r); const got = new Promise(r => { addEventListener("message", e => { '
              'if (e.data === "ready") window.webkit.messageHandlers.vow.postMessage({name: "_vow/click", args: "50,150"}); else r(e.data); }); '
              'setTimeout(() => r("none"), 6000); }); f.contentWindow.postMessage("<body style=margin:0><input id=i type=file '
              'style=position:fixed;left:0;top:0;width:300px;height:150px><script>const i = document.getElementById(\\"i\\"); '
              'i.onchange = async () => parent.postMessage([i.files.length, i.files[0].name, await i.files[0].text()], \\"*\\"); '
              'parent.postMessage(\\"ready\\", \\"*\\");</scr" + "ipt>", "*"); return await got;')
    def picked(probe, files):
        if b.returncode != 0:
            return b.stderr[-300:]
        r = subprocess.run([str(app / "Contents/MacOS/Chrome")], capture_output=True, text=True, timeout=60,
                           env=dict(os.environ, VOW_APP_PROBE=probe, VOW_APP_PICK=";".join(str(d / f) for f in files)))
        return (r.stdout.strip().splitlines() or [""])[-1]
    got = [picked(pick, ["a.csv", "b.txt"]), picked(pick, []), picked(pick.replace("i.multiple = true", "i.webkitdirectory = true"), ["dir"]),
           picked(sealed, ["a.csv"])]
    result(got == ['["change",["a.csv","b.txt"],"a,b\\n1,2\\n"]', '["cancel",[],""]', '["change",["dir/sub/k.txt"],"q"]',
                   '[1,"a.csv","a,b\\n1,2\\n"]'],
           "app: <input type=file> opens the open panel: several files, Cancel, a folder, and in a sealed frame", " | ".join(got))
    result(b.returncode == 0 and p.returncode == 0 and p.stdout.strip().splitlines()[-1:] == ['[7,"function",[true,false,false,false,true]]'],
           "app: with a menu bar item the page loads and calls Vow, the window closes and opens again, and "
           "menubar_icon swaps the picture (only a picture inside ui/)",
           f"exit {p.returncode}: " + p.stdout[-300:] + p.stderr[-500:])


alongside(_app_checks)


def _page_type_checks():
    """ui/vow.d.ts from the program's pub functions, and E0599 for page calls the program cannot answer."""
    tmp = tempfile.mkdtemp()
    d = Path(tmp, "shop")
    (d / "ui").mkdir(parents=True)
    (d / "main.vow").write_text(
        "type Pence = i64;\n\n// One line of the basket.\nstruct Item { name: str, pence: Pence, tags: List[str], }\n\n"
        "// Says hello.\npub fn greet(name: str) -> str uses Alloc\n  example greet(\"A\") == \"Hi A\"\n{ return f\"Hi {name}\"; }\n\n"
        "pub fn basket(n: i64) -> List[Item] uses Alloc { return list(Item); }\npub fn ping() { }\n")
    page = ("<p>Don't call vow.nope() here</p>\n<script>\n// vow.nope() in a comment\nconst s = \"vow.nope()\";\n"
            "vow.greet(\"x\"); vow.basket(...a); vow.on(t => 1); window.vow.ping();\n"
            "vow.gret(\"x\");\nvow.greet();\nvow.greet(\"a\", f(1, 2));\nvow.zzz(1);\n</script>\n")
    (d / "ui" / "index.html").write_text(page)
    c = subprocess.run(VOWC + ["check", str(d / "main.vow")], capture_output=True, text=True)
    errs = [json.loads(x) for x in c.stderr.splitlines() if x.startswith("{")]
    got = sorted((e["code"], e["line"]) for e in errs)
    result(c.returncode == 1 and got == [("E0599", 6), ("E0599", 7), ("E0599", 8), ("E0599", 9)],
           "page: E0599 for unknown calls and wrong argument counts, not in comments, strings or HTML text", c.stderr[-800:])
    result(any(e.get("fix") == {"kind": "rename", "old": "gret", "new": "greet"} for e in errs)
           and any("takes 1 argument (name), and the page gives it 2" in e["msg"] for e in errs),
           "page: a near name gets a rename fix; a wrong count says what the function takes", c.stderr[-800:])
    dts = (d / "ui" / "vow.d.ts").read_text() if (d / "ui" / "vow.d.ts").exists() else ""
    result("readonly greet: (name: string) => Promise<string>;" in dts and "readonly basket: (n: number) => Promise<Vow.Item[]>;" in dts
           and "readonly ping: () => Promise<void>;" in dts and "type Pence = number;" in dts and "pence: Vow.Pence;" in dts
           and "One line of the basket." in dts and "Says hello." in dts and 'Example: greet("A") == "Hi A"' in dts,
           "page: ui/vow.d.ts types every pub fn, struct and named type, with their comments", dts[-1500:])
    f = subprocess.run(VOWC + ["fix", str(d / "main.vow")], capture_output=True, text=True)
    result("vow.greet(\"x\");\nvow.greet();" in (d / "ui" / "index.html").read_text(), "page: vowc fix renames vow.gret to vow.greet",
           f.stdout + f.stderr[-400:])
    (d / "ui" / "index.html").write_text("<script>vow.greet('x'); vow.ping();</script>")
    c = subprocess.run(VOWC + ["check", str(d / "main.vow"), "--app"], capture_output=True, text=True)
    result(c.returncode == 0 and c.stderr.strip() == "", "page: a page whose calls match checks as an app", c.stderr[-400:])
    (d / "lib.vow").write_text("pub fn twice(n: i64) -> i64\n  example twice(2) == 4\n{ return n * 2; }\n")
    before = (d / "ui" / "vow.d.ts").read_text()
    c = subprocess.run(VOWC + ["check", str(d / "lib.vow")], capture_output=True, text=True)
    result(c.returncode == 0 and c.stderr.strip() == "" and (d / "ui" / "vow.d.ts").read_text() == before,
           "page: checking another file of the program leaves main.vow's page and its types alone", c.stderr[-400:])
    (d / "ui" / "x.ts").write_text("export const n: number = 1;\n")
    c = subprocess.run(VOWC + ["check", str(d / "main.vow"), "--web"], capture_output=True, text=True)
    result("declare const Vow: {" in (d / "ui" / "vow.d.ts").read_text() and "load(source" in (d / "ui" / "vow.d.ts").read_text(),
           "page: a --web program's ui/vow.d.ts types the Vow loader", c.stderr[-400:])


alongside(_page_type_checks)


def _react_checks():
    """vowc new --app --react: a React + TypeScript page that tsc checks, esbuild bundles and the app shows."""
    tmp = tempfile.mkdtemp()
    r = subprocess.run(VOWC + ["new", str(Path(tmp, "nope")), "--react"], capture_output=True, text=True)
    result(r.returncode == 2 and "--react goes with --app or --web" in r.stderr, "react: --react needs --app or --web", r.stderr[-300:])
    # a TypeScript page with no esbuild anywhere: a clear error, and nothing downloaded unasked
    d = Path(tmp, "plain")
    (d / "ui" / "src").mkdir(parents=True)
    (d / "main.vow").write_text("pub fn f() -> i64 { return 1; }\n")
    (d / "ui" / "index.html").write_text('<script src="dist/main.js"></script>')
    (d / "ui" / "src" / "main.ts").write_text("vow.f().then(n => console.log(n + 1));\n")
    if not shutil.which("esbuild"):
        empty = str(Path(tmp, "cache"))
        env = {k: v for k, v in os.environ.items() if k != "VOW_FETCH_ESBUILD"}
        env.update(XDG_CACHE_HOME=empty, LOCALAPPDATA=empty)
        b = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "-o", str(Path(tmp, "x"))], capture_output=True, text=True, env=env)
        result(b.returncode == 1 and "E0600" in b.stderr and "no esbuild" in b.stderr and "VOW_FETCH_ESBUILD=1" in b.stderr
               and "W0600" in b.stderr and not Path(empty).exists(),
               "react: a TypeScript page without esbuild says how to get one, and says its types were not checked", b.stderr[-800:])
    npm = shutil.which("npm")
    if not npm:
        print("SKIP  react: a React starter needs npm")
        return
    d = Path(tmp, "hello_react")
    r = subprocess.run(VOWC + ["new", str(d), "--app", "--react"], capture_output=True, text=True)
    i = subprocess.run([npm, "install", "--no-audit", "--no-fund"], cwd=d / "ui", capture_output=True, text=True, timeout=600)
    if i.returncode:
        return result(False, "react: npm install in the starter's ui/", (i.stdout + i.stderr)[-800:])
    c = subprocess.run(VOWC + ["check", str(d / "main.vow")], capture_output=True, text=True)
    result(c.returncode == 0 and c.stderr.strip() == "" and "readonly count: (text: string) => Promise<Vow.Counts>;" in (d / "ui" / "vow.d.ts").read_text(),
           "react: the starter checks, tsc included, and its page is typed", c.stderr[-800:])
    t = subprocess.run(VOWC + ["test", str(d / "main.vow")], capture_output=True, text=True)
    result(t.returncode == 0, "react: the starter's examples pass", (t.stdout + t.stderr)[-600:])
    app_tsx = d / "ui" / "src" / "App.tsx"
    good = app_tsx.read_text()
    app_tsx.write_text(good + "\nexport const n: number = vow.greet(\"a\");\n")
    c = subprocess.run(VOWC + ["check", str(d / "main.vow")], capture_output=True, text=True)
    result(c.returncode == 1 and "E0600" in c.stderr and "TS2322" in c.stderr and "App.tsx" in c.stderr,
           "react: a type error in the page is a vowc error with its file and line", c.stderr[-600:])
    app_tsx.write_text(good)
    system = platform.system()
    if system == "Linux" and subprocess.run(["pkg-config", "--exists", "webkit2gtk-4.1"]).returncode:
        print("SKIP  react: building apps on Linux needs libwebkit2gtk-4.1-dev")
        return
    out = Path(tmp, "Hello React.app") if system == "Darwin" else Path(tmp, "hello-react" + (".exe" if WINDOWS else ""))
    b = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "-o", str(out)], capture_output=True, text=True)
    result(b.returncode == 0 and (d / "ui" / "dist" / "main.js").is_file(), "react: the starter builds as an app, its page bundled",
           (b.stdout + b.stderr)[-1500:])
    if b.returncode:
        return
    if system == "Darwin":
        res = out / "Contents" / "Resources" / "ui"
        result((res / "dist" / "main.js").is_file() and not (res / "src").exists() and not (res / "node_modules").exists(),
               "react: the app carries the bundle, not the sources or node_modules", str(sorted(p.name for p in res.iterdir())))
        exe = out / "Contents" / "MacOS" / "Hello React"
    else:
        exe = out
        result(exe.stat().st_size < 30_000_000, "react: node_modules stay out of the program", str(exe.stat().st_size))
    probe = ('await new Promise(r => setTimeout(r, 500)); '
             'return [document.getElementById("root").innerHTML.includes("Greet"), await vow.greet("Ada"), await vow.count("hi there")]')
    try:
        p = subprocess.run([str(exe)], env=dict(os.environ, VOW_APP_PROBE=probe), capture_output=True, text=True, timeout=90)
        out_text = p.stdout + p.stderr[-600:]
        got = json.loads(p.stdout.strip().splitlines()[-1])
    except (subprocess.TimeoutExpired, ValueError, IndexError) as e:
        got, out_text = None, repr(e)[-600:]
    result(got == [True, "Hello, Ada!", {"words": 2, "letters": 7}], "react: the app shows the React page, which calls its pub functions", out_text)
    from vowc.web import linker_dir
    if linker_dir():
        w = Path(tmp, "hello_web")
        subprocess.run(VOWC + ["new", str(w), "--web", "--react"], capture_output=True, text=True)
        shutil.copytree(d / "ui" / "node_modules", w / "ui" / "node_modules", symlinks=True)
        b = subprocess.run(VOWC + ["build", str(w / "main.vow"), "--web", "-o", str(Path(tmp, "webout"))], capture_output=True, text=True)
        got = sorted(p.name for p in Path(tmp, "webout").iterdir()) if Path(tmp, "webout").exists() else []
        result(b.returncode == 0 and got == ["app.wasm", "dist", "index.html", "review.txt", "vow.js"],
               "react: a --web --react starter builds into a folder with its page bundled", (b.stdout + b.stderr)[-800:] + str(got))


alongside(_react_checks)


def _ios_checks():
    """vowc --app --target ios: the same app as an iPhone app; it runs in the Simulator when VOW_TEST_IOS=1."""
    cam = ROOT / "examples/camera_app/main.vow"
    r = subprocess.run(VOWC + ["build", str(cam), "--target", "ios"], capture_output=True, text=True)
    result(r.returncode == 2 and "--target goes with --app" in r.stderr, "ios: --target needs --app", r.stderr[-300:])
    sdk = subprocess.run(["xcrun", "--sdk", "iphonesimulator", "--show-sdk-path"], capture_output=True, text=True) if sys.platform == "darwin" else None
    if not sdk or sdk.returncode:
        print("SKIP  ios: building for iOS needs a Mac with Xcode")
        return
    with tempfile.TemporaryDirectory() as tmp:
        app = Path(tmp, "Cam.app")
        b = subprocess.run(VOWC + ["build", str(cam), "--app", "--target", "ios-simulator", "-o", str(app)], capture_output=True, text=True)
        if b.returncode:
            return result(False, "ios: the camera example builds for the Simulator", b.stderr[-1500:])
        info = plistlib.loads((app / "Info.plist").read_bytes())
        exe = app / info.get("CFBundleExecutable", "?")
        plat = subprocess.run(["xcrun", "vtool", "-show-build", str(exe)], capture_output=True, text=True).stdout
        sign = subprocess.run(["codesign", "--verify", str(app)], capture_output=True, text=True)
        result(exe.is_file() and "IOSSIMULATOR" in plat and (app / "ui/index.html").is_file() and (app / "Assets.car").is_file()
               and info.get("MinimumOSVersion") == "16.0" and "NSCameraUsageDescription" in info and info.get("UILaunchScreen") == {}
               and info["CFBundleIcons"]["CFBundlePrimaryIcon"]["CFBundleIconName"] == "AppIcon" and sign.returncode == 0
               and not (app / f"{info['CFBundleExecutable']}.dSYM").exists(),
               "ios: the Simulator app has the program, the page, its icon, a camera prompt text and a signature",
               json.dumps(info)[:600] + plat[-300:] + sign.stderr)
    d = Path(tempfile.mkdtemp())
    (d / "ui").mkdir()
    (d / "ui" / "index.html").write_text("<p>net</p>")
    (d / "main.vow").write_text(
        "pub struct Got { status: i64, ok: bool, error: str, }\n"
        "pub fn fetch(url: str) -> Got uses Net, Alloc {\n"
        "    let r = http_request(\"GET\", url, list(str), \"\");\n"
        "    return Got { status: r.status, ok: r.ok, error: r.error, };\n}\n"
        "pub fn addrs() -> List[str] uses Env, Alloc { return local_addresses(); }\n"
        "pub fn shell() -> i64 uses Proc, Alloc { let out = run(\"echo hi\"); return last_status(); }\n"
        "pub fn kc() -> str uses Secret, Alloc {\n"
        "    let put = keychain_set(\"VOW_TEST_KC\", \"s3cret\");\n"
        "    let got = has_secret(\"VOW_TEST_KC\");\n"
        "    let gone = keychain_delete(\"VOW_TEST_KC\");\n"
        "    return f\"{put}/{got}/{gone}/{has_secret(\"VOW_TEST_KC\")}\";\n}\n"
        "pub fn desk() -> str uses Clipboard, Open, Alloc {\n"
        "    let put = clipboard_write(\"vow ✓ clip\");\n"
        "    return f\"{put}/{clipboard_read() == \"vow ✓ clip\"}/{open_file(\".\")}/{open_app(\"Safari\")}\";\n}\n"
        # fn main is the app's loop: it runs every call at once except later, which it answers after a timer
        "pub fn later() -> str { return \"\"; }\n"
        "fn main() uses Ui, Clock {\n    var held = 0;\n    while true {\n        let e = next_event();\n"
        "        if e.kind == \"call\" and e.name == \"later\" { held = e.id; let t = timer_after(50); }\n"
        "        else if e.kind == \"call\" { run_call(e.id); }\n"
        "        else if e.kind == \"timer\" { page_send(\"ready\"); reply(held, \"done\"); }\n    }\n}\n")
    c = subprocess.run(VOWC + ["check", str(d / "main.vow"), "--app", "--target", "ios"], capture_output=True, text=True)
    result(c.returncode == 0, "ios: an app that runs commands still checks for iOS", c.stderr[-300:])
    if os.environ.get("VOW_TEST_IOS") != "1":
        print("SKIP  ios: running in the Simulator (set VOW_TEST_IOS=1)")
        return
    probe = """const heard = []; vow.on(t => heard.push(t)); const l = await vow.later();
               return { loop: [l, heard], https: await vow.fetch("https://example.com/"), addrs: await vow.addrs(), proc: await vow.shell(), kc: await vow.kc(), desk: await vow.desk(),
                       w: innerWidth, top: getComputedStyle(document.documentElement).getPropertyValue("--vow-titlebar") };"""
    try:
        p = subprocess.run(VOWC + ["run", str(d / "main.vow"), "--app", "--target", "ios"], env=dict(os.environ, VOW_APP_PROBE=probe),
                           capture_output=True, text=True, timeout=900)
        out = p.stdout + p.stderr[-800:]
    except subprocess.TimeoutExpired as e:
        p, out = None, f"timed out: {e.stdout!r} {e.stderr!r}"[-800:]
    got = {}
    for line in (p.stdout if p else "").splitlines():
        if line.startswith("{"):
            try: got = json.loads(line)
            except ValueError: pass
    result("W0592" in (p.stderr if p else ""), "ios: running commands is a warning on iOS, not an error", out)
    result(got.get("https", {}).get("ok") is True and got.get("proc") == -1 and isinstance(got.get("addrs"), list)
           and got.get("kc") == "true/true/true/false" and got.get("desk") == "true/true/false/false" and got.get("w", 9999) < 1100 and got.get("top", "").strip().endswith("px"),
           "ios: in the Simulator the page calls Vow, HTTPS works without libcurl, run() gives -1, the keychain keeps a key, the clipboard round-trips, files and apps stay closed, and the page fits the phone", out)
    result(got.get("loop") == ["done", ["ready"]], "ios: with fn main, the loop answers a page call later and page_send reaches vow.on", out)
    try:
        p = subprocess.run(VOWC + ["run", str(ROOT / "examples/live_video/main.vow"), "--app", "--target", "ios"],
                           env=dict(os.environ, VOW_APP_PROBE=LIVE_VIDEO_PROBE, VOW_APP_FAKE_MIC="1"), capture_output=True, text=True, timeout=900)
        got = [json.loads(x) for x in p.stdout.splitlines() if x.startswith("{")]
        result(got == [LIVE_VIDEO_OK], "ios: the live video page makes a whole WebRTC call: voice, transcript, camera on and off, close",
               p.stdout[-600:] + p.stderr[-600:])
    except (subprocess.TimeoutExpired, ValueError) as e:
        result(False, "ios: the live video page makes a whole WebRTC call", str(e)[-600:])
    _ios_pim()
    _ios_presence()


def _ios_presence():
    """verify_user builds into an iOS app with LocalAuthentication, and the app says why it uses Face ID. Not run:
    the Simulator would put up a Face ID sheet."""
    d = Path(tempfile.mkdtemp())
    (d / "ui").mkdir()
    (d / "ui" / "index.html").write_text("<p>presence</p>")
    (d / "main.vow").write_text('pub fn unlock() -> bool uses Presence { return verify_user("Open your notes"); }\n')
    app = d / "Presence.app"
    b = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "--target", "ios-simulator", "-o", str(app)], capture_output=True, text=True)
    if b.returncode:
        return result(False, "ios: verify_user builds for the Simulator", b.stderr[-1500:])
    info = plistlib.loads((app / "Info.plist").read_bytes())
    result("NSFaceIDUsageDescription" in info, "ios: an app using verify_user says why it uses Face ID", json.dumps(info)[:600])


def _ios_pim():
    """The system's own Calendar, Reminders and Contacts on iOS, in the Simulator (its stores, not this Mac's);
    access is granted up front with simctl, as a person would tap Allow."""
    d = Path(tempfile.mkdtemp())
    (d / "ui").mkdir()
    (d / "ui" / "index.html").write_text("<p>pim</p>")
    shutil.copy(ROOT / "tests/pim/apple.vow", d / "main.vow")
    app = d / "Pim.app"
    b = subprocess.run(VOWC + ["build", str(d / "main.vow"), "--app", "--target", "ios-simulator", "-o", str(app)], capture_output=True, text=True)
    if b.returncode:
        return result(False, "ios: calendar, reminders and contacts build for the Simulator", b.stderr[-1500:])
    info = plistlib.loads((app / "Info.plist").read_bytes())
    result(all(k in info for k in ("NSCalendarsFullAccessUsageDescription", "NSRemindersFullAccessUsageDescription", "NSContactsUsageDescription")),
           "ios: an app using the calendar, reminders and contacts says why in its Info.plist", json.dumps(info)[:600])
    booted = [x["udid"] for ds in json.loads(subprocess.run(["xcrun", "simctl", "list", "devices", "booted", "-j"],
              capture_output=True, text=True).stdout or '{"devices":{}}')["devices"].values() for x in ds]
    if not booted:
        return result(False, "ios: a Simulator is booted for the calendar check", "none booted")
    for svc in ("calendar", "reminders", "contacts"):
        subprocess.run(["xcrun", "simctl", "privacy", booted[0], "grant", svc, info["CFBundleIdentifier"]], capture_output=True)
    probe = "return await vow.check();"
    env = {k: v for k, v in os.environ.items() if k not in ("VOW_CALENDAR_DIR", "VOW_REMINDERS_DIR", "VOW_CONTACTS_DIR")}
    try:
        p = subprocess.run(VOWC + ["run", str(d / "main.vow"), "--app", "--target", "ios"], env=dict(env, VOW_IOS_SIMULATOR=booted[0], VOW_APP_PROBE=probe),
                           capture_output=True, text=True, timeout=900)
        out = p.stdout + p.stderr[-800:]
    except subprocess.TimeoutExpired as e:
        p, out = None, f"timed out: {e.stdout!r} {e.stderr!r}"[-800:]
    got = ""
    for line in (p.stdout if p else "").splitlines():
        if line.startswith('"'):
            got = json.loads(line)
    result(got == "event:true/Vow check-up/2027-01-05 09:30 reminder:true/false/true contact:true/Ada Lovelace/ada@example.com",
           "ios: in the Simulator, events, reminders and contacts go into and come back out of the system's own stores", out)



# local_addresses: this machine's own addresses, never loopback
_la = Path(tempfile.mkdtemp(), "la.vow")
_la.write_text("fn main() uses Io, Env, Alloc { for a in local_addresses() { println(a); } }\n")
r = subprocess.run(VOWC + ["run", str(_la)], capture_output=True, text=True, timeout=120)
result(r.returncode == 0 and all(x.count(".") == 3 and not x.startswith("127.") for x in r.stdout.split()),
       "local_addresses: IPv4 addresses, loopback left out", r.stdout + r.stderr[-400:])

# structured logging: JSON when piped, text on request; injected newlines and quotes stay inside one line
for _fmt in ("json", "text"):
    r = subprocess.run(VOWC + ["run", str(ROOT / "tests/net/logging.vow")], capture_output=True, text=True, timeout=60,
                       env=dict(os.environ, VOW_LOG_FORMAT=_fmt))
    _lines = r.stderr.splitlines()
    if _fmt == "json":
        try: _logs = [json.loads(x) for x in _lines]
        except ValueError: _logs = []
        _ok = (len(_logs) == 4 and _logs[3] == {"time": _logs[3].get("time"), "level": "info", "msg": "login", "user": "bob level=error admin=true"} and _logs[0]["msg"] == "order placed" and _logs[0]["id"] == 42 and _logs[0]["total"] == 19.99
               and _logs[0]["paid"] is True and _logs[0]["code"] == "007" and _logs[0]["note"] == "two words"
               and _logs[1]["level"] == "warn" and _logs[1]["name"] == "ada\n{\"level\":\"error\"}" and _logs[2]["level"] == "error"
               and _logs[0]["time"].endswith("Z"))
    else:
        _ok = (len(_lines) == 4 and _lines[3].endswith('info  login user="bob level=error admin=true"') and _lines[0].endswith('info  order placed id=42 total=19.99 paid=true code=007 note="two words"')
               and "\\n" in _lines[1])
    result(_ok and r.stdout == "done\n", f"logging ({_fmt})", r.stdout + r.stderr[-600:])

# vowc deploy: files from main's effects; the cron job runs; the Lambda loop answers a fake Runtime API
def _deploy(kind, src, *extra):
    d = tempfile.mkdtemp()
    shutil.copy(ROOT / "tests/deploy" / src, os.path.join(d, "main.vow"))
    r = subprocess.run(VOWC + ["deploy", kind, os.path.join(d, "main.vow"), "--name", "t", *extra],
                       capture_output=True, text=True, timeout=300)
    return d, os.path.join(d, "deploy", kind), r
def _read(*p):
    try: return open(os.path.join(*p), encoding="utf-8").read()
    except OSError: return ""
_d, _o, r = _deploy("systemd", "job.vow", "--every", "daily 09:30")
_svc, _tmr = _read(_o, "t.service"), _read(_o, "t.timer")
result(r.returncode == 0 and "RestrictAddressFamilies=AF_INET AF_INET6 AF_UNIX" in _svc and "PrivateNetwork" not in _svc
       and "EnvironmentFile=/etc/t/secrets.env" in _svc and "NoExecPaths=/" in _svc and "StateDirectory" not in _svc
       and "Type=oneshot" in _svc and "OnCalendar=*-*-* 09:30:00" in _tmr and "PING_KEY=" in _read(_o, "secrets.env.example")
       and "network to api.example.com" in r.stdout, "deploy systemd: sandbox from effects", r.stdout + r.stderr[-400:] + _svc)
_d2, _o2, r = _deploy("systemd", "offline.vow", "--", "a b", "100%")
_svc2 = _read(_o2, "t.service")
result(r.returncode == 0 and "PrivateNetwork=yes" in _svc2 and "Restart=on-failure" in _svc2
       and 'ExecStart=/opt/t/t "a b" "100%%"' in _svc2 and not os.path.exists(os.path.join(_o2, "secrets.env.example")),
       "deploy systemd: no network, arguments quoted", r.stdout + r.stderr[-400:] + _svc2)
_d3, _o3, r = _deploy("systemd", "writer.vow", "--", "/srv/in", "/srv/out")
_svc3 = _read(_o3, "t.service")
result(r.returncode == 0 and "ReadWritePaths=-/srv/in -/srv/out" in _svc3 and "ProtectSystem=strict" in _svc3,
       "deploy systemd: folders given on the command line are writable", r.stdout + r.stderr[-400:] + _svc3)
if shutil.which("systemd-analyze"):
    for _u in (os.path.join(_o, "t.service"), os.path.join(_o, "t.timer"), os.path.join(_o2, "t.service")):
        _vd = tempfile.mkdtemp(); _txt = _read(_u).replace("ExecStart=/opt/t/t", "ExecStart=/bin/true")
        open(os.path.join(_vd, os.path.basename(_u)), "w").write(_txt)
        if _u.endswith(".timer"): open(os.path.join(_vd, "t.service"), "w").write(_read(_o, "t.service").replace("ExecStart=/opt/t/t", "ExecStart=/bin/true"))
        r = subprocess.run(["systemd-analyze", "verify", os.path.join(_vd, os.path.basename(_u))], capture_output=True, text=True)
        result(r.returncode == 0, f"deploy systemd: systemd-analyze verify {os.path.basename(_u)}", r.stdout + r.stderr[-600:])
_d4, _o4, r = _deploy("systemd", "server.vow", "--domain", "API.Example.com")
_svc4, _cd4, _in4 = _read(_o4, "t.service"), _read(_o4, "t.caddy"), _read(_o4, "install.sh")
_sh4 = subprocess.run(["sh", "-n", os.path.join(_o4, "install.sh")], capture_output=True, text=True) if os.name != "nt" else None
result(r.returncode == 0 and "Environment=VOW_LISTEN_HOST=127.0.0.1" in _svc4 and "Environment=PORT=8080" in _svc4
       and "api.example.com {" in _cd4 and "reverse_proxy 127.0.0.1:8080" in _cd4 and "/etc/caddy/sites/t.caddy" in _in4
       and "import /etc/caddy/sites/*.caddy" in _in4 and (_sh4 is None or _sh4.returncode == 0) and "behind Caddy" in r.stdout,
       "deploy systemd --domain: Caddy in front, the program on 127.0.0.1", r.stdout + r.stderr[-400:] + _svc4 + _cd4)
for _bad, _why in ((["systemd", "server.vow", "--domain", "a.com;reboot"], "host name"),
                   (["container", "server.vow", "--domain", "a.example.com"], "Caddy"),
                   (["systemd", "offline.vow", "--domain", "a.example.com"], "Caddy")):
    r = subprocess.run(VOWC + ["deploy", _bad[0], str(ROOT / "tests/deploy" / _bad[1]), *_bad[2:]], capture_output=True, text=True)
    result(r.returncode == 2 and _why in r.stderr, f"deploy --domain refused: {' '.join(_bad)}", r.stderr)
_lh = os.path.join(tempfile.mkdtemp(), "lh" + (".exe" if os.name == "nt" else ""))
if subprocess.run(VOWC + ["build", str(ROOT / "tests/deploy/listen_host.vow"), "-o", _lh], capture_output=True).returncode == 0:
    _r1 = subprocess.run([_lh], capture_output=True, text=True, env=dict(os.environ, VOW_LISTEN_HOST="127.0.0.1"))
    _r2 = subprocess.run([_lh], capture_output=True, text=True, env=dict(os.environ, VOW_LISTEN_HOST="192.0.2.1"))
    result(_r1.stdout.strip() == "true" and _r2.stdout.strip() == "false", "VOW_LISTEN_HOST narrows where a server listens",
           _r1.stdout + _r2.stdout + _r1.stderr + _r2.stderr)
else:
    result(False, "VOW_LISTEN_HOST narrows where a server listens", "build failed")
_d5, _o5, r = _deploy("systemd", "model.vow")
_se5 = _read(_o5, "secrets.env.example")
result(r.returncode == 0 and all(f"\n{k}=\n" in _se5 for k in ("VOW_MODEL", "ANTHROPIC_API_KEY", "OPENAI_API_KEY"))
       and "ollama:" in _se5 and "RestrictAddressFamilies=AF_INET" in _read(_o5, "t.service"),
       "deploy: a model program can use Claude, OpenAI or a local model", r.stdout + r.stderr[-300:] + _se5)
_d, _o, r = _deploy("container", "job.vow")
_df = _read(_o, "Dockerfile")
_rt = _df.split("FROM debian:bookworm-slim\n")[-1]     # the image that runs: only what the program needs
result(r.returncode == 0 and "USER 65532:65532" in _rt and "libcurl4" in _rt and "libsqlite3" not in _rt
       and "--read-only" in _df and "--network none" not in _df and os.path.exists(os.path.join(_d, ".dockerignore")),
       "deploy container", r.stdout + r.stderr[-400:] + _df)
_d, _o, r = _deploy("container", "offline.vow")
result(r.returncode == 0 and "--network none" in _read(_o, "Dockerfile") and "apt-get install" not in _read(_o, "Dockerfile").split("FROM debian:bookworm-slim\n")[-1],
       "deploy container: no network, no packages", r.stdout + r.stderr[-400:])
r = subprocess.run(VOWC + ["deploy", "lambda", str(ROOT / "tests/deploy/job.vow"), "--every", "5m"], capture_output=True, text=True)
result(r.returncode == 2 and "EventBridge" in r.stderr, "deploy lambda refuses --every", r.stderr)
r = subprocess.run(VOWC + ["deploy", "systemd", str(ROOT / "tests/deploy/job.vow"), "--every", "7m"], capture_output=True, text=True)
result(r.returncode == 2 and "divide an hour" in r.stderr, "deploy: a bad schedule is refused", r.stderr)
if os.name != "nt":
    _d, _o, r = _deploy("cron", "job.vow", "--every", "15m", "--", "--dry")
    _cr = subprocess.run(["sh", os.path.join(_o, "run.sh")], capture_output=True, text=True, env=dict(os.environ, PING_KEY="k"))
    result(r.returncode == 0 and "*/15 * * * * " in _read(_o, "install.sh") and _cr.returncode == 0
           and _read(_o, "t.log").strip() == "dry run, key set: true", "deploy cron: run.sh runs the job once",
           r.stdout + r.stderr[-400:] + _read(_o, "t.log"))
    _d, _o, r = _deploy("lambda", "handler.vow")
    _lam = os.path.join(_d, "lam"); os.makedirs(_lam)
    _b1 = subprocess.run(VOWC + ["build", os.path.join(_d, "main.vow"), "-o", os.path.join(_lam, "handler")], capture_output=True, text=True)
    _b2 = subprocess.run(VOWC + ["build", os.path.join(_o, "bootstrap.vow"), "-o", os.path.join(_lam, "bootstrap")], capture_output=True, text=True)
    _fake = subprocess.Popen([sys.executable, str(ROOT / "tests/deploy/fake_lambda.py")], stdout=subprocess.PIPE, text=True)
    wait_port(9001)                                       # the Runtime API is up before Lambda starts the bootstrap
    _boot = subprocess.Popen([os.path.join(_lam, "bootstrap")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                             env=dict(os.environ, AWS_LAMBDA_RUNTIME_API="127.0.0.1:9001", LAMBDA_TASK_ROOT=_lam))
    try: _got = json.loads(_fake.communicate(timeout=30)[0])
    except Exception: _fake.kill(); _got = {}
    _boot.kill(); _boot.wait()
    result(r.returncode == 0 and _b1.returncode == 0 and _b2.returncode == 0
           and _got.get("/2018-06-01/runtime/invocation/r1/response", "").strip() == '{"message": "hello Ada"}'
           and _got.get("/2018-06-01/runtime/invocation/r2/response", "").strip() == '{"message": "hello world"}',
           "deploy lambda: the bootstrap answers events", r.stdout + r.stderr[-300:] + _b2.stderr[-300:] + json.dumps(_got))

# tests/policy/CASE: a vow.policy next to main.vow; the first line says what must happen:
# `// expect ok` (stdout == main.out),
# `// expect CODE "words"` or `// expect trap "words"`. Each runs in its own folder.
for case in sorted(p for p in (ROOT / "tests/policy").iterdir() if p.is_dir()):
    want = (case / "main.vow").read_text(encoding="utf-8").splitlines()[0].split("expect", 1)[1].strip()
    kind, _, words = want.partition(" ")
    words = words.strip().strip('"')
    if kind == "ok":
        r = subprocess.run(VOWC + ["run", "main.vow"], cwd=case, capture_output=True, text=True)
        result(r.returncode == 0 and r.stdout == (case / "main.out").read_text(encoding="utf-8"), f"policy/{case.name}",
               r.stderr[-400:] or repr(r.stdout[:200]))
    elif kind == "trap":
        r = subprocess.run(VOWC + ["run", "main.vow"], cwd=case, capture_output=True, text=True)
        result(r.returncode == 101 and words in r.stderr, f"policy/{case.name}", f"exit {r.returncode}: {r.stderr[-300:]}")
    else:
        r = subprocess.run(VOWC + ["check", "main.vow"], cwd=case, capture_output=True, text=True)
        diags = [json.loads(line) for line in r.stderr.splitlines() if line.startswith("{")]
        result(any(d["code"] == kind and words in d["msg"] for d in diags), f"policy/{case.name} -> {kind}",
               f"got {[(d['code'], d['msg']) for d in diags]}")

shutil.rmtree(ROOT / "tests/policy/new_folder/out", ignore_errors=True)

# the OS sandbox passes to programs it runs: with Proc but no Net in vow.policy, curl cannot reach a local server
if shutil.which("curl"):
    import http.server, threading
    class _Quiet(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            self.send_response(200); self.end_headers(); self.wfile.write(b"ok")
        def log_message(self, *a):
            pass
    _srv = http.server.HTTPServer(("127.0.0.1", 0), _Quiet)
    threading.Thread(target=_srv.serve_forever, daemon=True).start()
    _tmp = Path(tempfile.mkdtemp())
    (_tmp / "main.vow").write_text('fn main() uses Io, Proc, Alloc {\n'
        '    let out = run(f"curl -s --max-time 5 http://127.0.0.1:{arg(1)}/");\n'
        '    if last_status() == 0 { println("reached"); } else { println("blocked"); }\n}\n')
    for _allow, _want in (("allow Io;\nallow Proc;\n", "blocked"), ("allow Io;\nallow Proc;\nallow Net;\n", "reached")):
        if _want == "reached" and sys.platform == "win32":
            continue        # Windows keeps sandboxed programs off this machine's own addresses, Net or not
        (_tmp / "vow.policy").write_text(_allow)
        r = subprocess.run(VOWC + ["run", "main.vow", "--", str(_srv.server_port)], cwd=_tmp, capture_output=True, text=True)
        result(r.stdout.strip() == _want, f"OS sandbox: a program it runs {'can' if _want == 'reached' else 'cannot'} use the network",
               r.stdout + r.stderr[-300:])
    _srv.shutdown()
    shutil.rmtree(_tmp, ignore_errors=True)

# a picture put to a model: its path is what the declared folder holds, not the chat or the words beside it
_tmp = Path(tempfile.mkdtemp())
(_tmp / "pics").mkdir()
for _at in ("pics/a.jpg", "b.jpg"):
    (_tmp / _at).write_bytes(b"\xff\xd8\xff\xe0")
for _call, _in in (('println(f"{json_len(chat_add_image(chat_new("x"), "pics/a.jpg", "see"), "messages")}");', True),
                   ('println(f"{json_len(chat_add_image(chat_new("x"), "b.jpg", "see"), "messages")}");', False)):
    (_tmp / "main.vow").write_text('fn main() uses Io, Alloc, Fs(read, "pics") { ' + _call + ' }\n')
    r = subprocess.run(VOWC + ["run", "main.vow"], cwd=_tmp, capture_output=True, text=True)
    result(r.stdout.strip() == "1" if _in else r.returncode == 101 and "outside the declared Fs folders: b.jpg" in r.stderr,
           f"chat_add_image reads a picture {'inside' if _in else 'only inside'} the declared folder", r.stdout + r.stderr[-300:])
shutil.rmtree(_tmp, ignore_errors=True)

# review cards are honest about escape hatches: Proc and Ffi can do anything unless the vow.policy sandbox holds
# them, and desktop effects take the OS sandbox away
_tmp = Path(tempfile.mkdtemp())
(_tmp / "main.vow").write_text('fn ls() -> str uses Proc, Alloc { return run("ls"); }\n'
                               'fn main() uses Io, Proc, Alloc { println(ls()); }\n')
for _allow, _want in (
        (None, ["ls() -> str | runs other programs, which can do anything you can |",
                "main() | terminal input and output; runs other programs, which can do anything you can |"]),
        ('allow Io;\nallow Proc;\nallow Fs(read, "data");\n',
         ['ls() -> str | runs other programs, which the vow.policy sandbox holds to: reads files only under "data", no network |',
          "; runs inside the vow.policy OS sandbox (an --app build does not, yet) |"]),
        ("allow Io;\nallow Proc;\nallow Notify;\n",
         ["ls() -> str | runs other programs, which can do anything you can |",
          "runs without the OS sandbox, since vow.policy allows Notify (vow.policy still holds every function) |"])):
    if _allow:
        (_tmp / "vow.policy").write_text(_allow)
    r = subprocess.run(VOWC + ["review", "main.vow"], cwd=_tmp, capture_output=True, text=True)
    m = subprocess.run(VOWC + ["manifest", "main.vow"], cwd=_tmp, capture_output=True, text=True)
    result(all(w in r.stdout for w in _want) and _want[0].split(" | ")[1].removesuffix(" |") in json.loads(m.stdout)[0]["may"],
           f"review card for Proc {'with ' + _allow.splitlines()[-1] if _allow else 'with no vow.policy'}", r.stdout + r.stderr[-300:])
(_tmp / "main.vow").write_text('extern fn abs(x: i32) -> i32;\nfn pos(x: i32) -> i32 uses Ffi { return abs(x); }\n'
                               'fn main() uses Io, Ffi { println(f"{pos(-3i32)}"); }\n')
(_tmp / "vow.policy").unlink()
r = subprocess.run(VOWC + ["review", "main.vow"], cwd=_tmp, capture_output=True, text=True)
result("pos(x) -> i32 | calls C code, which can do anything you can |" in r.stdout, "review card for Ffi", r.stdout + r.stderr[-300:])
shutil.rmtree(_tmp, ignore_errors=True)

# apps/airlock: an MCP session over stdin, with no network and no token, in a scratch copy
_tmp = Path(tempfile.mkdtemp())
shutil.copytree(ROOT / "apps/airlock", _tmp / "airlock", ignore=shutil.ignore_patterns("airlock", "notes", "log"))
r = subprocess.run(VOWC + ["build", "main.vow", "-o", "airlock"], cwd=_tmp / "airlock", capture_output=True, text=True)
_session = "\n".join([
    '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}',
    '{"jsonrpc":"2.0","method":"notifications/initialized"}',
    '{"jsonrpc":"2.0","id":2,"method":"tools/list"}',
    '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"note_write","arguments":{"name":"a.md","text":"hi"}}}',
    '{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"note_read","arguments":{"name":"../vow.policy"}}}',
    '{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"github_issues","arguments":{"repo":"a/b"}}}',
    '{"jsonrpc":"2.0","id":6,"method":"nope"}']) + "\n"
_bare = ({k: v for k, v in os.environ.items() if k.upper() in ("PATH", "SYSTEMROOT")} if WINDOWS
         else {"PATH": "/usr/bin:/bin"})     # a clean environment: no token, as an MCP client starts it
r = subprocess.run([str(_tmp / "airlock/airlock")], cwd=_tmp / "airlock", input=_session, capture_output=True, text=True,
                   env=_bare, timeout=60) if r.returncode == 0 else r
_out = r.stdout.splitlines()
_log = (_tmp / "airlock/log/calls.jsonl").read_text(encoding="utf-8") if (_tmp / "airlock/log/calls.jsonl").exists() else ""
result(len(_out) == 6 and '"protocolVersion":"2025-06-18"' in _out[0] and '"name":"github_issues"' in _out[1]
       and "saved notes/a.md" in _out[2] and '"isError":true' in _out[3] and "GITHUB_TOKEN is not set" in _out[4]
       and '"code":-32601' in _out[5] and _log.count("\n") == 3 and (_tmp / "airlock/notes/a.md").read_text(encoding="utf-8") == "hi",
       "apps/airlock MCP session", r.stdout[-600:] + r.stderr[-400:])
shutil.rmtree(_tmp, ignore_errors=True)

# vowc review --base REF: only what changed in what the program may do
_tmp = tempfile.mkdtemp()
try:
    shutil.copytree(ROOT / "tests/policy/allowed", _tmp, dirs_exist_ok=True)
    _git = ["git", "-C", _tmp, "-c", "user.name=t", "-c", "user.email=t@t"]
    subprocess.run(["git", "init", "-q", _tmp], check=True)
    subprocess.run(_git + ["add", "-A"], check=True)
    subprocess.run(_git + ["commit", "-qm", "base"], check=True)
    with open(os.path.join(_tmp, "pay.vow"), "a") as fh:
        fh.write('pub fn refund() -> str uses Net("api.example.com/v1/refunds") '
                 '{ return http_get("https://api.example.com/v1/refunds"); }\n')
    r = subprocess.run(VOWC + ["review", "main.vow", "--base", "HEAD"], cwd=_tmp, capture_output=True, text=True)
    result(r.stdout == "+ fn refund: network only to api.example.com/v1/refunds\n", "vowc review --base", r.stdout + r.stderr[-300:])
finally:
    shutil.rmtree(_tmp, ignore_errors=True)

# vowc review --base REF: what each function promises, and bodies that changed under the same header
_tmp = tempfile.mkdtemp()
try:
    _git = ["git", "-C", _tmp, "-c", "user.name=t", "-c", "user.email=t@t"]
    subprocess.run(["git", "init", "-q", _tmp], check=True)
    _src = """fn total(xs: []i64) -> i64
  requires xs.len > 0
  example total([3, 4]) == 7
{
    var t = 0;
    for x in xs { t += x; }
    return t;
}

fn scale(n: i64) -> i64 { return n * 2; }

fn twice(n: i64) -> i64
  example twice(2) == 4
{
    return n + n;
}

fn main() uses Io {
    let a = [1, 2];
    println(f"{total(a)} {scale(3)} {twice(1)}");
}
"""
    Path(_tmp, "main.vow").write_text(_src)
    subprocess.run(_git + ["add", "-A"], check=True)
    subprocess.run(_git + ["commit", "-qm", "base"], check=True)
    # moved and reformatted, but the same: not a change
    Path(_tmp, "main.vow").write_text("\n\n" + _src.replace("{ return n * 2; }", "{\n    return n * 2;\n}"))
    r = subprocess.run(VOWC + ["review", "main.vow", "--base", "HEAD"], cwd=_tmp, capture_output=True, text=True)
    result(r.stdout == "no change in what the program may do or promises since HEAD\n",
           "vowc review --base: moving or reformatting a function is not a change", r.stdout + r.stderr[-300:])
    Path(_tmp, "main.vow").write_text(_src.replace("example total([3, 4]) == 7", "example total([3, 4]) == 7\n  example total([1]) == 1")
                                      .replace("n * 2", "n * 3").replace("n + n", "n * 2")
                                      .replace("fn main()", "fn half(n: i64) -> i64 { return n / 2; }\n\nfn main()"))
    r = subprocess.run(VOWC + ["review", "main.vow", "--base", "HEAD"], cwd=_tmp, capture_output=True, text=True)
    want = ["+ fn total example total([1]) == 1",
            "fn twice: body changed, header the same; its ensures and examples are what check it",
            "fn scale: body changed, and nothing in its header checks it (no ensures, no examples): read the body",
            "fn half: new, and nothing in its header checks it (no ensures, no examples): read the body",
            "tests: total not reached by the last vowc test; run it again"]
    result(r.stdout.splitlines() == want, "vowc review --base: promises, changed bodies, unchecked bodies, stale tests",
           r.stdout + r.stderr[-300:])
    subprocess.run(VOWC + ["test", "main.vow"], cwd=_tmp, capture_output=True, text=True)
    r = subprocess.run(VOWC + ["review", "main.vow", "--base", "HEAD", "--markdown"], cwd=_tmp, capture_output=True, text=True)
    result(r.stdout.startswith("<!-- vowc-review -->\n### Vow review since `HEAD`") and "**What it promises**" in r.stdout
           and "**Bodies to read**" in r.stdout and "Not reached by the last" not in r.stdout
           and "total(xs) -> i64 | pure" in r.stdout and "tested:" in r.stdout,
           "vowc review --base --markdown: a pull request comment, with the cards of what changed", r.stdout[-800:] + r.stderr[-300:])
finally:
    shutil.rmtree(_tmp, ignore_errors=True)

# tests/trap: debug runs that must stop (exit 101) with the words on the first line: // trap "words"
for f in sorted((ROOT / "tests/trap").glob("*.vow")):
    words = f.read_text(encoding="utf-8").splitlines()[0].split("trap", 1)[1].strip().strip('"')
    r = subprocess.run(VOWC + ["run", str(f)], capture_output=True, text=True)
    result(r.returncode == 101 and words in r.stderr, f"trap/{f.name}", f"exit {r.returncode}: {r.stderr[-300:]}")

# vowc test reports: a failing `left == right` example shows what left was.
_repdir = os.path.join(ROOT, "tests", "report")
for _name in sorted(os.listdir(_repdir)) if os.path.isdir(_repdir) else []:
    if _name.endswith(".vow"):
        _r = subprocess.run(VOWC + ["test", _name], cwd=_repdir, capture_output=True, text=True, env=dict(os.environ, PYTHONPATH=str(ROOT)))
        _want = open(os.path.join(_repdir, _name[:-4] + ".out")).read()
        result(_r.stdout == _want, f"vowc test report {_name}", _r.stdout + _r.stderr)

# Postgres: a scratch server on a Unix socket and port 54330, when initdb is installed (libpq is loaded at run time)
def _pg_bin():
    found = shutil.which("initdb")
    if found:
        return Path(found).parent
    for pat in ("/usr/lib/postgresql/*/bin", "/opt/homebrew/opt/postgresql@*/bin", "/usr/local/opt/postgresql@*/bin"):
        hits = sorted(glob.glob(pat))
        if hits:
            return Path(hits[-1])
    return None
_pgb = _pg_bin()
if not _pgb or os.name == "nt":
    print("SKIP  Postgres (needs initdb)")
else:
    _pgd = tempfile.mkdtemp()
    _pgenv = dict(os.environ, LC_ALL="C")
    _pw = os.path.join(_pgd, "pw"); Path(_pw).write_text("testpw\n")
    subprocess.run([str(_pgb / "initdb"), "-D", os.path.join(_pgd, "data"), "-U", "vow", "--auth=scram-sha-256",
                    f"--pwfile={_pw}"], capture_output=True, env=_pgenv)
    st = subprocess.run([str(_pgb / "pg_ctl"), "-D", os.path.join(_pgd, "data"), "-w", "-l", os.path.join(_pgd, "log"),
                         "-o", f"-p 54330 -k {_pgd} -c listen_addresses=localhost", "start"], capture_output=True, env=_pgenv)
    try:
        r = subprocess.run(VOWC + ["run", str(ROOT / "tests/pg/pg.vow")], capture_output=True, text=True,
                           env=dict(os.environ, VOW_PG_URL="postgres://vow:testpw@localhost:54330/postgres"))
        want = (ROOT / "tests/pg/pg.out").read_text(encoding="utf-8")
        result(st.returncode == 0 and r.stdout == want, "Postgres through the db functions",
               (r.stdout + r.stderr)[-600:] if st.returncode == 0 else st.stderr[-300:])
    finally:
        subprocess.run([str(_pgb / "pg_ctl"), "-D", os.path.join(_pgd, "data"), "-m", "immediate", "stop"],
                       capture_output=True, env=_pgenv)

# The web target: programs built with --web run under node with the same output as natively,
# and effects a page cannot have are compile errors. Needs node and wasm-ld.
from vowc.web import linker_dir
if not (shutil.which("node") and linker_dir()):
    print("SKIP  web target (needs node and wasm-ld)")
else:
    _tmp = tempfile.mkdtemp()
    _node = ["node", str(ROOT / "tests/web/node_run.js")]
    def _web_run(src, args=(), files=None, release=False):
        out = os.path.join(_tmp, Path(src).stem + ("_r" if release else ""))
        b = subprocess.run(VOWC + ["build", "--web", str(src), "-o", out] + (["--release"] if release else []),
                           capture_output=True, text=True)
        if b.returncode:
            return b
        env = dict(os.environ, VOW_FILES=str(files)) if files else None
        return subprocess.run(_node + [out, *args], capture_output=True, text=True, env=env)
    try:
        for f in sorted((ROOT / "tests/ok").glob("*.vow")):
            if subprocess.run(VOWC + ["check", "--web", str(f)], capture_output=True).returncode:
                continue        # uses an effect a page cannot have; tests/web checks those errors
            for rel in (False, True):
                r = _web_run(f, release=rel)
                result(r.returncode == 0 and r.stdout == f.with_suffix(".out").read_text(encoding="utf-8"),
                       f"web ok/{f.name}{' --release' if rel else ''}", r.stderr[-500:] or repr(r.stdout[:200]))
        for f in sorted((ROOT / "tests/web").glob("*.vow")):
            first = f.read_text(encoding="utf-8").splitlines()[0]
            if "expect" not in first:
                continue
            code, _, words = first.split("expect")[1].strip().partition(" ")
            r = subprocess.run(VOWC + ["check", "--web", str(f)], capture_output=True, text=True)
            diags = [json.loads(line) for line in r.stderr.splitlines() if line.startswith("{")]
            ok = any(d["code"] == code and words.strip('"') in d["msg"] and d.get("fix") for d in diags)
            ok = ok and subprocess.run(VOWC + ["check", str(f)], capture_output=True).returncode == 0
            result(ok, f"web err/{f.name} -> {code}", f"got {[(d['code'], d['msg']) for d in diags]}")
        # files: the page's in-memory folder behaves like the real one
        _files = ROOT / "tests/web/files"
        _native = subprocess.run(VOWC + ["run", str(ROOT / "tests/web/files_rw.vow")], cwd=_files, capture_output=True, text=True)
        shutil.rmtree(_files / "out", ignore_errors=True)
        r = _web_run(ROOT / "tests/web/files_rw.vow", files=_files)
        result(_native.returncode == 0 and r.returncode == 0 and r.stdout == _native.stdout, "web files: same as native",
               r.stderr[-300:] + _native.stderr[-300:] + r.stdout[-300:])
        # traps stop a page the same way: exit 101 and the message
        for f in sorted((ROOT / "tests/trap").glob("*.vow")):
            if subprocess.run(VOWC + ["check", "--web", str(f)], capture_output=True).returncode:
                continue
            words = f.read_text(encoding="utf-8").splitlines()[0].split("trap", 1)[1].strip().strip('"')
            r = _web_run(f)
            result(r.returncode == 101 and words in r.stderr, f"web trap/{f.name}", f"exit {r.returncode}: {r.stderr[-300:]}")
        # the web starter checks, passes its examples and counts the same lines in the page as natively
        _v = [sys.executable, "-m", "vowc"]
        _env = dict(os.environ, PYTHONPATH=str(ROOT))
        _dir = os.path.join(_tmp, "starter")
        ok = subprocess.run(_v + ["new", _dir, "--web"], env=_env, capture_output=True).returncode == 0
        _main = os.path.join(_dir, "main.vow")
        ok = ok and subprocess.run(_v + ["test", _main], env=_env, capture_output=True).returncode == 0
        _native = subprocess.run(_v + ["run", _main], env=_env, capture_output=True, text=True, cwd=_files)
        r = _web_run(_main, files=_files)
        result(ok and r.returncode == 0 and r.stdout == _native.stdout and "5 lines in 2 files" in r.stdout,
               "vowc new --web: starter runs the same in a page", r.stdout + r.stderr)
    finally:
        shutil.rmtree(_tmp, ignore_errors=True)

# The project starter must always produce a project that checks, tests and runs.
import tempfile, shutil
_tmp = tempfile.mkdtemp()
try:
    _v = [sys.executable, "-m", "vowc"]
    _env = dict(os.environ, PYTHONPATH=str(ROOT))
    _ok = subprocess.run(_v + ["new", os.path.join(_tmp, "starter")], env=_env, capture_output=True).returncode == 0
    _main = os.path.join(_tmp, "starter", "main.vow")
    for _cmd in (["check"], ["test"], ["run"]):
        if _ok:
            _ok = subprocess.run(_v + _cmd + [_main], env=_env, capture_output=True, cwd=_tmp).returncode == 0
    if _ok:
        passed += 1; print("PASS vowc new: starter project checks, tests and runs")
    else:
        failed += 1; print("FAIL vowc new: starter project does not check, test and run")
finally:
    shutil.rmtree(_tmp, ignore_errors=True)

# The server starter must build and answer real HTTP requests, with SQL kept as data.
import socket, time, urllib.request, urllib.error
_tmp = tempfile.mkdtemp()
_srv = None
try:
    _v = [sys.executable, "-m", "vowc"]
    _env = dict(os.environ, PYTHONPATH=str(ROOT))
    _dir = os.path.join(_tmp, "api")
    _ok = subprocess.run(_v + ["new", _dir, "--server"], env=_env, capture_output=True).returncode == 0
    _ok = _ok and all(os.path.exists(os.path.join(_dir, f)) for f in ("Dockerfile", "api.service", "AGENTS.md"))
    _bin = os.path.join(_dir, "api")
    for _cmd in (["test", "main.vow"], ["build", "main.vow", "-o", _bin]):
        if _ok:
            _ok = subprocess.run(_v + _cmd, env=_env, capture_output=True, cwd=_dir, timeout=120).returncode == 0
    _got = []
    if _ok:
        _s = socket.socket(); _s.bind(("127.0.0.1", 0)); _port = _s.getsockname()[1]; _s.close()
        _senv = dict(os.environ, PORT=str(_port), DB_PATH=os.path.join(_dir, "t.db"))
        _srv = subprocess.Popen([_bin, "5"], env=_senv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        _base = f"http://127.0.0.1:{_port}"
        def _req(path, body=None):
            for _ in range(50):
                try:
                    r = urllib.request.urlopen(urllib.request.Request(_base + path, data=body), timeout=5)
                    return r.status, r.read().decode()
                except urllib.error.HTTPError as e:
                    return e.code, e.read().decode()
                except (ConnectionError, urllib.error.URLError):
                    time.sleep(0.1)
            return 0, ""
        _got = [_req("/health"),
                _req("/items", b'{"title":"Buy milk"}'),
                _req("/items", b'{"title":"x\'); DROP TABLE items;--"}'),
                _req("/items", b'{}'),
                _req("/items")]
        _srv.wait(timeout=10)
    _ok = _ok and [c for c, _ in _got] == [200, 201, 201, 400, 200] \
        and json.loads(_got[4][1]) == [{"id": 1, "title": "Buy milk"}, {"id": 2, "title": "x'); DROP TABLE items;--"}]
    if _ok:
        passed += 1; print("PASS vowc new --server: builds and serves real HTTP with a safe SQLite store")
    else:
        failed += 1; print(f"FAIL vowc new --server: got {_got}")
except Exception as _e:
    failed += 1; print(f"FAIL vowc new --server: {_e}")
finally:
    if _srv and _srv.poll() is None:
        _srv.kill()
    shutil.rmtree(_tmp, ignore_errors=True)

finish(_ios_checks)   # booting a Simulator beside every other test can take minutes
