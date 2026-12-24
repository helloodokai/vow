"""The page in ui/ and the program, kept in step.

- vow.d.ts: the page's view of the program in TypeScript. For an app, `vow` with one typed function per pub fn
  (each returning a Promise), the structs and named types they take and give as `Vow.Name`, and each function's
  comment, effects and examples as its doc comment. For a --web program, the `Vow` loader of runtime/wasm/vow.js.
  Editors and tsc read it from ui/; vowc writes it on check, build and run.
- E0599: a page call `vow.NAME(...)` to a function the program does not have, or with the wrong number of
  arguments, in any .html, .js, .jsx, .ts or .tsx file of ui/ (node_modules and the bundle left out)."""
import difflib
import os
import re
from pathlib import Path

from .types import BOOL, STR, ListT, SliceT, StructT, plain, is_num

PAGE_FILES = {".html", ".htm", ".js", ".mjs", ".cjs", ".jsx", ".ts", ".tsx", ".mts"}
SKIP_DIRS = {"node_modules", "dist"}
SHELL = {"on": ["f"]}          # vow.on(f): the page hears page_send


def ui_dir(entry):
    return Path(entry).resolve().parent / "ui"


def is_page(entry):
    return (ui_dir(entry) / "index.html").is_file()


# ---------- vow.d.ts ----------

def _doc(text, indent):
    if not text.strip():
        return []
    lines = text.replace("*/", "* /").split("\n")
    return [f"{indent}/**"] + [f"{indent} * {ln}".rstrip() for ln in lines] + [f"{indent} */"]


class _Types:
    """TypeScript for the Vow types a page sees, collecting the structs and named types they mention."""

    def __init__(self, ck):
        self.ck, self.structs, self.aliases = ck, {}, {}

    def ts(self, t, top=True):
        alias = getattr(t, "alias", "")
        p = plain(t)
        if alias == "Json":
            return "string" if top else "unknown"      # inside a struct or list, the JSON goes in as it is
        if alias:
            self.aliases[alias] = "string" if p == STR else "boolean" if p == BOOL else "number"
            return f"Vow.{alias}"
        if p == STR:
            return "string"
        if p == BOOL:
            return "boolean"
        if is_num(p):
            return "number"
        if isinstance(t, (ListT, SliceT)):
            inner = self.ts(t.elem, False)
            return f"({inner})[]" if " " in inner else f"{inner}[]"
        if isinstance(t, StructT):
            if t.name not in self.structs:
                self.structs[t.name] = None                 # a struct that holds itself through a List
                self.structs[t.name] = [(n, self.ts(ft, False)) for n, ft in self.ck.inst_fields(t)]
            return f"Vow.{t.name}"
        return "unknown"

    def namespace(self):
        out = []
        for name in sorted(self.aliases):
            out += _doc(getattr(self.ck.decl_node.get(name), "doc", ""), "  ")
            out.append(f"  type {name} = {self.aliases[name]};")
        for name in sorted(self.structs):
            out += _doc(getattr(self.ck.decl_node.get(name), "doc", ""), "  ")
            out.append(f"  interface {name} {{")
            out += [f"    {n}: {t};" for n, t in self.structs[name]]
            out.append("  }")
        return ["declare namespace Vow {"] + out + ["}"] if out else []


HEAD = "// {where}vow.d.ts: written by vowc from {entry} each time it checks, builds or runs it. Do not edit.\n"

APP_SHELL = """\
/** Keys the page keeps in the keychain itself (page uses Secret("NAME")); the program never sees the value. */
declare const vowSecret: {
  readonly save: (name: string, value: string) => Promise<boolean>;
  readonly forget: (name: string) => Promise<boolean>;
};
/** Draws each camera frame on canvas (after camera_start in the program); returns a function that stops it. */
declare const vowCamera: {
  readonly preview: (canvas: HTMLCanvasElement, opts?: { mirror?: boolean; onFps?: (fps: number) => void }) => () => void;
};
/** A WebSocket the program opened and handed over with ws_to_page. It is open already: set onmessage and onclose, then send. */
interface VowSocket {
  onmessage: ((e: { data: string }) => void) | null;
  onclose: ((e: { code: number; reason: string }) => void) | null;
  /** 1 open, 2 closing, 3 closed */
  readonly readyState: number;
  send(text: string): void;
  close(): void;
}
/** id: the number ws_to_page returned. */
declare const vowSocket: (id: number) => VowSocket;
/** Opens a second page the program declares, page "call.html" uses ...; it is seen by nobody and ends with this page. */
declare const vowPage: (name: string) => VowSocket;
/** In such a page: the line to the page that opened it; close() ends this page. */
declare const vowMain: VowSocket;
/** The app's window: show() brings it forward, from a menu bar popover. */
declare const vowWindow: { readonly show: () => Promise<void> };
"""

WEB_SHELL = """\
declare namespace Vow {
  interface Result {
    code: number;
    stdout: string;
    stderr: string;
    /** every file of the in-memory folder, including those the program wrote */
    files: Record<string, Uint8Array>;
  }
  interface RunOptions {
    args?: string[];
    /** an in-memory folder: path (relative to the program's working folder) to its contents */
    files?: Record<string, string | Uint8Array>;
    /** each piece of output as it is written; stream 1 is stdout, 2 is stderr */
    onOutput?: (text: string, stream: 1 | 2) => void;
  }
  interface Program {
    run(opts?: RunOptions): Result;
  }
  type Keep = (path: string, isFolder: boolean) => boolean;
}
/** runtime/wasm/vow.js: loads app.wasm (the program, built by vowc build --web) and runs it. */
declare const Vow: {
  load(source: string | ArrayBuffer | Uint8Array): Promise<Vow.Program>;
  readDrop(data: DataTransfer, keep?: Vow.Keep): Promise<Record<string, Uint8Array>>;
  readPicked(files: FileList, keep?: Vow.Keep): Promise<Record<string, Uint8Array>>;
};
"""


def page_fns(ck, entry):
    """The pub fns of the entry file a page can call: those with JSON arguments and a JSON result."""
    from . import mcp as M
    tools = M.tool_fns(ck, entry)
    bad = {f.name for f, _ in M.problems(ck, tools, "")}
    return [f for f in tools if f.name not in bad]


def app_dts(ck, entry):
    from .mcp import describe
    types = _Types(ck)
    fns = []
    for f in page_fns(ck, entry):
        params = ", ".join(f"{n}: {types.ts(t)}" for n, t, _ in f.sig.params)
        ret = "void" if f.sig.ret is None else types.ts(f.sig.ret)
        fns += _doc(describe(f, getattr(ck, "policy", None)), "  ")
        fns.append(f"  readonly {f.name}: ({params}) => Promise<{ret}>;")
    if "on" not in {f.name for f in page_fns(ck, entry)}:
        fns += _doc("f(text) for each page_send(text) from the program's main loop.", "  ")
        fns.append("  readonly on: (f: (text: string) => void) => void;")
    out = [HEAD.format(where="ui/", entry=Path(entry).name)] + types.namespace()
    out += ["/** The program's pub functions. Each call goes to the program and its promise holds the result;"
            " a panic, a broken requires or a wrong argument rejects it. */",
            "declare const vow: {"] + fns + ["};", APP_SHELL]
    return "\n".join(out)


def web_dts(entry):
    return HEAD.format(where="ui/", entry=Path(entry).name) + WEB_SHELL


def write_dts(ck, entry, web):
    """Writes ui/vow.d.ts when it would change. Returns its path."""
    path = ui_dir(entry) / "vow.d.ts"
    text = web_dts(entry) if web else app_dts(ck, entry)
    try:
        if not path.is_file() or path.read_text(encoding="utf-8") != text:
            path.write_text(text, encoding="utf-8")
    except OSError:
        pass                      # a read-only folder: the types are a help, not part of the build
    return path


# ---------- page calls ----------

def page_sources(ui):
    for root, dirs, files in os.walk(ui):
        dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS and not d.startswith("."))
        for name in sorted(files):
            p = Path(root) / name
            if p.suffix.lower() in PAGE_FILES and name != "vow.d.ts" and not name.endswith(".d.ts"):
                yield p


_SCRIPT = re.compile(r"(<script\b[^>]*>)(.*?)(</script\s*>)", re.I | re.S)
_CALL = re.compile(r"(?<![\w$.])(?:window\s*\.\s*)?vow\s*\.\s*([A-Za-z_$][\w$]*)\s*\(")


def _blank(s):
    return re.sub(r"[^\n]", " ", s)


def code_of(path, text):
    """The file's code with comments, strings and (in HTML) everything outside <script> blanked to spaces,
    so positions stay where they are. A quote never runs past the end of its line (JSX text such as Don't)."""
    if path.suffix.lower() in (".html", ".htm"):
        keep, last = [], 0
        for m in _SCRIPT.finditer(text):
            keep.append(_blank(text[last:m.start(2)]))
            keep.append(m.group(2))
            last = m.end(2)
        keep.append(_blank(text[last:]))
        text = "".join(keep)
    out, i, n = list(text), 0, len(text)
    while i < n:
        c = text[i]
        if c == "/" and text.startswith("//", i):
            j = text.find("\n", i)
            lo, hi = i, (n if j < 0 else j)
            nxt = hi
        elif c == "/" and text.startswith("/*", i):
            j = text.find("*/", i + 2)
            lo, hi = i, (n if j < 0 else j + 2)
            nxt = hi
        elif c in "'\"`":
            j = i + 1
            while j < n and text[j] != c and (c == "`" or text[j] != "\n"):
                j += 2 if text[j] == "\\" else 1
            lo, hi = i + 1, min(j, n)          # the quotes stay: an argument that is only a string still counts
            nxt = min(j + 1, n)
        else:
            i += 1
            continue
        for k in range(lo, hi):
            if out[k] != "\n":
                out[k] = " "
        i = nxt
    return "".join(out)


def _args(code, start):
    """The number of arguments of the call whose ( is at start, or None when it cannot be told (a spread, or
    the file ends first)."""
    depth, count, seen = 0, 0, False
    for i in range(start, len(code)):
        c = code[i]
        if c in "([{":
            depth += 1
            if depth > 1:
                seen = True
        elif c in ")]}":
            depth -= 1
            if depth == 0:
                return count + 1 if seen else count
        elif depth == 1:
            if c == ",":
                count, seen = count + (1 if seen else 0), False
            elif code.startswith("...", i):
                return None
            elif not c.isspace():
                seen = True
    return None


def check_calls(ck, entry, d):
    """E0599 for each page call to a function the program does not have, or with the wrong number of arguments."""
    ui = ui_dir(entry)
    fns = {f.name: [n for n, _, _ in f.sig.params] for f in page_fns(ck, entry)}
    names = {**SHELL, **fns}
    for path in page_sources(ui):
        try:
            text = path.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        code = code_of(path, text)
        side = next((p for p in getattr(ck, "side_pages", []) if path == ui / p.name), None)
        shown = os.path.relpath(path) if path.is_relative_to(Path.cwd()) else str(path)
        for m in _CALL.finditer(code):
            name = m.group(1)
            line = code.count("\n", 0, m.start(1)) + 1
            col = m.start(1) - (code.rfind("\n", 0, m.start(1)) + 1) + 1
            where = (shown, line, col)
            if name not in names:
                near = difflib.get_close_matches(name, list(names), n=1, cutoff=0.7)
                have = ", ".join(sorted(fns)) or "none"
                if near:
                    d.err("E0599", where, f"the page calls vow.{name}, and {Path(entry).name} has no pub fn {name}; "
                          f"did you mean vow.{near[0]}?", {"kind": "rename", "old": name, "new": near[0]})
                else:
                    d.err("E0599", where, f"the page calls vow.{name}, and {Path(entry).name} has no pub fn {name} "
                          f"(its pub functions: {have})",
                          f"add pub fn {name} to {Path(entry).name}, or call one it has")
                continue
            if side and name in fns and name not in side.calls:
                d.err("E0599", where, f"{side.name} calls vow.{name}, which its declaration does not list",
                      f'add it: page "{side.name}" uses ... calls {", ".join((*side.calls, name))};')
                continue
            given = _args(code, m.end() - 1)
            want = names[name]
            if given is not None and given != len(want):
                d.err("E0599", where, f"vow.{name} takes {len(want)} argument{'' if len(want) == 1 else 's'}"
                      f"{' (' + ', '.join(want) + ')' if want else ''}, and the page gives it {given}",
                      f"call it as vow.{name}({', '.join(want)})")

