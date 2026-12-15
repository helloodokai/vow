"""vowc map SERVICE_DIRS...: one picture of what a system of Vow services may do, built from their
vow.policy files. Each folder is a service named after the folder, with main.vow and vow.policy.

The map only states what the policies allow, and each service is compiled against its policy, so
what the map says is what the compiler and the OS sandbox enforce. A service is called by name: a
policy entry Net("orders.internal/v1") in billing is a call to the service in the folder `orders`.
"""
import html
import os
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
    calls: list = field(default_factory=list)           # (service name, path)
    uses: list = field(default_factory=list)            # (resource, how)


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
            for h in eff_args(e) or ["*"]:
                host, _, path = h.partition("/")
                peer = next((n for n in names if host == n or host.startswith(n + ".")), None)
                if peer and peer != svc.name:
                    svc.calls.append((peer, "/" + path if path else ""))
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
            ok = front_end([str(main)], diags) is not None
        finally:
            os.chdir(cwd)
        if not ok:
            first = next(x for x in diags.items if x.severity == "error")
            s.problem = f"does not compile against its policy: {first.msg}"
        s.uses = resource_uses(s, names)
    return services


def text_map(services):
    lines = [f"{len(services)} services: {', '.join(s.name for s in services)}"]
    bad = [s for s in services if s.problem]
    if bad:
        lines.append("")
        lines.append("not vouched for (the rest of the map can't speak for these)")
        lines += [f"  {s.name}: {s.problem}" for s in bad]
    calls = [(s.name, p, path) for s in services for p, path in s.calls]
    if calls:
        lines.append("")
        lines.append("who calls whom")
        lines += [f"  {a} -> {b}{path}" for a, b, path in calls]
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
    return "\n".join(lines)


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


def html_map(services, title="System map"):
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
        for peer, path in s.calls:
            if peer not in sy:
                continue
            y1, y2 = sy[s.name] + BOX_H / 2, sy[peer] + BOX_H / 2
            bend = 60 + abs(y2 - y1) * 0.25
            out.append(f'<path class="call" data-a="s:{esc(s.name)}" data-b="s:{esc(peer)}" '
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
            "policy, and on macOS runs inside a sandbox made from it, so this is what the services can do, "
            "not a drawing of what someone believes they do. Hover a box to see its connections.")
    return (f'<!doctype html><html lang="en"><head><meta charset="utf-8"><title>{esc(title)}</title>'
            f'<meta name="viewport" content="width=device-width, initial-scale=1"><style>{CSS}</style></head><body><main>'
            f'<h1>{esc(title)}</h1><p class="sub">{len(services)} services, {len(resources)} things they can reach</p>'
            f'{warn}{"".join(out)}{legend}<p class="foot">{foot}</p></main><script>{JS}</script></body></html>')


def run(dirs, out=None):
    services = load_services(dirs)
    print(text_map(services))
    if out:
        Path(out).write_text(html_map(services))
        print(f"\nwrote {out}")
    return 1 if any(s.problem for s in services) else 0
