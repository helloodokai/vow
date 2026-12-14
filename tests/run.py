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

for f in sorted((ROOT / "tests/err").glob("*.vow")):
    code = f.read_text().splitlines()[0].split("expect")[1].strip()
    r = subprocess.run(VOWC + ["check", str(f)], capture_output=True, text=True)
    codes = [json.loads(line)["code"] for line in r.stderr.splitlines() if line.startswith("{")]
    result(code in codes, f"err/{f.name} -> {code}", f"got {codes}")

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

print(f"\n{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
