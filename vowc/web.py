"""`vowc build --web` and `vowc run --web`: a Vow program as a folder a browser can open.

The folder holds app.wasm (the program, compiled by clang for wasm32 with runtime/wasm/vow_libc.h
standing in for the C library), vow.js (loads and runs it) and index.html (the page). The page is
runtime/wasm/index.html, unless the program's folder has its own index.html. review.txt holds the
program's review cards (vowc review), so a page can show what the program may do."""
import functools
import http.server
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import webbrowser
from pathlib import Path

from .agent_cmds import effects_in_english, review_cards

WASM = Path(__file__).resolve().parent.parent / "runtime" / "wasm"
NO_LINKER = ("vowc build --web needs wasm-ld, the WebAssembly linker (part of LLVM's lld). "
             "On a Mac: brew install lld. On Debian or Ubuntu: sudo apt-get install lld")


def linker_dir():
    """The folder holding wasm-ld, or None. Homebrew keeps lld out of PATH, so look there too."""
    found = shutil.which("wasm-ld")
    if found:
        return str(Path(found).parent)
    for d in ("/opt/homebrew/opt/lld/bin", "/usr/local/opt/lld/bin"):
        if os.path.exists(os.path.join(d, "wasm-ld")):
            return d
    return None


def compile_wasm(csrc, out, release, emit_c=None):
    from .driver import RUNTIME, c_compiler
    ld = linker_dir()
    if not ld:
        print(json.dumps({"severity": "error", "code": "E0901", "msg": NO_LINKER}), file=sys.stderr)
        return False
    if emit_c:
        Path(emit_c).write_text(csrc, encoding="utf-8")
    with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False, encoding="utf-8") as fh:
        fh.write(csrc)
        cpath = fh.name
    cc = shutil.which("clang", path=ld + os.pathsep + os.environ.get("PATH", "")) or c_compiler()   # gcc has no wasm32
    cmd = [cc, "--target=wasm32", "-nostdlib", "-DVOW_WASM", f"-I{RUNTIME}", cpath, "-o", out,
           "-mbulk-memory",       # memcpy and memset are these instructions; clang before 20 leaves them off, and memcpy calls itself
           "-std=gnu11", "-fwrapv", "-fno-math-errno", "-ffp-contract=off",
           "-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable",
           "-Wl,--no-entry", "-Wl,--export=vow_start", "-Wl,--stack-first", "-Wl,-z,stack-size=8388608"]
    cmd += ["-O3", "-DNDEBUG"] if release else ["-O2", "-DVOW_DEBUG=1"]
    env = dict(os.environ, PATH=ld + os.pathsep + os.environ.get("PATH", ""))
    r = subprocess.run(cmd, capture_output=True, text=True, env=env)
    os.unlink(cpath)
    if r.returncode != 0:
        print(json.dumps({"severity": "error", "code": "E0900", "msg": "C compiler failed (a vowc bug)",
                          "detail": r.stderr[-4000:]}), file=sys.stderr)
        return False
    return True


def page_config(ck, entry, args):
    """What the default page needs to know: the name, whether to ask for files, and main's review card."""
    main = ck.fns["main"]
    used = {u.replace("*", "") for u in main.used}
    return {"name": Path(entry).resolve().parent.name if Path(entry).name == "main.vow" else Path(entry).stem,
            "files": any(u.startswith("Fs") for u in used),
            "may": "; ".join(effects_in_english(used)),
            "args": args}


def build(ck, csrc, entry, out_dir, release, args=(), emit_c=None):
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    if not compile_wasm(csrc, str(out / "app.wasm"), release, emit_c):
        return False
    shutil.copy(WASM / "vow.js", out / "vow.js")
    root = Path(entry).resolve().parent
    cards = []
    for c in review_cards(ck):                  # file:line at the end, shown from the program's folder
        rest, _, where = c.rpartition(" | ")
        path, _, line = where.rpartition(":")
        cards.append(f"{rest} | {os.path.relpath(os.path.abspath(path), root)}:{line}")
    (out / "review.txt").write_text("\n".join(cards) + "\n", encoding="utf-8")
    own = Path(entry).resolve().parent / "index.html"
    ui = Path(entry).resolve().parent / "ui"
    if (ui / "index.html").is_file():           # a page in ui/, as an app keeps it (TypeScript bundled into dist/)
        from .ui_bundle import copy_ui
        copy_ui(ui, out)
    elif own.exists():
        shutil.copy(own, out / "index.html")
    else:
        cfg = json.dumps(page_config(ck, entry, list(args))).replace("</", "<\\/")
        (out / "index.html").write_text((WASM / "index.html").read_text(encoding="utf-8").replace("__VOW_CONFIG__", cfg))
    return True


def free_port(start=8100):
    for port in range(start, start + 100):
        with socket.socket() as s:
            try:
                s.bind(("127.0.0.1", port))
                return port
            except OSError:
                continue
    return 0


def serve(folder):
    """Serve the folder on this machine only, open the browser, and keep serving until Ctrl-C."""
    class Handler(http.server.SimpleHTTPRequestHandler):
        extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".wasm": "application/wasm",
                          ".js": "text/javascript"}

        def log_message(self, *a):
            pass

        def end_headers(self):
            self.send_header("Cache-Control", "no-store")
            super().end_headers()

    srv = http.server.ThreadingHTTPServer(("127.0.0.1", free_port()), functools.partial(Handler, directory=folder))
    url = f"http://127.0.0.1:{srv.server_address[1]}/"
    print(f"serving {url}  (Ctrl-C to stop)", flush=True)
    threading.Timer(0.2, webbrowser.open, [url]).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    srv.server_close()
    return 0
