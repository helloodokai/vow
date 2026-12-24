"""vowc build --app: a desktop app, a native window around the program's ui/ folder.

The page calls every pub fn of the entry file through vow.js, written here from the functions' types; the
calls go through the same argument checks as MCP tools (vowc/mcp.py, runtime/vow_mcp.h). The window, the
locked-down page and the camera are each system's own: runtime/vow_app_mac.m (AppKit, WKWebView,
AVFoundation; a signed .app bundle), vow_app_linux.c (GTK, WebKitGTK, Video4Linux; one executable) and
vow_app_win.c (Win32, WebView2, Media Foundation; one .exe). The last two embed ui/ in the program.
iPhone and iPad: vowc/ios.py and runtime/vow_app_ios.m."""
import json
import os
import platform
import plistlib
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from .types import STR, plain, eff_base

RUNTIME = Path(__file__).resolve().parent.parent / "runtime"
FRAMEWORKS = ("Cocoa", "WebKit", "AVFoundation", "CoreImage", "CoreMedia", "CoreVideo", "Carbon")   # Carbon: the menu bar key
WEBKITGTK = "webkit2gtk-4.1"
WIN_LIBS = ["-lole32", "-loleaut32", "-luuid", "-lshlwapi", "-lshell32", "-ldwmapi", "-luser32", "-lgdi32", "-ladvapi32",
            "-lmfplat", "-lmf", "-lmfreadwrite", "-lmfuuid"]

# one end of a line that carries text both ways: vowSocket, vowPage and vowMain are each one
LINE = r"""
  const line = (send, close) => {
    let state = 1, onmessage = null, onclose = null, end = null, told = false, clear = () => {};
    const early = [];                               // what came before a handler was set waits for it, and so does the end
    const tell = (f, e) => { try { if (typeof f === "function") f(e); } catch (err) { console.error(err); } };
    const closed = () => { if (state === 3 && onclose && !told) { told = true; tell(onclose, { code: end[0], reason: end[1] }); } };
    const drain = () => {
      while (early.length && (onmessage || state !== 1)) { const data = early.shift(); if (state === 1) tell(onmessage, { data }); }
      if (early.length) return;
      clear();
      if (end && state !== 3) { state = 3; closed(); }
    };
    const s = {
      get onmessage() { return onmessage; }, set onmessage(f) { onmessage = f; if (f) queueMicrotask(drain); },
      get onclose() { return onclose; }, set onclose(f) { onclose = f; if (f) queueMicrotask(closed); },
      get readyState() { return state; },
      send(text) {
        if (typeof text !== "string") throw new TypeError("send takes text; for JSON, JSON.stringify it first");
        if (text.includes("\0")) throw new TypeError("send: a message cannot hold a zero character");
        if (state === 1) send(text.replace(/[\ud800-\udfff]/gu, "\ufffd")).catch(() => {});
      },
      close() { if (state === 1) { state = 2; close().catch(() => {}); drain(); } },
    };
    return { s, hear(data) { early.push(data); drain(); }, finish(code, reason) { end = [code, reason]; drain(); },
             heard: () => early.length ? new Promise(r => { clear = r; }) : undefined };
  };
"""

# what a second page (page "call.html" uses ...) gets besides the functions it may call: the line to the app's own page
SIDE_HELPERS = r"""
  // vowMain: the page that opened this one. onmessage (e.data), send(text), close() (ends this page)
  const main = line(text => raw("_page/say", text), () => raw("_page/bye", ""));
  Object.defineProperty(window, "__vowPage", { value: (id, data) => main.hear(data) });
  Object.defineProperty(window, "vowMain", { value: main.s });
  raw("_page/ready", "").catch(() => {});
"""

# helpers the page gets besides the program's own functions
PAGE_HELPERS = r"""
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  // vowCamera.preview(canvas, {mirror, onFps}): draws each camera frame once, as soon as it exists; returns stop()
  const preview = (canvas, opts = {}) => {
    const ctx = canvas.getContext("2d");
    let seq = 0, on = true, frames = 0, since = performance.now();
    (async () => {
      while (on) {
        let r;
        try { r = await fetch(`/_vow/camera/frame?after=${seq}`); } catch (e) { await sleep(250); continue; }
        if (r.status !== 200) { if (r.headers.get("X-Vow-Camera") === "off") await sleep(250); continue; }
        seq = Number(r.headers.get("X-Vow-Frame")) || seq + 1;
        const bmp = await createImageBitmap(await r.blob());
        if (!on) { bmp.close(); break; }
        if (canvas.width !== bmp.width || canvas.height !== bmp.height) { canvas.width = bmp.width; canvas.height = bmp.height; }
        ctx.save();
        if (opts.mirror) { ctx.translate(bmp.width, 0); ctx.scale(-1, 1); }
        ctx.drawImage(bmp, 0, 0);
        ctx.restore();
        bmp.close();
        frames++;
        const now = performance.now();
        if (now - since >= 1000) { if (opts.onFps) opts.onFps(Math.round(frames * 1000 / (now - since))); frames = 0; since = now; }
      }
    })();
    return () => { on = false; };
  };
  Object.defineProperty(window, "vowCamera", { value: Object.freeze({ preview }) });
  // the window: elements marked data-vow-drag move it (a double click zooms), as a title bar would;
  // buttons, links and fields inside them, and anything marked data-vow-nodrag, still get their clicks
  const shell = name => Promise.resolve(post(`_vow/${name}`, "")).then(() => undefined, () => undefined);
  const fixed = "button, a, input, select, textarea, label, [contenteditable], [data-vow-nodrag]";
  window.addEventListener("mousedown", e => {
    if (e.button !== 0 || !e.target.closest || !e.target.closest("[data-vow-drag]") || e.target.closest(fixed)) return;
    e.preventDefault();
    shell(e.detail === 2 ? "zoom" : "drag");
  }, true);
  // vowSocket(id): the WebSocket the program opened and handed over with ws_to_page, used like the browser's own:
  // onmessage (e.data), onclose (e.code, e.reason), send(text), close(), readyState. It is open already.
  const live = new Set();
  const socket = id => {
    const l = line(text => raw(`_ws/send/${id}`, text), () => raw(`_ws/close/${id}`, ""));
    (async () => {
      let end = Number.isSafeInteger(id) && id >= 0 ? null : [1006, "not connected"];
      await null;                                   // the handlers are usually set by now
      live.add(l.s);
      while (!end) {
        let got;
        try { got = JSON.parse(await raw(`_ws/next/${id}`, "")); } catch (e) { got = { msgs: [], end: [1006, "the app did not answer"] }; }
        for (const data of got.msgs) l.hear(data);
        await l.heard();                            // a page that is not listening yet is not sent more
        end = got.end;
      }
      live.delete(l.s);
      l.finish(...end);
    })();
    return l.s;
  };
  window.addEventListener("pagehide", () => live.forEach(s => s.close()));
  Object.defineProperty(window, "vowSocket", { value: socket });
  // vowPage("call.html"): opens a second page the program declares (page "call.html" uses ...), and talks with it the
  // same way; the page itself has vowMain. The app closes it when this page reloads or goes.
  const pages = new Map();
  let opened = 0;
  const page = name => {
    const id = ++opened, l = line(text => raw("_page/send", `${id}\n${text}`), () => raw("_page/close", String(id)));
    pages.set(id, l);
    raw("_page/open", `${id}\n${name}`).catch(e => { pages.delete(id); l.finish(1006, String(e && e.message || e)); });
    return l.s;
  };
  Object.defineProperty(window, "__vowPage", { value: (id, data, code, reason) => {
    const l = pages.get(id);
    if (!l) return;
    if (data !== null) l.hear(data); else { pages.delete(id); l.finish(code, reason); }
  } });
  Object.defineProperty(window, "vowPage", { value: page });
  Object.defineProperty(window, "vowWindow", { value: Object.freeze({ show: () => shell("show") }) });
"""


def page_js(ck, tools, side=None):
    """vow.js: window.vow with one async function per pub fn, taking the Vow parameters in order. side: the second page
    (PageReach) it is for, which gets only the functions its declaration lists."""
    if side:
        tools = [f for f in tools if f.name in side.calls]
    out = ["// written by vowc --app: each pub fn of the program, as an async function",
           "(() => {",
           # WebKit (macOS, Linux) answers a message itself; WebView2 (Windows) answers with a message carrying the same id
           "  const wk = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.vow;",
           # Linux gives the page a word before this runs, so only this page can call (vow_app_linux.c)
           "  const own = window.__vowOwn ? { own: window.__vowOwn } : {};",
           "  delete window.__vowOwn;",
           "  const cw = !wk && window.chrome && window.chrome.webview;",
           "  const waiting = new Map(), heard = [];",
           "  let next = 0;",
           "  if (cw) cw.addEventListener(\"message\", e => {",
           "    const m = e.data;",
           "    if (m && typeof m.push === \"string\") { window.__vowPush(m.push); return; }",
           "    const w = m && waiting.get(m.id);",
           "    if (!w) return;",
           "    waiting.delete(m.id);",
           "    if (m.ok) w[0](m.text); else w[1](new Error(m.text));",
           "  });",
           "  const raw = (name, args) => wk ? wk.postMessage({ ...own, name, args }) : new Promise((ok, no) => {",
           "    const id = ++next;",
           "    waiting.set(id, [ok, no]);",
           "    cw.postMessage(`${id}\\n${name}\\n${args}`);",
           "  });",
           "  const post = (name, args) => raw(name, JSON.stringify(args));",
           # $-names: a Vow name never has a $, so no parameter can hide these
           "  const $text = (name, args) => post(name, args);",
           "  const $json = (name, args) => post(name, args).then(t => JSON.parse(t));",
           "  const $none = (name, args) => post(name, args).then(() => undefined);",
           "  const fns = {"]
    for f in tools:
        params = [n for n, _, _ in f.sig.params]
        r = f.sig.ret
        how = "$none" if r is None else "$text" if plain(r) == STR else "$json"
        # positional names in JS ($0, $1...), so a parameter called json, text or new is still fine
        args = "{ " + ", ".join(f"{json.dumps(n)}: ${i}" for i, n in enumerate(params)) + " }" if params else "{}"
        out.append(f"    {f.name}: ({', '.join(f'${i}' for i in range(len(params)))}) => {how}({json.dumps(f.name)}, {args}),")
    if not side and "on" not in {f.name for f in tools}:
        # vow.on(fn): fn(text) for each page_send from the program's main loop
        out.append("    on: f => { if (typeof f === \"function\") heard.push(f); },")
    if side:
        return "\n".join(out + ["  };", '  Object.defineProperty(window, "vow", { value: Object.freeze(fns) });',
                                LINE.rstrip("\n"), SIDE_HELPERS.rstrip("\n"), "})();"]) + "\n" + side.guard_js()
    out += ["  };",
            '  Object.defineProperty(window, "__vowPush", { value: t => heard.forEach(f => { try { f(t); } catch (e) { console.error(e); } }) });',
            '  Object.defineProperty(window, "vow", { value: Object.freeze(fns) });',
            # the page keeps a key in the keychain itself (page uses Secret("NAME")); the program never sees the value
            '  Object.defineProperty(window, "vowSecret", { value: Object.freeze({',
            '    save: (name, value) => Promise.resolve(post("_secret/set", { name, value: String(value) })).then(t => t === "true"),',
            '    forget: name => Promise.resolve(post("_secret/forget", { name })).then(t => t === "true"),',
            '  }) });',
            LINE.rstrip("\n"), PAGE_HELPERS.rstrip("\n"),
            "})();"]
    return "\n".join(out) + "\n" + ck.page.guard_js()


def embedded(app):
    """The files of ui/ and the icon, for a program that carries them inside (Windows, Linux)."""
    if not app.get("embed"):
        return [], b""
    from .ui_bundle import skipped
    ui = Path(app["ui"])
    left_out = skipped(ui)
    files = sorted((f.relative_to(ui).as_posix(), f.read_bytes()) for f in ui.rglob("*")
                   if f.is_file() and not any(part.startswith(".") or part == "node_modules" for part in f.relative_to(ui).parts)
                   and f.relative_to(ui).parts[0] not in left_out)
    icon = ui.parent / "icon.png"
    return files, icon.read_bytes() if icon.is_file() else b""


# Window settings live in the page, so they read the same on every platform; the shell gets them as JSON
# in vow_app_chrome: {"window": {"min_width", "min_height"}, "menubar": {"icon", "page", "width", "height", "template"}}
#   <meta name="vow-window" content="min=360x640">   (the smallest the window may be made)
#   <meta name="vow-menubar" content="icon=menubar.png; page=menubar.html; size=320x420">
#     (template=no: the icon shows in its own colours instead of being tinted to match the menu bar;
#      key=ctrl+option+k: that key, whatever app is in front, does what a click on the item does)
CHROME = {"vow-window": {"min": None},
          "vow-menubar": {"icon": None, "page": None, "size": None, "template": ("yes", "no"), "key": None}}
MODS = {"ctrl": "ctrl", "control": "ctrl", "option": "option", "alt": "option", "opt": "option",
        "cmd": "cmd", "command": "cmd", "shift": "shift"}
KEYS = set("abcdefghijklmnopqrstuvwxyz0123456789") | {f"f{i}" for i in range(1, 13)} | {"space"}


def menubar_key(text):
    """key=ctrl+option+k as (["ctrl", "option"], "k"), or None if it is not one: modifiers then one key, with at
    least one of ctrl, option and cmd (shift alone would take a letter from every app)."""
    parts = [p.strip() for p in text.lower().split("+")]
    mods, key = parts[:-1], parts[-1]
    if not mods or key not in KEYS or any(m not in MODS for m in mods):
        return None
    norm = [MODS[m] for m in mods]
    if len(set(norm)) != len(norm) or not set(norm) & {"ctrl", "option", "cmd"}:
        return None
    return sorted(norm, key=["ctrl", "option", "cmd", "shift"].index), key
_META = re.compile(r"<meta\b[^>]*>", re.I)


def _meta_attr(tag, name):
    m = re.search(r"\b" + name + r"""\s*=\s*(?:"([^"]*)"|'([^']*)')""", tag, re.I)
    return None if not m else (m.group(1) if m.group(1) is not None else m.group(2))


def chrome(ui):
    """The page's vow-window and vow-menubar settings: ({"window": {...}, "menubar": {...}}, [(message, hint)])."""
    found, bad = {}, []
    if not (ui / "index.html").is_file():
        return found, bad
    page = (ui / "index.html").read_text(errors="replace")
    for tag in _META.findall(page):
        name = (_meta_attr(tag, "name") or "").lower()
        if name not in CHROME:
            continue
        keys = CHROME[name]
        opts = {}
        for part in filter(None, (p.strip() for p in (_meta_attr(tag, "content") or "").split(";"))):
            k, _, v = (x.strip() for x in part.partition("="))
            if k not in keys:
                bad.append((f"{name} has no setting {k!r}", f"{name} takes: {', '.join(keys)}"))
            elif keys[k] and v not in keys[k]:
                bad.append((f"{name}: {k}={v!r} is not one of {', '.join(keys[k])}", f"write {k}={keys[k][-1]}"))
            else:
                opts[k] = v
        found[name.removeprefix("vow-")] = opts
    win = found.get("window")
    if win is not None and "min" in win:
        m = re.fullmatch(r"(\d+)x(\d+)", win.pop("min"))
        if not m or not all(200 <= int(n) <= 2000 for n in m.groups()):
            bad.append(("vow-window min should be WIDTHxHEIGHT, each 200 to 2000", "e.g. min=360x640, about a phone"))
        else:
            win["min_width"], win["min_height"] = int(m.group(1)), int(m.group(2))
    mb = found.get("menubar")
    if mb is not None:
        if not mb.get("icon"):
            bad.append(("vow-menubar needs an icon", 'name a picture in ui/: content="icon=menubar.png"; '
                        "black on clear, about 36 pixels high; the system tints it to match the menu bar"))
        for k in ("icon", "page"):
            f = mb.get(k)
            if f and not ((ui / f).resolve().is_file() and (ui / f).resolve().is_relative_to(ui.resolve())):
                bad.append((f"vow-menubar {k} {f} is not a file in ui/", f"put {f} in {ui}"))
        if "key" in mb:
            k = menubar_key(mb.pop("key"))
            if k is None:
                bad.append(("vow-menubar key should be modifiers and a key, e.g. key=ctrl+option+k",
                            "modifiers: ctrl, option, cmd, shift (at least one of ctrl, option, cmd); "
                            "key: a letter, a digit, f1 to f12 or space"))
            else:
                mb["key_mods"], mb["key"] = k
        size = mb.get("size", "320x420")
        m = re.fullmatch(r"(\d+)x(\d+)", size)
        if not m or not all(160 <= int(n) <= 900 for n in m.groups()):
            bad.append((f"vow-menubar size {size!r} should be WIDTHxHEIGHT, each 160 to 900", "e.g. size=320x420"))
        else:
            mb["width"], mb["height"] = int(m.group(1)), int(m.group(2))
            mb.pop("size", None)
    return found, bad


def problems(entry):
    """(message, hint) for anything that stops this file being an app."""
    ui = Path(entry).resolve().parent / "ui"
    if not (ui / "index.html").is_file():
        return [(f"an app needs its page: {ui / 'index.html'} is missing",
                 "put the page in ui/ next to the program (index.html, and its CSS and JS), or start one with: "
                 "vowc new NAME --app")]
    return chrome(ui)[1]


def _err(msg):
    print(json.dumps({"severity": "error", "code": "E0591", "msg": msg}), file=sys.stderr)


def title(name):
    return " ".join(w[:1].upper() + w[1:] for w in name.replace("-", "_").split("_") if w) or "App"


def _uses_camera(ck):
    return any(p.cam for p in (ck.page, *ck.side_pages)) or any(eff_base(u) == "Camera" for f in ck.fn_decls for u in getattr(f.sig, "uses", ()))


def _icns(png, out):
    """icon.png (square, 1024 pixels is best) as the .icns every size of Finder and the Dock asks for."""
    with tempfile.TemporaryDirectory() as td:
        sets = Path(td) / "AppIcon.iconset"
        sets.mkdir()
        for px in (16, 32, 128, 256, 512):
            for scale, name in ((1, f"icon_{px}x{px}.png"), (2, f"icon_{px}x{px}@2x.png")):
                r = subprocess.run(["sips", "-s", "format", "png", "-z", str(px * scale), str(px * scale), str(png),
                                    "--out", str(sets / name)], capture_output=True, text=True)
                if r.returncode:
                    _err(f"icon.png could not be read as an image: {r.stderr.strip()[-200:]}")
                    return False
        r = subprocess.run(["iconutil", "-c", "icns", str(sets), "-o", str(out)], capture_output=True, text=True)
        if r.returncode:
            _err(f"could not make the app icon from icon.png: {r.stderr.strip()[-200:]}")
            return False
    return True


def _bundle(ck, csrc, entry, bundle, release, emit_c, copy_ui):
    from .driver import compile_c, pim_usage
    name, shown = ck.mcp["name"], ck.mcp["app"]["title"]
    macos = bundle / "Contents" / "MacOS"
    macos.mkdir(parents=True)
    extra = [str(RUNTIME / "vow_app_mac.m"), "-DVOW_APP", "-fobjc-arc"]
    for fw in FRAMEWORKS:
        extra += ["-framework", fw]
    if not compile_c(csrc, str(macos / shown), release, emit_c=emit_c, links=ck.links, extra=extra):
        return False
    res = bundle / "Contents" / "Resources"
    res.mkdir()
    if copy_ui:
        from .ui_bundle import copy_ui
        copy_ui(Path(entry).resolve().parent / "ui", res / "ui")
    icon = Path(entry).resolve().parent / "icon.png"
    if icon.is_file() and not _icns(icon, res / "AppIcon.icns"):
        return False
    info = {"CFBundleName": shown, "CFBundleDisplayName": shown, "CFBundleExecutable": shown,
            "CFBundleIdentifier": "dev.vow.app." + "".join(c if c.isalnum() else "-" for c in name),
            "CFBundlePackageType": "APPL", "CFBundleShortVersionString": "1.0", "CFBundleVersion": "1",
            "LSMinimumSystemVersion": "12.0", "NSHighResolutionCapable": True,
            "NSSupportsAutomaticGraphicsSwitching": True}
    if (res / "AppIcon.icns").is_file():
        info["CFBundleIconFile"] = "AppIcon"
    if _uses_camera(ck):
        info["NSCameraUsageDescription"] = f"{shown} shows and uses what your camera sees."
    if any(p.rtc for p in (ck.page, *ck.side_pages)):                                     # a call first looks for a way through this network
        info["NSLocalNetworkUsageDescription"] = f"{shown} makes calls, which can go straight to devices on your network."
    info.update(pim_usage(csrc, shown))
    with open(bundle / "Contents" / "Info.plist", "wb") as fh:
        plistlib.dump(info, fh)
    sign = subprocess.run(["codesign", "--force", "--sign", "-", str(bundle)], capture_output=True, text=True)
    if sign.returncode != 0:
        _err("could not sign the app for this Mac: " + sign.stderr.strip()[-300:])
        return False
    return True


def _compile(ck, csrc, exe, release, emit_c):
    """The program and this system's shell, as one executable."""
    from .driver import compile_c
    system = platform.system()
    if system == "Windows":
        extra = [str(RUNTIME / "vow_app_win.c"), "-I", str(RUNTIME / "win"), "-DVOW_APP"] + WIN_LIBS
        if release:
            extra.append("-mwindows")                    # no console window; a debug build keeps it for messages
    else:
        flags = subprocess.run(["pkg-config", "--cflags", "--libs", WEBKITGTK], capture_output=True, text=True)
        if flags.returncode:
            _err(f"vowc --app needs WebKitGTK to build: sudo apt install libwebkit2gtk-4.1-dev "
                 f"(Fedora: webkit2gtk4.1-devel; Arch: webkit2gtk-4.1)")
            return False
        extra = [str(RUNTIME / "vow_app_linux.c"), "-DVOW_APP"] + shlex.split(flags.stdout)
    return compile_c(csrc, str(exe), release, emit_c=emit_c, links=ck.links, extra=extra)


def _exe_name(ck):
    shown = ck.mcp["app"]["title"]
    return shown + ".exe" if platform.system() == "Windows" else ck.mcp["name"].replace("_", "-")


def build(ck, csrc, entry, out, release, emit_c=None):
    system = platform.system()
    if system not in ("Darwin", "Linux", "Windows"):
        _err(f"vowc --app builds for macOS, Windows and Linux, not {system}")
        return 1
    if system != "Darwin":
        exe = Path(out) if out else Path(entry).resolve().parent / _exe_name(ck)
        if system == "Windows" and exe.suffix.lower() != ".exe":
            exe = exe.with_name(exe.name + ".exe")
        if not _compile(ck, csrc, exe, release, emit_c):
            return 1
        print(f"built {exe}: one file with its page inside; run it with: {shlex.quote(str(exe))}")
        return 0
    bundle = Path(out) if out else Path(entry).resolve().parent / f"{ck.mcp['app']['title']}.app"
    if bundle.suffix != ".app":
        bundle = bundle.with_name(bundle.name + ".app")
    if bundle.exists():
        if not (bundle / "Contents" / "Info.plist").is_file():
            _err(f"{bundle} is in the way and is not an app; move it or choose another -o")
            return 1
        shutil.rmtree(bundle)
    if not _bundle(ck, csrc, entry, bundle, release, emit_c, copy_ui=True):
        shutil.rmtree(bundle, ignore_errors=True)
        return 1
    print(f"built {bundle}: open it with: open {shlex.quote(str(bundle))}")
    if (Path(entry).resolve().parent / "vow.policy").exists():
        print("vow.policy is checked against every function; apps do not run in the OS sandbox yet")
    return 0


def run(ck, csrc, entry, release, run_args, emit_c=None):
    """Build into a scratch folder; the app reads ui/ from where it is, so a page edit shows on Reload (Ctrl/Cmd-R)."""
    system = platform.system()
    with tempfile.TemporaryDirectory() as td:
        if system == "Darwin":
            shown = ck.mcp["app"]["title"]
            bundle = Path(td) / f"{shown}.app"
            if not _bundle(ck, csrc, entry, bundle, release, emit_c, copy_ui=False):
                return 1
            exe = bundle / "Contents" / "MacOS" / shown
        elif system in ("Linux", "Windows"):
            exe = Path(td) / _exe_name(ck)
            if not _compile(ck, csrc, exe, release, emit_c):
                return 1
        else:
            _err(f"vowc --app runs on macOS, Windows and Linux, not {system}")
            return 1
        try:
            return subprocess.run([str(exe)] + run_args).returncode
        except KeyboardInterrupt:
            return 130
