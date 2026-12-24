"""Expression lowering to C (mixed into CGen)."""
from . import ast as A
from .types import *
from .stdlib import STD, STRUCTS
from .check_expr import LIST_FNS

CPRIM = {"bool": "bool", "i32": "int32_t", "i64": "int64_t", "u8": "uint8_t", "u32": "uint32_t",
         "u64": "uint64_t", "f32": "float", "f64": "double", "void": "void", "ptr": "void *"}
WIDTH = {"i32": 32, "i64": 64, "u8": 8, "u32": 32, "u64": 64}
MATH = {"sqrt": "sqrt", "sin": "sin", "cos": "cos", "exp": "exp", "log": "log", "floor": "floor",
        "ceil": "ceil", "fabs": "fabs"}


def c_str(b):
    out = []
    for ch in b:
        if ch in (34, 92):
            out.append("\\" + chr(ch))
        elif 32 <= ch < 127 and ch != 63:
            out.append(chr(ch))
        else:
            out.append("\\%03o" % ch)
    return "".join(out)


def field_c(t, name):
    """The C name of a struct's field: prefixed, as any C keyword or macro is a fine Vow name. Not v_, which constants
    are #defined with. The runtime reads library structs by their own names, so those keep them."""
    return name if t.name in STRUCTS else f"m_{name}"


def variant_c(name):
    return f"m_{name}"


SWAP = {"<": "<=", "<=": "<", ">": ">=", ">=": ">", "==": "!=", "!=": "=="}   # strength changes

class ExprGen:
    def g(self, e):
        return getattr(self, "g_" + type(e).__name__)(e)

    def loc(self, e):
        return f'"{c_str(str(getattr(e, "file", "?")).encode())}", {getattr(e, "line", 0)}'

    def fn_uses(self):
        """Effects the function being generated may use: its uses clause, or for main the policy."""
        fn = getattr(self, "fn", None)
        if fn is None:
            return []
        pol = getattr(fn, "policy_uses", None)
        return pol if pol is not None else [u for u, _ in fn.uses]

    def net_hosts(self, send=False):
        """Comma-separated Net allow-list (host or host/path, "*" for any host, "!" before an entry that may only
        read); "" means any host, sending too. send: for calls that always send, which Net(read) never reaches."""
        from .types import scope_parts
        found = []
        for u in self.fn_uses():
            if u.split("(")[0] != "Net":
                continue
            modes, hosts = scope_parts(u)
            ro = "write" not in modes
            if send and ro:
                continue
            if not hosts and not ro:
                return ""
            found += [("!" if ro else "") + h for h in sorted(hosts) or ["*"]]
        return ",".join(found)

    def app_scope(self, base):
        """Comma-separated app names a Screen or Control effect allows; "" means any app."""
        found = []
        for u in self.fn_uses():
            if u == base:
                return ""
            if u.startswith(base + "("):
                found += [x.strip().strip('"') for x in u[len(base) + 1:-1].split(",")]
        return ",".join(found).replace("\\", "\\\\").replace('"', '\\"')

    def db_scope(self):
        """Db tables the function may touch, as "rw:orders,r:*"; "" when any table may be read and written."""
        from .types import scope_parts
        entries, named, writes = [], False, False
        for u in self.fn_uses():
            if u.split("(")[0] != "Db":
                continue
            modes, tables = scope_parts(u)
            named = named or bool(tables)
            writes = writes or "write" in modes
            m = "".join(x[0] for x in sorted(modes))
            entries += [f"{m}:{t.strip(chr(34))}" for t in sorted(tables)] or [f"{m}:*"]
        return ",".join(entries) if named or not writes else ""   # Db(read) alone: the runtime refuses writes

    def fs_scopes(self, eff):
        """The calling function's declared folders for this kind of file access, as a C string body:
        entries split by \\n, '*args' for paths given on the command line. "" means anywhere."""
        from .types import fs_parts
        need = fs_parts(next(x for x in eff if x.startswith("Fs")))[0]
        found = []
        for u in self.fn_uses():
            if not u.startswith("Fs"):
                continue
            modes, scopes = fs_parts(u)
            if not need <= modes:
                continue
            if not scopes:
                return ""
            found += ["*" + s if s in ("args", "picked") else s.strip('"') for s in sorted(scopes)]
        esc = [s.replace("\\", "\\\\").replace('"', '\\"') for s in found]
        return "\\n".join(esc)

    def tmp(self):
        self.tmpn += 1
        return f"t_{self.tmpn}"

    # ----- variable access
    def is_split(self, info):
        return info.split or info.uid in self.split_override

    def whole(self, info):
        if isinstance(info.ty, SliceT) and self.is_split(info):
            et = self.cty(info.ty.elem)
            return f"(({self.cty(info.ty)}){{({et} *){info.cname}_ptr, {info.cname}_len}})"
        if info.by_ptr:
            return f"(*{info.cname})"
        return info.cname

    def simple(self, e):
        if isinstance(e, A.Name):
            return True
        if isinstance(e, A.Field):
            return self.simple(e.base)
        if isinstance(e, A.Index):
            return self.simple(e.base) and isinstance(e.idx, (A.Name, A.Int))
        return False

    def ptr_len(self, e):
        """For a simple slice expression, C expressions for its pointer and length."""
        if isinstance(e, A.Name) and getattr(e, "var", None) and self.is_split(e.var):
            return f"{e.var.cname}_ptr", f"{e.var.cname}_len"
        s = self.g(e)
        return f"{s}.ptr", f"{s}.len"

    def with_slice(self, e, body):
        """body(ptr, len) -> C expression; hoists e into a temporary if it is not simple."""
        if self.simple(e):
            return body(*self.ptr_len(e))
        t = self.tmp()
        return f"({{ {self.cty(e.ty)} {t} = {self.g(e)}; {body(t + '.ptr', t + '.len')}; }})"

    # ----- leaves
    def g_Int(self, e):
        if self.mut_on and e.ty.name == "i64" and e.val < 2 ** 62:
            self.mut_on = False
            v = self.g_Int(e)
            self.mut_on = True
            return self.mutant(e, v, f"INT64_C({e.val + 1})", f"`{e.val}` became `{e.val + 1}`")
        t, v = e.ty.name, e.val
        if t == "i64":
            return f"INT64_C({v})" if v < 2 ** 63 else "INT64_MIN"
        if t == "u64":
            return f"UINT64_C({v})"
        if t == "i32":
            return f"((int32_t){v})" if v < 2 ** 31 else "INT32_MIN"
        if t == "u32":
            return f"((uint32_t){v}u)"
        if t == "u8":
            return f"((uint8_t){v})"
        return repr(float(v)) + ("f" if t == "f32" else "")

    def g_Float(self, e):
        r = repr(float(e.val))
        if r in ("inf", "-inf", "nan"):
            r = {"inf": "INFINITY", "-inf": "(-INFINITY)", "nan": "NAN"}[r]
        return r + ("f" if e.ty.name == "f32" and r[0].isdigit() else "")

    def g_Str(self, e):
        return f'((VS_u8){{(uint8_t *)"{c_str(e.val)}", {len(e.val)}}})'

    def g_Bool(self, e):
        v = "true" if e.val else "false"
        return self.mutant(e, v, "false" if e.val else "true", f"`{v}` became `{'false' if e.val else 'true'}`")

    def mutant(self, e, orig, alt, what):
        """vowc test --strength: one deliberate change to the function body, switched on by VOW_MUT."""
        if not self.mut_on:
            return orig
        self.mutants.append((self.fn.name, getattr(e, "file", "?"), getattr(e, "line", 0), what))
        return f"(vow_mut == {len(self.mutants)} ? {alt} : {orig})"

    def mutant_id(self, e, what):
        """Like mutant, for callers that build the switch themselves so no operand is written out twice
        (copying both sides makes nested expressions grow exponentially)."""
        self.mutants.append((self.fn.name, getattr(e, "file", "?"), getattr(e, "line", 0), what))
        return f"(vow_mut == {len(self.mutants)})"

    def g_Name(self, e):
        if getattr(e, "fnref", None):
            return self.thunk(e.fnref)
        if getattr(e, "is_result", False):
            return self.result_name
        if getattr(e, "const", False):
            return f"v_{e.id}"
        return self.whole(e.var)

    # ----- operators
    def arith(self, op, a, b, t, e):
        ct = self.cty(t)
        if is_float(t):
            return f"({a} {op} {b})"
        if op == "/":
            return f"VOW_DIV({a}, {b}, {self.loc(e)})"
        if op == "%":
            return f"VOW_REM({a}, {b}, {self.loc(e)})"
        if op in ("<<", ">>"):
            return f"(({ct})({a} {op} ({b} & {WIDTH[t.name] - 1})))"
        if op in ("&", "|", "^"):
            return f"(({ct})({a} {op} {b}))"
        if self.debug and not self.in_const:
            m = {"+": "VOW_ADD", "-": "VOW_SUBI", "*": "VOW_MUL"}[op]
            return f"{m}(({ct})({a}), ({ct})({b}), {self.loc(e)})"
        return f"(({ct})({a} {op} {b}))"

    def g_Unary(self, e):
        a = self.g(e.e)
        if e.op == "not":
            if not self.mut_on:
                return f"(!{a})"
            t = self.tmp()
            return f"({{ bool {t} = {a}; {self.mutant_id(e, '`not` was dropped')} ? {t} : !{t}; }})"
        if is_float(e.ty):
            return f"(-{a})"
        if e.op == "-" and isinstance(e.e, A.Int) and a in ("INT64_MIN", "INT32_MIN"):
            return a
        return f"(({self.cty(e.ty)})({e.op}{a}))"

    def g_FString(self, e):
        b, out = self.fstring_sb(e.parts)
        out.append(f"vow_sb_finish(&{b}, arena, {self.loc(e)});")
        return "({ " + " ".join(out) + " })"

    def fstring_sb(self, parts):
        """C statements building an f-string's parts into a new VowSB; returns its name and the statements."""
        quote, self.log_quote = getattr(self, "log_quote", False), False   # only this f-string, not ones inside it
        b = self.tmp()
        out = [f"VowSB {b} = vow_sb_new();"]
        for p in parts:
            if isinstance(p, bytes):
                out.append(f'vow_sb_add(&{b}, (const uint8_t *)"{c_str(p)}", {len(p)});')
                continue
            x, digits, pad = p
            if pad is None:
                out.append(self.sb_add(b, x.ty, self.g(x), digits, quote))
                continue
            width, fill, align = pad
            if not align:
                align = ">" if is_num(plain(x.ty)) else "<"
            start = self.tmp()
            out.append(f"int64_t {start} = {b}.len;")
            out.append(self.sb_add(b, x.ty, self.g(x), digits, quote))
            out.append(f"vow_sb_pad(&{b}, {start}, {width}, {ord(fill.encode()[:1] or b' ')}, '{align}');")
        return b, out

    def sb_add(self, b, t, v, digits=None, quote=False):
        """C statement appending value v of type t to string builder b, as an f-string shows it."""
        t = plain(t)
        if t == STR:
            return f"vow_sb_logq(&{b}, {v});" if quote else f"vow_sb_str(&{b}, {v});"
        if t == BOOL:
            return f"vow_sb_bool(&{b}, {v});"
        if is_float(t):
            return f"vow_sb_f64(&{b}, (double)({v}), {-1 if digits is None else digits});"
        if is_signed(t):
            return f"vow_sb_i64(&{b}, (int64_t)({v}));"
        return f"vow_sb_u64(&{b}, (uint64_t)({v}));"

    def g_Binary(self, e):
        op = e.op
        if op in ("and", "or"):
            a, b = self.g(e.l), self.g(e.r)
            if not self.mut_on:
                return f"({a} {'&&' if op == 'and' else '||'} {b})"
            # and needs b when a is true, or when a is false; the switch flips which, so b is written once
            m, t = self.mutant_id(e, f"`{op}` became `{'or' if op == 'and' else 'and'}`"), self.tmp()
            need = f"({t} != {m})" if op == "and" else f"({t} == {m})"
            return f"({{ bool {t} = {a}; {need} ? (bool)({b}) : {t}; }})"
        if getattr(e, "deep_eq", False):
            ta, tb = self.tmp(), self.tmp()
            st = self.cty(e.l.ty)
            r = f"({{ {st} {ta} = {self.g(e.l)}; {st} {tb} = {self.g(e.r)}; {self.equal(e.l.ty, ta, tb)}; }})"
            return r if op == "==" else f"(!{r})"
        if getattr(e, "concat", False):
            return f"vow_concat(arena, {self.g(e.l)}, {self.g(e.r)}, {self.loc(e)})"
        if getattr(e, "str_cmp", False):
            return f'(vow_compare({self.g(e.l)}, {self.g(e.r)}, "", 0) {op} 0)'
        if op in ("==", "!=", "<", "<=", ">", ">="):
            a, b = self.g(e.l), self.g(e.r)
            if not self.mut_on:
                return f"({a} {op} {b})"
            alt, ta, tb = SWAP[op], self.tmp(), self.tmp()
            m = self.mutant_id(e, f"`{op}` became `{alt}`")
            return f"({{ __auto_type {ta} = {a}; __auto_type {tb} = {b}; {m} ? ({ta} {alt} {tb}) : ({ta} {op} {tb}); }})"
        a, b = self.g(e.l), self.g(e.r)
        if op in ("+", "-") and self.mut_on:
            alt, ta, tb = ("-" if op == "+" else "+"), self.tmp(), self.tmp()
            m = self.mutant_id(e, f"`{op}` became `{alt}`")
            return (f"({{ __auto_type {ta} = {a}; __auto_type {tb} = {b}; "
                    f"{m} ? {self.arith(alt, ta, tb, e.ty, e)} : {self.arith(op, ta, tb, e.ty, e)}; }})")
        return self.arith(op, a, b, e.ty, e)

    def equal(self, t, a, b):
        """C bool expression: are the values at lvalues a and b equal? Text and sequences compare
        by content, structs field by field (what checker.comparable allows)."""
        t = plain(t)
        if is_num(t) or t == BOOL:
            return f"({a} == {b})"
        if isinstance(t, StructT):
            fs = [self.equal(ft, f"{a}.{field_c(t, fn)}", f"{b}.{field_c(t, fn)}") for fn, ft in self.ck.inst_fields(t)]
            return "(" + " && ".join(fs or ["true"]) + ")"
        if isinstance(t, UnionT):           # same variant, then the same payload
            body = "true"
            for idx, (vn, tys) in reversed(list(enumerate(self.ck.unions[t.name]))):
                if tys:
                    fs = " && ".join(self.equal(x, f"{a}.u.{variant_c(vn)}.f{i}", f"{b}.u.{variant_c(vn)}.f{i}") for i, x in enumerate(tys))
                    body = f"({a}.tag == {idx} ? ({fs}) : {body})"
            return f"({a}.tag == {b}.tag && {body})"
        if isinstance(t, ArrayT):
            pa, na, pb, nb = f"{a}.e", t.n, f"{b}.e", t.n
        elif isinstance(t, ListT):
            pa, na, pb, nb = f"{a}->ptr", f"{a}->len", f"{b}->ptr", f"{b}->len"
        else:
            pa, na, pb, nb = f"{a}.ptr", f"{a}.len", f"{b}.ptr", f"{b}.len"
        et = self.cty(t.elem)
        if is_num(t.elem) or t.elem == BOOL:
            return f"vow_slice_eq({pa}, {na}, {pb}, {nb}, sizeof({et}))"
        i, ok, xa, xb = self.tmp(), self.tmp(), self.tmp(), self.tmp()
        return (f"({{ bool {ok} = {na} == {nb}; const {et} *{xa} = (const {et} *){pa}, *{xb} = (const {et} *){pb}; "
                f"for (int64_t {i} = 0; {ok} && {i} < {na}; {i}++) {ok} = {self.equal(t.elem, f'{xa}[{i}]', f'{xb}[{i}]')}; {ok}; }})")

    def g_IfE(self, e):
        return f"({self.g(e.cond)} ? {self.g(e.a)} : {self.g(e.b)})"

    def g_Cast(self, e):
        if getattr(e, "relabel", False):
            return self.g(e.e)            # a named type and its base share one C type
        if getattr(e, "byte_str", False):
            return f"vow_byte_str(arena, {self.g(e.e)}, {self.loc(e)})"
        return f"(({self.cty(e.ty)})({self.g(e.e)}))"

    # ----- places
    def g_Index(self, e):
        bt = e.base.ty
        idx = self.g(e.idx)
        if e.idx.ty != I64:
            idx = f"(int64_t)({idx})"
        safe = getattr(e, "safe", False)
        if isinstance(bt, ListT):
            t, et = self.tmp(), self.cty(bt.elem)
            return (f"(*({{ VowList *{t} = {self.g(e.base)}; "
                    f"&(({et} *){t}->ptr)[vow_bi({idx}, {t}->len, {self.loc(e)})]; }}))")
        if isinstance(bt, ArrayT):
            i = idx if safe else f"vow_bi({idx}, {bt.n}, {self.loc(e)})"
            return f"{self.g(e.base)}.e[{i}]"
        if self.simple(e.base):
            p, l = self.ptr_len(e.base)
            i = idx if safe else f"vow_bi({idx}, {l}, {self.loc(e)})"
            return f"{p}[{i}]"
        t = self.tmp()
        i = idx if safe else f"vow_bi({idx}, {t}.len, {self.loc(e)})"
        return f"(*({{ {self.cty(bt)} {t} = {self.g(e.base)}; &{t}.ptr[{i}]; }}))"

    def g_SliceE(self, e):
        st, et = self.cty(e.ty), self.cty(e.ty.elem)
        lo, hi, loc = self.g(e.lo), self.g(e.hi), self.loc(e)
        bt = e.base.ty
        if isinstance(bt, ArrayT):
            if isinstance(e.lo, A.Int) and isinstance(e.hi, A.Int) and 0 <= e.lo.val <= e.hi.val <= bt.n:
                # no block around the base: an array literal must outlive the slice made from it
                return f"(({st}){{ ({et} *){self.g(e.base)}.e + {e.lo.val}, {e.hi.val - e.lo.val} }})"
            return f"VOW_SUB({st}, ({et} *){self.g(e.base)}.e, {bt.n}, {lo}, {hi}, {loc})"
        return self.with_slice(e.base, lambda p, l: f"VOW_SUB({st}, ({et} *){p}, {l}, {lo}, {hi}, {loc})")

    def g_Field(self, e):
        if getattr(e, "variant", None):
            u, k = e.variant
            return f"((U_{u}){{.tag = {k}}})"
        bt = e.base.ty
        if isinstance(bt, (ListT, MapT)):
            return f"(({self.g(e.base)})->len)"
        if isinstance(bt, ArrayT):
            return f"INT64_C({bt.n})"
        if isinstance(bt, SliceT):
            if self.simple(e.base):
                return self.ptr_len(e.base)[1]
            return f"({self.g(e.base)}).len"
        return f"{self.g(e.base)}.{field_c(bt, e.name)}"

    def g_StructLit(self, e):
        t = getattr(e, "sty", StructT(e.name))
        fs = ", ".join(f".{field_c(t, n)} = {self.g(v)}" for n, v in e.fields)
        lit = f"(({self.cty(t)}){{{fs}}})"
        if not self.has_inv(t):
            return lit
        v = self.tmp()
        return f"({{ {self.cty(t)} {v} = {lit}; {self.inv_check(t, v, e.file, e.line)} {v}; }})"

    def g_ArrayLit(self, e):
        return f"(({self.cty(e.ty)}){{{{{', '.join(self.g(x) for x in e.elems)}}}}})"

    def g_ArrayRep(self, e):
        ct = self.cty(e.ty)
        if isinstance(e.elem, (A.Int, A.Float)) and e.elem.val == 0:
            return f"(({ct}){{0}})"
        t, v, k = self.tmp(), self.tmp(), self.tmp()
        return (f"({{ {ct} {t}; {self.cty(e.ty.elem)} {v} = {self.g(e.elem)}; "
                f"for (int64_t {k} = 0; {k} < {e.count}; {k}++) {t}.e[{k}] = {v}; {t}; }})")

    # ----- calls
    def g_Call(self, e):
        if e.kind == "old":
            return e.old_name
        if e.kind == "variant":
            u, k = e.variant
            vname = self.ck.unions[u][k][0]
            if not e.args:
                return f"((U_{u}){{.tag = {k}}})"
            return f"((U_{u}){{.tag = {k}, .u.{variant_c(vname)} = {{{', '.join(self.g(a) for a in e.args)}}}}})"
        if e.kind == "builtin":
            return self.builtin(e)
        if e.kind == "fnval":
            return f"({self.g(e.callee)})({', '.join(['arena'] + [self.g(a) for a in e.args])})"
        sig = e.sig
        parts, pre = [], []
        if "Alloc" in sig.uses:
            parts.append("arena")
        for a, (pn, pt, pm) in zip(e.args, sig.params):
            if isinstance(pt, SliceT):
                if self.simple(a):
                    parts.extend(self.ptr_len(a))
                else:
                    t = self.tmp()
                    pre.append(f"{self.cty(pt)} {t} = {self.g(a)};")
                    parts.extend([t + ".ptr", t + ".len"])
            elif pm:
                parts.append(f"&{self.g(a)}")
            else:
                parts.append(self.g(a))
        call = f"{getattr(sig, 'cname', None) or 'v_' + sig.name}({', '.join(parts)})"
        if pre:
            return f"({{ {' '.join(pre)} {call}; }})"
        return call

    def map_key(self, kt, expr):
        t = self.tmp()
        if plain(kt) == STR:
            return t, f"VS_u8 {t} = {expr};"
        return t, f"int64_t {t} = (int64_t)({expr});"

    def map_builtin(self, e, n, a, loc):
        mt = a[0].ty
        M, V = self.tmp(), self.cty(mt.val)
        h = f"VowMap *{M} = {self.g(a[0])};"
        if n in ("clear",):
            return f"({{ {h} vow_map_clear({M}); }})"
        if n == "keys":
            return f"({{ {h} vow_map_keys(arena, {M}, {loc}); }})"
        if n == "values":
            return f"({{ {h} vow_map_values(arena, {M}, {loc}); }})"
        k, kd = self.map_key(mt.key, self.g(a[1]))
        if n == "set":
            v = self.tmp()
            return f"({{ {h} {kd} {V} {v} = {self.g(a[2])}; *({V} *)vow_map_slot({M}, &{k}) = {v}; }})"
        if n == "get":
            return f"({{ {h} {kd} *({V} *)vow_map_get({M}, &{k}, {loc}); }})"
        if n == "get_or":
            v, i = self.tmp(), self.tmp()
            return (f"({{ {h} {kd} {V} {v} = {self.g(a[2])}; int64_t {i} = vow_map_find({M}, &{k}); "
                    f"{i} < 0 ? {v} : *({V} *)VOW_MAP_VAL({M}, {i}); }})")
        if n == "has":
            return f"({{ {h} {kd} vow_map_find({M}, &{k}) >= 0; }})"
        if n == "remove":
            return f"({{ {h} {kd} vow_map_remove({M}, &{k}); }})"
        raise NotImplementedError(n)

    def thunk(self, sig):
        """A function as a value: a small C function with the shape every function value has (arena first,
        whole values), which calls the real one. Only functions that are used as values get one."""
        name = f"vt_{sig.name}"
        if name not in self.fn_helpers:
            self.fn_helpers[name] = None            # reserve the name first: the types below may add helpers
            ps, args = ["VowArena *arena"], []
            if "Alloc" in sig.uses:
                args.append("arena")
            for i, (_, t, _) in enumerate(sig.params):
                ps.append(f"{self.cty(t)} a{i}")
                args.extend([f"a{i}.ptr", f"a{i}.len"] if isinstance(t, SliceT) else [f"a{i}"])
            ret = self.cty(sig.ret) if sig.ret else "void"
            call = f"{getattr(sig, 'cname', None) or 'v_' + sig.name}({', '.join(args)})"
            self.fn_helpers[name] = (f"static {ret} {name}({', '.join(ps)}) {{ (void)arena; "
                                     f"{'return ' if sig.ret else ''}{call}; }}")
        return name

    def sort_by_helper(self, elem, ft):
        """A stable merge sort for one element type and one function type (the function says a < b)."""
        et, vf = self.cty(elem), self.cty(ft)
        name = f"vsort_{self.mangle(elem)}_{vf}"
        if name in self.fn_helpers:
            return name
        self.fn_helpers[name] = f"""static void {name}(VowArena *arena, {et} *p, int64_t n, {vf} less) {{
    if (n < 2) return;
    {et} *tmp = ({et} *)malloc((size_t)n * sizeof({et}));
    if (!tmp) vow_panic("out of memory in sort_by", __FILE__, __LINE__);
    for (int64_t w = 1; w < n; w *= 2) {{
        for (int64_t lo = 0; lo < n; lo += 2 * w) {{
            int64_t mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n, i = lo, j = mid, k = lo;
            while (i < mid && j < hi) tmp[k++] = less(arena, p[j], p[i]) ? p[j++] : p[i++];
            while (i < mid) tmp[k++] = p[i++];
            while (j < hi) tmp[k++] = p[j++];
        }}
        memcpy(p, tmp, (size_t)n * sizeof({et}));
    }}
    free(tmp);
}}"""
        return name

    def fn_method(self, e, n, a, loc):
        L, F, i, x = self.tmp(), self.tmp(), self.tmp(), self.tmp()
        lt, ft = a[0].ty, a[1].ty
        et = self.cty(lt.elem)
        h = f"VowList *{L} = {self.g(a[0])}; {self.cty(ft)} {F} = {self.g(a[1])};"
        each = f"for (int64_t {i} = 0; {i} < {L}->len; {i}++) {{ {et} {x} = (({et} *){L}->ptr)[{i}]; "
        if n == "sort_by":
            return f"({{ {h} {self.sort_by_helper(lt.elem, ft)}(arena, ({et} *){L}->ptr, {L}->len, {F}); }})"
        if n in ("any", "all"):
            r = self.tmp()
            hit, miss = ("true", "false") if n == "any" else ("false", "true")
            test = f"{F}(arena, {x})" if n == "any" else f"!{F}(arena, {x})"
            return f"({{ {h} bool {r} = {miss}; {each}if ({test}) {{ {r} = {hit}; break; }} }} {r}; }})"
        o = self.tmp()
        ot = self.cty(e.ty.elem)
        add = lambda v: f"{{ {ot} y_ = {v}; vow_list_reserve({o}, {o}->len + 1, sizeof({ot})); (({ot} *){o}->ptr)[{o}->len++] = y_; }}"
        body = f"if ({F}(arena, {x})) {add(x)}" if n == "filter" else add(f"{F}(arena, {x})")
        return f"({{ {h} VowList *{o} = vow_list_new(arena, {loc}); {each}{body} }} {o}; }})"

    def list_builtin(self, e, n, a, loc):
        if n in ("sort_by", "filter", "any", "all") or (n == "map" and len(a) == 2):
            return self.fn_method(e, n, a, loc)
        if n == "map":
            mt = e.ty
            kind = 1 if plain(mt.key) == STR else 0
            return f"vow_map_new(arena, {kind}, sizeof({self.cty(mt.val)}), {loc})"
        if a and isinstance(a[0].ty, MapT):
            return self.map_builtin(e, n, a, loc)
        if n == "list":
            return f"vow_list_new(arena, {loc})"
        if n == "list_of":
            et = self.cty(a[0].ty.elem)
            if type(a[0].ty).__name__ == "ArrayT":
                t = self.tmp()
                return (f"({{ {self.cty(a[0].ty)} {t} = {self.g(a[0])}; "
                        f"vow_list_from(arena, {t}.e, {a[0].ty.n}, sizeof({et}), {loc}); }})")
            return self.with_slice(a[0], lambda p, l: f"vow_list_from(arena, {p}, {l}, sizeof({et}), {loc})")
        if n == "sort":
            t = a[0].ty
            fn = "vow_sort_" + ("str" if plain(t.elem) == STR else t.elem.name)
            if isinstance(t, SliceT):
                return self.with_slice(a[0], lambda p, l: f"{fn}({p}, {l})")
            L = self.tmp()
            return f"({{ VowList *{L} = {self.g(a[0])}; {fn}({L}->ptr, {L}->len); }})"
        L, et = self.tmp(), self.cty(a[0].ty.elem)
        h = f"VowList *{L} = {self.g(a[0])};"
        P = f"(({et} *){L}->ptr)"
        if n == "push":
            v = self.tmp()
            return (f"({{ {h} {et} {v} = {self.g(a[1])}; vow_list_reserve({L}, {L}->len + 1, sizeof({et})); "
                    f"{P}[{L}->len++] = {v}; }})")
        if n == "pop":
            return f"({{ {h} vow_list_nonempty({L}, \"pop\", {loc}); {P}[--{L}->len]; }})"
        if n == "last":
            return f"({{ {h} vow_list_nonempty({L}, \"last\", {loc}); {P}[{L}->len - 1]; }})"
        if n == "clear":
            return f"({{ {h} {L}->len = 0; }})"
        if n == "insert":
            i, v = self.tmp(), self.tmp()
            return (f"({{ {h} int64_t {i} = {self.g(a[1])}; {et} {v} = {self.g(a[2])}; "
                    f"vow_list_open({L}, {i}, sizeof({et}), {loc}); {P}[{i}] = {v}; }})")
        if n == "remove_at":
            i, v = self.tmp(), self.tmp()
            return (f"({{ {h} int64_t {i} = vow_bi({self.g(a[1])}, {L}->len, {loc}); {et} {v} = {P}[{i}]; "
                    f"vow_list_close({L}, {i}, sizeof({et})); {v}; }})")
        if n == "to_slice":
            st = self.cty(e.ty)
            return (f"({{ {h} {st} s_ = {{({et} *)vow_arena_alloc(arena, {L}->len, sizeof({et}), {loc}), {L}->len}}; "
                    f"if ({L}->len) memcpy(s_.ptr, {L}->ptr, (size_t){L}->len * sizeof({et})); s_; }})")
        if n in ("list_contains", "list_find"):
            v, i, r, x = self.tmp(), self.tmp(), self.tmp(), self.tmp()
            found = (f"({{ {h} {et} {v} = {self.g(a[1])}; int64_t {r} = -1; "
                     f"for (int64_t {i} = 0; {i} < {L}->len; {i}++) {{ {et} {x} = {P}[{i}]; "
                     f"if ({self.equal(a[0].ty.elem, x, v)}) {{ {r} = {i}; break; }} }} {r}; }})")
            return f"({found} >= 0)" if n == "list_contains" else found
        if n == "list_reverse":
            i, j, t = self.tmp(), self.tmp(), self.tmp()
            return (f"({{ {h} for (int64_t {i} = 0, {j} = {L}->len - 1; {i} < {j}; {i}++, {j}--) {{ "
                    f"{et} {t} = {P}[{i}]; {P}[{i}] = {P}[{j}]; {P}[{j}] = {t}; }} }})")
        if n == "extend":
            return f"({{ {h} " + self.with_slice(a[1], lambda p, l: f"vow_list_append({L}, {p}, {l}, sizeof({et}))") + "; })"
        raise NotImplementedError(n)

    # ----- to_json / from_json: one C helper per type, made on first use
    def json_key(self, t):
        """The helper name's type part: Json is str underneath but has helpers of its own, as do lists of it."""
        if getattr(t, "alias", "") == "Json":
            return "Json"
        if isinstance(t, ListT):
            return "L_" + self.json_key(t.elem)
        if isinstance(t, SliceT) and plain(t) != STR:
            return "S_" + self.json_key(t.elem)
        return self.mangle(t)

    def json_enc(self, t):
        name = "vow_enc_" + self.json_key(t)
        if name in self.json_protos:
            return name
        ct = self.cty(t)
        self.json_protos[name] = f"static void {name}(VowSB *sb, VowArena *arena, {ct} v);"
        p = plain(t)
        lit = lambda s: f'vow_sb_add(sb, (const uint8_t *)"{s}", {len(s.encode()) - s.count(chr(92))});'
        if getattr(t, "alias", "") == "Json":
            body = 'vow_sb_json(sb, v);'
        elif p == STR:
            body = 'vow_sb_str(sb, vow_json_quote(arena, v, "json", 0));'
        elif isinstance(t, StructT):
            parts = []
            for i, (fn, ft) in enumerate(self.ck.inst_fields(t)):
                parts.append(lit(("," if i else "") + '\\"' + fn + '\\":').replace("\\\\", "\\"))
                parts.append(f"{self.json_enc(ft)}(sb, arena, v.{field_c(t, fn)});")
            body = lit("{") + " " + " ".join(parts) + " " + lit("}")
        elif isinstance(t, (ListT, SliceT)):
            ec = self.cty(t.elem)
            ptr, n = ("v->ptr", "v->len") if isinstance(t, ListT) else ("v.ptr", "v.len")
            body = (lit("[") + f" for (int64_t i = 0; i < {n}; i++) {{ if (i) " + lit(",") +
                    f" {self.json_enc(t.elem)}(sb, arena, (({ec} *){ptr})[i]); }} " + lit("]"))
        else:
            body = self.sb_add("(*sb)", t, "v")
        self.json_defs[name] = f"static void {name}(VowSB *sb, VowArena *arena, {ct} v) {{ (void)arena; {body} }}"
        return name

    def json_zero(self, t):
        """C expression for an empty value of t: what a missing list element decodes into."""
        if isinstance(t, StructT):
            return f"(({self.cty(t)}){{0}})" if not any(isinstance(ft, ListT) for _, ft in self.ck.inst_fields(t)) else \
                f"(({self.cty(t)}){{" + ", ".join(f".{field_c(t, fn)} = {self.json_zero(ft)}" for fn, ft in self.ck.inst_fields(t)) + "})"
        if isinstance(t, ListT):
            return 'vow_list_new(arena, "json", 0)'
        return f"(({self.cty(t)}){{0}})" if isinstance(t, SliceT) or plain(t) == STR else f"(({self.cty(t)})0)"

    def json_dec(self, t):
        name = "vow_dec_" + self.json_key(t)
        if name in self.json_protos:
            return name
        ct = self.cty(t)
        self.json_protos[name] = f"static {ct} {name}(VowArena *arena, VS_u8 j, {ct} d);"
        p = plain(t)
        path = lambda s: f'((VS_u8){{(uint8_t *)"{s}", {len(s)}}})'
        if getattr(t, "alias", "") == "Json":
            body = "return j.len ? j : d;"
        elif p == STR:
            body = f'return vow_json_str(arena, j, {path("")}, d, "json", 0);'
        elif p == BOOL:
            body = f'return vow_json_bool(j, {path("")}, d, "json", 0);'
        elif is_float(p):
            body = f'return ({ct})vow_json_f64(j, {path("")}, (double)d, "json", 0);'
        elif is_num(p):
            body = f'return ({ct})vow_json_i64(j, {path("")}, (int64_t)d, "json", 0);'
        elif isinstance(t, StructT):
            fs = " ".join(f'r.{field_c(t, fn)} = {self.json_dec(ft)}(arena, vow_json_raw(j, {path(fn)}, "json", 0), d.{field_c(t, fn)});'
                          for fn, ft in self.ck.inst_fields(t))
            body = f"if (j.len == 0) return d; {ct} r = d; {fs} return r;"
        else:
            ec = self.cty(t.elem)
            fill = (f"int64_t n = vow_json_len(j, {path('')}, \"json\", 0); "
                    f"{ec} *e = ({ec} *)vow_arena_alloc(arena, n, sizeof({ec}), \"json\", 0); "
                    f"for (int64_t i = 0; i < n; i++) {{ char k[24]; int kl = snprintf(k, sizeof k, \"%lld\", (long long)i); "
                    f"e[i] = {self.json_dec(t.elem)}(arena, vow_json_raw(j, (VS_u8){{(uint8_t *)k, kl}}, \"json\", 0), {self.json_zero(t.elem)}); }}")
            done = (f'return vow_list_from(arena, e, n, sizeof({ec}), "json", 0);' if isinstance(t, ListT)
                    else f"return ({ct}){{e, n}};")
            body = f"if (j.len == 0 || j.ptr[0] != '[') return d; {fill} {done}"
        self.json_defs[name] = f"static {ct} {name}(VowArena *arena, VS_u8 j, {ct} d) {{ (void)arena; {body} }}"
        return name

    def builtin(self, e):
        n, a, loc = e.bname, e.args, self.loc(e)
        if n == "to_json":
            sb, v = self.tmp(), self.tmp()
            return (f"({{ {self.cty(a[0].ty)} {v} = {self.g(a[0])}; VowSB {sb} = vow_sb_new(); "
                    f"{self.json_enc(a[0].ty)}(&{sb}, arena, {v}); vow_sb_finish(&{sb}, arena, {loc}); }})")
        if n == "from_json":
            r = self.tmp()
            dec = f"{self.json_dec(a[1].ty)}(arena, {self.g(a[0])}, {self.g(a[1])})"
            if self.has_inv(a[1].ty):
                return f"({{ {self.cty(a[1].ty)} {r} = {dec}; {self.inv_check(a[1].ty, r, e.file, e.line)} {r}; }})"
            return dec
        if n == "classify_start":
            self.classified.add(e.label_union)
            return f"vow_classify_start(&vow_labels_{e.label_union}, {self.g(a[0])}, {loc})"
        if n in ("classify_take", "classify_p_take"):
            u = e.label_union
            self.classified.add(u)
            p, k, r = self.tmp(), self.tmp(), self.tmp()
            core = (f"({{ double {p}; int64_t {k} = vow_classify_take(&vow_labels_{u}, {self.g(a[0])}, &{p}, {loc}); "
                    f"U_{u} {r} = {self.g(a[1])}; if ({k} >= 0) {r}.tag = (uint32_t){k}; ")
            if n == "classify_take":
                return core + f"{r}; }})"
            return core + f"({self.cty(e.ty)}){{ {r}, {k} >= 0 ? {p} : 0.0 }}; }})"
        if n in ("classify", "classify_p"):
            u = e.label_union
            self.classified.add(u)
            p, k, r = self.tmp(), self.tmp(), self.tmp()
            core = (f"({{ double {p}; int64_t {k} = vow_classify(&vow_labels_{u}, {self.g(a[0])}, &{p}, {loc}); "
                    f"U_{u} {r} = {self.g(a[1])}; if ({k} >= 0) {r}.tag = (uint32_t){k}; ")
            if n == "classify":
                return core + f"{r}; }})"
            return core + f"({self.cty(e.ty)}){{ {r}, {k} >= 0 ? {p} : 0.0 }}; }})"
        if n in LIST_FNS:
            return self.list_builtin(e, n, a, loc)
        if n == "make":
            et, st, t = self.cty(e.ty.elem), self.cty(e.ty), self.tmp()
            return (f"({{ int64_t {t} = {self.g(a[0])}; "
                    f"({st}){{({et} *)vow_arena_alloc(arena, {t}, sizeof({et}), {loc}), {t}}}; }})")
        if n == "copy":
            return self.with_slice(a[0], lambda dp, dl: self.with_slice(
                a[1], lambda sp, sl: f"memmove({dp}, {sp}, (size_t)({dl} < {sl} ? {dl} : {sl}) * sizeof(*{dp}))"))
        if n == "fill":
            v, k = self.tmp(), self.tmp()
            et = self.cty(a[0].ty.elem)
            return self.with_slice(a[0], lambda p, l: f"({{ {et} {v} = {self.g(a[1])}; "
                                   f"for (int64_t {k} = 0; {k} < {l}; {k}++) {p}[{k}] = {v}; }})")
        if n in ("print", "println"):
            nl = 'vow_out_bytes((const uint8_t *)"\\n", 1)'
            if not a:
                return nl
            x, t = a[0], plain(a[0].ty)
            if t == STR:
                if isinstance(x, A.Str):
                    s = f'vow_out_bytes((const uint8_t *)"{c_str(x.val)}", {len(x.val)})'
                else:
                    s = self.with_slice(x, lambda p, l: f"vow_out_bytes({p}, {l})")
            elif t == BOOL:
                s = f"vow_out_bool({self.g(x)})"
            elif is_signed(t):
                s = f"vow_out_i64((int64_t)({self.g(x)}))"
            else:
                s = f"vow_out_u64((uint64_t)({self.g(x)}))"
            return f"({{ {s}; {nl}; }})" if n == "println" else s
        if n == "print_f64":
            return f"vow_out_f64({self.g(a[0])}, {self.g(a[1])})"
        if n == "write_bytes":
            return self.with_slice(a[0], lambda p, l: f"vow_out_bytes({p}, {l})")
        if n == "eprintln":
            return self.with_slice(a[0], lambda p, l: f'({{ vow_flush(); fprintf(stderr, "%.*s\\n", (int)({l}), (const char *)({p})); }})')
        if n == "panic":
            return self.with_slice(a[0], lambda p, l: f"vow_panic_s({p}, {l}, {loc})")
        if n == "arg_count":
            return "vow_arg_count()"
        if n == "arg_i64":
            return f"vow_arg_i64({self.g(a[0])}, {loc})"
        if n == "now_ns":
            return "vow_now_ns()"
        if n == "rand_u64":
            return "vow_rand_u64()"
        if n == "rand_seed":
            return f"vow_rand_seed({self.g(a[0])})"
        if n in MATH:
            return f"{MATH[n]}({', '.join(self.g(x) for x in a)})"
        if n == "pow_f64":
            return f"pow({self.g(a[0])}, {self.g(a[1])})"
        if n == "fma":
            return f"fma({self.g(a[0])}, {self.g(a[1])}, {self.g(a[2])})"
        if n in ("wrap_add", "wrap_sub", "wrap_mul"):
            ct = self.cty(e.ty)
            ut = "uint64_t" if ct in ("int64_t", "uint64_t") else "uint32_t" if ct in ("int32_t", "uint32_t") else "uint8_t"
            op = {"wrap_add": "+", "wrap_sub": "-", "wrap_mul": "*"}[n]
            return f"(({ct})(({ut})({self.g(a[0])}) {op} ({ut})({self.g(a[1])})))"
        if n in ("min", "max"):
            ct, x, y = self.cty(e.ty), self.tmp(), self.tmp()
            return f"({{ {ct} {x} = {self.g(a[0])}, {y} = {self.g(a[1])}; {x} {'<' if n == 'min' else '>'} {y} ? {x} : {y}; }})"
        if n == "abs":
            if is_float(e.ty):
                return f"{'fabsf' if e.ty == F32 else 'fabs'}({self.g(a[0])})"
            ct, x = self.cty(e.ty), self.tmp()
            return f"({{ {ct} {x} = {self.g(a[0])}; {x} < 0 ? ({ct})(-{x}) : {x}; }})"
        if n in ("log_debug", "log_info", "log_warn", "log_error") and type(a[0]).__name__ == "FString":
            self.log_quote = True      # text values stay one field value each: a value cannot add fields
            try:
                return f"{STD[n][3]}({self.g(a[0])}, {loc})"
            finally:
                self.log_quote = False
        if n in STD:
            ps, ret, eff, cfn = STD[n]
            args = (["arena"] if "Alloc" in eff else []) + [self.g(x) for x in a]
            if n in ("http_request", "http_get", "http_post", "http_send", "http_all", "http_get_all", "http_start", "tcp_listen", "tcp_connect", "http_listen", "ws_connect", "mcp_connect"):
                args.append(f'"{self.net_hosts(send=n in ("http_post", "tcp_listen", "tcp_connect", "http_listen", "ws_connect", "mcp_connect"))}"')
            if cfn.startswith("vow_ctl_") and n != "screen_size":
                args.append(f'"{self.app_scope("Screen" if "Screen*" in eff else "Control")}"')
            lim = getattr(self.fn, "limits", None) if self.fn is not None else None
            waits = n in ("http_request", "http_get", "http_post", "http_send", "http_all", "http_get_all") or (
                "Model" in eff and not n.startswith(("chat_stream", "realtime")))   # every model call that waits for its answer
            if lim and waits:
                t, r = lim.get("timeout", (0, None))[0], lim.get("retries", (0, None))[0]
                v, ot, orr = self.tmp(), self.tmp(), self.tmp()
                return (f"({{ long {ot} = vow_net_timeout, {orr} = vow_net_retries; vow_net_timeout = {t}; vow_net_retries = {r}; "
                        f"{self.cty(ret)} {v} = {cfn}({', '.join(args + [loc])}); vow_net_timeout = {ot}; vow_net_retries = {orr}; {v}; }})")
            if n in ("db_exec", "db_query"):
                args.append(f'"{self.db_scope()}"')
            args.append(loc)
            scopes = self.fs_scopes(eff) if any(x.startswith("Fs") for x in eff) else ""
            if scopes:
                # the path is the first argument, but for a picture put to a model, which comes after the words or the chat
                p, i = self.tmp(), (1 if "Alloc" in eff else 0) + (1 if n in ("ask_image", "chat_add_image") else 0)
                path, args[i] = args[i], p
                return f'({{ VS_u8 {p} = {path}; vow_fs_check({p}, "{scopes}", {loc}); {cfn}({", ".join(args)}); }})'
            return f"{cfn}({', '.join(args)})"
        raise NotImplementedError(n)
