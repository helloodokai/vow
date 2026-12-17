"""vowc build --mcp: every pub fn in the entry file becomes an MCP tool.

From the checked program this writes two things:
- the tool list the server sends: name, the // comment above the function as its description (with what the
  function may do, its requires lines and examples added), a JSON Schema from the parameter types, an output
  schema for a struct result, and hints from the effects (read-only, open world);
- a small Vow file: one wrapper per tool that reads the arguments into a struct and calls the function, and a
  dispatcher by name. It is checked like any other Vow code; runtime/vow_mcp.h speaks the protocol around it."""
import json
from pathlib import Path

from . import ast as A
from .types import (BOOL, STR, INT_RANGE, ListT, SliceT, StructT, plain, is_num, is_float, eff_base)

GEN_FILE = "<mcp>"
# effects that can change things outside the program, and ones that reach beyond it
CHANGES = ("Fs", "Db", "Proc", "Ffi", "Net", "Mcp", "Ui", "Clipboard", "Notify", "Open", "Calendar", "Reminders", "Contacts", "Control", "Schedule", "Overlay", "Speech")
OPEN = ("Net", "Model", "Proc", "Mcp")


def tool_fns(ck, entry):
    root = str(Path(entry).resolve())
    return [f for f in ck.fn_decls if getattr(f, "pub", False) and f.name != "main"
            and not getattr(f, "extern", None) and not getattr(f, "scenario", None)
            and str(Path(f.file).resolve()) == root]


def schema(ck, t, seen=()):
    """JSON Schema for a Vow type, or None when MCP arguments cannot carry it."""
    p = plain(t)
    if p == BOOL:
        return {"type": "boolean"}
    if p == STR:
        return {"type": "string"}
    if is_float(p):
        return {"type": "number"}
    if is_num(p):
        s = {"type": "integer"}
        lo, hi = INT_RANGE[p.name]
        if p.name != "i64":
            s["minimum"] = lo
            if p.name != "u64":
                s["maximum"] = hi
        return s
    if isinstance(t, (ListT, SliceT)):
        inner = schema(ck, t.elem, seen)
        return None if inner is None else {"type": "array", "items": inner}
    if isinstance(t, StructT) and not getattr(t, "args", None):
        if t in seen:
            return {"type": "object"}
        props = {}
        for fn, ft in ck.inst_fields(t):
            s = schema(ck, ft, seen + (t,))
            if s is None:
                return None
            props[fn] = s
        return {"type": "object", "properties": props, "required": list(props)}
    return None


def type_src(t):
    if getattr(t, "alias", ""):
        return t.alias
    p = plain(t)
    if p == STR:
        return "str"
    if isinstance(t, ListT):
        return f"List[{type_src(t.elem)}]"
    if isinstance(t, SliceT):
        return f"[]{type_src(t.elem)}"
    if isinstance(t, StructT):
        return t.name
    return p.name


def zero_src(ck, t, seen=()):
    """A Vow expression for an empty value of t: the default from_json starts from."""
    p = plain(t)
    alias = getattr(t, "alias", "")
    if p == BOOL:
        v = "false"
    elif p == STR:
        v = '""'
    elif is_float(p):
        v = "0.0" if p.name == "f64" else "(0.0 as f32)"
    elif is_num(p):
        v = "0" if p.name == "i64" else f"(0 as {p.name})"
    elif isinstance(t, ListT):
        return f"list({type_src(t.elem)})"
    elif isinstance(t, SliceT):
        return f"make({type_src(t.elem)}, 0)"
    else:
        fields = ", ".join(f"{fn}: {zero_src(ck, ft)}" for fn, ft in ck.inst_fields(t))
        return f"{t.name} {{ {fields}, }}" if fields else f"{t.name} {{ }}"
    return f"({v} as {alias})" if alias else v


def describe(f, pol=None):
    from .agent_cmds import effects_in_english, sandbox_in_english
    parts = [f.doc] if getattr(f, "doc", "") else []
    effs = effects_in_english(set(f.sig.uses), sandbox_in_english(pol))
    parts.append("Effects: " + ("none (pure)" if effs in (["pure"], ["allocates; otherwise pure"]) else "; ".join(effs)) + ".")
    if f.requires:
        parts.append("Needs: " + "; ".join(c.text for c in f.requires) + ".")
    for c in f.examples:
        parts.append("Example: " + c.text)
    return "\n".join(parts)


def tool_entry(ck, f):
    props = {n: schema(ck, t) for n, t, _ in f.sig.params}
    entry = {"name": f.name, "description": describe(f, getattr(ck, "policy", None)),
             "inputSchema": {"type": "object", "properties": props, "required": list(props)}}
    if isinstance(f.sig.ret, StructT):
        entry["outputSchema"] = schema(ck, f.sig.ret)
    bases = {eff_base(u) for u in f.sig.uses}
    changes = any(b in CHANGES and not (b in ("Fs", "Db", "Clipboard", "Calendar", "Reminders", "Contacts", "Schedule") and all(u.endswith("read)") for u in f.sig.uses
                                                                  if eff_base(u) == b)) for b in bases)
    entry["annotations"] = {"readOnlyHint": not changes, "openWorldHint": bool(bases & set(OPEN))}
    return entry


def problems(ck, tools, what="MCP tool"):
    """(fn, message) for each tool MCP (or an app's page) cannot call as written."""
    out = []
    for f in tools:
        for n, t, mut in f.sig.params:
            if mut:
                out.append((f, f"{what} {f.name}: parameter '{n}' is mut; its arguments come from the caller, "
                               "so take them as plain values and return the result"))
            elif schema(ck, t) is None:
                out.append((f, f"{what} {f.name}: parameter '{n}' is {t}; it can take str, numbers, bool, "
                               "structs of those and List[...] of those"))
        if f.sig.ret is not None and ck.not_jsonable(f.sig.ret):
            out.append((f, f"{what} {f.name} returns {f.sig.ret}, which has no JSON form; return str, a number, "
                           "bool, a struct or a List"))
    return out


def source(ck, tools):
    """The generated Vow file, and the effects each generated function needs (by name)."""
    lines, uses = ["// written by vowc --mcp: reads each tool's arguments and calls it"], {}
    for f in tools:
        call_args = []
        if f.sig.params:
            sname = f"McpArgs_{f.name}"
            lines.append(f"pub struct {sname} {{ " + " ".join(f"{n}: {type_src(t)}," for n, t, _ in f.sig.params) + " }")
            zero = f"{sname} {{ " + " ".join(f"{n}: {zero_src(ck, t)}," for n, t, _ in f.sig.params) + " }"
            call_args = [f"x.{n}" for n, _, _ in f.sig.params]
        lines.append(f"pub fn mcp_call_{f.name}(args: str) -> str {{")
        if f.sig.params:
            lines.append(f"    let x = from_json(args, {zero});")
        call = f"{f.name}({', '.join(call_args)})"
        r = f.sig.ret
        if r is None:
            lines += [f"    {call};", '    return "done";']
        elif plain(r) == STR and not getattr(r, "alias", ""):
            lines.append(f"    return {call};")
        elif plain(r) == STR:
            lines.append(f"    return {call} as str;")
        else:
            lines.append(f"    return to_json({call});")
        lines.append("}")
        uses[f"mcp_call_{f.name}"] = set(f.sig.uses) | {"Alloc"}
    lines.append("pub fn mcp_dispatch(name: str, args: str) -> str {")
    for f in tools:
        lines.append(f'    if name == "{f.name}" {{ return mcp_call_{f.name}(args); }}')
    lines += ['    return "";', "}"]
    uses["mcp_dispatch"] = set().union(*uses.values()) if uses else {"Alloc"}
    return "\n".join(lines) + "\n", uses


def patch_uses(uses):
    """Gives the generated functions the effects of the tools they call (the effect strings are already canonical)."""
    def patch(items):
        for it in items:
            if isinstance(it, A.Fn) and it.name in uses:
                it.uses = [(u, it) for u in sorted(uses[it.name])]
    return patch


def tools_json(ck, tools):
    return json.dumps([tool_entry(ck, f) for f in tools], separators=(",", ":"))
