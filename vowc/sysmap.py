"""vowc map SERVICE_DIRS...: one picture of what a system of Vow services may do, built from their
vow.policy files. Each folder is a service named after the folder, with main.vow and vow.policy.

The map only states what the policies allow, and each service is compiled against its policy, so
what the map says is what the compiler and the OS sandbox enforce. A service is called by name: a
policy entry Net("orders.internal/v1") in billing is a call to the service in the folder `orders`.

A call is typed when the caller imports a file from the callee's folder (its api.vow: the structs both
ends send with to_json/from_json), so both sides compile against one definition of the message.

system.policy, next to the service folders, holds rules about where data may go:

    never table "cards" -> Model;           // card data may never reach a model
    never table "cards" -> host "*";        // nor any outside host
    assume "orders" stops table "cards";    // a person vouches that orders passes no card data on

Data is followed conservatively: whatever a service can read may travel to every service it calls or
that calls it, unless an assume line stops it there. Assumptions are shown on the map, unchecked.
"""
import html
import os
import re
from dataclasses import dataclass, field
from pathlib import Path

from . import policy as P
from .diag import Diags
from .types import eff_args, eff_base, scope_parts

LOCAL = ("127.0.0.1", "localhost", "0.0.0.0")


@dataclass
class Service:
    name: str
    folder: Path
    policy: object = None
    problem: str = ""                                   # why the map can't vouch for this service
    calls: list = field(default_factory=list)           # Call
    uses: list = field(default_factory=list)            # (resource, how)
    ck: object = None


@dataclass
class Call:
    peer: str
    path: str
    types: list = None              # struct names from the callee's files the caller imports; None if untyped
    timeouts: list = field(default_factory=list)       # (fn, seconds or None) for each function that may make it


def resource_uses(svc, names):
    """(resource, how) for every policy entry. Resources are strings like 'table orders' or 'host api.x.com'."""
    out = []
    for e, _ in svc.policy.entries:
        base = eff_base(e)
        if base == "Db":
            modes, tables = scope_parts(e)
            for t in sorted(tables) or ["*"]:
                out.append(("table " + t.strip('"') if t != "*" else "any table", "/".join(sorted(modes))))
        elif base == "Net":
            for h in scope_parts(e)[1] or ["*"]:
                host, _, path = h.partition("/")
                peer = next((n for n in names if host == n or host.startswith(n + ".")), None)
                if peer and peer != svc.name:
                    svc.calls.append(Call(peer, "/" + path if path else ""))
                elif host in LOCAL:
                    out.append(("serves on this machine", ""))
                else:
                    out.append(("any host" if host == "*" else "host " + host, "/" + path if path else ""))
        elif base == "Fs":
            modes, folders = scope_parts(e)
            for f in sorted(folders) or ["*"]:
                where = ("any file" if f == "*" else "command-line paths" if f == "args"
                         else f"{svc.name}/{f.strip(chr(34))}")
                out.append(("files " + where, "/".join(sorted(modes))))
        elif base == "Model":
            out.append(("AI model", "sends data"))
        elif base == "Mcp":
            out.append(("MCP tools", "calls"))
        elif base == "Proc":
            out.append(("other programs", "runs"))
        elif base == "Ffi":
            out.append(("C code", "calls"))
    for lib in sorted(svc.policy.links):
        out.append((f"C library {lib}", "loads"))
    return list(dict.fromkeys(out))


def load_services(dirs):
    from .driver import front_end
    services = []
    for d in dirs:
        folder = Path(d).resolve()
        if folder.is_file():
            folder = folder.parent
        services.append(Service(folder.name, folder))
    names = [s.name for s in services]
    for s in services:
        main = s.folder / "main.vow"
        if not main.exists():
            s.problem = "no main.vow"
            continue
        s.policy = P.load(main, Diags())
        if s.policy is None:
            s.problem = "no vow.policy: it may do anything"
            continue
        diags = Diags()
        cwd = os.getcwd()
        try:
            os.chdir(s.folder)
            s.ck = front_end([str(main)], diags)
        finally:
            os.chdir(cwd)
        if s.ck is None:
            first = next(x for x in diags.items if x.severity == "error")
            s.problem = f"does not compile against its policy: {first.msg}"
        s.uses = resource_uses(s, names)
    by_name = {s.name: s for s in services}
    for s in services:
        if s.ck is None:
            continue
        for c in s.calls:
            peer_dir = str(by_name[c.peer].folder) + os.sep
            shared = [f for f in s.ck.files if f.startswith(peer_dir)]
            if shared:
                c.types = sorted({m for f in shared for m in re.findall(r"^pub struct (\w+)", Path(f).read_text(encoding="utf-8"), re.M)})
            for f in s.ck.fn_decls:
                hosts = [h for e, _ in getattr(f, "uses", []) if eff_base(e) == "Net" for h in (scope_parts(e)[1] or ["*"])]
                if any(h == "*" or h.split("/")[0] == c.peer or h.split("/")[0].startswith(c.peer + ".") for h in hosts):
                    c.timeouts.append((f.name, getattr(f, "limits", {}).get("timeout", (None,))[0]))
    return services


# ---------- data rules (system.policy)

RULE = re.compile(r'^(?:never\s+(table|files)\s+"([^"]+)"\s*->\s*(Model|host\s+"[^"]+"|table\s+"[^"]+"|files\s+"[^"]+")'
                  r'|assume\s+"([^"]+)"\s+stops\s+(table|files)\s+"([^"]+)")\s*;$')


def load_rules(services):
    """(never rules, assumptions, problems) from system.policy in the folder holding the services."""
    root = Path(os.path.commonpath([str(s.folder) for s in services])) if services else Path(".")
    if len(services) == 1:
        root = root.parent
    path = root / "system.policy"
    nevers, assumes, problems = [], [], []
    if not path.exists():
        return nevers, assumes, problems, None
    for n, raw in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.split("//", 1)[0].strip()
        if not line:
            continue
        m = RULE.match(line)
        if not m:
            problems.append(f'system.policy:{n}: rules look like: never table "cards" -> Model; '
                            f'or never files "secrets" -> host "*"; or assume "orders" stops table "cards";')
            continue
        kind, name, sink, svc, akind, aname = m.groups()
        if kind:
            sink = re.sub(r'\s+"', " ", sink).replace('"', "")
            nevers.append((f"{kind} {name}", sink))
        else:
            assumes.append((svc, f"{akind} {aname}"))
    return nevers, assumes, problems, path


def holds(s, source):
    """Can service s read this source ('table cards' or 'files secrets')?"""
    kind, _, name = source.partition(" ")
    for res, how in s.uses:
        if "read" not in how and kind == "table":
            continue
        if kind == "table" and res in (f"table {name}", "any table"):
            return True
        if kind == "files" and "read" in how and (res == "files any file" or res == f"files {s.name}/{name}"
                                                  or res.startswith(f"files {s.name}/{name}/")):
            return True
    return False


def reaches(s, sink):
    """Can service s put data into this sink ('Model', 'host api.x.com', 'host *', 'table t', 'files f')?"""
    for res, how in s.uses:
        if sink == "Model" and res == "AI model":
            return True
        if sink.startswith("host "):
            h = sink[5:]
            if res == "any host" or (res.startswith("host ") and (h == "*" or res[5:] == h)):
                return True
        if sink.startswith("table ") and "write" in how and res in (sink, "any table"):
            return True
        if sink.startswith("files ") and "write" in how and res in (f"files {s.name}/{sink[6:]}", "files any file"):
            return True
    return False


def check_flows(services, nevers, assumes):
    """For each never rule: (rule, path of service names by which the data could reach the sink, or None)."""
    by = {s.name: s for s in services}
    nbr = {s.name: set() for s in services}
    for s in services:
        for c in s.calls:
            if c.peer in nbr:
                nbr[s.name].add(c.peer)
                nbr[c.peer].add(s.name)
    out = []
    for source, sink in nevers:
        stops = {svc for svc, src in assumes if src == source}
        prev = {s.name: None for s in services if holds(s, source)}
        queue = list(prev)
        while queue:
            n = queue.pop(0)
            if n in stops:
                continue
            for m in sorted(nbr[n]):
                if m not in prev:
                    prev[m] = n
                    queue.append(m)
        hit = next((n for n in prev if reaches(by[n], sink)), None)
        path = None
        if hit:
            path, n = [], hit
            while n is not None:
                path.append(n)
                n = prev[n]
            path.reverse()
        out.append(((source, sink), path))
    return out


def flow_lines(flows, assumes, problems):
    lines = []
    if flows or problems:
        lines.append("")
        lines.append("data rules (system.policy)")
        lines += [f"  {p}" for p in problems]
        for (source, sink), path in flows:
            if path:
                lines.append(f"  BROKEN  never {source} -> {sink}: {path[0]} reads it"
                             + "".join(f", passes it to {n}" for n in path[1:]) + f", and {path[-1]} can reach {sink}")
            else:
                lines.append(f"  holds   never {source} -> {sink}")
        lines += [f"  assumed (not checked): {svc} passes no {src} on" for svc, src in assumes]
    return lines


def text_map(services):
    lines = [f"{len(services)} services: {', '.join(s.name for s in services)}"]
    bad = [s for s in services if s.problem]
    if bad:
        lines.append("")
        lines.append("not vouched for (the rest of the map can't speak for these)")
        lines += [f"  {s.name}: {s.problem}" for s in bad]
    calls = [(s.name, c) for s in services for c in s.calls]
    if calls:
        lines.append("")
        lines.append("who calls whom")
        for a, c in calls:
            sends = f"typed: {', '.join(c.types)}" if c.types else "untyped: imports nothing from " + c.peer
            open_ = [f for f, t in c.timeouts if t is None]
            waits = (f"no timeout in {', '.join(open_)} (30s default)" if open_
                     else "gives up after " + "/".join(sorted({f"{t}s" for _, t in c.timeouts})) if c.timeouts else "")
            lines.append(f"  {a} -> {c.peer}{c.path}  [{sends}{'; ' + waits if waits else ''}]")
    by_res = {}
    for s in services:
        for res, how in s.uses:
            by_res.setdefault(res, []).append(f"{s.name} ({how})" if how else s.name)
    if by_res:
        lines.append("")
        lines.append("who can touch what")
        width = max(len(r) for r in by_res)
        for res in sorted(by_res, key=order):
            lines.append(f"  {res.ljust(width)}  {', '.join(by_res[res])}")
    return lines


GROUPS = [("table", "data"), ("any table", "data"), ("files", "files"), ("command-line", "files"),
          ("host", "network"), ("any host", "network"), ("serves", "network"), ("AI model", "model"),
          ("other programs", "unchecked"), ("C ", "unchecked")]


def group(res):
    return next((g for p, g in GROUPS if res.startswith(p)), "other")


def order(res):
    return ([g for _, g in GROUPS].index(group(res)) if group(res) != "other" else 99, res)


# ---------- the picture: services on the left, what they can reach on the right

CSS = """
:root { --ink:#1b1b1f; --soft:#6b6b76; --line:#d9d9e0; --bg:#fafaf8; --card:#fff;
        --data:#2f6fdf; --files:#3a9a6a; --network:#c27a12; --model:#8a4fd6; --unchecked:#d0453a; }
* { box-sizing: border-box; }
body { margin:0; background:var(--bg); color:var(--ink); font:15px/1.45 -apple-system, "Inter", system-ui, sans-serif; }
main { max-width: 1100px; margin: 0 auto; padding: 48px 32px 64px; }
h1 { font-size: 28px; font-weight: 650; margin: 0 0 4px; letter-spacing: -0.01em; }
.sub { color: var(--soft); margin: 0 0 32px; }
.warn { border-left: 3px solid var(--unchecked); background: #fff4f2; padding: 10px 14px; margin: 0 0 24px; border-radius: 4px; }
svg { width: 100%; height: auto; display: block; }
.node rect { fill: var(--card); stroke: var(--line); stroke-width: 1; rx: 8; }
.node text { font-size: 14px; fill: var(--ink); }
.node .kind { font-size: 11px; fill: var(--soft); text-transform: uppercase; letter-spacing: .06em; }
.svc rect { stroke: var(--ink); stroke-width: 1.5; }
.svc.bad rect { stroke: var(--unchecked); stroke-dasharray: 4 3; }
.edge { fill: none; stroke-width: 1.6; opacity: .55; transition: opacity .15s; }
.edge.read { stroke-dasharray: 5 4; }
.call { fill: none; stroke: var(--ink); stroke-width: 1.6; opacity: .55; marker-end: url(#arrow); }
svg.focus .edge, svg.focus .call { opacity: .06; }
svg.focus .node { opacity: .35; }
svg.focus .on { opacity: 1 !important; }
.legend { display: flex; gap: 20px; flex-wrap: wrap; color: var(--soft); font-size: 13px; margin-top: 24px; }
.legend span::before { content: ""; display: inline-block; width: 18px; height: 0; border-top: 2px solid currentColor; margin-right: 6px; vertical-align: middle; }
.legend .dash::before { border-top-style: dashed; }
h2 { font-size: 17px; font-weight: 650; margin: 32px 0 8px; }
ul.rules { list-style: none; padding: 0; margin: 0; font: 13px/1.6 ui-monospace, Menlo, monospace; }
ul.rules li.bad { color: var(--unchecked); font-weight: 600; }
p.foot { color: var(--soft); font-size: 13px; margin-top: 28px; max-width: 70ch; }
"""

JS = """
const svg = document.querySelector('svg');
svg.querySelectorAll('.node').forEach(n => {
  n.addEventListener('mouseenter', () => {
    const id = n.dataset.id;
    svg.classList.add('focus');
    n.classList.add('on');
    svg.querySelectorAll(`[data-a="${id}"], [data-b="${id}"]`).forEach(e => {
      e.classList.add('on');
      svg.querySelector(`.node[data-id="${e.dataset.a === id ? e.dataset.b : e.dataset.a}"]`).classList.add('on');
    });
  });
  n.addEventListener('mouseleave', () => {
    svg.classList.remove('focus');
    svg.querySelectorAll('.on').forEach(e => e.classList.remove('on'));
  });
});
"""


def html_map(services, rules=(), title="System map"):
    esc = html.escape
    resources = sorted({r for s in services for r, _ in s.uses}, key=order)
    W, BOX_H, GAP = 1040, 52, 16
    sx, sw, rx, rw = 120, 220, 680, 300
    sy = {s.name: 40 + i * (BOX_H + GAP * 2) for i, s in enumerate(services)}
    ry, y, last = {}, 40, None
    for r in resources:
        if last is not None and group(r) != last:
            y += 18
        ry[r], y, last = y, y + BOX_H + GAP, group(r)
    H = max([sy[s.name] for s in services] + list(ry.values()) + [0]) + BOX_H + 40
    out = [f'<svg viewBox="0 0 {W} {H}" xmlns="http://www.w3.org/2000/svg">',
           '<defs><marker id="arrow" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" markerHeight="7" orient="auto">'
           '<path d="M0,0 L10,5 L0,10 z" fill="#1b1b1f"/></marker></defs>']
    for s in services:                                      # resource edges
        for r, how in s.uses:
            y1, y2 = sy[s.name] + BOX_H / 2, ry[r] + BOX_H / 2
            x1, x2 = sx + sw, rx
            cls = "edge read" if how == "read" else "edge"
            out.append(f'<path class="{cls}" data-a="s:{esc(s.name)}" data-b="r:{esc(r)}" stroke="var(--{group(r)})" '
                       f'd="M{x1},{y1} C{x1 + 160},{y1} {x2 - 160},{y2} {x2},{y2}"><title>{esc(s.name)} {esc(how)} {esc(r)}</title></path>')
    for s in services:                                      # service-to-service calls, as arcs on the left
        for c in s.calls:
            peer, path = c.peer, c.path + (f" ({', '.join(c.types)})" if c.types else " (untyped)")
            if peer not in sy:
                continue
            y1, y2 = sy[s.name] + BOX_H / 2, sy[peer] + BOX_H / 2
            bend = 60 + abs(y2 - y1) * 0.25
            dash = "" if c.types else ' stroke-dasharray="3 3"'
            out.append(f'<path class="call"{dash} data-a="s:{esc(s.name)}" data-b="s:{esc(peer)}" '
                       f'd="M{sx},{y1} C{sx - bend},{y1} {sx - bend},{y2} {sx},{y2}"><title>{esc(s.name)} calls {esc(peer)}{esc(path)}</title></path>')
    for s in services:
        bad = " bad" if s.problem else ""
        sub = esc(s.problem) if s.problem else "service"
        out.append(f'<g class="node svc{bad}" data-id="s:{esc(s.name)}"><rect x="{sx}" y="{sy[s.name]}" width="{sw}" height="{BOX_H}"/>'
                   f'<text class="kind" x="{sx + 14}" y="{sy[s.name] + 19}">{sub[:34]}</text>'
                   f'<text x="{sx + 14}" y="{sy[s.name] + 39}" font-weight="600">{esc(s.name)}</text></g>')
    for r in resources:
        kind, _, name = r.partition(" ") if not r.startswith(("any ", "AI ", "other ", "C ", "serves")) else (group(r), "", r)
        out.append(f'<g class="node" data-id="r:{esc(r)}"><rect x="{rx}" y="{ry[r]}" width="{rw}" height="{BOX_H}" '
                   f'style="stroke:var(--{group(r)})"/>'
                   f'<text class="kind" x="{rx + 14}" y="{ry[r] + 19}">{esc(kind)}</text>'
                   f'<text x="{rx + 14}" y="{ry[r] + 39}">{esc(name)}</text></g>')
    out.append("</svg>")
    bad = [s for s in services if s.problem]
    warn = "".join(f'<div class="warn"><b>{esc(s.name)}</b>: {esc(s.problem)}. The map cannot vouch for it.</div>' for s in bad)
    legend = ('<div class="legend"><span style="color:var(--data)">database</span><span style="color:var(--files)">files</span>'
              '<span style="color:var(--network)">network</span><span style="color:var(--model)">AI model</span>'
              '<span style="color:var(--unchecked)">outside Vow\'s checks</span><span class="dash">read only</span>'
              '<span style="color:var(--ink)">calls another service</span></div>')
    foot = ("Built from each service's vow.policy. Every service shown without a warning compiles against its "
            "policy, and runs inside an OS sandbox made from it, so this is what the services can do, "
            "not a drawing of what someone believes they do. Hover a box to see its connections.")
    rule_html = ""
    if rules:
        items = "".join(f'<li class="{"bad" if "BROKEN" in r or "system.policy:" in r else ""}">{esc(r.strip())}</li>'
                        for r in rules[2:])
        rule_html = f'<h2>Data rules</h2><ul class="rules">{items}</ul>'
    return (f'<!doctype html><html lang="en"><head><meta charset="utf-8"><title>{esc(title)}</title>'
            f'<meta name="viewport" content="width=device-width, initial-scale=1"><style>{CSS}</style></head><body><main>'
            f'<h1>{esc(title)}</h1><p class="sub">{len(services)} services, {len(resources)} things they can reach</p>'
            f'{warn}{"".join(out)}{legend}{rule_html}<p class="foot">{foot}</p></main><script>{JS}</script></body></html>')


def run(dirs, out=None):
    services = load_services(dirs)
    nevers, assumes, problems, _ = load_rules(services)
    flows = check_flows(services, nevers, assumes)
    rules = flow_lines(flows, assumes, problems)
    print("\n".join(text_map(services) + rules))
    if out:
        Path(out).write_text(html_map(services, rules), encoding="utf-8")
        print(f"\nwrote {out}")
    broken = problems or any(path for _, path in flows)
    return 1 if broken or any(s.problem for s in services) else 0
