"""Writes selfhost/stdlib.vow from vowc/stdlib.py, so the Vow compiler knows the same library.
Run after changing the library: python3 tools/selfhost_gen.py (tests/run.py checks it is current)."""
import json, sys
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from vowc.stdlib import STD, STRUCTS
from vowc.check_expr import BUILTIN_EFFECTS


def q(s):
    return json.dumps(s)


def strs(xs):
    return "list_of([" + ", ".join(q(x) for x in xs) + "])" if xs else "list(str)"


def text():
    out = ["// Written by tools/selfhost_gen.py from vowc/stdlib.py: do not edit.",
           "",
           "pub struct StdFn { name: str, params: List[str], ret: str, effs: List[str], cfn: str, }",
           "pub struct StdField { owner: str, name: str, ty: str, }",
           "",
           "pub fn std_fns() -> List[StdFn] {",
           "    var t = list(StdFn);"]
    for name, (ps, ret, eff, cfn) in STD.items():
        effs = sorted(BUILTIN_EFFECTS[name])
        out.append(f"    t.push(StdFn {{ name: {q(name)}, params: {strs([str(p) for p in ps])}, "
                   f"ret: {q(str(ret) if ret is not None else '')}, effs: {strs(effs)}, cfn: {q(cfn)}, }});")
    out += ["    return t;", "}", "", "pub fn std_structs() -> List[StdField] {", "    var t = list(StdField);"]
    for sname, fields in STRUCTS.items():
        for fname, ft in fields:
            out.append(f"    t.push(StdField {{ owner: {q(sname)}, name: {q(fname)}, ty: {q(str(ft))}, }});")
    out += ["    return t;", "}", ""]
    return "\n".join(out)


if __name__ == "__main__":
    target = ROOT / "selfhost" / "stdlib.vow"
    if sys.argv[1:] == ["--check"]:
        sys.exit(0 if target.read_text() == text() else 1)
    target.write_text(text())
