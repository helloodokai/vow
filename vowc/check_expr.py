import re
"""Expression typing for the checker (mixed into Checker)."""
import difflib
from . import habits as H
from . import ast as A
from .types import *

MATH1 = ("sqrt", "sin", "cos", "exp", "log", "floor", "ceil", "fabs")
BUILTINS = set(MATH1) | {"make", "copy", "fill", "print", "println", "print_f64", "eprintln", "write_bytes",
                         "arg_count", "arg_i64", "now_ns", "rand_u64", "rand_seed", "fma", "min", "max",
                         "abs", "panic", "wrap_add", "wrap_sub", "wrap_mul", "to_json", "from_json",
                         "classify", "classify_p", "classify_start", "classify_take", "classify_p_take"}
CLASSIFY_FNS = ("classify", "classify_p", "classify_start", "classify_take", "classify_p_take")
BUILTIN_EFFECTS = {"classify": {"Model"}, "classify_p": {"Model"}, "classify_start": {"Model"}, "classify_take": {"Model"},
                   "classify_p_take": {"Model"}, "to_json": {"Alloc"}, "from_json": {"Alloc"}, "make": {"Alloc"}, "print": {"Io"}, "println": {"Io"}, "print_f64": {"Io"},
                   "eprintln": {"Io"}, "write_bytes": {"Io"}, "arg_count": {"Io"}, "arg_i64": {"Io"},
                   "now_ns": {"Clock"}, "rand_u64": {"Rand"}, "rand_seed": {"Rand"}}
from .stdlib import STD
FN_METHODS = ("sort_by", "filter", "any", "all", "map")      # list methods that take a function value
LIST_FNS = {"list", "push", "pop", "last", "clear", "insert", "remove_at", "to_slice", "extend", "sort", "list_of",
            "sort_by", "filter", "any", "all", "map", "set", "get", "get_or", "has", "remove", "keys", "values",
            "list_contains", "list_find", "list_reverse"}   # xs.contains / xs.find / xs.reverse on a list
BUILTINS |= LIST_FNS
for _n in ("list", "push", "insert", "to_slice", "extend", "list_of", "map", "filter", "set", "keys", "values"):
    BUILTIN_EFFECTS[_n] = {"Alloc"}
BUILTINS |= set(STD)
for _n, (_ps, _r, _eff, _c) in STD.items():
    BUILTIN_EFFECTS[_n] = {e if "*" in e else eff_base(e) + "*" + e[len(eff_base(e)):] if eff_base(e) in ("Fs", "Db") and "(" in e
                           else e for e in _eff}
ARITH = ("+", "-", "*", "/", "%")
BITS = ("&", "|", "^", "<<", ">>")
CMPS = ("==", "!=", "<", "<=", ">", ">=")


def _sugg(n, opts):
    m = difflib.get_close_matches(n, list(opts), n=1)
    return m[0] if m else None


def _safe_fix(old, new):
    """Only near-certain renames become automatic fixes: a typo, not a different word that happens to
    share letters (Status -> run_status). Anything else is a hint in the message, never applied by vowc fix."""
    if not new:
        return False
    if old.lower() == new.lower():
        return True
    if old[:1].isupper() != new[:1].isupper():      # a type or variant name is never a function
        return False
    if new in old or old in new:                     # str_split -> split, len -> length
        return True
    return difflib.SequenceMatcher(None, old.lower(), new.lower()).ratio() >= 0.8 and abs(len(old) - len(new)) <= 2


class ExprMixin:
    def check(self, e, exp=None):
        t = getattr(self, "e_" + type(e).__name__)(e, exp)
        if isinstance(t, FnT) and isinstance(exp, FnT) and t != exp and fits(t, exp):
            t = exp             # a function that does less fits a type that allows more
        e.ty = t
        return t

    def is_lit(self, e):
        if isinstance(e, (A.Int, A.Float)) and not e.suffix:
            return True
        return isinstance(e, A.Unary) and e.op == "-" and self.is_lit(e.e)

    def operands(self, l, r, exp):
        if self.is_lit(l) and not self.is_lit(r):
            rt = self.check(r, exp)
            return self.check(l, rt), rt
        lt = self.check(l, exp)
        return lt, self.check(r, lt)

    def e_Int(self, e, exp):
        if getattr(e, "char", None) and plain(exp) == STR:
            self.char_as_text(e)
            return exp
        if e.suffix:
            t = PRIMS[e.suffix]
        elif is_int(exp):
            t = exp
        elif is_float(exp):
            self.d.err("E0202", e, f"integer literal {e.val} where {exp} is expected; write {e.val}.0",
                       {"kind": "insert_text", "line": e.line, "col": e.col + len(str(e.val)), "text": ".0"})
            return exp
        else:
            t = I64
        lo, hi = INT_RANGE[t.name]
        if e.val > hi + (1 if is_signed(t) else 0):
            self.d.err("E0003", e, f"{e.val} does not fit in {t}")
        return t

    def e_Float(self, e, exp):
        if e.suffix:
            return PRIMS[e.suffix]
        if is_float(exp):
            return exp
        if is_int(exp):
            self.d.err("E0202", e, f"float literal where {exp} is expected; Vow does not mix integers and floats, "
                                   f"so cast the integer side: n as f64")
            return exp
        return F64

    def e_Str(self, e, exp):
        return exp if plain(exp) == STR else STR       # a literal fits a named text type: let e: Email = "a@b";

    def e_Bool(self, e, exp):
        return exp if plain(exp) == BOOL else BOOL

    def e_Name(self, e, exp):
        if e.id == "result" and self.ctx == "ensures":
            if self.fn.ret:
                e.is_result = True
                return self.fn.ret
            self.d.err("E0201", e, "'result' in an ensures clause needs a function that returns a value")
            return ERR
        info = self.lookup(e.id)
        if info:
            e.var = info
            return info.ty
        if e.id in self.consts:
            self._vis(e.id, e)
            e.const = True
            return self.consts[e.id]
        if e.id in self.unions:
            self._vis(e.id, e)
            return TypeRef(UnionT(e.id))
        if e.id in self.fns:
            return self.fn_value(e, self.fns[e.id], exp)
        if e.id in BUILTINS:
            self.d.err("E0204", e, f"'{e.id}' is a library function, which cannot be passed as a value; "
                                   f"call it with (), or pass your own fn that calls it")
            return ERR
        owner = self.variant_owner(e.id)
        if owner:
            new = f"{owner}.{e.id}"
            self.d.err("E0201", e, f"'{e.id}' is a variant of union {owner}: write {new}",
                       {"kind": "rename", "line": e.line, "col": e.col, "old": e.id, "new": new})
            return ERR
        if e.id in H.NAMES:
            msg, new = H.NAMES[e.id]
            self.d.err("E0201", e, f"unknown name '{e.id}': {msg}",
                       {"kind": "rename", "line": e.line, "col": e.col, "old": e.id, "new": new} if new else None)
            return ERR
        opts = [n for s in self.scopes for n in s] + list(self.consts)
        s = _sugg(e.id, opts)
        self.d.err("E0201", e, f"unknown name '{e.id}'" + (f"; did you mean '{s}'?" if s else ""),
                   {"kind": "rename", "line": e.line, "col": e.col, "old": e.id, "new": s} if _safe_fix(e.id, s) else None)
        return ERR

    def field_path(self, b):
        """A variable or a chain of its fields (r, r.routes0): safe to type twice, as method calls on it are."""
        while isinstance(b, A.Field):
            b = b.base
        return isinstance(b, A.Name) and self.lookup(b.id) is not None

    def fn_value(self, e, sig, exp):
        """A named function used as a value. There are no closures: the value is the function itself, so it
        holds nothing that could escape an arena, and its header (effects, contracts, examples) still applies."""
        self._vis(e.id, e)
        why = ("main is the program's entry point" if sig.name == "main" else
               "a generic function has no single type; write a non-generic fn that calls it" if getattr(sig, "generic", False) else
               "it is a C function; wrap it in a Vow fn" if getattr(sig.decl, "extern", None) else
               "a function with mut parameters changes its arguments in place" if any(m for _, _, m in sig.params) else None)
        if why:
            self.d.err("E0204", e, f"{sig.name} cannot be used as a value: {why}")
            return ERR
        e.fnref = sig
        return FnT(tuple(pt for _, pt, _ in sig.params), sig.ret, frozenset(sig.uses - {"Alloc"}))

    def value_call(self, e, callee, ft, label):
        """A call through a function value: checked against its type, whose effects the caller must declare.
        Any function value may allocate, so contracts and par for bodies cannot call one."""
        e.kind, e.fnty, e.callee = "fnval", ft, callee
        if len(e.args) != len(ft.params):
            self.d.err("E0203", e, f"{label} takes {len(ft.params)} argument(s), not {len(e.args)}")
        for i, a in enumerate(e.args):
            if i >= len(ft.params):
                self.check(a)
                continue
            pt = ft.params[i]
            at = self.check(a, pt)
            if not same(at, pt):
                self.d.err("E0202", a, f"argument {i + 1} of {label} is {pt}, not {at}" + self.cast_hint(pt, at),
                           fix=self.cast_fix(a, pt, at))
        if self.ctx in ("requires", "ensures", "invariant"):
            self.d.err("E0530", e, f"contracts cannot call {label}: any function value may allocate, and contracts are pure")
        elif self.par_stack:
            self.d.err("E0520", e, f"'par for' cannot call {label}: any function value may allocate; "
                                   f"call a named function, or run the loop without par")
        else:
            self.use_effects(ft.uses | {"Alloc"}, e, label)
            return ft.ret or VOID
        self.use_effects(ft.uses, e, label)
        return ft.ret or VOID

    def variant_owner(self, name):
        """The one union that has a variant called name, if exactly one does."""
        owners = [u for u, vs in self.unions.items() if vs and any(v == name for v, _ in vs)]
        return owners[0] if len(owners) == 1 else None

    def e_Unary(self, e, exp):
        if e.op == "not":
            t = self.check(e.e, BOOL)
            if not same(t, BOOL):
                self.d.err("E0202", e, f"'not' needs a bool, not {t}")
            return BOOL
        t = self.check(e.e, exp)
        if e.op == "-" and not (is_num(t) or t == ERR):
            self.d.err("E0202", e, f"cannot negate a {t}")
        if e.op == "~" and not (is_int(t) or t == ERR):
            self.d.err("E0202", e, f"'~' needs an integer, not {t}")
        return t

    def e_FString(self, e, exp):
        self.use_effects({"Alloc"}, e, "f-string")
        for p in e.parts:
            if isinstance(p, bytes):
                continue
            x, digits, pad = p
            t = plain(self.check(x))
            if not (t in (STR, BOOL, ERR) or is_num(t)):
                self.d.err("E0202", x, f"f-strings can show str, bool and numbers, not {t}")
            elif digits is not None and not (is_float(t) or t == ERR):
                self.d.err("E0202", x, f"':.{digits}' sets decimal places, so it only applies to floats, not {t}")
        return STR

    def e_Binary(self, e, exp):
        op = e.op
        if op in ("and", "or"):
            for x in (e.l, e.r):
                t = self.check(x, BOOL)
                if not same(t, BOOL):
                    self.d.err("E0202", x, f"'{op}' needs bools, not {t}")
            return BOOL
        if op in CMPS:
            lt, rt = self.operands(e.l, e.r, None)
            if not same(lt, rt):
                byte_side = e.l if plain(lt) == U8 else e.r if plain(rt) == U8 else None
                text_side = e.r if byte_side is e.l else e.l
                one = isinstance(text_side, A.Str) and H.src(text_side) and len(text_side.val) == 1 \
                    and text_side.val not in (b"'", b"\\")
                if byte_side is not None and plain(lt if text_side is e.l else rt) == STR:
                    c = text_side.val.decode("latin-1") if one else "a"
                    self.d.err("E0202", e, f"cannot compare u8 with str: s[i] is one byte, so compare it with a byte, "
                                           f"'{c}', or compare text with s[i..i + 1] == \"{c}\"",
                               {"kind": "rename", "line": text_side.line, "col": text_side.col, "old": f'"{c}"',
                                "new": f"'{c}'"} if one else None)
                elif STR in (plain(lt), plain(rt)) and (is_num(lt) or is_num(rt)):
                    self.d.err("E0202", e, f"cannot compare {lt} with {rt}: read the number from the text first, "
                                           f"parse_i64(s, 0) == 3, or compare text with text, s == \"3\"")
                else:
                    self.d.err("E0202", e, f"cannot compare {lt} with {rt}" + self.cast_hint(*self.named_first(lt, rt)))
            elif op in ("==", "!=") and (plain(lt) == STR or (self.testing() and self.comparable(lt))) \
                    and not (is_num(lt) or plain(lt) == BOOL):
                e.deep_eq = True
            elif op in ("==", "!=") and not (is_num(lt) or plain(lt) in (BOOL, ERR)):
                hint = ""
                if isinstance(lt, (ListT, SliceT, StructT, ArrayT, UnionT)):
                    hint = ("; outside examples, compare fields or use match (examples may compare structs, unions, "
                            "arrays, lists and slices made of numbers, bools and text)")
                self.d.err("E0202", e, f"'{op}' works on numbers and bools, not {lt}{hint}")
            elif op not in ("==", "!=") and plain(lt) == STR:
                e.str_cmp = True          # byte order, the same order sort uses
            elif op not in ("==", "!=") and not (is_num(lt) or lt == ERR):
                self.d.err("E0202", e, f"'{op}' works on numbers and text, not {lt}")
            return BOOL
        lt, rt = self.operands(e.l, e.r, exp)
        if not same(lt, rt) and op == "+" and STR in (plain(lt), plain(rt)) and ERR not in (lt, rt):
            self.text_join_hint(e, lt, rt)
            return ERR
        if not same(lt, rt):
            self.d.err("E0202", e, f"'{op}' needs both sides the same type, but got {lt} and {rt}" + self.cast_hint(*self.named_first(lt, rt)))
            return ERR
        if op == "+" and plain(lt) == STR:
            e.concat = True               # text joins, like concat(a, b)
            self.use_effects({"Alloc"}, e, "+")
            return lt
        if op in ARITH and not (is_num(lt) or lt == ERR):
            self.d.err("E0202", e, f"'{op}' works on numbers, not {lt}")
        if (op == "%" or op in BITS) and not (is_int(lt) or lt == ERR):
            self.d.err("E0202", e, f"'{op}' works on integers, not {lt}")
        return lt

    def char_as_text(self, e):
        """'x' where text is meant: single quotes make one byte, a u8."""
        inner = e.char[1:-1]
        ok = '"' not in inner and "\\" not in inner
        self.d.err("E0202", e, f"{e.char} is one byte (the number {e.val}), not text; text goes in double quotes: "
                               f"\"{inner}\"", {"kind": "rename", "line": e.line, "col": e.col, "old": e.char,
                                                "new": f'"{inner}"'} if ok else None)

    def text_join_hint(self, e, lt, rt):
        """'+' between text and a number: an f-string says it, and a fix writes one when both sides are simple."""
        def part(x):
            if isinstance(x, A.Str):
                s = H.src(x)
                return s[1:-1] if s else None
            s = H.src(x)
            return "{" + s + "}" if s else None
        a, b = part(e.l), part(e.r)
        la, lb = H.src(e.l), H.src(e.r)
        fix = None
        if a is not None and b is not None and la and lb:
            fix = {"kind": "rename", "line": e.line, "col": e.col, "old": f"{la} + {lb}", "new": f'f"{a}{b}"',
                   "search": True}
        show = f'f"{a}{b}"' if fix else 'f"n={n}"'
        self.d.err("E0202", e, f"'+' joins text only with text, and this side is {rt if plain(lt) == STR else lt}: "
                               f"build it with an f-string, {show}", fix)

    def named_first(self, a, b):
        """For a hint on `p + n`: suggest converting to the named side, Pence rather than i64."""
        return (b, a) if plain(a) == a != b else (a, b)

    def cast_fix(self, e, want, got):
        """A fix that converts the expression `e` (of type `got`) to the named type `want`, e.g. `x as Pence`."""
        src = getattr(e, "src", None)
        if not src or plain(want) != plain(got) or want == got:
            return None
        line, col, text = src
        wrapped = f"({text})" if type(e).__name__ in ("Binary", "Unary", "Cast", "IfE") else text
        return {"kind": "change_binding", "line": line, "col": col, "old": text, "new": f"{wrapped} as {want}"}

    def cast_hint(self, want, got):
        """How to fix a mismatch between `want` (the type needed) and `got`."""
        if {plain(want), plain(got)} == {I64, PTR}:
            return ("; handles such as a database from db_open or a socket from tcp_listen and tcp_accept are i64: "
                    "declare them i64 (ptr is only for C, with Ffi)")
        if plain(want) == plain(got) and want != got:
            return f"; {got} and {want} are different types, so convert on purpose with 'x as {want}'"
        if is_num(want) and is_num(got):
            return f"; convert one side with 'as', e.g. 'x as {want}'"
        if isinstance(want, FnT) and isinstance(got, FnT) and (want.params, want.ret) == (got.params, got.ret):
            extra = sorted(u for u in got.uses if not satisfies(u, want.uses))
            return (f"; this function uses {', '.join(extra)}, which the type does not allow: add it to the type "
                    f"(and to the caller's header), or pass a function without it")
        return ""

    def e_IfE(self, e, exp):
        ct = self.check(e.cond, BOOL)
        if not same(ct, BOOL):
            self.d.err("E0202", e.cond, f"an if condition must be a bool, not {ct}")
        ta = self.check(e.a, exp)
        tb = self.check(e.b, ta if ta != ERR else exp)
        if not (same(ta, tb) or ERR in (ta, tb)):
            self.d.err("E0202", e.b, f"both branches of an if value must have the same type, not {ta} and {tb}")
        return ta

    def e_Cast(self, e, exp):
        it = self.check(e.e)
        t = self.resolve(e.tyx)
        if plain(it) == U8 and plain(t) == STR:
            e.byte_str = True         # one byte as one-character text, like byte_str(b)
            self.use_effects({"Alloc"}, e, "as str")
        elif plain(it) == plain(t):
            e.relabel = True          # same values under another name (UserId -> i64, str -> Email): no code
        elif not ((is_num(it) or it == ERR) and (is_num(t) or t == ERR)):
            self.d.err("E0202", e, f"'as' converts between number types, a byte to str, or to and from a named type, not {it} to {t}")
        return t

    def e_Index(self, e, exp):
        bt = self.check(e.base)
        if isinstance(bt, MapT):
            self.check(e.idx, bt.key)
            b = H.src(e.base) or "m"
            self.d.err("E0202", e, f"maps are not indexed with []: read with {b}.get(k) or {b}.get_or(k, default), "
                                   f"write with {b}.set(k, v), test with {b}.has(k)")
            return ERR
        it = self.check(e.idx, I64)
        if not (is_int(it) or it == ERR):
            self.d.err("E0202", e.idx, f"an index must be an integer, not {it}")
        if isinstance(bt, (SliceT, ArrayT, ListT)):
            return bt.elem
        if bt != ERR:
            self.d.err("E0202", e, f"cannot index a value of type {bt}")
        return ERR

    def e_SliceE(self, e, exp):
        bt = self.check(e.base)
        for x in (e.lo, e.hi):
            it = self.check(x, I64)
            if not (is_int(it) or it == ERR):
                self.d.err("E0202", x, f"slice bounds must be integers, not {it}")
        if isinstance(bt, ArrayT) and not isinstance(e.base, (A.Name, A.Field, A.Index)) and not getattr(e, "whole", False):
            self.d.err("E0202", e, "only an array stored in a variable can be sliced",
                       "store it first: 'let a = [...];' then 'a[0..n]'; in one expression (an example) use 'list_of([...]).to_slice()'")
        if isinstance(bt, (SliceT, ArrayT)):
            return SliceT(bt.elem)
        if bt != ERR:
            self.d.err("E0202", e, f"cannot slice a value of type {bt}")
        return ERR

    def testing(self):
        """In an example or a scenario, where == may compare whole structs and sequences."""
        return self.ctx == "example" or getattr(self.fn, "scenario", None) is not None

    def comparable(self, t):
        """Can an example compare two values of type t with ==? Numbers, bools, text, and
        structs, unions, arrays, lists and slices built from them."""
        if is_num(t) or plain(t) in (BOOL, STR):
            return True
        if isinstance(t, (SliceT, ListT, ArrayT)):
            return self.comparable(t.elem)
        if isinstance(t, StructT):
            return all(self.comparable(ft) for _, ft in self.inst_fields(t))
        if isinstance(t, UnionT) and t.name in self.unions:
            return all(self.comparable(x) for _, tys in self.unions[t.name] for x in tys)
        return False

    def e_Field(self, e, exp):
        if isinstance(e.base, A.Name) and self.lookup(e.base.id) is None and e.base.id in self.unions:
            return self.variant(e, e.base.id, e.name, [])
        bt = self.check(e.base)
        if isinstance(bt, (SliceT, ArrayT, ListT, MapT)) and e.name == "len":
            return I64
        if isinstance(bt, StructT):
            flds = self.inst_fields(bt)
            for fname, ft in flds:
                if fname == e.name:
                    return ft
            s = _sugg(e.name, [f for f, _ in flds])
            self.d.err("E0205", e, f"struct {bt.name} has no field '{e.name}'",
                       {"kind": "rename", "line": e.line, "col": e.col, "old": e.name, "new": s} if s else None)
            return ERR
        if bt != ERR and e.name in H.FIELDS:
            at = getattr(e, "name_at", None) or (e.line, e.col)
            self.d.err("E0205", e, f"a value of type {bt} has no field '{e.name}': lengths are .len",
                       {"kind": "rename", "line": at[0], "col": at[1], "old": e.name, "new": "len", "search": True})
            return ERR
        if bt != ERR:
            self.d.err("E0205", e, f"a value of type {bt} has no field '{e.name}'")
        return ERR

    def variant(self, e, uname, vname, args):
        vs = self.unions[uname]
        names = [v for v, _ in vs]
        if vname not in names:
            s = _sugg(vname, names)
            self.d.err("E0602", e, f"union {uname} has no variant '{vname}'",
                       {"kind": "rename", "line": e.line, "col": e.col, "old": vname, "new": s} if s else None)
            return ERR
        idx = names.index(vname)
        tys = vs[idx][1]
        if len(args) != len(tys):
            self.d.err("E0603", e, f"{uname}.{vname} takes {len(tys)} value(s), not {len(args)}")
        for a, t in zip(args, tys):
            at = self.check(a, t)
            if not same(at, t):
                self.d.err("E0202", a, f"{uname}.{vname} expects {t} here, not {at}")
        e.variant = (uname, idx)
        return UnionT(uname)

    def e_StructLit(self, e, exp):
        if e.name not in self.structs:
            s = _sugg(e.name, self.structs)
            self.d.err("E0201", e, f"unknown struct '{e.name}'",
                       {"kind": "rename", "line": e.line, "col": e.col, "old": e.name, "new": s} if s else None)
            for _, v in e.fields:
                self.check(v)
            return ERR
        self._vis(e.name, e)
        tps = self.struct_tparams.get(e.name)
        if tps:
            return self.generic_struct_lit(e, tps)
        fields = dict(self.structs[e.name])
        seen = set()
        for fname, v in e.fields:
            if fname not in fields:
                self.d.err("E0205", v, f"struct {e.name} has no field '{fname}'")
                self.check(v)
                continue
            if fname in seen:
                self.d.err("E0206", v, f"field '{fname}' given twice")
            seen.add(fname)
            vt = self.check(v, fields[fname])
            if not same(vt, fields[fname]):
                self.d.err("E0202", v, f"field {e.name}.{fname} is {fields[fname]}, not {vt}" + self.cast_hint(fields[fname], vt), fix=self.cast_fix(v, fields[fname], vt))
        missing = [f for f in fields if f not in seen]
        if missing:
            self.d.err("E0205", e, f"struct literal {e.name} is missing field(s): {', '.join(missing)}")
        e.sty = StructT(e.name)
        return e.sty

    def generic_struct_lit(self, e, tps):
        template = self.structs[e.name]
        env = {}
        for fname, v in e.fields:
            ft = dict(template).get(fname)
            if ft is None:
                self.d.err("E0205", v, f"struct {e.name} has no field '{fname}'")
                self.check(v)
                continue
            if has_tvar(ft):
                vt = self.check(v)
                unify(ft, vt, env)
            else:
                vt = self.check(v, ft)
                if not same(vt, ft):
                    self.d.err("E0202", v, f"field {e.name}.{fname} is {ft}, not {vt}" + self.cast_hint(ft, vt), fix=self.cast_fix(v, ft, vt))
        missing_t = [tp for tp in tps if tp not in env]
        if missing_t:
            self.d.err("E0202", e, f"cannot infer {', '.join(missing_t)} for {e.name} from its fields")
            for f in template:
                if f[0] not in [fn for fn, _ in e.fields]:
                    self.d.err("E0205", e, f"struct literal {e.name} is missing field(s): {f[0]}")
            return ERR
        # re-verify fields against the substituted types
        subst_fields = dict((fn, subst(ft, env)) for fn, ft in template)
        seen = set()
        for fname, v in e.fields:
            if fname not in subst_fields:
                continue
            if fname in seen:
                self.d.err("E0206", v, f"field '{fname}' given twice")
            seen.add(fname)
            vt = self.check(v, subst_fields[fname])
            if not same(vt, subst_fields[fname]):
                self.d.err("E0202", v, f"field {e.name}.{fname} is {subst_fields[fname]}, not {vt}" + self.cast_hint(subst_fields[fname], vt), fix=self.cast_fix(v, subst_fields[fname], vt))
        e.sty = StructT(e.name, tuple(env[tp] for tp in tps if tp in env))
        return e.sty
        missing = [f for f in subst_fields if f not in seen]
        if missing:
            self.d.err("E0205", e, f"struct literal {e.name} is missing field(s): {', '.join(missing)}")
        return StructT(e.name, tuple(env[tp] for tp in tps))

    def e_ArrayLit(self, e, exp):
        et = exp.elem if isinstance(exp, ArrayT) else None
        t = self.check(e.elems[0], et)
        for x in e.elems[1:]:
            xt = self.check(x, t)
            if not same(xt, t):
                self.d.err("E0202", x, f"array elements must all be {t}, not {xt}")
        return ArrayT(len(e.elems), t)

    def e_ArrayRep(self, e, exp):
        et = exp.elem if isinstance(exp, ArrayT) else None
        if e.count <= 0:
            self.d.err("E0202", e, "array length must be positive")
        return ArrayT(e.count, self.check(e.elem, et))

    # ---------- calls
    def e_Call(self, e, exp):
        f = e.fn
        method = False                                  # x.name(...) of a library function: a local called name does not hide it
        if isinstance(f, A.Field) and self.field_path(f.base):
            bt = self.check(f.base)
            ft = dict(self.inst_fields(bt)).get(f.name) if isinstance(bt, StructT) else None
            if isinstance(ft, FnT):                     # r.handle(x): a struct field that holds a function
                return self.value_call(e, f, ft, f"{bt}.{f.name}")
        if isinstance(f, A.Field):
            if (isinstance(f.base, A.Name) and self.lookup(f.base.id) is None
                    and f.base.id in getattr(self, "module_aliases", {})):
                if not self.module_ok(f.base.id, f.name, f):
                    for a in e.args:
                        self.check(a)
                    return ERR
                if f.name in self.fns:
                    self._vis(f.name, f)
                    nm = f.name
                    e.fn = A.Name(nm, at=f)
                    return self.user_call(e, self.fns[nm])
                self.d.err("E0204", f, f"module '{f.base.id}' member '{f.name}' is not a function")
                for a in e.args:
                    self.check(a)
                return ERR
            if isinstance(f.base, A.Name) and self.lookup(f.base.id) is None and f.base.id in self.unions:
                self._vis(f.base.id, f.base)
                e.kind = "variant"
                return self.variant(e, f.base.id, f.name, e.args)
            if (f.name in ("contains", "find", "reverse") and f.name not in self.fns and self.field_path(f.base)
                    and isinstance(self.check(f.base), ListT)):    # the list kind of a text method
                e.args = [f.base] + e.args
                e.fn = f = A.Name("list_" + f.name, at=f, name_at=getattr(f, "name_at", None))
                method = True
            elif f.name in self.fns or f.name in BUILTINS:
                e.args = [f.base] + e.args
                e.fn = f = A.Name(f.name, at=f, name_at=getattr(f, "name_at", None))
                method = f.id not in self.fns
            elif f.name == "len" and not e.args:
                self.d.err("E0204", f, "'len' is a field, not a method: write '.len' without '()'",
                           {"kind": "rename", "line": f.name_at[0], "col": f.name_at[1], "old": "len()", "new": "len"})
                for a in e.args:
                    self.check(a)
                return ERR
            elif f.name in H.METHODS and not (f.name in ("count", "index", "size", "length") and e.args
                                              and H.METHODS[f.name][1] == ".len"):
                msg, new = H.METHODS[f.name]
                at = getattr(f, "name_at", None)
                fix = None
                if new == ".len" and not e.args and at:
                    fix = {"kind": "rename", "line": at[0], "col": at[1], "old": f"{f.name}()", "new": "len"}
                elif new and new != ".len" and at:
                    fix = {"kind": "rename", "line": at[0], "col": at[1], "old": f.name, "new": new}
                self.d.err("E0204", f, f"no method '{f.name}': {msg}", fix)
                for a in e.args:
                    self.check(a)
                return ERR
            else:
                self.d.err("E0204", f, f"no function named '{f.name}'")
                for a in e.args:
                    self.check(a)
                return ERR
        if not isinstance(f, A.Name):
            ft = self.check(f)
            if isinstance(ft, FnT):                     # handlers.get("x")(arg)
                return self.value_call(e, f, ft, "this function value")
            if ft != ERR:
                self.d.err("E0204", e, f"only functions can be called, and this is {ft}")
            return ERR
        name = f.id
        if name == "old" and name not in self.fns and self.lookup(name) is None:
            return self.old(e)
        info = None if method else self.lookup(name)
        if info is not None:
            if isinstance(info.ty, FnT):
                f.var = info
                f.ty = info.ty
                return self.value_call(e, f, info.ty, name)
            if name in self.fns:
                self.d.err("E0204", f, f"'{name}' is a variable here, which hides the function {name}: rename the variable")
            else:
                self.d.err("E0204", f, f"'{name}' is a variable, not a function")
            return ERR
        if name in self.fns:
            self._vis(name, f)
            return self.user_call(e, self.fns[name])
        if name in BUILTINS:
            return self.builtin(e, name, exp)
        owner = self.variant_owner(name)
        if owner:
            new = f"{owner}.{name}"
            self.d.err("E0201", f, f"'{name}' is a variant of union {owner}: write {new}(...)",
                       {"kind": "rename", "line": f.line, "col": f.col, "old": name, "new": new})
            for a in e.args:
                self.check(a)
            return ERR
        if name in H.CALLS:
            msg, rw = H.CALLS[name]
            args = [H.src(a) for a in e.args]
            new = rw(args) if rw and all(args) else None
            self.d.err("E0201", f, f"Vow has no '{name}': {msg}",
                       {"kind": "rename", "line": f.line, "col": f.col, "old": f"{name}({', '.join(args)})", "new": new,
                        "search": True} if new else None)
            for a in e.args:
                self.check(a)
            return ERR
        s = _sugg(name, list(self.fns) + list(BUILTINS))
        self.d.err("E0201", f, f"unknown function '{name}'" + (f"; did you mean '{s}'?" if s else ""),
                   {"kind": "rename", "line": f.line, "col": f.col, "old": name, "new": s} if _safe_fix(name, s) else None)
        for a in e.args:
            self.check(a)
        return ERR

    def old(self, e):
        """old(x) in ensures: x's value when the call began (saved on entry in debug builds)."""
        if self.ctx != "ensures" or getattr(self, "in_old", False):
            self.d.err("E0201", e, "old(...) can be used only in ensures, and not inside another old(...): "
                                   "it is a value from when the call began")
            for a in e.args:
                self.check(a)
            return ERR
        if len(e.args) != 1:
            self.d.err("E0203", e, f"old takes 1 argument, not {len(e.args)}")
            return ERR
        self.in_old = True
        t = self.check(e.args[0])
        self.in_old = False
        if not (is_num(t) or t in (BOOL, STR, ERR)):
            self.d.err("E0202", e, f"old() keeps numbers, bools and text, not {t}; for a list or slice use old(xs.len)")
            return ERR
        e.kind = "old"
        return t

    def user_call(self, e, sig):
        if getattr(sig, "generic", False):
            return self.generic_call(e, sig)
        e.kind, e.sig = "user", sig
        if len(e.args) != len(sig.params):
            self.d.err("E0203", e, f"{sig.name} takes {len(sig.params)} argument(s), not {len(e.args)}")
        for i, a in enumerate(e.args):
            if i >= len(sig.params):
                self.check(a)
                continue
            pn, pt, pm = sig.params[i]
            a, at = self.whole_slice(e, i, self.check(a, pt), pt)
            if not same(at, pt):
                self.d.err("E0202", a, f"argument '{pn}' of {sig.name} is {pt}, not {at}" + self.cast_hint(pt, at),
                           fix=self.cast_fix(a, pt, at))
            if pm:
                self.check_mut_arg(a, pt, sig.name)
        self.use_effects(sig.uses, e, sig.name, sig)
        return sig.ret or VOID

    def whole_slice(self, e, i, at, pt):
        """A fixed array passed where a slice is wanted becomes a slice of all of it.

        An array literal is fine here: in C it lives until the end of the caller's block,
        as long as a local variable would.
        """
        a = e.args[i]
        if not (isinstance(pt, SliceT) and isinstance(at, ArrayT) and same(at.elem, pt.elem)
                and isinstance(a, (A.Name, A.Field, A.Index, A.ArrayLit, A.ArrayRep))):
            return a, at
        lo, hi = A.Int(0, None, at=a), A.Int(at.n, None, at=a)
        e.args[i] = A.SliceE(a, lo, hi, at=a, whole=True)
        return e.args[i], self.check(e.args[i], pt)

    def generic_call(self, e, sig):
        """Infer T/U from the arguments, instantiate, then check like a plain call."""
        if len(e.args) != len(sig.params):
            self.d.err("E0203", e, f"{sig.name} takes {len(sig.params)} argument(s), not {len(e.args)}")
            for a in e.args:
                self.check(a)
            return ERR
        env = {}
        ats = []
        for i, a in enumerate(e.args):
            pn, pt, pm = sig.params[i]
            if has_tvar(pt):
                at = self.check(a)
                ats.append((a, at))
                m = unify(pt, at, env)
                if m:
                    self.d.err("E0202", a, f"argument '{pn}' of {sig.name} does not fit: {m}")
            else:
                a, at = self.whole_slice(e, i, self.check(a, pt), pt)
                if not same(at, pt):
                    self.d.err("E0202", a, f"argument '{pn}' of {sig.name} is {pt}, not {at}" + self.cast_hint(pt, at),
                           fix=self.cast_fix(a, pt, at))
        missing = [tp for tp in sig.tparams if tp not in env]
        if missing:
            self.d.err("E0202", e, f"cannot infer {', '.join(missing)} for {sig.name} from the arguments")
            return ERR
        sig2 = self.instantiate(sig.decl, env)
        e.kind, e.sig = "user", sig2
        for i, a in enumerate(e.args):
            pn, pt, pm = sig2.params[i]
            a, at = self.whole_slice(e, i, self.check(a, pt), pt)
            if not same(at, pt):
                self.d.err("E0202", a, f"argument '{pn}' of {sig.name} is {pt}, not {at}" + self.cast_hint(pt, at),
                           fix=self.cast_fix(a, pt, at))
            if pm:
                self.check_mut_arg(a, pt, sig.name)
        self.use_effects(sig2.uses, e, sig.name, sig2)
        return sig2.ret or VOID

    def json_builtin(self, e, name, args):
        """to_json(v) -> str and from_json(text, default) -> the default's type: typed messages, so two
        services that import the same struct definitions agree on what they send."""
        n = 1 if name == "to_json" else 2
        if len(args) != n:
            self.d.err("E0203", e, "to_json takes one value: to_json(order)" if n == 1 else
                       "from_json takes the text and a default of the type to read: from_json(body, Order { id: 0, item: \"\", })")
            for a in args:
                self.check(a)
            return ERR
        if name == "from_json":
            tt = self.check(args[0], STR)
            if tt not in (STR, ERR) and plain(tt) != STR:
                self.d.err("E0202", args[0], f"from_json reads JSON text, not {tt}")
        t = self.check(args[-1])
        bad = self.not_jsonable(t)
        if bad:
            self.d.err("E0202", args[-1], f"{name} works on numbers, bool, str, structs, lists and slices of those, "
                                         f"not {bad}")
            return ERR
        return STR if name == "to_json" else t

    def classify_builtin(self, e, name, args):
        """classify(Label, text, default) -> Label and classify_p(Label, text, default) -> Classified[Label]:
        a model picks one variant of a union whose variants carry nothing, so `match` covers every answer.
        classify_start(Label, text) -> i64 asks without waiting; classify_take / classify_p_take(Label, id, default)
        wait for that answer."""
        start, take = name == "classify_start", name.endswith("_take")
        form = {"classify_start": "classify_start(Mood, text)"}.get(name, f"{name}(Mood, {'id' if take else 'text'}, Mood.Neutral)")
        if e.type_arg is None or len(e.type_arg) != 1 or len(args) != (1 if start else 2):
            what = ("the union to pick from and the text" if start else
                    f"the union to pick from, the {'id classify_start gave' if take else 'text'} and a default for when the call fails")
            self.d.err("E0203", e, f"{name} takes {what}: {form}")
            for a in args:
                self.check(a)
            return ERR
        t = self.resolve(e.type_arg[0])
        if t == ERR:
            return ERR
        vs = self.unions.get(t.name) if isinstance(t, UnionT) else None
        if not vs:
            self.d.err("E0202", e, f"{name} picks a variant of a union, and {t} is not one: "
                                   "union Mood { Happy 'pleased or glad', Sad, Neutral, }")
            return ERR
        carry = [v for v, tys in vs if tys]
        if carry:
            self.d.err("E0202", e, f"{name} needs a union whose variants carry nothing, so each answer is just a label; "
                                   f"{t}'s {carry[0]} carries a value")
            return ERR
        if len(vs) < 2:
            self.d.err("E0202", e, f"{name} needs a union with at least two variants to choose between")
            return ERR
        if take:
            it = self.check(args[0], I64)
            if it != ERR and plain(it) != I64:
                self.d.err("E0202", args[0], f"{name} takes the i64 id classify_start gave, not {it}")
        else:
            tt = self.check(args[0], STR)
            if tt != ERR and plain(tt) != STR:
                self.d.err("E0202", args[0], f"{name} reads text, not {tt}")
        if not start:
            dt = self.check(args[1], t)
            if dt != ERR and not same(dt, t):
                self.d.err("E0202", args[1], f"the default is one of {t}'s variants, given when the call fails; not {dt}")
        e.label_union = t.name
        if take:
            return t if name == "classify_take" else StructT("Classified", (t,))
        if self.ctx == "body" and self.fn is not None:
            self.fn.model_uses = getattr(self.fn, "model_uses", set()) | {f"classifies into {t}"}
            self.fn.classifies = getattr(self.fn, "classifies", set()) | {t.name}    # its examples become worked examples
        if start:
            return I64
        return t if name == "classify" else StructT("Classified", (t,))

    def not_jsonable(self, t, seen=()):
        """The first part of t that has no JSON form, or None."""
        p = plain(t)
        if t == ERR or is_num(p) or p in (BOOL, STR):
            return None
        if isinstance(t, (ListT, SliceT)):
            return self.not_jsonable(t.elem, seen)
        if isinstance(t, StructT):
            if t in seen:
                return None
            for _, ft in self.inst_fields(t):
                bad = self.not_jsonable(ft, seen + (t,))
                if bad:
                    return bad
            return None
        return t

    def fn_method(self, e, name, args, lt):
        """xs.sort_by(less), xs.filter(keep), xs.any(test), xs.all(test), xs.map(f). The call has the effects
        of the function passed in, so a reviewer sees them in the caller's header like any other call."""
        el = lt.elem
        if len(args) != 2:
            self.d.err("E0203", e, f"{name} takes one function")
            for a in args[1:]:
                self.check(a)
            return ERR
        ft = self.check(args[1])
        shape = {"sort_by": f"fn({el}, {el}) -> bool, true when the first comes before the second",
                 "map": f"fn({el}) -> R, giving a List[R]"}.get(name, f"fn({el}) -> bool")
        if ft == ERR:
            return ERR
        ok = (isinstance(ft, FnT) and ft.params == ((el, el) if name == "sort_by" else (el,))
              and (ft.ret is not None if name == "map" else ft.ret == BOOL))
        if not ok:
            self.d.err("E0202", args[1], f"{name} on {lt} takes a function {shape}; this is {ft}")
            return ERR
        self.use_effects(ft.uses | {"Alloc"}, e, name)
        if name == "sort_by":
            self.mut_handle(args[0], name)
            return VOID
        if name == "map":
            return ListT(ft.ret)
        return ListT(el) if name == "filter" else BOOL

    def list_builtin(self, e, name, args, want):
        if name in FN_METHODS and args and not (name == "map" and e.type_arg is not None):
            lt = self.check(args[0])
            if isinstance(lt, ListT):
                return self.fn_method(e, name, args, lt)
            if lt != ERR:
                self.d.err("E0202", args[0], f"{name} works on a List, not {lt}" +
                           ("; for a slice, list_of(xs) copies it into one" if isinstance(lt, SliceT) else ""))
            for a in args[1:]:
                self.check(a)
            return ERR
        if name == "list":
            if e.type_arg is None or len(e.type_arg) != 1:
                self.d.err("E0203", e, "list needs an element type: list(i64)")
                return ERR
            want([], None)
            return ListT(self.resolve(e.type_arg[0]))
        if name == "map":
            if e.type_arg is None or len(e.type_arg) != 2:
                self.d.err("E0203", e, "map needs a key and a value type: map(str, i64)")
                return ERR
            want([], None)
            return self.resolve(A.TGeneric("Map", e.type_arg, at=e))
        if not args:
            self.d.err("E0203", e, f"{name} needs a list or map as its first argument")
            return ERR
        lt = self.check(args[0])
        if isinstance(lt, MapT):
            return self.map_builtin(e, name, args, want, lt)
        if name in ("set", "get", "get_or", "has", "remove", "keys", "values"):
            if lt != ERR:
                self.d.err("E0202", args[0], f"{name} needs a Map, not {lt}")
            for a in args[1:]:
                self.check(a)
            return ERR
        if name == "sort" and isinstance(lt, SliceT):
            if not self.writable(args[0]):
                self.d.err("E0310", args[0], "sort writes to this slice, but it is read-only here")
            elif not (is_num(lt.elem) or plain(lt.elem) == STR):
                self.d.err("E0202", args[0], f"sort works on numbers and str, not {lt.elem}")
            want([lt], None)
            return VOID
        if name == "list_of":
            if isinstance(lt, ArrayT):
                want([lt], None)
                return ListT(lt.elem)
            if not isinstance(lt, SliceT):
                if lt != ERR:
                    self.d.err("E0202", args[0], f"list_of copies a slice into a new list, not {lt}")
                return ERR
            want([lt], None)
            return ListT(lt.elem)
        if not isinstance(lt, ListT):
            if lt != ERR:
                self.d.err("E0202", args[0], f"{name} needs a List, not {lt}")
            for a in args[1:]:
                self.check(a)
            return ERR
        el = lt.elem
        sig = {
            "push": ([lt, el], None), "pop": ([lt], el), "last": ([lt], el), "clear": ([lt], None),
            "insert": ([lt, I64, el], None), "remove_at": ([lt, I64], el),
            "to_slice": ([lt], SliceT(el)), "extend": ([lt, SliceT(el)], None), "sort": ([lt], None),
            "list_contains": ([lt, el], BOOL), "list_find": ([lt, el], I64), "list_reverse": ([lt], None),
        }[name]
        if name in ("list_contains", "list_find") and not (is_num(el) or plain(el) in (STR, BOOL, ERR)):
            self.d.err("E0202", args[0], f"{name[5:]} compares items, so it works on lists of numbers, bools and str, "
                                         f"not {lt}; for other items write a loop")
        want(*sig)
        if name in ("push", "pop", "clear", "insert", "remove_at", "extend", "sort", "list_reverse"):
            self.mut_handle(args[0], name.removeprefix("list_"), el if name in ("push", "insert", "extend") else None,
                            args[1:2] if name in ("push", "extend") else args[2:3] if name == "insert" else ())
        if name == "sort" and not (is_num(el) or plain(el) in (STR, ERR)):
            self.d.err("E0202", args[0], f"sort works on lists of numbers and str, not {lt}")
        return sig[1] or VOID

    def map_builtin(self, e, name, args, want, mt):
        K, V = mt.key, mt.val
        sig = {
            "set": ([mt, K, V], None), "get": ([mt, K], V), "get_or": ([mt, K, V], V),
            "has": ([mt, K], BOOL), "remove": ([mt, K], BOOL), "clear": ([mt], None),
            "keys": ([mt], ListT(K)), "values": ([mt], ListT(V)),
        }.get(name)
        if sig is None:
            self.d.err("E0202", args[0], f"{name} does not work on a Map; maps have set, get, get_or, has, remove, keys, values, clear and len")
            for a in args[1:]:
                self.check(a)
            return ERR
        want(*sig)
        if name in ("set", "remove", "clear"):
            esc = V if self.carries_slice(V) else K
            self.mut_handle(args[0], name, esc if name == "set" else None, args[1:3] if name == "set" else ())
        return sig[1] or VOID

    def builtin(self, e, name, exp):
        e.kind, e.bname = "builtin", name
        args = e.args
        shown = name[5:] if name in ("list_contains", "list_find", "list_reverse") else name   # as the program wrote it

        def want(types, ret):
            if len(args) != len(types):
                if name == "get" and len(args) == 3:
                    at = getattr(e.fn, "name_at", None)
                    self.d.err("E0203", e, "get takes a key only; for a default when the key is missing use get_or(key, default)",
                               {"kind": "rename", "line": at[0], "col": at[1], "old": "get", "new": "get_or"} if at else None)
                else:
                    self.d.err("E0203", e, f"{shown} takes {len(types)} argument(s), not {len(args)}")
            for a, t in zip(args, types):
                at = self.check(a, t)
                if not same(at, t) and not (t == STR and getattr(at, "alias", "") == "Json"):   # library calls read Json as text
                    self.d.err("E0202", a, f"{shown} expects {t} here, not {at}" + self.cast_hint(t, at), fix=self.cast_fix(a, t, at))
            for a in args[len(types):]:
                self.check(a)
            return ret

        effects = BUILTIN_EFFECTS.get(name, set())
        if name in ("http_request", "http_send", "http_start") and args and isinstance(args[0], A.Str):
            m = args[0].val.decode() if isinstance(args[0].val, bytes) else args[0].val
            if m not in ("GET", "HEAD"):      # a method that sends: Net(read) cannot; a computed one is checked at run time
                effects = {"Net*(write)" if x == "Net*" else x for x in effects}
        if name == "run_call":    # it runs whichever pub fn the page called, so it may do anything one of them may
            effects = effects | {u for g in self.fns.values() if getattr(g.decl, "pub", False) and g.name != "main"
                                 for u in g.uses}
        self.use_effects(effects, e, name)
        if getattr(self, "web", False) and name in ("next_event", "timer_every", "timer_after", "timer_at", "timer_stop"):
            self.d.err("E0550", e, f"{name} needs the program's own event loop, which a web page does not have",
                       "a page has its own: use the browser's setTimeout and events, and keep this loop in the native build")
        if name in CLASSIFY_FNS:
            return self.classify_builtin(e, name, args)
        if name in ("to_json", "from_json"):
            return self.json_builtin(e, name, args)
        if name in LIST_FNS:
            return self.list_builtin(e, name, args, want)
        if name == "make":
            if e.type_arg is None:
                self.d.err("E0203", e, "make needs a type and a length: make(f64, n)")
                return ERR
            t = self.resolve(e.type_arg[0])
            want([I64], None)
            if self.has_fn(t):
                self.d.err("E0202", e, f"make fills a slice with zeros, and {t} holds a function, which has no zero; "
                                       f"build a list with push instead")
            return SliceT(t)
        if name in ("copy", "fill"):
            if len(args) != 2:
                self.d.err("E0203", e, f"{name} takes 2 arguments")
                return VOID
            dt = self.check(args[0])
            if not isinstance(dt, SliceT):
                if dt != ERR:
                    self.d.err("E0202", args[0], f"{name} needs a slice to write into, not {dt}")
                return VOID
            st = self.check(args[1], dt if name == "copy" else dt.elem)
            want_t = dt if name == "copy" else dt.elem
            if not same(st, want_t):
                self.d.err("E0202", args[1], f"{name} expects {want_t} here, not {st}")
            self.check_mut_arg(args[0], dt, name)
            return VOID
        if name in ("print", "println"):
            if name == "println" and not args:
                return VOID
            if len(args) != 1:
                parts = [H.src(a) for a in args]
                fix = None
                if all(parts):
                    body = " ".join(p[1:-1] if isinstance(a, A.Str) else "{" + p + "}" for a, p in zip(args, parts))
                    fix = {"kind": "rename", "line": e.line, "col": e.col, "old": f"{name}({', '.join(parts)})",
                           "new": f'{name}(f"{body}")', "search": True}
                self.d.err("E0203", e, f"{name} takes one argument: put several in one f-string, "
                                       f"{name}(f\"{{a}} {{b}}\")", fix)
                for a in args:
                    self.check(a)
                return VOID
            if getattr(args[0], "char", None):
                self.char_as_text(args[0])
                return VOID
            t = plain(self.check(args[0]))
            if not (t in (STR, BOOL, ERR) or is_int(t)):
                self.d.err("E0202", args[0], f"{name} prints str, bool or integers; use print_f64(x, digits) for {t}")
            return VOID
        if name == "print_f64":
            return want([F64, I64], VOID)
        if name in ("eprintln", "write_bytes", "panic"):
            return want([STR], VOID)
        if name in ("arg_count", "now_ns"):
            return want([], I64)
        if name == "arg_i64":
            return want([I64], I64)
        if name == "rand_u64":
            return want([], U64)
        if name == "rand_seed":
            return want([U64], VOID)
        if name in MATH1:
            return want([F64], F64)
        if name == "pow_f64":
            return want([F64, F64], F64)
        if name == "fma":
            return want([F64, F64, F64], F64)
        if name in ("wrap_add", "wrap_sub", "wrap_mul"):
            if len(args) != 2:
                self.d.err("E0203", e, f"{name} takes 2 arguments")
                return ERR
            lt, rt = self.operands(args[0], args[1], exp)
            if not same(lt, rt) or not (is_int(lt) or lt == ERR):
                self.d.err("E0202", e, f"{name} needs two integers of the same type, not {lt} and {rt}",
                           fix=None)
            return lt
        if name in ("min", "max"):
            if len(args) != 2:
                self.d.err("E0203", e, f"{name} takes 2 arguments")
                return ERR
            lt, rt = self.operands(args[0], args[1], exp)
            if not same(lt, rt) or not (is_num(lt) or lt == ERR):
                self.d.err("E0202", e, f"{name} needs two numbers of the same type, not {lt} and {rt}")
            return lt
        if name == "abs":
            if len(args) != 1:
                self.d.err("E0203", e, "abs takes 1 argument")
                return ERR
            t = self.check(args[0], exp)
            if not (is_num(t) or t == ERR):
                self.d.err("E0202", e, f"abs needs a number, not {t}")
            return t
        if name in STD:
            if name == "printed" and getattr(self.fn, "scenario", None) is None:
                self.d.err("E0540", e, "printed() works only in a scenario: example \"title\" { ...; check printed() == \"hi\\n\"; }")
            ps, ret, _, _ = STD[name]
            if name == "env" and args and type(args[0]).__name__ == "Str" \
                    and re.search(r"(KEY|TOKEN|SECRET|PASSWORD|PASSWD)", bytes(args[0].val).decode("utf-8", "replace")):
                v = bytes(args[0].val).decode("utf-8", "replace")
                self.d.warn("W0510", e, f"{v} looks like a secret: env() gives its value as text that can be printed, "
                            f"logged or sent to a model", f"use secret(\"{v}\", \"host.it.is.for\"), which can only be sent to that host")
            if name == "secret" and len(args) == 2:
                literal = all(type(a).__name__ == "Str" for a in args)
                if not literal:
                    self.d.warn("W0570", e, "this secret's name or host is chosen at run time, so a reviewer cannot see which "
                                "secret goes to which host; it is still sent only to the host it is first used with",
                                "if they are known, write them as literals: secret(\"STRIPE_KEY\", \"api.stripe.com\")")
                if self.fn is not None:
                    # for the review card: which secret goes where; ("*", "*") is one named at run time
                    pair = tuple(bytes(a.val).decode("utf-8", "replace") for a in args) if literal else ("*", "*")
                    seen = getattr(self.fn, "secrets", [])
                    if pair not in seen:
                        self.fn.secrets = seen + [pair]
            return want(ps, ret or VOID)
        return ERR
