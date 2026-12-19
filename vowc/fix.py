"""vowc fix: apply the compiler's suggested fixes to the source files.

The checker already attaches a machine-readable `fix` to many diagnostics
(rename a typo, let -> var, add a missing uses clause, insert text).
This command applies them, re-checks, and repeats until nothing changes
(at most `rounds` times). Only diagnostics that carry a fix are touched;
everything else is left alone and reported.

Fixes are only applied where the source still matches what the fix expects,
so a fix that no longer applies is skipped, not guessed.
"""
import re
import sys
from pathlib import Path

from .diag import Diags


def _line_starts(text):
    starts = [0]
    for i, c in enumerate(text):
        if c == "\n":
            starts.append(i + 1)
    return starts


def _find_body_brace(text, fn):
    """Offset of the `{` that opens fn's body, or None. Skips strings."""
    m = re.search(rf"(?m)^fn\s+{re.escape(fn)}\b", text)
    if not m:
        return None
    i, n = m.end(), len(text)
    depth = 0
    instr = False
    while i < n:
        c = text[i]
        if instr:
            if c == "\\":
                i += 2
                continue
            if c == '"':
                instr = False
        elif c == '"':
            instr = True
        elif c in "([":
            depth += 1
        elif c in ")]":
            depth -= 1
        elif c == "{" and depth <= 0:
            return i
        i += 1
    return None


def _plan_add_clause(text, starts, fn, effs):
    """Add effects to the header's last `uses` clause, or insert `uses A, B` just before the body `{`."""
    body = _find_body_brace(text, fn)
    if body is None:
        return None
    head = re.search(rf"(?m)^fn\s+{re.escape(fn)}\b", text).start()
    clause = None
    for clause in re.finditer(r"\buses\s+[A-Z]\w*(?:\([^)]*\))?(?:\s*,\s*[A-Z]\w*(?:\([^)]*\))?)*", text[head:body]):
        pass
    if clause:
        at = head + clause.end()
        line = sum(1 for s in starts if s <= at)
        return (line, at - starts[line - 1] + 1, 0, f", {effs}", f"added {effs} to the uses clause of fn {fn}")
    prev = text[body - 1] if body > 0 else "\n"
    if prev in " \t\n":
        ins = f"uses {effs} "
    else:
        ins = f" uses {effs} "
    line = sum(1 for s in starts if s <= body)
    col = body - starts[line - 1] + 1
    return (line, col, 0, ins, f"added `uses {effs}` to fn {fn}")


def plan_round(text, fixes):
    """Turn one file's fix dicts into concrete edits.

    Returns (edits, skipped): edits are (line, col, delete_len, insert_text,
    note) sorted for bottom-up application, duplicates removed.
    """
    starts = _line_starts(text)
    edits, skipped = [], []
    clause_by_fn = {}
    for x in fixes:
        f = x.fix
        if f.get("kind") == "add_clause":
            eff = f["text"][len("uses "):]
            clause_by_fn.setdefault(f["fn"], []).append(eff)
    for fn, effs in clause_by_fn.items():
        effs = ", ".join(dict.fromkeys(effs))
        e = _plan_add_clause(text, starts, fn, effs)
        if e is None:
            skipped.append(f"fn {fn}: could not find its header to add uses {effs}")
        else:
            edits.append(e)
    for x in fixes:
        f = x.fix
        kind = f.get("kind")
        if kind == "add_clause":
            continue
        line = f.get("line", x.line)
        col = f.get("col", x.col)
        if line - 1 >= len(starts):
            skipped.append(f"{x.file}:{line}: line vanished, did not apply")
            continue
        i = starts[line - 1] + col - 1
        if kind in ("rename", "change_binding"):
            old, new = f["old"], f["new"]
            if text[i:i + len(old)] != old and f.get("search"):      # somewhere on that line: the first one
                end = text.find("\n", starts[line - 1])
                j = text.find(old, starts[line - 1], end if end >= 0 else len(text))
                if j >= 0:
                    i, col = j, j - starts[line - 1] + 1
            if text[i:i + len(old)] != old:
                skipped.append(f"{x.file}:{line}:{col}: source changed, did not apply")
                continue
            verb = "renamed" if kind == "rename" else "changed"
            edits.append((line, col, len(old), new, f"{verb} `{old}` to `{new}`"))
        elif kind == "insert_text":
            edits.append((line, col, 0, f["text"], f"inserted {f['text']!r}"))
        elif kind == "move_lines":
            lines = text.split("\n")
            if "\n".join(lines[f["line"] - 1:f["end_line"]]) != f["text"]:
                skipped.append(f"{x.file}:{line}: source changed, did not apply")
                continue
            for ln in range(f["line"], f["end_line"] + 1):
                edits.append((ln, 1, None, "", "removed"))
            before = lines[f["to_line"] - 1][:f["to_col"] - 1]
            gap = len(before) - len(before.rstrip())
            ins = ("\n" if before.strip() else "") + f["text"] + "\n"
            edits.append((f["to_line"], f["to_col"] - gap, gap, ins, f"moved lines {f['line']}-{f['end_line']} into the header"))
        else:
            skipped.append(f"unknown fix kind {kind!r}")
    edits.sort(key=lambda e: (-e[0], -e[1]))
    seen, out = set(), []
    for e in edits:
        k = (e[0], e[1], e[2], e[3])
        if k in seen:
            continue
        seen.add(k)
        out.append(e)
    return out, skipped


def apply_round(path, fixes, dry=False):
    """Apply one file's fixes. Returns (notes, skipped)."""
    p = Path(path)
    text = p.read_text(encoding="utf-8")
    lines = text.split("\n")
    edits, skipped = plan_round(text, fixes)
    notes = []
    for line, col, dl, ins, note in edits:
        if line - 1 >= len(lines):
            skipped.append(f"{path}:{line}: line vanished, did not apply")
            continue
        if dl is None:                      # drop the whole line
            lines[line - 1] = None
            continue
        s = lines[line - 1]
        i = col - 1
        if i > len(s) or (dl and s[i:i + dl] == ""):
            skipped.append(f"{path}:{line}:{col}: position moved, did not apply")
            continue
        lines[line - 1] = s[:i] + ins + s[i + dl:]
        notes.append(f"{path}:{line}: {note}")
    if notes and not dry:
        p.write_text("\n".join(s for s in lines if s is not None), encoding="utf-8")
    return notes, skipped


def fix_files(files, front_end, pretty=False, dry=False, rounds=8, focus=None):
    """focus: the module asked for, checked inside its program (files is then that program's entry):
    only its diagnostics are fixed and reported, though a fix may edit another file (E0208's `pub`)."""
    def ours(d):
        return [x for x in d.items if focus is None or Path(x.file).resolve() == focus]
    applied = 0
    for _ in range(rounds):
        d = Diags()
        front_end(files, d)
        by_file = {}
        for x in ours(d):
            if not (isinstance(x.fix, dict) and x.file and Path(x.file).exists()):   # a text fix is advice, not an edit
                continue
            tgt = x.fix.get("file", x.file) if x.fix.get("kind") in ("insert_text", "rename", "change_binding") else x.file
            if not Path(tgt).exists():
                tgt = x.file
            by_file.setdefault(tgt, []).append(x)
        if not by_file:
            break
        changed = False
        for path, xs in by_file.items():
            notes, skipped = apply_round(path, xs, dry=dry)
            for n in notes:
                print("fixed " + n)
            for s in skipped:
                print("skipped " + s, file=sys.stderr)
            if notes:
                applied += len(notes)
                changed = True
        if not changed:
            break
        if dry:
            break
    d = Diags()
    front_end(files, d)
    left = ours(d)
    for x in left:
        print(x.pretty() if pretty else x.to_json(), file=sys.stderr)
    verb = "would have applied" if dry else "applied"
    print(f"{verb} {applied} fix(es)", file=sys.stderr)
    return 1 if any(x.severity == "error" for x in left) else 0
