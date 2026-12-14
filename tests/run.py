"""Run the Vow test suite: tests/ok (expected output), tests/err (expected error code), bench examples."""
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
os.environ["VOW_MODEL_CASSETTE"] = str(ROOT / "tests/ok/model.cassette")
os.environ.pop("VOW_MODEL_MODE", None)
VOWC = ["sh", str(ROOT / "vowc.sh")]
passed = failed = 0


def result(ok, name, detail=""):
    global passed, failed
    passed += ok
    failed += not ok
    print(f"{'PASS' if ok else 'FAIL'}  {name}{('  ' + detail) if detail and not ok else ''}")


for mode in ([], ["--release"]):
    for f in sorted((ROOT / "tests/ok").glob("*.vow")):
        want = f.with_suffix(".out").read_text()
        r = subprocess.run(VOWC + ["run", str(f)] + mode, capture_output=True, text=True)
        result(r.returncode == 0 and r.stdout == want, f"ok/{f.name} {' '.join(mode)}".strip(),
               r.stderr[-500:] or repr(r.stdout[:200]))

# first line: `// expect CODE` or `// expect CODE "words the message must contain"`
for f in sorted((ROOT / "tests/err").glob("*.vow")):
    code, _, words = f.read_text().splitlines()[0].split("expect")[1].strip().partition(" ")
    words = words.strip().strip('"')
    r = subprocess.run(VOWC + ["check", str(f)], capture_output=True, text=True)
    diags = [json.loads(line) for line in r.stderr.splitlines() if line.startswith("{")]
    hit = any(d["code"] == code and words in d["msg"] for d in diags)
    result(hit, f"err/{f.name} -> {code}", f"got {[(d['code'], d['msg']) for d in diags]}")

for f in sorted((ROOT / "tests/ok").glob("*.vow")) + sorted((ROOT / "bench").glob("*.vow")):
    if "example" in f.read_text():
        r = subprocess.run(VOWC + ["test", str(f)], capture_output=True, text=True)
        result(r.returncode == 0, f"examples in {f.relative_to(ROOT)}", r.stdout[-300:] + r.stderr[-300:])

# examples/: every example must type-check and pass its worked examples
for f in sorted((ROOT / "examples").glob("*/main.vow")):
    r = subprocess.run(VOWC + ["test", str(f)], capture_output=True, text=True)
    result(r.returncode == 0, f"examples/{f.parent.name}", (r.stdout + r.stderr)[-400:])

# agent commands
r = subprocess.run(VOWC + ["doc", "json_str"], capture_output=True, text=True)
result(r.returncode == 0 and "json_str(str, str, str) -> str" in r.stdout, "vowc doc", r.stdout[-200:])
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

# tests/trap: debug runs that must stop (exit 101) with the words on the first line: // trap "words"
for f in sorted((ROOT / "tests/trap").glob("*.vow")):
    words = f.read_text().splitlines()[0].split("trap", 1)[1].strip().strip('"')
    r = subprocess.run(VOWC + ["run", str(f)], capture_output=True, text=True)
    result(r.returncode == 101 and words in r.stderr, f"trap/{f.name}", f"exit {r.returncode}: {r.stderr[-300:]}")

# vowc test reports: a failing `left == right` example shows what left was.
_repdir = os.path.join(ROOT, "tests", "report")
for _name in sorted(os.listdir(_repdir)) if os.path.isdir(_repdir) else []:
    if _name.endswith(".vow"):
        _r = subprocess.run(VOWC + ["test", _name], cwd=_repdir, capture_output=True, text=True, env=dict(os.environ, PYTHONPATH=str(ROOT)))
        _want = open(os.path.join(_repdir, _name[:-4] + ".out")).read()
        result(_r.stdout == _want, f"vowc test report {_name}", _r.stdout + _r.stderr)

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

print(f"\n{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
