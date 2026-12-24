"""Command line: vowc check | build | run | test | manifest (spec section 13)."""
import json
import re
import plistlib
import os
import platform
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from .diag import Diags
from .lexer import lex
from .parser import parse
from .checker import Checker
from .analysis import analyse
from .cgen import CGen
from . import ast as A

RUNTIME = Path(__file__).resolve().parent.parent / "runtime"
USAGE = """usage:
  vowc check    FILES... [--pretty] [--web] [--mcp]
  vowc build    FILES... --web [-o DIR] [--release]    a folder a browser opens (default: web/ beside the file)
  vowc run      FILES... --web [-- ARGS...]            build it and open it in the browser
  vowc build    FILE --mcp -o OUT [--release]          an MCP tool server: every pub fn of FILE is a tool
  vowc run      FILE --mcp                             serve FILE's pub functions as MCP tools on stdio
  vowc fix      FILES... [--dry-run]   apply the compiler's suggested fixes
  vowc build    FILES... -o OUT [--release [--native]] [--unchecked] [--fast-math] [--emit-c PATH]
                                       --release runs on any CPU of this architecture; --native tunes for this machine only
  vowc run      FILES... [--release [--native]] [--unchecked] -- ARGS...
  vowc test     FILES... [--strength]   fails on a contract no test reached; writes NAME.tested.json; warns (W0610)
                                       on each deliberate change to a body no test noticed (--strength: per function)
  vowc test     FILES... --quick       the same pass or fail, without the deliberate changes: for editors
  vowc review   FILES... [--strength]   one card per function: what it may do, in plain English, and
                                        whether tests reached its contracts
  vowc review   FILES... --base REF [--markdown]   what changed since git REF: power, promises, and bodies
                                        that changed under the same header (--markdown: a PR comment)
  vowc manifest FILES...
  vowc map      SERVICE_DIRS... [-o map.html]   what a system of services may do, from their vow.policy files
  vowc doc [WORD]          every library function, optionally filtered; vowc doc E0501 explains a diagnostic
  vowc explain CODE        the same as vowc doc CODE
  vowc build    FILE --app [-o OUT] [--release]        a desktop app: a native window around FILE's ui/ folder
                                                       (macOS .app, Windows .exe, Linux executable)
  vowc run      FILE --app                             build it and open the window; Ctrl/Cmd-R reloads the page
  vowc build    FILE --app --target ios [-o OUT]       an iPhone and iPad app (.app; --target ios-simulator for the Simulator)
  vowc run      FILE --app --target ios                build it and open it in the iOS Simulator
  vowc new NAME [--server | --web | --app] [--react]   start a project folder with main.vow and AGENTS.md
                                           (--react: the page in ui/ is React + TypeScript)
  vowc deploy systemd|cron|container|lambda main.vow [--every WHEN] [--name NAME] [--port N] [-o DIR]
                           files to run it as a service, a scheduled job, a container or a Lambda function,
                           with a sandbox no wider than main's effects"""


STD = RUNTIME.parent / "std"


def import_path(spec, from_file):
    """'std/json' -> <vow>/std/json.vow ; 'util' or './util.vow' -> next to the importing file."""
    name = spec if spec.endswith(".vow") else spec + ".vow"
    if spec.startswith("std/"):
        return STD / name[4:]
    return Path(from_file).resolve().parent / name


MAIN_FN = re.compile(r"^[ \t]*(?:pub[ \t]+)?fn[ \t]+main[ \t]*\(", re.M)
IMPORT = re.compile(r'^[ \t]*import[ \t]+"([^"]+)"', re.M)


def program_of(path):
    """The entry file a module belongs to: a file with fn main in the same folder that imports it, directly or
    through other files (main.vow first). Every file shares the program's names, so a module that uses a
    name from main or from a file main imports can only be checked as part of that program. None for an entry
    file, or a file no program here imports."""
    me = Path(path).resolve()
    try:
        if MAIN_FN.search(me.read_text(encoding="utf-8")):
            return None
    except OSError:
        return None
    for cand in sorted(me.parent.glob("*.vow"), key=lambda c: (c.name != "main.vow", c.name)):
        try:
            if cand.resolve() == me or not MAIN_FN.search(cand.read_text(encoding="utf-8")):
                continue
        except OSError:
            continue
        seen, queue = set(), [cand.resolve()]
        while queue:
            f = queue.pop()
            if f in seen:
                continue
            seen.add(f)
            try:
                queue += [import_path(m, f).resolve() for m in IMPORT.findall(f.read_text(encoding="utf-8"))]
            except OSError:
                pass
        if me in seen:
            return cand
    return None


def front_end(paths, d, web=False, extra=None):
    """extra: (name, source, patch) for generated code (vowc --mcp); patch(items) runs before checking."""
    from .policy import load as load_policy
    items, links, done, pages = [], [], set(), []
    policy = load_policy(paths[0], d) if paths else None
    mod_aliases = {}
    queue = [(Path(p), None) for p in paths]
    while queue:
        p, at = queue.pop(0)
        key = str(p.resolve()) if p.exists() else str(p)
        if key in done:
            continue
        done.add(key)
        try:
            src = p.read_text(encoding="utf-8")
        except OSError as e:
            d.err("E0000", at or (str(p), 0, 0), f"cannot read file {p}: {e.strerror}")
            continue
        for it in parse(lex(src, str(p), d), src, d):
            if isinstance(it, A.Import):
                queue.append((import_path(it.path, p), it))
                al = getattr(it, "alias", None)
                if al:
                    mod_aliases[al] = str(import_path(it.path, p))
            elif isinstance(it, A.Link):
                if policy is not None and it.lib not in policy.links:
                    d.err("E0560", it, f'link {it.lib} loads C code that vowc cannot check; vow.policy needs allow link "{it.lib}";')
                if (it.kind, it.lib) not in links:
                    links.append((it.kind, it.lib))
            elif isinstance(it, A.Page):
                pages.append(it)
            else:
                items.append(it)
    for name, src, patch in extra or ():
        made = parse(lex(src, name, d), src, d)
        patch(made)
        items += made
    if d.has_errors:
        return None
    ck = Checker(items, d, web=web)
    ck.policy = policy
    ck.module_aliases = {a: os.path.normpath(t) for a, t in mod_aliases.items()}
    ck.run()
    ck.links = links
    from .page import page_reach
    ck.page = page_reach(pages, d, policy, web)
    ck.files = sorted(done)
    if d.has_errors:
        return None
    analyse(ck, d)
    return None if d.has_errors else ck


def mcp_front_end(ck, files, d, web, app=False):
    """vowc --mcp (and --app): checks the program again with the generated wrappers for its pub functions added."""
    from . import mcp as M
    tools = M.tool_fns(ck, files[0])
    code, what = ("E0590", "app function") if app else ("E0580", "MCP tool")
    if not tools:
        if app:
            d.err(code, (files[0], 1, 1), "vowc --app lets the page call the pub functions of this file, and it has none",
                  "mark each function the page may call pub")
        else:
            d.err(code, (files[0], 1, 1), "vowc --mcp serves the pub functions of this file as tools, and it has none",
                  "mark each function a client may call pub, with a // comment above it saying what it does")
        return None
    for f, msg in M.problems(ck, tools, what):
        d.err(code, f, msg)
    for f in tools:
        if not app and not getattr(f, "doc", ""):
            d.warn("W0580", f, f"MCP tool {f.name} has no description; put a // comment right above it saying what it does")
    if d.has_errors:
        return None
    src, uses = M.source(ck, tools)
    full = front_end(files, d, web=web, extra=[(M.GEN_FILE, src, M.patch_uses(uses))])
    if full:
        entry = Path(files[0]).resolve()
        name = entry.parent.name if entry.stem == "main" else entry.stem     # examples/mcp_notes/main.vow is "mcp_notes"
        full.mcp = {"tools": M.tools_json(full, tools), "name": name, "fns": {f.name for f in tools}}
        if app:
            from .app import page_js, title, chrome
            full.mcp["app"] = {"js": page_js(full, tools), "ui": str(entry.parent / "ui"), "title": title(name),
                               "chrome": json.dumps(chrome(entry.parent / "ui")[0])}
    return full


def page_pass(ck, files, d, web, mcp_only=False):
    """The page in ui/ beside the entry file: writes ui/vow.d.ts and checks the page's vow.x(...) calls (E0599).
    A --web program's page gets the loader's types; a program with pub functions, or built --app, is an app."""
    from . import ui_types as U
    if ck is None or mcp_only or not U.is_page(files[0]):
        return ck
    entry = Path(files[0])
    if entry.name != "main.vow" and (entry.parent / "main.vow").is_file():
        return ck   # the page is main.vow's: checking another file of the program leaves it and its types alone
    from .ui_bundle import entry_of, typecheck
    if web:
        U.write_dts(ck, files[0], web=True)
    elif U.page_fns(ck, files[0]) or getattr(ck, "mcp", None):
        U.check_calls(ck, files[0], d)
        U.write_dts(ck, files[0], web=False)
    else:
        return ck
    if entry_of(U.ui_dir(files[0])):
        typecheck(U.ui_dir(files[0]), d)
    return None if d.has_errors else ck


def report(d, pretty):
    for x in d.items:
        print(x.pretty() if pretty else x.to_json(), file=sys.stderr)


def c_compiler():
    if platform.system() == "Windows":     # MinGW-w64 gcc: clang on Windows usually expects Visual Studio's headers
        return os.environ.get("VOW_CC") or shutil.which("gcc") or "gcc"
    return os.environ.get("VOW_CC") or shutil.which("clang") or shutil.which("cc") or "gcc"


def cpu_flags(machine, system, native):
    """The CPU a release build is made for (docs/decisions/0001-portable-release-builds.md)."""
    x86, arm64 = machine in ("x86_64", "AMD64"), machine in ("aarch64", "arm64", "ARM64")
    if native:
        return ["-march=native" if x86 else "-mcpu=native"]
    if x86:
        return ["-march=x86-64"]            # named, since some distributions build their compiler for newer CPUs only
    if arm64:
        return ["-mcpu=apple-m1" if system == "Darwin" else "-march=armv8-a"]
    return []


def cc_flags(release, unchecked, fast_math, cross=False, native=False):
    f = ["-std=gnu11", "-fwrapv", "-fno-math-errno", f"-I{RUNTIME}",
         "-Wno-unused-variable", "-Wno-unused-function", "-Wno-unused-but-set-variable"]
    if release:
        f += ["-O3", "-DNDEBUG"] + ([] if cross else cpu_flags(platform.machine(), platform.system(), native))
    else:
        f += ["-O1", "-g", "-DVOW_DEBUG=1"]
    if unchecked:
        f.append("-DVOW_UNCHECKED=1")
    f.append("-ffast-math" if fast_math else "-ffp-contract=off")
    return f


def pim_usage(csrc, shown):
    """The words the system shows when the program first asks for the calendar, reminders, contacts, speech
    recognition, the microphone, location, photos or Face ID (macOS and iOS); empty when it uses none of them."""
    keys = {}
    if "vow_calendar_events(" in csrc:
        keys["NSCalendarsFullAccessUsageDescription"] = keys["NSCalendarsUsageDescription"] = \
            f"{shown} reads and adds events in your calendar."
    elif "vow_calendar_add(" in csrc:
        keys["NSCalendarsWriteOnlyAccessUsageDescription"] = keys["NSCalendarsUsageDescription"] = \
            f"{shown} adds events to your calendar."
    if "vow_reminders(" in csrc or "vow_reminder_" in csrc:
        keys["NSRemindersFullAccessUsageDescription"] = keys["NSRemindersUsageDescription"] = \
            f"{shown} uses your reminders."
    if "vow_contact" in csrc:
        keys["NSContactsUsageDescription"] = f"{shown} uses your contacts."
    if "vow_sp_transcribe(" in csrc:
        keys["NSSpeechRecognitionUsageDescription"] = f"{shown} turns speech into text, on this device only."
    if "vow_sp_record(" in csrc or "vow_live_listen(" in csrc or "const bool vow_app_mic = true;" in csrc:
        keys["NSMicrophoneUsageDescription"] = f"{shown} records from the microphone."
    if "vow_loc_here(" in csrc:
        keys["NSLocationWhenInUseUsageDescription"] = keys["NSLocationUsageDescription"] = f"{shown} uses where this device is."
    if "vow_photos_list(" in csrc or "vow_photo_data(" in csrc:
        keys["NSPhotoLibraryUsageDescription"] = f"{shown} reads your photos."
    if "vow_verify_user(" in csrc:
        keys["NSFaceIDUsageDescription"] = f"{shown} checks that it is you."
    return keys


def pim_apple(csrc, apple, app, out):
    """Compiler arguments for the system's own calendar, reminders and contacts (runtime/vow_pim_apple.m), and a
    folder to remove after: a command-line program carries its own Info.plist, which the system reads for the words
    it shows (an app has its bundle's)."""
    keys = pim_usage(csrc, Path(out).stem)
    if not keys or not apple:
        return [], None
    args = []
    if any(k.startswith(("NSCalendars", "NSReminders", "NSContacts")) for k in keys):
        args = [str(RUNTIME / "vow_pim_apple.m"), "-DVOW_PIM_APPLE", "-fobjc-arc",
                "-framework", "Foundation", "-framework", "EventKit", "-framework", "Contacts"]
    if "vow_calendar_add(" in csrc and "vow_calendar_events(" not in csrc:
        args.append("-DVOW_CALENDAR_WRITE_ONLY")      # it only adds: the system gives it add-only access
    tmpdir = None
    if not app:
        tmpdir = tempfile.mkdtemp(prefix="vow-plist-")
        plist = Path(tmpdir) / "Info.plist"
        keys.update({"CFBundleIdentifier": "dev.vow.cli." + "".join(c if c.isalnum() else "-" for c in Path(out).stem),
                     "CFBundleName": Path(out).stem})
        with open(plist, "wb") as fh:
            plistlib.dump(keys, fh)
        args += ["-Wl,-sectcreate,__TEXT,__info_plist," + str(plist)]
    return args, tmpdir


def compile_c(csrc, out, release=False, unchecked=False, fast_math=False, emit_c=None, links=(), extra=(), cross=False,
              native=False):
    """cross: built for another system (a phone), so no flags for this machine's CPU or its libraries.
    native: tuned for this machine's CPU, so it may not run on another."""
    if emit_c:
        Path(emit_c).write_text(csrc, encoding="utf-8")
    with tempfile.NamedTemporaryFile("w", suffix=".c", delete=False, encoding="utf-8") as fh:
        fh.write(csrc)
        cpath = fh.name
    cmd = [c_compiler(), cpath, "-o", out] + cc_flags(release, unchecked, fast_math, cross, native) + ["-lm"]
    if "vow_db_" in csrc:
        cmd += ["-DVOW_USE_SQLITE", "-lsqlite3"]
    if "vow_ov_" in csrc or "vow_pick_" in csrc:  # the overlay and pickers (runtime/vow_overlay.h)
        cmd.append("-DVOW_OVERLAY")
        if "-DVOW_IOS" in extra:
            pass
        elif not cross and platform.system() == "Darwin":
            cmd += [str(RUNTIME / "vow_overlay_mac.m"), "-fobjc-arc", "-framework", "AppKit"]
        elif not cross and platform.system() == "Windows":
            cmd += ["-lole32", "-lgdi32", "-luuid"]
    if "vow_sp_" in csrc:                      # speech and the microphone (runtime/vow_voice.h)
        cmd.append("-DVOW_VOICE")
        if "-DVOW_IOS" in extra or (not cross and platform.system() == "Darwin"):
            cmd += [str(RUNTIME / "vow_voice_apple.m"), "-fobjc-arc", "-framework", "Foundation", "-framework", "AVFoundation",
                    "-framework", "Speech"]
        elif not cross and platform.system() == "Windows":
            cmd += ["-lwinmm"]
    if "vow_live_" in csrc:                    # a live voice conversation with a realtime model (runtime/vow_live.h)
        cmd.append("-DVOW_LIVE")
        if not cross and platform.system() == "Darwin":
            cmd += ["-framework", "AudioToolbox", "-framework", "CoreFoundation"]
        elif not cross and platform.system() == "Windows":
            cmd += ["-lwinmm"]
    if "vow_loc_here" in csrc or "vow_photo" in csrc:   # where this device is, and photos (runtime/vow_media.h)
        cmd.append("-DVOW_MEDIA")
        if "-DVOW_IOS" in extra or (not cross and platform.system() == "Darwin"):
            cmd += [str(RUNTIME / "vow_media_apple.m"), "-fobjc-arc", "-framework", "Foundation", "-framework", "CoreLocation",
                    "-framework", "Photos", "-framework", "ImageIO"]
        elif not cross and platform.system() == "Windows":
            cmd += ["-lshell32", "-lole32", "-luuid"]
    if "vow_verify_user" in csrc:              # is the person there: Touch ID, Face ID, Hello, fprintd (runtime/vow_presence.h)
        cmd.append("-DVOW_PRESENCE")
        if "-DVOW_IOS" in extra or (not cross and platform.system() == "Darwin"):
            cmd += [str(RUNTIME / "vow_presence_apple.m"), "-fobjc-arc", "-framework", "Foundation", "-framework", "LocalAuthentication"]
    if "vow_sch_add" in csrc or "vow_sch_remove" in csrc or "vow_sch_list" in csrc:
        cmd.append("-DVOW_SCHEDULE")           # running later (runtime/vow_schedule.h)
    if "vow_ctl_" in csrc:                     # seeing the screen and controlling the computer (runtime/vow_control.h)
        cmd.append("-DVOW_CONTROL")
        if "-DVOW_IOS" in extra:
            pass
        elif not cross and platform.system() == "Darwin":
            cmd += [str(RUNTIME / "vow_control_mac.m"), "-fobjc-arc", "-framework", "AppKit", "-framework", "ApplicationServices",
                    "-framework", "ScreenCaptureKit", "-framework", "CoreGraphics"]
        elif not cross and platform.system() == "Windows":
            cmd += ["-lole32", "-loleaut32", "-lgdi32"]
    if "vow_notify(" in csrc and "-DVOW_IOS" not in extra and not cross and platform.system() == "Darwin":
        cmd += [str(RUNTIME / "vow_notify_mac.m"), "-DVOW_NOTIFY_MAC", "-fobjc-arc",   # notify from inside an .app comes from that app
                "-framework", "Foundation", "-framework", "UserNotifications", "-framework", "CoreServices"]
    for kind, lib in links:
        cmd += ["-framework", lib] if kind == "framework" else ["-l" + lib]
    cmd += list(extra)
    pim, plist_dir = pim_apple(csrc, "-DVOW_IOS" in extra or (not cross and platform.system() == "Darwin"), "-DVOW_APP" in extra, out)
    cmd += pim
    if cross:
        pass
    elif platform.system() == "Windows":
        cmd += ["-lws2_32", "-lwinhttp", "-lbcrypt", "-ladvapi32", "-luser32", "-lshell32", "-lpthread", "-static"]   # sockets, HTTP, randomness, credentials, desktop, threads; one .exe that needs no compiler DLLs
    elif platform.system() != "Darwin":
        cmd += ["-lpthread", "-ldl"]   # libcurl is loaded at run time, so building needs no curl headers
    r = subprocess.run(cmd, capture_output=True, text=True)
    os.unlink(cpath)
    if plist_dir:
        shutil.rmtree(plist_dir, ignore_errors=True)
    if r.returncode != 0:
        print(json.dumps({"severity": "error", "code": "E0900", "msg": "C compiler failed (a vowc bug)",
                          "detail": r.stderr[-4000:]}), file=sys.stderr)
        return False
    return True


def manifest(ck):
    out = []
    for f in ck.fn_decls:
        s = f.sig
        out.append({
            "name": f.name, "file": f.file, "line": f.line,
            "params": [{"name": n, "type": str(t), "mut": m} for n, t, m in s.params],
            "returns": str(s.ret) if s.ret else None,
            "uses": sorted(s.uses), "declared": getattr(f, "policy_uses", None) or [u for u, _ in getattr(f, "uses", [])],
            "used": sorted(getattr(s, "used", [])), "pure": not s.uses, "extern": bool(getattr(f, "extern", None)),
            "requires": [c.text for c in f.requires],
            "ensures": [c.text for c in f.ensures],
            "examples": [c.text for c in f.examples],
            "limits": {k: n for k, (n, _) in getattr(f, "limits", {}).items()},
        })
    from .agent_cmds import fn_effects
    for r in out:
        r["may"] = fn_effects(r, getattr(ck, "policy", None))    # in plain words, as the review card says it
    return out


def strength_run(ck, emit_c=None):
    """Build the tests once with every deliberate change to function bodies behind a switch and run them
    once per change. Returns [(fn, file, line, what, caught)], or None if the examples fail as written."""
    from concurrent.futures import ThreadPoolExecutor
    gen = CGen(ck, release=False, test_mode=True, mutate=True)
    csrc = gen.program()
    with tempfile.TemporaryDirectory() as td:
        exe = os.path.join(td, "vow_test")
        if not compile_c(csrc, exe, emit_c=emit_c, links=ck.links):
            return None
        cover = os.path.join(td, "reach")
        base = subprocess.run([exe], capture_output=True, text=True, env=dict(os.environ, VOW_COVER=cover))
        if base.returncode:
            return None
        gens = [line for line in base.stdout.splitlines() if " generated inputs" in line]
        skip = "," + ",".join(str(i) for i, line in enumerate(gens, 1) if not line.startswith("PASS")) + ","
        quiet = dict(stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        reach = {}                # mutated function's index -> the test runs that entered it
        try:
            for line in Path(cover).read_text().splitlines():
                if line.startswith("reach "):
                    k, *fs = line.split()[1:]
                    for f in fs:
                        reach.setdefault(int(f), []).append(k)
        except OSError:
            reach = None          # no record: try every change against every run

        def caught(k):
            env = dict(os.environ, VOW_MUT=str(k), VOW_GEN_SKIP=skip)
            if reach is not None:
                runs = reach.get(gen.reach_fns.index(gen.mutants[k - 1][0]), [])
                if not runs:
                    return False  # no test enters this function, so no test can notice the change
                env["VOW_RUNS"] = "," + ",".join(runs) + ","
            try:
                return subprocess.run([exe], env=env, timeout=60, **quiet).returncode != 0
            except subprocess.TimeoutExpired:
                return True
        with ThreadPoolExecutor(os.cpu_count() or 4) as pool:
            results = list(pool.map(caught, range(1, len(gen.mutants) + 1)))
    return [m + (c,) for m, c in zip(gen.mutants, results)]


def strength(ck, emit_c):
    """vowc test --strength: for each function, how many deliberate changes to its body the examples and
    generated inputs notice, worst first, with each change that went unnoticed."""
    runs = strength_run(ck, emit_c)
    if runs is None:
        print("strength: the examples fail as written; fix them first (vowc test)", file=sys.stderr)
        return 1
    by_fn = {}
    for fn, file, line, what, ok in runs:
        by_fn.setdefault((fn, os.path.relpath(file)), []).append((line, what, ok))
    rows = sorted(by_fn.items(), key=lambda kv: sum(ok for *_, ok in kv[1]) / len(kv[1]))
    for (fn, file), ms in rows:
        print(f"{sum(ok for *_, ok in ms)} of {len(ms)} caught  fn {fn}  {file}")
        for line, what, ok in ms:
            if not ok:
                print(f"    missed {file}:{line}  {what}")
    caught = sum(r[-1] for r in runs)
    pct = f" ({100 * caught // len(runs)}%)" if runs else ""
    print(f"strength: {caught} of {len(runs)} deliberate changes caught{pct}; each miss is behaviour no example pins down")
    return 0


def survivors(ck, pretty):
    """Part of every vowc test: each deliberate change to a body that no test noticed is a W0610 warning naming
    the change and its line. Warnings, not failures: some changes cannot be told apart by any example."""
    runs = strength_run(ck) or []
    d = Diags()
    for fn, file, line, what, ok in runs:
        if not ok:
            change = re.sub(r"^(`.*`) became (`.*`)$", r"changing \1 to \2", what)
            d.warn("W0610", (file, line, 0), f"fn {fn} line {line}: {change} kept every test passing; "
                   "add an example or an ensures that tells them apart")
    report(d, pretty)
    if runs:
        caught = sum(r[-1] for r in runs)
        print(f"{caught} of {len(runs)} deliberate changes to function bodies caught by tests")


def test(ck, entry, emit_c):
    """vowc test: run every example, scenario and generated input, then fail on any contract no test
    reached and any ensures that only bounds the result; write NAME.tested.json for vowc review."""
    from . import tested
    gen = CGen(ck, release=False, test_mode=True)
    csrc = gen.program()
    with tempfile.TemporaryDirectory() as td:
        exe = os.path.join(td, "vow_test")
        if not compile_c(csrc, exe, emit_c=emit_c, links=ck.links):
            return 1
        cover = os.path.join(td, "cover")
        code = subprocess.run([exe], env=dict(os.environ, VOW_COVER=cover)).returncode
        try:
            rows = [[int(n) for n in line.split()] for line in Path(cover).read_text().splitlines()]
        except OSError:
            rows = []
    rec = tested.build(ck, gen.cover, rows, code == 0, entry)
    bad = tested.problems(ck, rec)
    focus = getattr(ck, "focus", None)
    if focus:
        rec["fns"] = {n: r for n, r in rec["fns"].items() if (Path(entry).parent / r["file"]).resolve() == focus}
        rec["files"] = {f: h for f, h in rec["files"].items() if (Path(entry).parent / f).resolve() == focus}
        bad = [b for b in bad if Path(b[0]).resolve() == focus]
    for file, line, msg in bad:
        print(f"FAIL {os.path.relpath(file)}:{line}  {msg}")
    open_fns = {f.name for f in tested.checked_fns(ck) if not tested.untestable(f) and f.name in rec["fns"]}
    rows = [(name in open_fns, row) for name, f in rec["fns"].items() for row in f["requires"] + f["ensures"]]
    total = sum(1 for testable, _ in rows if testable)
    shut = len(rows) - total
    if rows:
        print(f"{sum(1 for t, row in rows if t and sum(row))} of {total} contract clauses reached by tests"
              + (f" ({shut} more in functions tests may not reach)" if shut else ""))
    rec["passed"] = code == 0 and not bad
    try:
        text = re.sub(r"\[\s+(\d+),\s+(\d+),\s+(\d+)\s+\]", r"[\1, \2, \3]", json.dumps(rec, indent=1))
        tested.record_path(entry).write_text(text + "\n")
    except OSError:
        pass                      # a read-only folder: the run still counts, there is just no record
    return code or (1 if bad else 0)


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if not argv or argv[0] in ("-h", "--help", "help"):
        print(USAGE)
        return 0
    cmd, rest = argv[0], argv[1:]
    if cmd == "explain":                         # rustc's habit: vowc explain E0202 is vowc doc E0202
        cmd = "doc"
    if cmd == "doc":
        from .agent_cmds import doc
        if "--html" in rest:
            return doc(html=True)
        return doc(rest[0] if rest else None)
    if cmd == "new":
        from .agent_cmds import new
        names = [a for a in rest if not a.startswith("--")]
        if not names:
            print("usage: vowc new NAME [--server | --web | --app] [--react]", file=sys.stderr)
            return 2
        if "--react" in rest and not ({"--web", "--app"} & set(rest)):
            print("--react goes with --app or --web: vowc new NAME --app --react", file=sys.stderr)
            return 2
        return new(names[0], server="--server" in rest, web="--web" in rest, app="--app" in rest, react="--react" in rest)
    if cmd == "deploy":
        from .deploy import deploy
        return deploy(rest)
    run_args = []
    if "--" in rest:
        k = rest.index("--")
        rest, run_args = rest[:k], rest[k + 1:]
    flags = {a for a in rest if a.startswith("--") and a not in ("--emit-c", "--base", "--target")}
    out, emit_c, base, target, files, i = None, None, None, None, [], 0
    while i < len(rest):
        a = rest[i]
        if a == "-o":
            out, i = rest[i + 1], i + 2
            continue
        if a == "--emit-c":
            emit_c, i = rest[i + 1], i + 2
            continue
        if a == "--base":
            base, i = rest[i + 1], i + 2
            continue
        if a == "--target":
            target, i = (rest[i + 1] if i + 1 < len(rest) else ""), i + 2
            continue
        if not a.startswith("-"):
            if cmd == "run" and files and not a.endswith(".vow"):
                run_args.append(a)
            else:
                files.append(a)
        i += 1
    pretty = "--pretty" in flags
    release, unchecked, fast = "--release" in flags, "--unchecked" in flags, "--fast-math" in flags
    web, native = "--web" in flags, "--native" in flags
    if native and (cmd not in ("build", "run") or not release or web or "--app" in flags):
        print("--native goes with --release, on vowc build or run: a program tuned for this machine's CPU, "
              "which may not run on another (not with --web or --app)", file=sys.stderr)
        return 2
    if target is not None and (target not in ("ios", "ios-simulator") or "--app" not in flags or cmd not in ("build", "run", "check")):
        print("--target goes with --app: --target ios (an iPhone or iPad) or --target ios-simulator", file=sys.stderr)
        return 2
    if cmd == "map" and files:
        from .sysmap import run as system_map
        return system_map(files, out)
    known = ("check", "build", "run", "test", "manifest", "fix", "review", "doc", "new", "deploy", "map")
    if cmd not in known:
        import difflib
        near = [{"compile": "build", "lint": "check", "init": "new", "create": "new", "docs": "doc",
                 "exec": "run", "start": "run"}.get(cmd)] if cmd in ("compile", "lint", "init", "create", "docs",
                                                                     "exec", "start") else difflib.get_close_matches(cmd, known, n=1)
        print(f"vowc: unknown command '{cmd}'" + (f"; did you mean 'vowc {near[0]}'?" if near else "")
              + " (vowc --help lists them)", file=sys.stderr)
        return 2
    if cmd not in known[:7] or not files:
        print(USAGE, file=sys.stderr)
        return 2
    if cmd == "review":
        from .agent_cmds import review
        return review(files, base, "--strength" in flags, "--markdown" in flags)
    focus = None
    if cmd in ("check", "test", "fix") and len(files) == 1 and not web and "--app" not in flags and "--mcp" not in flags:
        entry = program_of(files[0])
        if entry is not None:            # a module: checked and tested as part of its program, reported on its own
            focus, files = Path(files[0]).resolve(), [str(entry)]
            try:
                files = [os.path.relpath(entry)]
            except ValueError:            # another drive, on Windows
                pass
    if cmd == "fix":
        from .fix import fix_files
        def fix_front_end(fs, d):
            ck = front_end(fs, d)
            return ck if focus is not None else page_pass(ck, fs, d, web, "--mcp" in flags)
        return fix_files(files, fix_front_end, pretty=pretty, dry="--dry-run" in flags, focus=focus)
    d = Diags()
    ck = front_end(files, d, web=web)
    if focus is not None:
        elsewhere = sum(1 for x in d.items if x.severity == "error" and Path(x.file).resolve() != focus)
        d.items = [x for x in d.items if Path(x.file).resolve() == focus]
        if elsewhere:
            d.err("E0000", (str(focus), 1, 1), f"{elsewhere} error(s) in other files of the program {files[0]}; "
                  f"vowc check {files[0]} shows them" + ("" if cmd == "check" else ", and tests need the whole program to build"))
            if cmd == "check" and not any(x.severity == "error" and x.code != "E0000" for x in d.items):
                report(d, pretty)
                return 1
        if ck is not None:
            ck.focus = focus
    app = "--app" in flags and cmd in ("build", "run", "check")
    mcp = ("--mcp" in flags or app) and cmd in ("build", "run", "check")
    if ck and mcp:
        d = Diags()           # the second pass reports everything again, with the wrappers checked too
        ck = mcp_front_end(ck, files, d, web, app)
    if ck and app:
        ck.mcp["app"]["embed"] = cmd == "build" and platform.system() != "Darwin" and not target   # one file; a bundle keeps ui/ inside
        from .app import problems as app_problems
        for msg, hint in app_problems(files[0]):
            d.err("E0591", (files[0], 1, 1), msg, hint)
        if d.has_errors:
            ck = None
    if cmd in ("check", "build", "run") and focus is None:
        ck = page_pass(ck, files, d, web, mcp and not app)
    if ck and cmd in ("build", "run") and "main" not in ck.fns and not mcp:
        d.err("E0201", (files[0], 1, 1), "no fn main to run")
        ck = None
    report(d, pretty)
    if ck is None:
        return 1
    if cmd == "check":
        return 0
    if cmd == "manifest":
        print(json.dumps(manifest(ck), indent=2))
        return 0
    if cmd == "test" and not os.environ.get("VOW_RANDOM_SEED"):
        os.environ["VOW_RANDOM_SEED"] = "1"       # examples that make tokens or seal text repeat exactly (debug builds only)
    if cmd == "test" and not os.environ.get("VOW_MODEL_CASSETTE"):
        # examples never reach a model: answers replay from NAME.cassette beside the program
        # (VOW_MODEL_MODE=record and a key record them, once)
        os.environ["VOW_MODEL_CASSETTE"] = str(Path(files[0]).resolve().with_suffix(".cassette"))
    if cmd == "test" and "--strength" in flags:
        return strength(ck, emit_c)
    if cmd == "test":
        code = test(ck, str(focus) if focus else files[0], emit_c)
        if code == 0 and "--quick" not in flags:   # --quick: pass or fail only, without the deliberate changes
            survivors(ck, pretty)
        return code
    if app or web:
        from .ui_bundle import bundle
        d = Diags()
        made = bundle(files[0], release, d)
        report(d, pretty)
        if not made:
            return 1
    csrc = CGen(ck, release=release, mcp=getattr(ck, "mcp", None), unchecked=unchecked).program()
    if app:
        from . import app as P
        if target:
            from . import ios
            if cmd == "build":
                return ios.build(ck, csrc, files[0], out, release, emit_c, simulator=target == "ios-simulator")
            return ios.run(ck, csrc, files[0], release, emit_c)
        if cmd == "build":
            return P.build(ck, csrc, files[0], out, release, emit_c)
        from .ui_bundle import watching
        with watching(files[0], release):
            return P.run(ck, csrc, files[0], release, run_args, emit_c)
    if web and cmd in ("build", "run"):
        from . import web as W
        if cmd == "build":
            folder = out or str(Path(files[0]).resolve().parent / "web")
            if not W.build(ck, csrc, files[0], folder, release, emit_c=emit_c):
                return 1
            print(f"built {folder}: serve it and open index.html, or: vowc run {files[0]} --web")
            return 0
        with tempfile.TemporaryDirectory() as td:
            if not W.build(ck, csrc, files[0], td, release, run_args, emit_c):
                return 1
            return W.serve(td)
    if cmd == "build":
        if not out:
            print("build needs -o OUT", file=sys.stderr)
            return 2
        return 0 if compile_c(csrc, out, release, unchecked, fast, emit_c, links=ck.links, native=native) else 1
    with tempfile.TemporaryDirectory() as td:
        exe = os.path.join(td, "vow_prog")
        if not compile_c(csrc, exe, release, unchecked, fast, emit_c, links=ck.links, native=native):
            return 1
        return subprocess.run([exe] + run_args).returncode
