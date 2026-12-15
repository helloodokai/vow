"""Dumps of the Python compiler's stages, in the same text form the Vow compiler (selfhost/) prints,
so the two can be diffed: python3 tools/selfhost_dump.py lex FILE"""
import json, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from vowc.diag import Diags
from vowc.lexer import lex
from vowc.parser import parse
from vowc import ast as A


def dump_tokens(path):
    d = Diags()
    src = Path(path).read_text(encoding="utf-8")
    out = []
    for t in lex(src, path, d):
        v = ""
        if t.kind == "str":
            v = t.val.hex()
        elif t.kind == "fstr":
            v = t.val.encode().hex()
        elif t.kind in ("int", "char"):
            v = str(t.val)
        elif t.kind == "float":
            v = src[t.pos:t.end].replace("_", "")
            for s in ("f32", "f64"):
                if t.suffix == s:
                    v = v[:-3]
        out.append(f"{t.kind} {json.dumps(t.text)} {t.line}:{t.col} {v} {t.suffix or ''}")
    out += [x.to_json() for x in d.items]
    sys.stdout.write("\n".join(out) + "\n")


def val(v):
    if v is None:
        return "-"
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, (int, float)):
        return repr(v)
    if isinstance(v, str):
        return json.dumps(v)
    if isinstance(v, bytes):
        return "x" + v.hex()
    raise TypeError(type(v))


def pos(t):
    return f"{t.line}:{t.col}"


def dump_item(x, ind, out):
    """one entry of a node list: a node, or one of the tuples the parser builds"""
    if isinstance(x, A.Node):
        return dump_node(x, ind, out)
    if isinstance(x, bytes):
        return out.append(f"{ind}FPart {val(x)}")
    if len(x) == 3 and isinstance(x[0], str):          # struct field (name, type, token)
        out.append(f"{ind}FieldDecl {x[0]} {pos(x[2])}")
        return dump_item(x[1], ind + "  ", out)
    if len(x) == 3:                                     # f-string part (expr, digits, pad)
        pad = "-" if x[2] is None else f"{x[2][0]},{json.dumps(x[2][1])},{json.dumps(x[2][2])}"
        out.append(f"{ind}FExpr {val(x[1])} {pad}")
        return dump_item(x[0], ind + "  ", out)
    if isinstance(x[1], list):                          # union variant (name, [types])
        out.append(f"{ind}Variant {x[0]}")
        for t in x[1]:
            dump_item(t, ind + "  ", out)
        return
    if isinstance(x[1], A.Node):                        # struct literal field (name, expr)
        out.append(f"{ind}FieldInit {x[0]}")
        return dump_item(x[1], ind + "  ", out)
    out.append(f"{ind}Effect {x[0]} {pos(x[1])}")       # uses entry (text, token)


EXTRA = ("pub", "doc", "tparams", "scenario", "alias", "brace", "limits", "name_at", "end_col", "src")


def dump_node(n, ind, out):
    head, kids = [f"{ind}{type(n).__name__} {n.line}:{n.col}"], []
    for f in n._fields:
        v = getattr(n, f)
        if isinstance(v, A.Node) or (isinstance(v, list) and v and not all(isinstance(x, str) for x in v)):
            kids.append((f, v if isinstance(v, list) else [v]))
        elif isinstance(v, list):
            head.append(f"{f}=[{','.join(v)}]")
        else:
            head.append(f"{f}={val(v)}")
    for f in EXTRA:
        if not hasattr(n, f):
            continue
        v = getattr(n, f)
        if f == "brace":
            v = pos(v)
        elif f == "limits":
            v = "{" + ",".join(f"{k}:{x[0]}" for k, x in v.items()) + "}"
        elif f == "name_at":
            v = f"{v[0]}:{v[1]}"
        elif f == "src":
            v = f"{v[0]}:{v[1]}:{json.dumps(v[2])}"
        elif f == "tparams":
            v = "[" + ",".join(v) + "]"
        else:
            v = val(v)
        head.append(f"{f}={v}")
    out.append(" ".join(head))
    if getattr(n, "invariants", None):
        kids.append(("invariants", n.invariants))
    for f, xs in kids:
        out.append(f"{ind}  {f}:")
        for x in xs:
            dump_item(x, ind + "    ", out)


def dump_ast(path):
    d = Diags()
    src = Path(path).read_text(encoding="utf-8")
    out = []
    for it in parse(lex(src, path, d), src, d):
        dump_node(it, "", out)
    out += [x.to_json() for x in d.items]
    sys.stdout.write("\n".join(out) + "\n")


if __name__ == "__main__":
    {"lex": dump_tokens, "parse": dump_ast}[sys.argv[1]](sys.argv[2])
