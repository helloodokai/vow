"""Build the docs pages in docs/: every page gets the same head, header, sidebar, pager and footer around its own
content (kept between <!-- page --> markers), headings get ids, the generated parts of stdlib.html and
errors.html are refreshed from vowc, and docs/search.json is written for the search box.
    python3 tools/site_pages.py           rewrite docs/
    python3 tools/site_pages.py --check   exit 1 if anything is out of date (tests/run.py runs this)"""
import html as H, json, os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
from vowc.agent_cmds import doc_anchor, doc_html
from vowc.errors_docs import CODES
from vowc.stdlib_docs import GROUPS, entries

DOCS = os.path.join(ROOT, "docs")
GH = "https://github.com/helloodokai/vow"

# The sidebar, in reading order; the pager follows it too. (file, short title, page title, description)
SECTIONS = [
    ("Get started", [
        ("index.html", "Overview", "Vow: a language agents write and people review",
         "Vow is a small compiled language for AI agents to write and people to review. Every function header says what it may touch and what it promises; the compiler checks both."),
        ("install.html", "Install", "Install Vow",
         "Install vowc on macOS, Linux or Windows, check it works, and set up your editor and agent."),
        ("start.html", "The idea in 5 minutes", "Start here",
         "The whole idea of Vow in plain words: a function header that says what the body may do, checked by the compiler."),
        ("tutorial.html", "Tutorial", "Tutorial: build a real program",
         "Build a command-line expense tracker in Vow step by step: structs, examples, files, effects, tests and a release build."),
    ]),
    ("Learn", [
        ("language.html", "Language tour", "Language tour",
         "Every part of Vow, each with a working program: types, effects, contracts, scenarios, generics, function values, modules, files, HTTP, JSON, SQLite and Postgres, AI models, MCP and C."),
        ("cookbook.html", "Cookbook", "Cookbook",
         "Short, complete Vow recipes for everyday jobs: files, CLIs, HTTP servers, JSON, SQLite, AI calls, MCP tools, sorting and speed."),
        ("why-agents.html", "Why agents", "Why agents",
         "Why Vow is built for AI agents to write and people to review, and where it fits."),
        ("trust.html", "Trust and policy", "Trust and policy",
         "vow.policy, the OS sandbox on macOS, Linux and Windows, permission diffs, test strength and system maps: how to run code you did not read."),
        ("guarantees.html", "Guarantees", "What Vow guarantees, and what it doesn't",
         "Exactly what the compiler and runtime check, what tests add, and the escape hatches: Proc, Ffi, main, desktop effects and --unchecked."),
        ("rattle.html", "Vow and Rattle", "Vow and Rattle",
         "How Vow compares with Anthropic's Rattle: proved contracts down to the machine against checked contracts and enforced effects, and which to use when."),
    ]),
    ("Language", [
        ("basics.html", "Basics", "Basics: values, types and control flow",
         "Vow's syntax and types in full: statements, let and var, numbers, text, casts, operators, if, loops, match, constants and integer overflow."),
        ("functions.html", "Functions and contracts", "Functions and contracts",
         "Function headers in full: parameters and mut, requires, ensures, old, examples, scenarios, generated tests, the mutation check and struct invariants."),
        ("effects.html", "Effects", "Effects",
         "What a function may touch, in its header: every effect, fine-grained scopes for files, databases and hosts, how effects are checked and enforced, and what main may do."),
        ("data.html", "Data", "Data: structs, unions, lists and maps",
         "Structs, invariants, unions and match, missing values without null, slices, arrays, lists, maps, generics, type names and function values."),
        ("memory.html", "Memory and safety", "Memory and safety",
         "How Vow manages memory with arenas, and what it checks at run time: bounds, overflow, aliasing, read-only text, panics and release builds."),
        ("modules.html", "Modules and programs", "Modules and programs",
         "Splitting a program across files with pub and import, aliases, the entry point, command-line arguments, exit codes and parallel loops."),
    ]),
    ("Reference", [
        ("stdlib.html", "Library", "The library",
         "Every function in the Vow standard library, with its exact signature, effects and notes."),
        ("tooling.html", "The vowc command", "The vowc command",
         "Everything vowc does: check, fix, test, run, build, review, doc, manifest, map, deploy and more."),
        ("errors.html", "Error codes", "Error codes",
         "Every Vow compiler error and warning: what it means and how to fix it."),
        ("faq.html", "Help and FAQ", "Help and FAQ",
         "Answers to common questions and fixes for common problems when installing and using Vow."),
    ]),
]
SECTIONS.append(("Showcase", [
    ("built-with.html", "Built with Vow", "Built with Vow",
     "Real apps written in Vow: Noson, Space, Creed, kin, Altar and Airlock. What each one is, and what its headers let it do."),
]))
PAGES = [p for _, ps in SECTIONS for p in ps]
TOPNAV = [("start.html", "Learn"), ("basics.html", "Language"), ("cookbook.html", "Cookbook"),
          ("stdlib.html", "Library"), ("built-with.html", "Built with Vow")]

FAVICON = ("data:image/svg+xml,%3Csvg%20xmlns='http://www.w3.org/2000/svg'%20viewBox='0%200%2064%2064'%3E%3Crect%20"
           "width='64'%20height='64'%20fill='%23010101'/%3E%3Ccircle%20cx='32'%20cy='32'%20r='17'%20fill='none'%20"
           "stroke='%2332CD32'%20stroke-width='8'/%3E%3C/svg%3E")
ICON = {
    "menu": '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><path d="M4 7h16M4 12h16M4 17h16"/></svg>',
    "search": '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><circle cx="11" cy="11" r="7"/><path d="m20 20-3.5-3.5"/></svg>',
    "theme": '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2"><circle cx="12" cy="12" r="9"/><path d="M12 3a9 9 0 0 0 0 18z" fill="currentColor"/></svg>',
    "gh": '<svg viewBox="0 0 24 24" fill="currentColor"><path d="M12 .5a12 12 0 0 0-3.8 23.4c.6.1.8-.3.8-.6v-2.2c-3.3.7-4-1.4-4-1.4-.6-1.4-1.4-1.8-1.4-1.8-1.1-.7.1-.7.1-.7 1.2.1 1.8 1.2 1.8 1.2 1.1 1.8 2.8 1.3 3.5 1 .1-.8.4-1.3.8-1.6-2.7-.3-5.5-1.3-5.5-6 0-1.3.5-2.4 1.2-3.2-.1-.3-.5-1.5.1-3.2 0 0 1-.3 3.3 1.2a11.5 11.5 0 0 1 6 0c2.3-1.5 3.3-1.2 3.3-1.2.7 1.7.2 2.9.1 3.2.8.8 1.2 1.9 1.2 3.2 0 4.6-2.8 5.6-5.5 6 .4.4.8 1.1.8 2.2v3.3c0 .3.2.7.8.6A12 12 0 0 0 12 .5z"/></svg>',
}


def head(file, title, desc):
    t = H.escape(title if file == "index.html" else f"{title} · Vow")
    return f'''<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>{t}</title>
<meta name="description" content="{H.escape(desc)}">
<meta property="og:title" content="{t}">
<meta property="og:description" content="{H.escape(desc)}">
<meta name="theme-color" content="#080908">
<meta property="og:image" content="https://helloodokai.github.io/vow/img/og.png">
<meta name="twitter:card" content="summary_large_image">
<link rel="icon" href="{FAVICON}">
<script>try{{var t=localStorage.getItem("vow-theme");if(t)document.documentElement.dataset.theme=t}}catch(e){{}}</script>
<link rel="preconnect" href="https://fonts.googleapis.com">
<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>
<link href="https://fonts.googleapis.com/css2?family=Sora:wght@700;800&family=Inter:wght@400;600;700&family=JetBrains+Mono:wght@400;700&display=swap" rel="stylesheet">
<link rel="stylesheet" href="site.css">
</head>'''


def link(f, n, file):
    cur = ' aria-current="page"' if f == file else ""
    return f'<a href="{f}"{cur}>{n}</a>'


def nav_pages(f):
    """The pages a top-nav link stands for: Learn covers the first steps, Language the whole Language section."""
    if f == "start.html":
        return {"install.html", "start.html", "tutorial.html"}
    if f == "basics.html":
        return {p[0] for t, ps in SECTIONS if t == "Language" for p in ps}
    return {f}


def header(file):
    nav = "".join(link(f, n, f if file in nav_pages(f) else None) for f, n in TOPNAV)
    menu = "" if file == "index.html" else \
        f'<button class="iconbtn menubtn" type="button" aria-label="Open the docs menu" aria-expanded="false">{ICON["menu"]}</button>\n  '
    return f'''<a class="skip" href="#main">Skip to content</a>
<header class="top"><div class="top-in">
  {menu}<a class="brand" href="index.html"><span class="wordmark">V<span class="ring"></span>w</span><span class="byline">an Odokai language</span></a>
  <nav class="mainnav" aria-label="Main">{nav}</nav>
  <div class="tools">
    <button class="searchbtn" type="button" aria-label="Search the docs">{ICON["search"]}<span>Search the docs</span><kbd>/</kbd></button>
    <span class="verslot"></span>
    <button class="iconbtn themebtn" type="button" aria-label="Switch between light and dark">{ICON["theme"]}</button>
    <a class="iconbtn" href="{GH}" aria-label="Vow on GitHub">{ICON["gh"]}</a>
  </div>
</div></header>'''


def sidebar(file):
    out = ['<aside class="side" aria-label="Docs">']
    for title, ps in SECTIONS:
        out.append(f"  <h5>{title}</h5>")
        out += ["  " + link(f, n, file) for f, n, _, _ in ps]
    out += ["  <h5>Project</h5>", f'  <a href="{GH}">Source on GitHub</a>', f'  <a href="{GH}/releases">Releases</a>',
            f'  <a href="{GH}/blob/main/CHANGELOG.md">Changelog</a>', "</aside>"]
    return "\n".join(out)


def pager(file):
    i = [p[0] for p in PAGES].index(file)
    prev = f'<a class="prev" href="{PAGES[i - 1][0]}"><span>Previous</span>{PAGES[i - 1][1]}</a>' if i > 0 else ""
    nxt = f'<a class="next" href="{PAGES[i + 1][0]}"><span>Next</span>{PAGES[i + 1][1]}</a>' if i + 1 < len(PAGES) else ""
    return f'<nav class="pager" aria-label="Pages">{prev}{nxt}</nav>\n<a class="editlink" href="{GH}/edit/main/docs/{file}">Edit this page on GitHub</a>'


def footer():
    cols = "".join(f'<div><h5>{t}</h5>' + "".join(link(f, n, None) for f, n, _, _ in ps) + "</div>" for t, ps in SECTIONS)
    return f'''<footer class="site"><div class="foot-in">
  <div><span class="wordmark">V<span class="ring"></span>w</span><p class="fine">A small compiled language for AI agents to write and people to review. An <a href="https://odok.ai">Odokai</a> project, open source on <a href="{GH}">GitHub</a>. Like it? <a href="https://github.com/sponsors/helloodokai">Sponsor on GitHub</a> or <a href="https://ko-fi.com/helloodokai">tip on Ko-fi</a>.</p></div>
  {cols}
</div></footer>
<script src="site.js"></script>
</body>
</html>
'''


def slug(text, seen):
    s = re.sub(r"[^a-z0-9]+", "-", re.sub(r"<[^>]+>|&[a-z]+;", "", text).lower()).strip("-")[:60].strip("-") or "section"
    base, n = s, 2
    while s in seen:
        s, n = f"{base}-{n}", n + 1
    seen.add(s)
    return s


def with_ids(content):
    """Give every h2 and h3 an id (kept if it has one), so the table of contents and search can link to it."""
    seen = set(re.findall(r'\sid="([^"]+)"', content))

    def one(m):
        tag, attrs, inner = m.group(1), m.group(2), m.group(3)
        if re.search(r'\sid="', attrs):
            return m.group(0)
        return f'<{tag}{attrs} id="{slug(inner, seen)}">{inner}</{tag}>'
    return re.sub(r"<(h[23])([^>]*)>(.*?)</\1>", one, content, flags=re.S)


def generated(content, start, body):
    a, b = content.index(start) + len(start), content.index("<!-- end generated -->")
    return content[:a] + "\n" + body + "\n" + content[b:]


def errors_html():
    out = []
    for code, title, what, fix, bad, good in CODES:
        kind = " w" if code.startswith("W") else ""
        out.append(f'<div class="err" id="{code}"><h3><span class="code{kind}">{code}</span> {H.escape(title)}</h3>')
        out.append(f"<p>{H.escape(what)}</p><p><b>Fix.</b> {H.escape(fix)}</p>")
        if bad:
            out.append(f'<pre class="vow"><span class="codelabel">Instead of</span>{H.escape(bad)}</pre>')
        if good:
            out.append(f'<pre class="vow"><span class="codelabel">{"Write" if bad else "For example"}</span>{H.escape(good)}</pre>')
        out.append("</div>")
    return "\n".join(out)


STDLIB_MARK = "<!-- generated by: vowc doc --html (do not edit by hand; edit vowc/stdlib_docs.py) -->"
ERRORS_MARK = "<!-- generated from vowc/errors_docs.py (do not edit by hand) -->"


def page_content(file, text):
    if "<!-- page -->" in text:
        content = text[text.index("<!-- page -->") + len("<!-- page -->"):text.index("<!-- /page -->")]
    else:   # first run on a hand-written page: take what is inside <main>
        content = re.search(r"<main[^>]*>(.*)</main>", text, re.S).group(1)
    content = "\n" + content.strip("\n") + "\n"
    if file == "stdlib.html":
        content = generated(content, STDLIB_MARK, doc_html(GROUPS, entries()))
    if file == "errors.html":
        content = generated(content, ERRORS_MARK, errors_html())
    return with_ids(content)


def build(file, text):
    _, short, title, desc = next(p for p in PAGES if p[0] == file)
    content = page_content(file, text)
    if file == "index.html":
        body = f'<body class="home">\n{header(file)}\n<main id="main">\n<!-- page -->{content}<!-- /page -->\n</main>'
    else:
        body = (f'<body class="docpage">\n{header(file)}\n<div class="docs">\n{sidebar(file)}\n<main id="main" class="doc">\n'
                f'<!-- page -->{content}<!-- /page -->\n{pager(file)}\n</main>\n'
                f'<nav class="toc" aria-label="On this page"></nav>\n</div>')
    return f"{head(file, title, desc)}\n{body}\n{footer()}", content


def search_index(contents):
    out = []
    for file, short, title, _ in PAGES:
        c = contents[file]
        h1 = re.search(r"<h1[^>]*>(.*?)</h1>", c, re.S)
        out.append({"t": short, "s": strip(h1.group(1)) if h1 else title, "u": file})
        for m in re.finditer(r'<h([23])[^>]*\sid="([^"]+)"[^>]*>(.*?)</h\1>', c, re.S):
            if file == "errors.html" and m.group(1) == "3":
                continue
            out.append({"t": strip(m.group(3)), "s": short, "u": f"{file}#{m.group(2)}"})
    for _g, sig, _eff, note, _ex, _n in entries():
        out.append({"t": sig, "s": f"Library · {note}"[:120], "u": f"stdlib.html#{doc_anchor(sig)}"})
    for code, title, *_ in CODES:
        out.append({"t": f"{code} {title}", "s": "Error codes", "u": f"errors.html#{code}"})
    return json.dumps(out, ensure_ascii=False, separators=(",", ":")) + "\n"


def strip(s):
    return H.unescape(re.sub(r"<[^>]+>", "", s)).replace("\n", " ").strip()


def main(check):
    stale, contents = [], {}
    for file, *_ in PAGES:
        p = os.path.join(DOCS, file)
        old = open(p, encoding="utf-8").read()
        new, contents[file] = build(file, old)
        if new != old:
            stale.append(file)
            if not check:
                open(p, "w", encoding="utf-8").write(new)
    p = os.path.join(DOCS, "search.json")
    idx = search_index(contents)
    if not os.path.exists(p) or open(p, encoding="utf-8").read() != idx:
        stale.append("search.json")
        if not check:
            open(p, "w", encoding="utf-8").write(idx)
    if check and stale:
        print("out of date (run python3 tools/site_pages.py): " + ", ".join(stale))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main("--check" in sys.argv))
