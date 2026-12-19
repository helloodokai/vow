"""A page written in TypeScript or JSX: ui/src/main.tsx (or main.ts, main.jsx) bundled by esbuild into
ui/dist/main.js (and dist/main.css when the code imports CSS), which ui/index.html loads. tsc, when there is
one, checks the types first and its errors are vowc's (E0600).

esbuild comes from ui/node_modules (npm install in ui/), then PATH, then vowc's own cache. Failing those, vowc
fetches the pinned esbuild below from the npm registry and checks it against its sha512, but only once the
person says yes in a terminal or sets VOW_FETCH_ESBUILD=1: nothing is downloaded unasked."""
import base64
import contextlib
import hashlib
import io
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
from pathlib import Path

ENTRIES = ("src/main.tsx", "src/main.ts", "src/main.jsx")
OUT = "dist"
# left out of the app and the web folder when the page is bundled: the sources and the tools that built it
SOURCES = {"src", "package.json", "package-lock.json", "tsconfig.json", "vow.d.ts", "node_modules"}

ESBUILD = "0.28.2"
ESBUILD_SHA512 = {          # dist.integrity of each @esbuild/PLATFORM package on registry.npmjs.org
    "darwin-arm64": "n4KqkOQrraxHJcgjM1RvwbigfQKIKJVpM7xp+KsxiyUSrRdIXnt73VhrPAx0fV44hgfmIVKjxMN9J1t5jySVkw==",
    "darwin-x64": "uq6suIWYP37qzGddBKPw5QEQPi6HiLGsO7UmkpfyaYNQ3D+rN6w6WfwH+nuqcGXWvawGwxOEroO4YGnFh95azw==",
    "linux-x64": "4xTZr1FUmSoQW4XIWmit3tzQrUTZM+N3P0XV8xROKYF50XfI7xeO90+1bZvNwxIufQ9hDQVRJH5YhgPVF8A/HQ==",
    "linux-arm64": "pW4AC0P3it8c7do9MVM4p51FzHzdM/TZrerurgRcHJ2WTa1VQ1CIq18xncfpBJw4ojkiZZrKW2yIBWBP92j6Ug==",
    "win32-x64": "5ebpxr3nWMzrL/rnUI755Jkuee0bHL/Gq0WTF9lvcpv73wAp5eu8MfBUgWK9bhWvZjj7yX8etf/8tI8Ney695g==",
    "win32-arm64": "PIhhEkE9uPBleRBrQEJpUn7MBnibZzbGzYWPmY3x+YoVg/95zbjB4CxPPOQ8l5tYYM4mMaCthF8/1DIfBQQyWQ==",
}
WINDOWS = platform.system() == "Windows"


def entry_of(ui):
    """The page's TypeScript or JSX entry, relative to ui/, or None for a plain page."""
    return next((e for e in ENTRIES if (Path(ui) / e).is_file()), None)


def skipped(ui):
    """Names at the top of ui/ that stay out of a built app or web folder."""
    return SOURCES if entry_of(ui) else {"node_modules"}


def _err(d, ui, msg, fix=None, where=None):
    d.err("E0600", where or (str(Path(ui) / "index.html"), 1, 1), msg, fix)


# ---------- finding the tools ----------

def _local(ui, name):
    for f in ([f"{name}.cmd", f"{name}.exe"] if WINDOWS else [name]):
        p = Path(ui) / "node_modules" / ".bin" / f
        if p.is_file():
            return str(p)
    return None


def _platform():
    arch = {"arm64": "arm64", "aarch64": "arm64", "x86_64": "x64", "amd64": "x64"}.get(platform.machine().lower())
    system = {"Darwin": "darwin", "Linux": "linux", "Windows": "win32"}.get(platform.system())
    key = f"{system}-{arch}"
    return key if key in ESBUILD_SHA512 else None


def _cache():
    base = os.environ.get("LOCALAPPDATA") if WINDOWS else os.environ.get("XDG_CACHE_HOME")
    return Path(base or Path.home() / ".cache") / "vow" / f"esbuild-{ESBUILD}"


def _cached():
    p = _cache() / ("esbuild.exe" if WINDOWS else "esbuild")
    return str(p) if p.is_file() else None


def fetch_esbuild():
    """Downloads the pinned esbuild into vowc's cache, checked against its sha512. Returns its path, or raises."""
    key = _platform()
    if key is None:
        raise RuntimeError(f"vowc has no esbuild download for {platform.system()} {platform.machine()}")
    url = f"https://registry.npmjs.org/@esbuild/{key}/-/{key}-{ESBUILD}.tgz"
    with urllib.request.urlopen(url, timeout=120) as r:
        data = r.read()
    got = base64.b64encode(hashlib.sha512(data).digest()).decode()
    if got != ESBUILD_SHA512[key]:
        raise RuntimeError(f"the download from {url} does not match its checksum; nothing was kept")
    member = "package/esbuild.exe" if WINDOWS else "package/bin/esbuild"
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        exe = tar.extractfile(member).read()
    dest = _cache()
    dest.mkdir(parents=True, exist_ok=True)
    out = dest / Path(member).name
    tmp = out.with_suffix(".part")
    tmp.write_bytes(exe)
    tmp.chmod(0o755)
    os.replace(tmp, out)
    return str(out)


def _may_fetch():
    if os.environ.get("VOW_FETCH_ESBUILD") == "1":
        return True
    if not (sys.stdin.isatty() and sys.stderr.isatty()):
        return False
    print(f"This page is TypeScript and there is no esbuild to bundle it. Download esbuild {ESBUILD} "
          f"(about 10 MB, from registry.npmjs.org, checked against its sha512) into {_cache()}? [y/N] ",
          end="", file=sys.stderr, flush=True)
    return sys.stdin.readline().strip().lower() in ("y", "yes")


def esbuild(ui, d):
    found = _local(ui, "esbuild") or shutil.which("esbuild") or _cached()
    if found:
        return found
    if _may_fetch():
        try:
            return fetch_esbuild()
        except Exception as e:
            _err(d, ui, f"could not download esbuild: {e}")
            return None
    _err(d, ui, "the page is TypeScript or JSX and there is no esbuild to bundle it",
         f"run npm install in {ui} (the starter's package.json has esbuild), install esbuild on PATH, "
         f"or set VOW_FETCH_ESBUILD=1 to let vowc download esbuild {ESBUILD} into {_cache()}")
    return None


# ---------- types ----------

_TSC = re.compile(r"^(.+?)\((\d+),(\d+)\): (error|warning) (TS\d+): (.*)$")


def typecheck(ui, d):
    """tsc --noEmit over the page; each of its errors is an E0600. Says so when there is no tsc."""
    ui = Path(ui)
    tsc = _local(ui, "tsc") or shutil.which("tsc")
    if not tsc:
        d.warn("W0600", (str(ui / entry_of(ui)), 1, 1), "the page's types were not checked: there is no tsc",
               f"run npm install in {ui} (the starter's package.json has typescript), or install typescript on PATH")
        return
    cmd = [tsc, "--noEmit", "--pretty", "false"]
    if not (ui / "tsconfig.json").is_file():
        cmd += ["--strict", "--jsx", "react-jsx", "--module", "esnext", "--moduleResolution", "bundler",
                "--target", "es2020", "--lib", "es2020,dom", "--skipLibCheck", entry_of(ui)]
        if (ui / "vow.d.ts").is_file():
            cmd.append("vow.d.ts")
    r = subprocess.run(cmd, cwd=ui, capture_output=True, text=True)
    if r.returncode == 0:
        return
    found = False
    for line in r.stdout.splitlines():
        m = _TSC.match(line.strip())
        if m and m.group(4) == "error":
            found = True
            path = ui / m.group(1)
            shown = os.path.relpath(path) if path.resolve().is_relative_to(Path.cwd().resolve()) else str(path)
            _err(d, ui, f"{m.group(5)}: {m.group(6)}", where=(shown, int(m.group(2)), int(m.group(3))))
    if not found:
        _err(d, ui, "tsc could not check the page: " + (r.stdout + r.stderr).strip()[-600:])


# ---------- bundling ----------

def _esbuild_cmd(exe, entry, release):
    cmd = [exe, entry, "--bundle", f"--outdir={OUT}", "--entry-names=main", "--format=iife", "--target=es2020",
           "--jsx=automatic", "--log-level=error", "--color=false"]
    return cmd + (["--minify"] if release else ["--sourcemap"])


def bundle(entry_file, release, d):
    """Bundles ui/src/main.* into ui/dist/. True when there is nothing to bundle or it built."""
    ui = Path(entry_file).resolve().parent / "ui"
    entry = entry_of(ui)
    if not entry:
        return True
    exe = esbuild(ui, d)
    if not exe:
        return False
    shutil.rmtree(ui / OUT, ignore_errors=True)        # nothing left from an earlier build (a debug build's map)
    r = subprocess.run(_esbuild_cmd(exe, entry, release), cwd=ui, capture_output=True, text=True)
    if r.returncode:
        lines = [x for x in (r.stderr + r.stdout).splitlines() if x.strip()]
        _err(d, ui, "esbuild could not bundle the page: " + " ".join(lines)[-1200:],
             f"if it cannot find a package, run npm install in {ui}")
        return False
    return True


@contextlib.contextmanager
def watching(entry_file, release):
    """vowc run --app: esbuild rebuilds ui/dist/ on every save while the window is open, so Cmd-R shows it."""
    ui = Path(entry_file).resolve().parent / "ui"
    entry, exe = entry_of(ui), None
    if entry:
        exe = _local(ui, "esbuild") or shutil.which("esbuild") or _cached()
    proc = None
    if exe:
        proc = subprocess.Popen(_esbuild_cmd(exe, entry, release) + ["--watch=forever"], cwd=ui,
                                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL)
    try:
        yield
    finally:
        if proc:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


def copy_ui(ui, dest):
    """ui/ into dest, without what skipped() leaves out."""
    top = skipped(ui)
    shutil.copytree(ui, dest, ignore=lambda folder, names: [n for n in names if Path(folder) == Path(ui) and n in top
                                                            or n == "node_modules" or n.startswith(".")],
                    dirs_exist_ok=True)
