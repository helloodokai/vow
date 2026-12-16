"""The test record: which contract clauses `vowc test` reached, kept in NAME.tested.json beside the entry
file so `vowc review` can say, per function, whether its contracts were tested, never reached, or weak.

A contract no test reached is a failure, and so is an ensures that only bounds the result (unless the
author wrote `ensures at least ...`). Functions using effects beyond what scenarios may use (Net, Proc,
Model, Clock, ...) are exempt, since no test is sure to reach them, and the card says why."""
import hashlib, json, os
from pathlib import Path
from .analysis import weak_ensures

SOURCES = ("examples", "scenarios", "generated")
TESTABLE = {"Alloc", "Fs", "Db", "Io"}   # what scenarios may use; a Model answer in a test is only a recording


def record_path(entry):
    return Path(entry).resolve().with_suffix(".tested.json")


def digest(path):
    try:
        return hashlib.sha256(Path(path).read_bytes()).hexdigest()
    except OSError:
        return ""


def checked_fns(ck):
    """The functions whose contracts vowc test must reach: not main, extern or scenario code."""
    return [f for f in ck.fn_decls if f.name != "main" and not getattr(f, "extern", None)
            and not getattr(f, "scenario", None)]


def untestable(f):
    """The effects that keep tests from being sure to reach f, or [] if a test can."""
    return sorted({u.split("(")[0].rstrip("*") for u in f.sig.uses} - TESTABLE)


def build(ck, keys, rows, passed, entry):
    """The record as a dict, from cgen's clause keys [(fn, kind, k)] and the counts the test run wrote."""
    base = record_path(entry).parent
    counts = dict(zip(keys, rows))
    fns, files = {}, {}
    for f in checked_fns(ck):
        if not (f.requires or f.ensures or f.examples):
            continue
        rel = os.path.relpath(Path(f.file).resolve(), base)
        files[rel] = files.get(rel) or digest(f.file)
        fns[f.name] = {"file": rel,
                       "requires": [counts.get((f.name, "requires", k), [0, 0, 0]) for k in range(1, len(f.requires) + 1)],
                       "ensures": [counts.get((f.name, "ensures", k), [0, 0, 0]) for k in range(1, len(f.ensures) + 1)],
                       "examples": len(f.examples)}
    return {"about": "vowc test: how often each contract clause was checked, as [examples, scenarios, generated]",
            "passed": passed, "files": files, "fns": fns}


def problems(ck, rec):
    """(file, line, message) for each contract no test reached and each weak ensures: each fails vowc test."""
    out = []
    for f in checked_fns(ck):
        if weak_ensures(f):
            out.append((f.file, f.line, f"fn {f.name}: its ensures only bound the result, so a wrong body could "
                                        f"keep them; say what the result is (result == ...) or write ensures at least"))
        if untestable(f):
            continue
        r = rec["fns"].get(f.name, {})
        for kind in ("requires", "ensures"):
            for k, row in enumerate(r.get(kind, []), 1):
                if not sum(row):
                    c = getattr(f, kind)[k - 1]
                    out.append((c.file, c.line, f"fn {f.name}: {kind} #{k} ({c.text}) was never reached by a test"))
    return out


def load(files):
    """The records beside the given files, merged; None when there is none."""
    rec = None
    for f in files:
        p = record_path(f)
        try:
            r = json.loads(p.read_text())
        except (OSError, ValueError):
            continue
        r["fresh"] = {rel: digest(p.parent / rel) == h for rel, h in r.get("files", {}).items()}
        if rec is None:
            rec = r
        else:
            rec["fns"].update(r["fns"])
            rec["fresh"].update(r["fresh"])
    return rec


def status(f, rec):
    """What the card says about f's contracts: a list of 'label: text' parts, [] when there is nothing."""
    if not (f.requires or f.ensures):
        return []
    marks = []
    if weak_ensures(f):
        marks.append("weak: its ensures only bound the result")
    loose = [str(k) for k, c in enumerate(f.ensures, 1) if getattr(c, "loose", False)]
    if loose:
        marks.append("bound on purpose: ensures #" + ", #".join(loose))
    return [tested_part(f, rec)] + marks


def tested_part(f, rec):
    stop = untestable(f)
    r = (rec or {}).get("fns", {}).get(f.name)
    if stop and not (r and rec.get("fresh", {}).get(r["file"]) and all(sum(row) for row in r["requires"] + r["ensures"])):
        return f"untestable: uses {', '.join(stop)}"
    if r is None:
        return "untested: no vowc test record"
    if not rec.get("fresh", {}).get(r["file"], False):
        return "untested: changed since the last vowc test"
    missed = [f"{kind} #{k}" for kind in ("requires", "ensures") for k, row in enumerate(r[kind], 1) if not sum(row)]
    if missed:
        return "untested: " + ", ".join(missed)
    rows = r["requires"] + r["ensures"]
    by = [name for i, name in enumerate(SOURCES) if any(row[i] for row in rows)]
    return f"tested: {max(sum(row) for row in rows)} calls ({', '.join(by)})"
