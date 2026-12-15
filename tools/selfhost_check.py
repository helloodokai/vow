"""Equivalence of the Vow compiler written in Vow (selfhost/) with the Python one (vowc/).

Builds selfhost/main.vow with vowc, then for every test and example compares:
  - `check`: the JSON diagnostics and the exit code,
  - the emitted C, byte for byte, in debug, release and test builds,
  - the output of running tests/ok programs built by the Vow compiler,
  - bootstrap: the C the Vow compiler emits for itself equals the C vowc emits for it.
Prints PASS/FAIL lines; exit code 1 if anything differs.
Usage: python3 tools/selfhost_check.py [--quick]
"""
import os, subprocess, sys, tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from vowc.diag import Diags
from vowc.driver import front_end
from vowc.cgen import CGen

WINDOWS = os.name == "nt"
fails = 0


def result(ok, name, detail=""):
    global fails
    fails += not ok
    print(f"{'PASS' if ok else 'FAIL'}  selfhost {name}{('  ' + detail) if detail and not ok else ''}", flush=True)


def py_c(f, release=False, test=False):
    d = Diags()
    ck = front_end([f], d)
    return CGen(ck, release=release, test_mode=test).program() if ck else None


def rel(p):
    return os.path.relpath(p, ROOT)


def main():
    os.chdir(ROOT)
    env = dict(os.environ, VOWC_ROOT=str(ROOT), VOW_MODEL_CASSETTE=str(ROOT / "tests/ok/model.cassette"))
    env.pop("VOW_MODEL_MODE", None)
    tmp = Path(tempfile.mkdtemp())
    vow = str(tmp / ("vowc-vow" + (".exe" if WINDOWS else "")))
    r = subprocess.run([sys.executable, "-m", "vowc", "build", "selfhost/main.vow", "-o", vow], capture_output=True, text=True)
    result(r.returncode == 0, "builds", r.stderr[-500:])
    if r.returncode:
        return 1

    def vow_run(*args):
        return subprocess.run([vow, *args], capture_output=True, text=True, env=env)

    def py_run(*args):
        return subprocess.run([sys.executable, "-m", "vowc", *args], capture_output=True, text=True)

    every = sorted(rel(p) for p in [*ROOT.glob("tests/ok/*.vow"), *ROOT.glob("tests/err/*.vow"),
                                    *ROOT.glob("examples/*/*.vow"), *ROOT.glob("apps/*/*.vow"), *ROOT.glob("selfhost/*.vow")])
    bad = []
    for f in every:
        a, b = py_run("check", f), vow_run("check", f)
        if (a.returncode, a.stderr) != (b.returncode, b.stderr):
            bad.append(f)
    result(not bad, f"check: {len(every)} files, same diagnostics", " ".join(bad[:10]))

    progs = sorted(rel(p) for p in [*ROOT.glob("tests/ok/*.vow"), *ROOT.glob("examples/*/main.vow"), *ROOT.glob("apps/*/main.vow")])
    for label, extra, kw in (("debug", [], {}), ("release", ["--release"], {"release": True}), ("test", None, {"test": True})):
        bad = []
        for f in progs:
            want = py_c(f, **kw)
            if want is None or ("test" not in kw and "fn main(" not in Path(f).read_text()):
                continue
            out = tmp / "out.c"
            args = ["test", f, "--emit-c", str(out), "--no-cc"] if extra is None else ["build", f, "--emit-c", str(out), *extra]
            r = vow_run(*args)
            got = out.read_text(encoding="utf-8") if r.returncode == 0 and out.exists() else None
            if out.exists():
                out.unlink()
            if got != want:
                bad.append(f)
        result(not bad, f"emitted C ({label}): identical for {len(progs)} programs", " ".join(bad[:10]))

    if "--quick" not in sys.argv:
        bad, why = [], ""
        oks = sorted(ROOT.glob("tests/ok/*.vow"))
        for f in oks:
            if WINDOWS and "not run on Windows" in f.read_text().splitlines()[0]:
                continue
            r = vow_run("run", rel(f))
            if r.returncode != 0 or r.stdout != f.with_suffix(".out").read_text():
                bad.append(f.name)
                why = why if bad[1:] else (r.stderr or r.stdout)[-400:]
        result(not bad, f"run: {len(oks)} tests/ok programs give the expected output", " ".join(bad[:10]) + "  " + why)

    seed = str(tmp / "s0.c")
    r = vow_run("build", "selfhost/main.vow", "--emit-c", seed)
    same = r.returncode == 0 and Path(seed).read_text(encoding="utf-8") == py_c("selfhost/main.vow")
    result(same, "bootstrap: compiles itself to the same C", r.stderr[-300:])
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
