"""Agent-facing commands: `vowc doc` (every library function, one per line),
`vowc new NAME` (a ready-to-build project folder) and `vowc review FILES`
(one review card per function: what it may do, at a glance)."""
import os
import re, sys

from .stdlib import STD

def doc(filter_word=None, html=False):
    from .stdlib_docs import entries, GROUPS
    if html:
        print(doc_html(GROUPS, entries()))
        return 0
    if filter_word and len(filter_word) == 5 and filter_word[0] in "EWew" and filter_word[1:].isdigit():
        from .errors_docs import explain
        text = explain(filter_word)
        if text is None:
            print(f"no diagnostic {filter_word.upper()}; the list is at https://helloodokai.github.io/vow/errors.html")
            return 1
        print(text)
        return 0
    shown = 0
    rows = entries()
    if filter_word:
        # names first: `vowc doc env` is env, not every note that mentions an environment
        def head(sig):
            return sig.split("(")[0].split(" ")[-1].lstrip(".")
        by_name = [r for r in rows if head(r[1]).startswith(filter_word) or f" {filter_word}" in r[1].split("(")[0]
                   or any(p.strip().split("(")[0].split(".")[-1].startswith(filter_word) for p in r[1].split(" / "))]
        rows = by_name or [r for r in rows if filter_word in f"{r[1]} {r[3]}" or filter_word in r[0].lower()]
    for group, sig, eff, note, ex, _name in rows:
        line = f"{sig:58} uses {eff or '-':12} {note}".rstrip()
        print(line)
        if ex and filter_word:
            print(f"    e.g. {ex}")
        shown += 1
    if filter_word and not shown:
        print(f"nothing in the library matches '{filter_word}'; run vowc doc for the full list")
        return 1
    return 0


def doc_anchor(sig):
    """The id of a library entry's row in docs/stdlib.html: its first name, e.g. fn-sort_by for 'xs.sort_by(less)'."""
    return "fn-" + sig.split("(")[0].split(" ")[-1].split(".")[-1].split("[")[0]


def doc_html(groups, rows):
    """The body of docs/stdlib.html: one table per group, from the same entries vowc doc prints."""
    import html as H
    out, ids = [], set()
    for title, intro, _items in groups:
        out.append(f'  <h3 class="sub">{H.escape(title)}</h3>')
        if intro:
            out.append(f"  <p>{H.escape(intro)}</p>")
        out.append('  <table class="dtable"><tr><th>Function</th><th>Effects</th><th>Note</th></tr>')
        for g, sig, eff, note, ex, _n in rows:
            if g != title:
                continue
            ex_html = f'<br><span class="ex">{H.escape(ex)}</span>' if ex else ""
            anchor = doc_anchor(sig)
            rid = f' id="{anchor}"' if anchor not in ids else ""
            ids.add(anchor)
            out.append(f'      <tr{rid}><td class="code">{H.escape(sig)}</td><td>{H.escape(eff) or "pure"}</td>'
                       f"<td>{H.escape(note)}{ex_html}</td></tr>")
        out.append("  </table>")
    return "\n".join(out)


MAIN = '''// {name}: replace this with what the program does, in one line.
// Build:  vow run main.vow        Test the examples:  vow test main.vow

fn greeting(who: str) -> str
  uses Alloc
  requires who.len > 0
  example greeting("Ada") == "Hello, Ada!"
{{
    return f"Hello, {{who}}!";
}}

fn main() uses Io, Alloc {{
    var who = "world";
    if arg_count() > 1 {{ who = arg(1); }}
    println(greeting(who));
}}

'''
WEB = r'''// __NAME__: counts the lines in every file of a folder. The same program runs in a terminal
// and in a browser, where the folder is the one you drop on the page.
//   vowc run main.vow -- some/folder      in the terminal
//   vowc run main.vow --web               in the browser

fn line_count(text: str) -> i64
  example line_count("") == 0
  example line_count("a\nb\n") == 2
  example line_count("a\nb") == 2
{
    var n = 0;
    for i in 0..text.len {
        if text[i] == 10u8 { n += 1; }
    }
    if text.len > 0 and text[text.len - 1] != 10u8 { n += 1; }
    return n;
}

fn join_path(dir: str, name: str) -> str uses Alloc
  example join_path(".", "a.txt") == "a.txt"
  example join_path("src", "a.txt") == "src/a.txt"
{
    if dir == "." { return f"{name}"; }
    return f"{dir}/{name}";
}

// every file under `dir`, in name order
fn files_under(dir: str, mut out: List[str]) uses Alloc, Fs(read) {
    for name in list_dir(dir) {
        let path = join_path(dir, name);
        if is_dir(path) { files_under(path, out); } else { out.push(path); }
    }
}

fn main() uses Io, Alloc, Fs(read) {
    var dir = ".";
    if arg_count() > 1 { dir = arg(1); }
    var files = list(str);
    files_under(dir, files);
    var total = 0;
    for f in files {
        let n = line_count(read_file(f));
        println(f"{n}  {f}");
        total += n;
    }
    println(f"{total} lines in {files.len} files");
}
'''
SERVER = r'''// __NAME__: a JSON web service with a SQLite store. Runs the same on Linux servers, Macs and Windows.
//   vowc run main.vow                 serve on $PORT (default 8080), data in $DB_PATH
//   vowc run main.vow -- 3            answer 3 requests then stop (used by tests)
// Endpoints: GET /health   GET /items   POST /items  {"title": "..."}
// The runtime handles every connection side by side; SIGTERM finishes in-flight requests, then stops.

union Route { Health, ListItems, AddItem, NotFound, }

fn route(method: str, path: str) -> Route
  example route("GET", "/health") == Route.Health
  example route("POST", "/items") == Route.AddItem
  example route("DELETE", "/items") == Route.NotFound
{
    if method == "GET" and path == "/health" { return Route.Health; }
    if method == "GET" and path == "/items" { return Route.ListItems; }
    if method == "POST" and path == "/items" { return Route.AddItem; }
    return Route.NotFound;
}

fn reply(id: i64, status: i64, json: str) uses Net {
    http_respond(id, status, list_of(["Content-Type: application/json"]), json);
}

fn handle(db: i64, ev: HttpEvent) uses Db, Net {
    match route(ev.method, ev.path) {
        Health => { reply(ev.id, 200, "{\"ok\": true}"); }
        ListItems => { reply(ev.id, 200, db_query(db, "SELECT id, title FROM items ORDER BY id", list(str))); }
        AddItem => {
            let title = trim(json_str(ev.body, "title", ""));
            if title.len == 0 { reply(ev.id, 400, "{\"error\": \"title is required\"}"); return; }
            let _ = db_exec(db, "INSERT INTO items(title) VALUES (?)", list_of([title]));
            reply(ev.id, 201, f"{{\"id\": {db_last_id(db)}, \"title\": {json_quote(title)}}}");
        }
        NotFound => { reply(ev.id, 404, "{\"error\": \"not found\"}"); }
    }
}

fn main() uses Io, Net, Db {
    let port = parse_i64(env("PORT", "8080"), 8080);
    let db = db_open(env("DB_PATH", "__NAME__.db"));
    if db < 0 { panic("could not open the database"); }
    let _ = db_exec(db, "CREATE TABLE IF NOT EXISTS items(id INTEGER PRIMARY KEY, title TEXT NOT NULL)", list(str));
    var limit = -1;
    if arg_count() > 1 { limit = parse_i64(arg(1), -1); }
    let srv = http_listen(port);
    if srv < 0 { panic("could not listen; is the port in use?"); }
    log_info(f"listening port={listen_port(srv)}");
    var served = 0;
    var running = true;
    while running and (limit < 0 or served < limit) {
        arena {
            let ev = http_next(srv);
            if ev.kind == "shutdown" { running = false; }
            if ev.kind == "request" {
                handle(db, ev);
                log_info(f"request method={ev.method} path={ev.path}");
                served += 1;
            }
        }
    }
    db_close(db);
}
'''

DOCKERFILE = '''# Build and run __NAME__ on any Linux server: docker build -t __NAME__ . && docker run -p 8080:8080 -v __NAME__-data:/data __NAME__
FROM debian:bookworm-slim AS build
RUN apt-get update && apt-get install -y --no-install-recommends python3 gcc libc6-dev libsqlite3-dev git ca-certificates && rm -rf /var/lib/apt/lists/*
RUN git clone --depth 1 https://github.com/helloodokai/vow /opt/vow
WORKDIR /src
COPY . .
ENV VOW_PORTABLE=1
RUN sh /opt/vow/bin/vowc test main.vow && sh /opt/vow/bin/vowc build main.vow -o /src/app --release

FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends libsqlite3-0 curl ca-certificates && rm -rf /var/lib/apt/lists/*
COPY --from=build /src/app /usr/local/bin/__NAME__
ENV PORT=8080 DB_PATH=/data/__NAME__.db
VOLUME /data
EXPOSE 8080
CMD ["/usr/local/bin/__NAME__"]
'''

SERVICE = '''# systemd unit: copy the built binary to /opt/__NAME__/__NAME__, then
#   sudo cp __NAME__.service /etc/systemd/system/ && sudo systemctl enable --now __NAME__
[Unit]
Description=__NAME__ (Vow web service)
After=network.target

[Service]
ExecStart=/opt/__NAME__/__NAME__
Environment=PORT=8080
Environment=DB_PATH=/var/lib/__NAME__/__NAME__.db
StateDirectory=__NAME__
DynamicUser=yes
Restart=on-failure

[Install]
WantedBy=multi-user.target
'''


APP_MAIN = """// __NAME__: a desktop app. The page in ui/ calls the pub functions below and nothing else.
// vowc run main.vow --app      (Cmd-R in the window reloads the page after you edit ui/)

// Says hello, for the page's button.
pub fn greet(name: str) -> str uses Alloc
  example greet("Ada") == "Hello, Ada!"
{
    if name.trim() == "" { return "Hello!"; }
    return f"Hello, {name.trim()}!";
}
"""

APP_HTML = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>__TITLE__</title>
<meta name="color-scheme" content="light dark">
<style>
  :root { font: 14px/1.4 -apple-system, BlinkMacSystemFont, "Segoe UI", system-ui, sans-serif; color-scheme: light dark; }
  body { margin: 0; height: 100vh; display: grid; place-content: center; gap: 12px; text-align: center;
         background: Canvas; color: CanvasText; -webkit-user-select: none; user-select: none; cursor: default; }
  form { display: flex; gap: 8px; }
  input { font: inherit; padding: 6px 10px; border-radius: 7px; border: 1px solid color-mix(in srgb, CanvasText 20%, transparent);
          background: transparent; color: inherit; -webkit-user-select: text; user-select: text; }
  button { font: inherit; font-weight: 500; padding: 6px 14px; border: 0; border-radius: 7px; background: AccentColor; color: white; }
  h1 { font-size: 22px; font-weight: 600; margin: 0; min-height: 1.4em; }
</style>
</head>
<body>
<h1 id="out"></h1>
<form id="f"><input id="name" placeholder="Your name" autofocus><button>Greet</button></form>
<script>
  // vow.greet is written by vowc --app from the pub fn in main.vow; it returns a promise
  document.getElementById("f").addEventListener("submit", async e => {
    e.preventDefault();
    document.getElementById("out").textContent = await vow.greet(document.getElementById("name").value);
  });
</script>
</body>
</html>
"""


REACT_APP_MAIN = """// __NAME__: a desktop app whose page is React and TypeScript, in ui/src. It calls the pub functions below
// and nothing else; ui/vow.d.ts, written by vowc, types them for the page.
//   cd ui && npm install           (once: React, esbuild and TypeScript, into ui/node_modules)
//   vowc run main.vow --app        (Cmd-R in the window reloads the page after you edit ui/src)

// What the page shows for some text.
struct Counts { words: i64, letters: i64, }

// Says hello, for the page's button.
pub fn greet(name: str) -> str uses Alloc
  example greet("Ada") == "Hello, Ada!"
  example greet("  ") == "Hello!"
{
    if name.trim() == "" { return "Hello!"; }
    return f"Hello, {name.trim()}!";
}

// Counts the words and letters in text.
pub fn count(text: str) -> Counts uses Alloc
  example count("hi there") == Counts { words: 2, letters: 7, }
  example count("") == Counts { words: 0, letters: 0, }
{
    var letters = 0;
    for i in 0..text.len {
        if text[i] != 32u8 { letters += 1; }
    }
    return Counts { words: text.words().len, letters: letters, };
}
"""

REACT_WEB_MAIN = """// __NAME__: a program that runs in a browser, with a page in React and TypeScript (ui/src).
// The page runs the whole program with the arguments you type, as a terminal would.
//   cd ui && npm install           (once: React, esbuild and TypeScript, into ui/node_modules)
//   vowc run main.vow --web        (or in a terminal: vowc run main.vow -- some words)

fn shout(words: str) -> str uses Alloc
  example shout("hi there") == "HI THERE!"
  example shout("") == "!"
{
    return f"{words.to_upper()}!";
}

fn main() uses Io, Alloc {
    var words = list(str);
    for i in 1..arg_count() { words.push(arg(i)); }
    println(shout(join(words, " ")));
}
"""

REACT_HTML = """<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>__TITLE__</title>
<meta name="color-scheme" content="light dark">
<style>
  :root { font: 14px/1.4 -apple-system, BlinkMacSystemFont, "Segoe UI", system-ui, sans-serif; color-scheme: light dark; }
  body { margin: 0; min-height: 100vh; display: grid; place-content: center; text-align: center;
         background: Canvas; color: CanvasText; cursor: default; }
  main { display: grid; gap: 12px; padding: 24px; }
  form { display: flex; gap: 8px; }
  input { font: inherit; padding: 6px 10px; border-radius: 7px; border: 1px solid color-mix(in srgb, CanvasText 20%, transparent);
          background: transparent; color: inherit; }
  button { font: inherit; font-weight: 500; padding: 6px 14px; border: 0; border-radius: 7px; background: AccentColor; color: white; }
  h1 { font-size: 22px; font-weight: 600; margin: 0; min-height: 1.4em; }
  p { margin: 0; opacity: .7; min-height: 1.4em; }
</style>
</head>
<body>
<div id="root"></div>
__SCRIPTS__
</body>
</html>
"""

REACT_MAIN_TSX = """// The page's start: React draws App into #root. vowc bundles this with esbuild into dist/main.js.
import { createRoot } from "react-dom/client";
import { App } from "./App";

createRoot(document.getElementById("root")!).render(<App />);
"""

REACT_APP_TSX = """// The page: what it is made of. Each part is its own component in components/, one per file, and calls only the
// pub functions of main.vow it needs (vow.greet, vow.count; ui/vow.d.ts types them). App only puts them together.
import { useState } from "react";
import { Greeting } from "./components/Greeting";
import { NameForm } from "./components/NameForm";
import { WordCount } from "./components/WordCount";

export function App() {
  const [name, setName] = useState<string | null>(null);   // null until the form is sent

  return (
    <main>
      <Greeting name={name} />
      <NameForm onSend={setName} />
      <WordCount text={name} />
    </main>
  );
}
"""

REACT_GREETING_TSX = """// The greeting for a name, from vow.greet.
import { useEffect, useState } from "react";

export function Greeting({ name }: { name: string | null }) {
  const [hello, setHello] = useState("");

  useEffect(() => {
    if (name !== null) vow.greet(name).then(setHello);
  }, [name]);

  return <h1>{hello}</h1>;
}
"""

REACT_NAME_FORM_TSX = """// Where the person types a name; sends it up when they press Greet.
import { useState, type FormEvent } from "react";

export function NameForm({ onSend }: { onSend: (name: string) => void }) {
  const [name, setName] = useState("");

  function submit(e: FormEvent) {
    e.preventDefault();
    onSend(name);
  }

  return (
    <form onSubmit={submit}>
      <input value={name} onChange={e => setName(e.target.value)} placeholder="Your name" autoFocus />
      <button>Greet</button>
    </form>
  );
}
"""

REACT_WORD_COUNT_TSX = """// How many words and letters some text has, from vow.count.
import { useEffect, useState } from "react";

export function WordCount({ text }: { text: string | null }) {
  const [counts, setCounts] = useState<Vow.Counts | null>(null);

  useEffect(() => {
    if (text !== null) vow.count(text).then(setCounts);
  }, [text]);

  return <p>{counts && `${counts.words} words, ${counts.letters} letters`}</p>;
}
"""

REACT_WEB_APP_TSX = """// The page: what it is made of. Each part is its own component in components/, one per file.
// Vow.load runs the program (app.wasm, built by vowc --web); ui/vow.d.ts types it.
import { useState } from "react";
import { WordsForm } from "./components/WordsForm";

export function App() {
  const [out, setOut] = useState("");

  async function run(words: string) {
    const program = await Vow.load("app.wasm");
    const r = program.run({ args: words.split(" ").filter(w => w !== "") });
    setOut(r.code === 0 ? r.stdout : r.stderr);
  }

  return (
    <main>
      <h1>{out}</h1>
      <WordsForm onSend={run} />
    </main>
  );
}
"""

REACT_WORDS_FORM_TSX = """// Where the person types the words to run the program with.
import { useState, type FormEvent } from "react";

export function WordsForm({ onSend }: { onSend: (words: string) => void }) {
  const [words, setWords] = useState("");

  function submit(e: FormEvent) {
    e.preventDefault();
    onSend(words);
  }

  return (
    <form onSubmit={submit}>
      <input value={words} onChange={e => setWords(e.target.value)} placeholder="Some words" autoFocus />
      <button>Shout</button>
    </form>
  );
}
"""

REACT_PACKAGE = """{
  "name": "__NAME__-ui",
  "private": true,
  "dependencies": {
    "react": "^19.2.0",
    "react-dom": "^19.2.0"
  },
  "devDependencies": {
    "@types/react": "^19.2.0",
    "@types/react-dom": "^19.2.0",
    "esbuild": "0.28.2",
    "typescript": "^5.9.0"
  }
}
"""

REACT_TSCONFIG = """{
  "compilerOptions": {
    "target": "es2020",
    "lib": ["es2020", "dom", "dom.iterable"],
    "module": "esnext",
    "moduleResolution": "bundler",
    "jsx": "react-jsx",
    "strict": true,
    "noEmit": true,
    "skipLibCheck": true,
    "isolatedModules": true
  },
  "include": ["src", "vow.d.ts"]
}
"""


def react_starter(name, base, web):
    """ui/ with a React + TypeScript page: index.html, src/main.tsx, src/App.tsx putting together the components in
    src/components (one per file), package.json, tsconfig.json."""
    from .app import title
    ui = os.path.join(name, "ui")
    os.makedirs(os.path.join(ui, "src", "components"))
    scripts = ('<script src="vow.js"></script>\n<script src="dist/main.js"></script>' if web
               else '<script src="dist/main.js"></script>')
    files = {"main.vow": (REACT_WEB_MAIN if web else REACT_APP_MAIN).replace("__NAME__", base),
             "ui/index.html": REACT_HTML.replace("__TITLE__", title(base)).replace("__SCRIPTS__", scripts),
             "ui/src/main.tsx": REACT_MAIN_TSX,
             "ui/src/App.tsx": REACT_WEB_APP_TSX if web else REACT_APP_TSX,
             **({"ui/src/components/WordsForm.tsx": REACT_WORDS_FORM_TSX} if web else
                {"ui/src/components/Greeting.tsx": REACT_GREETING_TSX,
                 "ui/src/components/NameForm.tsx": REACT_NAME_FORM_TSX,
                 "ui/src/components/WordCount.tsx": REACT_WORD_COUNT_TSX}),
             "ui/package.json": REACT_PACKAGE.replace("__NAME__", base.lower().replace("_", "-")),
             "ui/tsconfig.json": REACT_TSCONFIG,
             "ui/.gitignore": "node_modules/\ndist/\nvow.d.ts\n"}
    for rel, text in files.items():
        with open(os.path.join(name, rel), "w", encoding="utf-8") as f:
            f.write(text)


def new(name, server=False, web=False, app=False, react=False):
    if os.path.exists(name):
        print(f"{name} already exists", file=sys.stderr)
        return 1
    os.makedirs(name)
    base = os.path.basename(os.path.normpath(name))
    if react:
        react_starter(name, base, web)
    elif app:
        from .app import title
        os.makedirs(os.path.join(name, "ui"))
        with open(os.path.join(name, "main.vow"), "w", encoding="utf-8") as f:
            f.write(APP_MAIN.replace("__NAME__", base))
        with open(os.path.join(name, "ui", "index.html"), "w", encoding="utf-8") as f:
            f.write(APP_HTML.replace("__TITLE__", title(base)))
    elif web:
        with open(os.path.join(name, "main.vow"), "w", encoding="utf-8") as f:
            f.write(WEB.replace("__NAME__", base))
    elif server:
        files = {"main.vow": SERVER, "Dockerfile": DOCKERFILE, f"{base}.service": SERVICE}
        for fname, text in files.items():
            with open(os.path.join(name, fname), "w", encoding="utf-8") as f:
                f.write(text.replace("__NAME__", base))
    else:
        with open(os.path.join(name, "main.vow"), "w", encoding="utf-8") as f:
            f.write(MAIN.format(name=base))
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    guide = os.path.join(here, "AGENTS.md")
    if os.path.exists(guide):
        with open(guide, encoding="utf-8") as src, open(os.path.join(name, "AGENTS.md"), "w", encoding="utf-8") as dst:
            dst.write(src.read())
    if react:
        print(f"created {name}/main.vow, a React page in {name}/ui and {name}/AGENTS.md")
        print(f"next: cd {name}/ui && npm install && cd .. && vowc run main.vow {'--web' if web else '--app'}")
        return 0
    print(f"created {name}/main.vow{', ' + name + '/ui/index.html' if app else ''} and {name}/AGENTS.md")
    if app:
        print(f"next: cd {name} && vowc run main.vow --app")
    if web:
        print(f"next: cd {name} && vowc run main.vow --web")
    return 0


def fs_in_english(e):
    from .types import fs_parts
    modes, scopes = fs_parts(e)
    what = {frozenset({"read"}): "reads files", frozenset({"write"}): "writes, creates or deletes files"}.get(
        frozenset(modes), "reads and writes files")
    if not scopes:
        return what
    if scopes == {"picked"}:
        return what.removesuffix(" files") + " only files you pick"
    where = [{"args": "paths given on the command line", "picked": "what you pick"}.get(s, s) for s in sorted(scopes)]
    return f"{what} only under {' or '.join(where)}"


def db_in_english(e):
    from .types import scope_parts
    modes, tables = scope_parts(e)
    what = {frozenset({"read"}): "reads the database", frozenset({"write"}): "changes the database"}.get(
        frozenset(modes), "full database access")
    return what + (" only in tables " + ", ".join(t.strip('"') for t in sorted(tables)) if tables else "")


def net_in_english(e):
    """Net, Net("a.com"), Net(read, "a.com", "b.com"): where it may reach, and "(reading only)" for Net(read)."""
    from .types import scope_parts
    modes, hosts = scope_parts(e)
    ro = " (reading only)" if "write" not in modes else ""
    if not hosts:
        return "network access (any host" + (", reading only)" if ro else ")")
    return "network only to " + ", ".join(a for a in e[4:-1].split(",") if a in hosts) + ro


def sandbox_in_english(pol):
    """What the vow.policy OS sandbox leaves a program it runs (Proc) or C code (Ffi) able to do, or None when
    nothing holds them: no vow.policy, or one allowing a desktop effect, which runs without the OS sandbox."""
    from .policy import sandbox_profile
    from .types import eff_base
    if pol is None or sandbox_profile(pol.sandbox_effects()) is None:
        return None
    effs = pol.sandbox_effects()
    files = [fs_in_english(e) for e in sorted(effs) if eff_base(e) == "Fs"] or ["no files but the system's own"]
    net = "the network, any host" if {eff_base(e) for e in effs} & {"Net", "Model", "Mcp"} else "no network"
    return ", ".join(files + [net])


def desktop_in_policy(pol):
    """The desktop effects vow.policy allows: each one takes the OS sandbox away."""
    from .policy import DESKTOP
    from .types import eff_base
    return sorted({eff_base(e) for e in pol.sandbox_effects()} & DESKTOP) if pol is not None else []


def effects_in_english(effs, sandbox=None):
    """sandbox: what the vow.policy OS sandbox holds the program to (sandbox_in_english), None with no OS sandbox."""
    from .types import satisfies
    effs = {e.replace("*", "") for e in effs}
    effs = {e for e in effs if not any(o != e and satisfies(e, {o}) for o in effs)}   # drop what a wider one covers
    parts = []
    for e in sorted(effs):
        if e == "Alloc":
            continue
        if e == "Microphone" and "Model" in effs:     # realtime_listen: the sound itself leaves the machine
            parts.append("listens through the microphone and may send what it hears to AI models"); continue
        if e.split("(")[0] == "Fs": parts.append(fs_in_english(e))
        elif e.split("(")[0] == "Db": parts.append(db_in_english(e))
        elif e.split("(")[0] == "Net": parts.append(net_in_english(e))
        elif e == "Io": parts.append("terminal input and output")
        elif e == "Proc": parts.append("runs other programs, " + (f"which the vow.policy sandbox holds to: {sandbox}" if sandbox
                                                                   else "which can do anything you can"))
        elif e == "Env": parts.append("reads environment variables")
        elif e == "Clock": parts.append("reads the clock")
        elif e == "Rand": parts.append("randomness")
        elif e == "Par": parts.append("parallel execution")
        elif e == "Ffi": parts.append("calls C code, " + (f"which the vow.policy sandbox holds to: {sandbox}" if sandbox
                                                             else "which can do anything you can"))
        elif e == "Model": parts.append("calls AI models")
        elif e == "Mcp": parts.append("calls tools on MCP servers")
        elif e == "Secret": parts.append("reads secrets (each can only be sent to its own host)")
        elif e == "Ui": parts.append("user interface")
        elif e == "Camera": parts.append("uses the camera")
        elif e == "Clipboard(read)": parts.append("reads the clipboard")
        elif e == "Clipboard(write)": parts.append("changes the clipboard")
        elif e.startswith("Clipboard"): parts.append("reads and changes the clipboard")
        elif e.split("(")[0] in ("Calendar", "Reminders", "Contacts"):
            what = {"Calendar": "the calendar", "Reminders": "reminders", "Contacts": "contacts"}[e.split("(")[0]]
            parts.append(("reads " if e.endswith("(read)") else "changes " if e.endswith("(write)") else "reads and changes ") + what)
        elif e == "Overlay": parts.append("draws on top of the screen")
        elif e == "Pick": parts.append("asks you to pick files")
        elif e == "Speech": parts.append("speaks, and turns speech into text, on this device")
        elif e == "Microphone": parts.append("listens through the microphone")
        elif e == "Location": parts.append("knows where this device is")
        elif e == "Photos": parts.append("reads your photos")
        elif e == "Presence": parts.append("asks you to prove you're there (fingerprint, face or password)")
        elif e == "Schedule(read)": parts.append("reads when it runs itself")
        elif e.startswith("Schedule"): parts.append("schedules itself to run later" + ("" if e.endswith("(write)") else " and reads when"))
        elif e == "Screen": parts.append("sees the screen and every window")
        elif e.startswith("Screen("): parts.append("sees the windows of " + ", ".join(x.strip('"') for x in e[7:-1].split(",")))
        elif e == "Control": parts.append("controls the mouse and keyboard in any app")
        elif e.startswith("Control("): parts.append("controls " + ", ".join(x.strip('"') for x in e[8:-1].split(",")))
        elif e == "Notify": parts.append("shows notifications")
        elif e == "Open": parts.append("opens links, files and apps")
        else: parts.append(e)
    if not parts:
        if "Alloc" in effs:
            return ["allocates; otherwise pure"]
        return ["pure"]
    return parts


def review(files, base=None, strength=False, markdown=False):
    """`vowc review FILES` — one review card per function, so a person can audit
    what every function may do without reading any body.
    `--base REF` instead shows what changed since git REF: in what the program may do, in each function's
    promises (requires, ensures, examples), and each body that changed under the same header.
    `--markdown` writes that as a pull request comment."""
    from .driver import front_end
    from .diag import Diags
    d = Diags()
    ck = front_end(files, d)
    if ck is None:
        for x in d.items:
            print(x.pretty(), file=sys.stderr)
        return 1
    if base is not None:
        old = at_ref(files, base, lambda c: (permissions(c), headers(c)))
        if old is None:
            return 1
        from .tested import load
        now = (permissions(ck), headers(ck))
        print(change_report(base, old, now, ck, load(files), markdown))
        return 0
    caught = None
    if strength:
        from .driver import strength_run
        runs = strength_run(ck)
        if runs is None:
            print("strength: the examples fail as written; fix them first (vowc test)", file=sys.stderr)
            return 1
        caught = {}
        for fn, *_, ok in runs:
            n, k = caught.get(fn, (0, 0))
            caught[fn] = (n + 1, k + ok)
    from .tested import load
    for card in review_cards(ck, caught, load(files)):
        print(card)
    return 0


def fn_effects(r, pol=None):
    """What a function may do, in plain English; for main, what it actually does, and whether the
    vow.policy OS sandbox holds the program."""
    from .types import satisfies
    effs = r["uses"]
    if r["name"] == "main" and r.get("used"):
        # what main actually does, each effect in the form main declares it (Net* -> Net("host"))
        effs = [next((d for d in r["declared"] if satisfies(u, {d})), u.replace("*", "")) for u in r["used"]]
    parts = effects_in_english(set(effs), sandbox_in_english(pol))
    if r["name"] == "main" and pol is not None:
        desk = desktop_in_policy(pol)
        parts.append("runs without the OS sandbox, since vow.policy allows " + ", ".join(desk)
                     + " (vow.policy still holds every function)" if desk else "runs inside the vow.policy OS sandbox (an --app build does not, yet)")
    return parts


def permissions(ck):
    """name -> what it may do: every function, every C library, every vow.policy line."""
    from .driver import manifest
    pol = getattr(ck, "policy", None)
    out = {f"fn {r['name']}": "; ".join(fn_effects(r, pol)) for r in manifest(ck) if not r["extern"]}
    out.update({f"link {lib}": link_in_english(pol) for _, lib in getattr(ck, "links", [])})
    page = getattr(ck, "page", None)
    if page is not None and page.in_english():
        out["page"] = page.in_english()
    out.update({f"page {p.name}": p.in_english() for p in getattr(ck, "side_pages", [])})
    if pol is not None:
        out.update({"policy allow " + e + (f' in "{f}"' if f else ""): "" for e, f in pol.entries})
        out.update({f'policy allow link "{lib}"': "" for lib in pol.links})
    return out


def at_ref(files, ref, take):
    """take(checker) of the same entry file at git ref, checked out into a scratch folder; ({}, {}) when the
    file did not exist there; None (and why, on stderr) when it cannot be read or does not compile."""
    import subprocess, tempfile
    from pathlib import Path
    from .driver import front_end
    from .diag import Diags
    entry = Path(files[0]).resolve()
    root = subprocess.run(["git", "-C", str(entry.parent), "rev-parse", "--show-toplevel"],
                          capture_output=True, text=True)
    if root.returncode:
        print("vowc review --base needs the files to be in a git repository", file=sys.stderr)
        return None
    root = Path(root.stdout.strip())
    with tempfile.TemporaryDirectory() as tmp:
        import io, tarfile
        arch = subprocess.run(["git", "-C", str(root), "archive", "--format=tar", ref], capture_output=True)
        if arch.returncode:
            print(f"vowc review --base: cannot read {ref}: {arch.stderr.decode(errors='replace').strip()}", file=sys.stderr)
            return None
        with tarfile.open(fileobj=io.BytesIO(arch.stdout)) as tf:   # no shell, no tar: the same on Windows
            tf.extractall(tmp, filter="data") if hasattr(tarfile, "data_filter") else tf.extractall(tmp)
        old = [str(Path(tmp) / Path(f).resolve().relative_to(root)) for f in files]
        if not Path(old[0]).exists():
            return {}, {}
        d = Diags()
        ck = front_end(old, d)
        if ck is None:
            print(f"vowc review --base: the program at {ref} does not compile", file=sys.stderr)
            return None
        return take(ck)


def headers(ck):
    """fn name -> what a reviewer reads: its signature and promises, and a fingerprint of its body
    (the syntax tree without positions, so moving or reformatting a function is not a change)."""
    import hashlib
    out = {}
    for f in ck.fn_decls:
        if getattr(f, "extern", None):
            continue
        sig = f.sig
        out[f.name] = {"sig": "(" + ", ".join(f"{'mut ' if m else ''}{n}: {t}" for n, t, m in sig.params) + ")"
                              + (f" -> {sig.ret}" if sig.ret else ""),
                       "requires": [c.text for c in f.requires], "ensures": [c.text for c in f.ensures],
                       "examples": [c.text for c in f.examples],
                       "body": hashlib.sha256(repr(f.body).encode()).hexdigest(),
                       "untestable": bool(getattr(f, "sig", None) and _untestable(f))}
    return out


def _untestable(f):
    from .tested import untestable
    return f.name != "main" and bool(untestable(f))


def promise_diff(old, new):
    """Per function present in both: what was added to (+) or taken from (-) its signature and contracts."""
    lines = []
    for k in sorted(set(old) & set(new)):
        a, b = old[k], new[k]
        if a["sig"] != b["sig"]:
            lines.append(f"~ fn {k}{b['sig']}: was {k}{a['sig']}")
        for kind in ("requires", "ensures", "example"):
            was, now = a[kind if kind != "example" else "examples"], b[kind if kind != "example" else "examples"]
            lines += [f"- fn {k} {kind} {t}" for t in was if t not in now]
            lines += [f"+ fn {k} {kind} {t}" for t in now if t not in was]
    return lines


def body_changes(old, new):
    """(name, checked): functions whose body changed under an unchanged header, and new functions;
    checked is False when nothing in the header (no ensures, no example) would notice a wrong body."""
    out = []
    for k in sorted(new):
        b, a = new[k], old.get(k)
        same_header = a is not None and all(a[x] == b[x] for x in ("sig", "requires", "ensures", "examples"))
        if (same_header and a["body"] != b["body"]) or (a is None and k != "main"):
            out.append((k, a is None, bool(b["ensures"] or b["examples"]) or b["untestable"]))
    return out


def change_report(base, old, now, ck, rec, markdown=False):
    """Everything a pull request changes that a reviewer should read, since git ref base."""
    (old_power, old_heads), (power, heads) = old, now
    if re.fullmatch(r"[0-9a-f]{40}", base):     # a commit, as a pull request's base is: short, as git shows it
        base = base[:12]
    pw, pr = permission_diff(old_power, power), promise_diff(old_heads, heads)
    bodies = body_changes(old_heads, heads)
    quiet = [k for k, new, checked in bodies if not new and not checked]
    unchecked_new = [k for k, new, checked in bodies if new and not checked]
    changed_body = [k for k, new, checked in bodies if not new and checked]
    touched = {k for k, *_ in bodies} | {l.split()[2].split("(")[0] for l in pr} \
        | {l.split()[2].rstrip(":") for l in pw if l.split()[1] == "fn"}
    cards = [c for c in review_cards(ck, None, rec) if c.split("(")[0] in touched]
    stale = [c.split("(")[0] for c in cards if "changed since the last vowc test" in c or "untested:" in c]
    body = [f"fn {k}: body changed, header the same; its ensures and examples are what check it" for k in changed_body]
    body += [f"fn {k}: body changed, and nothing in its header checks it (no ensures, no examples): read the body"
             for k in quiet]
    body += [f"fn {k}: new, and nothing in its header checks it (no ensures, no examples): read the body"
             for k in unchecked_new]
    if not markdown:
        lines = pw + pr + body
        if stale:
            lines.append("tests: " + ", ".join(sorted(set(stale))) + " not reached by the last vowc test; run it again")
        return "\n".join(lines) if lines else f"no change in what the program may do or promises since {base}"
    out = ["<!-- vowc-review -->", f"### Vow review since `{base}`", ""]
    if not (pw or pr or body):
        return "\n".join(out + [f"No change in what the program may do or promises since `{base}`."])
    for title, lines in (("What it may do", pw), ("What it promises", pr), ("Bodies to read", body)):
        if lines:
            out += [f"**{title}**", "", "```diff" if title != "Bodies to read" else "```", *lines, "```", ""]
    if stale:
        out += ["Not reached by the last `vowc test`: " + ", ".join(f"`{s}`" for s in sorted(set(stale))), ""]
    if cards:
        out += ["<details><summary>Review cards of what changed</summary>", "", "```", *cards, "```", "</details>"]
    return "\n".join(out)


def permission_diff(old, new):
    """+ added, - removed, ~ changed; new pure functions are not news."""
    lines = []
    for k in sorted(set(old) | set(new)):
        if k not in old:
            if new[k] != "pure":
                lines.append(f"+ {k}" + (f": {new[k]}" if new[k] else ""))
        elif k not in new:
            if old[k] != "pure":
                lines.append(f"- {k}")
        elif old[k] != new[k]:
            lines.append(f"~ {k}: was {old[k]}; now {new[k]}")
    return lines


def link_in_english(pol):
    box = sandbox_in_english(pol)
    return "loads C library code, which vowc cannot check and " + (f"which the vow.policy sandbox holds to: {box}" if box
                                                                   else "which can do anything you can")


def secrets_reached(sig):
    """Every (name, host) secret this function reads, itself or through the functions it calls."""
    seen, todo, out = set(), [sig] if sig else [], []
    while todo:
        f = todo.pop()
        if id(f) in seen:
            continue
        seen.add(id(f))
        out += [p for p in getattr(f, "secrets", []) if p not in out]
        todo += list(getattr(f, "secret_calls", ()))
    return sorted(out)


def model_uses_reached(sig):
    """What a function has a model do, itself or through the functions it calls: "classifies into Mood",
    "asks a model a yes-or-no question", ... or "calls AI models" for anything open-ended."""
    seen, todo, out = set(), [sig] if sig else [], set()
    while todo:
        f = todo.pop()
        if id(f) in seen:
            continue
        seen.add(id(f))
        out |= getattr(f, "model_uses", set())
        todo += list(getattr(f, "model_calls", ()))
    return out


def review_cards(ck, caught=None, rec=None):
    from .driver import manifest
    from .tested import status
    decls = {f.name: f for f in ck.fn_decls}
    pol = getattr(ck, "policy", None)
    cards = []
    for r in manifest(ck):
        head = r["name"] + "(" + ", ".join(p["name"] for p in r["params"]) + ")"
        if r["returns"]:
            head += " -> " + str(r["returns"])
        if r["extern"]:
            cards.append(f"{head} | extern (C) | {r['file']}:{r['line']}")
            continue
        parts = fn_effects(r, pol)
        named = secrets_reached(ck.fns.get(r["name"]))
        if named:
            said = "; ".join("secrets named at run time, each only to the host it was first used with" if n == "*"
                             else f"secret {n} only to {h}" if h else f"secret {n} kept in the program (hmac, secure_equal)"
                             for n, h in named)
            parts = [said if p.startswith("reads secrets") else p for p in parts]
        uses = model_uses_reached(ck.fns.get(r["name"]))
        if uses and "calls AI models" not in uses:        # every model call is a typed decision: say which
            parts = ["; ".join(sorted(uses)) if p == "calls AI models" else p for p in parts]
        lim = (r.get("limits") or {}) if any(u.split("(")[0].rstrip("*") in ("Net", "Model") for u in r["uses"]) else {}
        if lim.get("timeout"):
            parts.append(f"gives up after {lim['timeout']}s")
        if lim.get("retries"):
            parts.append(f"retries reads {lim['retries']} times")
        card = f"{head} | {'; '.join(parts)}"
        counts = []
        if r["requires"]: counts.append(f"{len(r['requires'])} requires")
        if r["ensures"]: counts.append(f"{len(r['ensures'])} ensures")
        if r["examples"]: counts.append(f"{len(r['examples'])} examples")
        if caught is not None and r["name"] in caught:
            n, k = caught[r["name"]]
            counts.append(f"tests catch {k} of {n} changes")
        if counts:
            card += " | " + ", ".join(counts)
        for part in status(decls[r["name"]], rec) if r["name"] != "main" else []:
            card += " | " + part
        card += f" | {r['file']}:{r['line']}"
        cards.append(card)
    page = getattr(ck, "page", None)
    if page is not None and page.in_english():
        cards.append(f"page | {page.in_english()} | {page.file}:{page.line}")
    cards += [f"page {p.name} | {p.in_english()} | {p.file}:{p.line}" for p in getattr(ck, "side_pages", [])]
    for kind, lib in getattr(ck, "links", []):
        name = f"framework {lib}" if kind == "framework" else lib
        cards.append(f"link {name} | {link_in_english(pol)}")
    return cards
