import os
import re
import zlib
from . import ast as A

LEVELS = {1: ("or",), 2: ("and",), 4: ("==", "!=", "<", "<=", ">", ">="), 5: ("|",), 6: ("^",),
          7: ("&",), 8: ("<<", ">>"), 9: ("+", "-"), 10: ("*", "/", "%")}
CMP = LEVELS[4]
ASSIGN_OPS = ("=", "+=", "-=", "*=", "/=")
TOP = ("fn", "struct", "union", "const", "type", "extern", "import", "pub")
TYPE_ARG_FNS = {"make": 1, "list": 1, "map": 2, "classify": 1, "classify_p": 1, "classify_start": 1, "classify_take": 1, "classify_p_take": 1}
GENERIC_TYPES = {"List": 1, "Map": 2, "Res": 1}


# f-string format after the last ':', as in Python and Rust: {x:.2}, {x:.2f}, {n:05}, {s:>8}, {s:-<10}
FMT_SPEC = re.compile(r"^(?:(.)?([<>^]))?(0)?(\d+)?(?:\.(\d+))?([dfs]?)$")

class ParseError(Exception):
    pass


def scenario_name(t):
    """A scenario's C name, unique across modules: two files may each have one on the same line."""
    stem = re.sub(r"\W", "_", os.path.splitext(os.path.basename(t.file))[0])
    return f"scenario_{stem}_{zlib.crc32(t.file.encode()):08x}_{t.line}"


class Parser:
    def __init__(self, toks, src, diags):
        self.t, self.i, self.src, self.d = toks, 0, src, diags

    # -- token helpers
    def peek(self, k=0):
        return self.t[min(self.i + k, len(self.t) - 1)]

    def at(self, text, k=0):
        t = self.peek(k)
        return t.kind in ("op", "kw") and t.text == text

    def next(self):
        t = self.peek()
        self.i += 1
        return t

    def accept(self, text):
        if self.at(text):
            return self.next()
        return None

    def expect(self, text):
        if not self.at(text):
            self.fail(f"expected '{text}' but found '{self.peek().text or 'end of file'}'")
        return self.next()

    def effect(self, ct):
        if self.peek().kind != "id":
            self.fail("'uses' needs at least one effect, like 'uses Io'; a pure function has no uses clause at all")
        name = self.ident().text
        if self.accept("("):
            args = []
            while True:
                t = self.peek()
                if t.kind == "str":
                    self.next()
                    v = t.val
                    v = v.decode() if isinstance(v, bytes) else v
                    args.append(f'"{v}"' if name in ("Fs", "Db") else v)
                else:
                    args.append(self.ident().text)
                if not self.accept(","):
                    break
            self.expect(")")
            if not args:
                self.d.err("E0101", ct, "effect arguments cannot be empty")
            return (f"{name}({','.join(args)})", ct)
        return (name, ct)

    def ident(self):
        t = self.peek()
        if t.kind != "id":
            self.fail(f"expected a name but found '{t.text or 'end of file'}'")
        return self.next()

    def fail(self, msg):
        hint, fix, at = self.habit(msg)
        self.d.err("E0101", at or self.peek(), f"{msg}: {hint}" if hint else msg, fix=fix)
        raise ParseError()

    def habit(self, msg):
        """A habit from another language behind this parse error: what to write instead, a fix, where it is."""
        here, prev = self.peek(), self.t[self.i - 1] if self.i > 0 else None
        if prev is not None and prev.kind == "id" and prev.text == "elif":
            return ("write 'else if'", {"kind": "rename", "line": prev.line, "col": prev.col, "old": "elif", "new": "else if"},
                    prev)
        if prev is not None and prev.text in ("+", "-") and here.text == prev.text and here.line == prev.line \
                and here.col == prev.col + 1:
            op = prev.text
            return (f"Vow has no {op}{op}: write x {op}= 1",
                    {"kind": "rename", "line": prev.line, "col": prev.col, "old": op + op, "new": f" {op}= 1"}, prev)
        if here.kind == "kw" and here.text == "if" and msg.startswith("expected ';'"):
            return ("Vow has no 'a if c else b': write 'if c { a } else { b }' as the value", None, None)
        if here.text == "?":
            return ("Vow has no 'c ? a : b': write 'if c { a } else { b }' as the value", None, None)
        if here.text == "," and msg.startswith("expected ')'"):
            return ("Vow has no tuples: use a struct, and return a struct to give back several values", None, None)
        if prev is not None and prev.kind == "id" and prev.text in ("switch", "case"):
            return ("Vow has no switch: use match x { 1 => { ... } _ => { ... } }", None, prev)
        near = next((t for t in self.t[max(0, self.i - 3):self.i] if t.kind == "id"
                     and t.text in ("catch", "except", "finally", "throw", "raise")), None)
        if near is not None:
            prev = near
            return ("Vow has no exceptions: a function that can fail returns a union, or use a try_ function with a "
                    "default; panic(\"why\") stops the program", None, prev)
        if prev is not None and prev.kind == "kw" and prev.text == "for" and here.text == "(":
            return ("no parentheses: write for i in 0..n { ... }", None, None)
        if msg.startswith("expected 'in'") and here.text == ",":
            return ("a for loop takes one name: for a map write for k in m { let v = m.get(k); ... }, and for a list "
                    "with indexes for i in 0..xs.len { let x = xs[i]; ... }", None, None)
        if msg.startswith("expected ':'") and here.text == "=" and self.i >= 2 and self.t[self.i - 2].text == "const":
            if self.peek(1).kind == "str":
                return ("a const is a number or a bool, not text: write the text where it is used, or return it from a fn", None, None)
            ty = {"int": "i64", "float": "f64"}.get(self.peek(1).kind)
            fix = {"kind": "insert_text", "line": prev.line, "col": prev.col + len(prev.text), "text": f": {ty}"} if ty else None
            return (f"a const names its type: const {prev.text}: {ty or 'i64'} = ...;", fix, None)
        if here.kind == "kw" and here.text == "example" and msg.startswith("expected 'fn'"):
            return ("a scenario at the top level gives its title in double quotes: example \"what it shows\" { ... }; "
                    "an example clause belongs in a function's header", None, None)
        if here.kind == "kw" and here.text == "uses" and msg.startswith("expected 'fn'"):
            return ("effects go in the header, before the body: fn main() uses Io { ... }", None, None)
        if here.text == "|" and msg.startswith("expected an expression"):
            return ("Vow has no lambdas: write a named fn and pass it by name", None, None)
        if msg.startswith("expected '{'"):
            if prev is not None and prev.text == ")" and here.kind in ("id", "kw") and self.after_params():
                return ("the return type follows '->': fn f(x: i64) -> i64 { ... }",
                        {"kind": "insert_text", "line": here.line, "col": here.col, "text": "-> "}, None)
            return ("blocks always use braces, even for one statement: if c { ... } else { ... }", None, None)
        if msg.startswith("expected ';'") and prev is not None and here.line > prev.line and "\n" not in prev.text:
            return (f"end line {prev.line} with ';'",
                    {"kind": "insert_text", "line": prev.line, "col": prev.col + len(prev.text), "text": ";"}, prev)
        return None, None, None

    def after_params(self):
        """Whether the ')' just read closes a function's parameter list (fn name(...))."""
        depth, k = 0, self.i - 1
        while k >= 0:
            t = self.t[k].text
            depth += t == ")"
            depth -= t == "("
            if depth == 0:
                return k >= 2 and self.t[k - 1].kind == "id" and self.t[k - 2].text == "fn"
            k -= 1
        return False

    # -- program
    def program(self):
        items = []
        while self.peek().kind != "eof":
            try:
                items.append(self.item())
                if isinstance(items[-1], A.Fn) and getattr(items[-1], "brace", None) is not None:
                    self.stray_clauses(items[-1])        # a scenario has no header to move a clause into
            except ParseError:
                self.i += 1
                while self.peek().kind != "eof" and not (self.peek().kind == "kw" and self.peek().text in TOP) \
                        and not self.at_scenario():
                    self.i += 1
        return items

    def at_scenario(self):
        return self.at("example") and self.peek(1).kind == "str"

    def at_clause(self):
        t = self.peek()
        return t.kind == "kw" and t.text in ("requires", "ensures", "example") and not self.at_scenario()

    def stray_clauses(self, fn):
        """requires/ensures/example written after a body: report it with a fix that moves them into the header."""
        first = self.peek()
        if not self.at_clause():
            return
        while self.at_clause():
            self.clause(fn.requires, fn.ensures, fn.examples)
        last = self.peek(-1).line
        text = "\n".join(self.src.split("\n")[first.line - 1:last])
        self.d.err("E0101", first, f"'{first.text}' belongs in the header of fn {fn.name}, before its body's '{{'",
                   {"kind": "move_lines", "line": first.line, "end_line": last,
                    "to_line": fn.brace.line, "to_col": fn.brace.col, "text": text})

    def clause(self, req, ens, exs):
        ct = self.next()
        # `ensures at least ...`: the author says this clause only bounds the result, on purpose
        loose = (ct.text == "ensures" and self.peek().kind == "id" and self.peek().text == "at"
                 and self.peek(1).kind == "id" and self.peek(1).text == "least")
        if loose:
            self.next(), self.next()
        start = self.peek()
        e = self.expr(ns=True)
        text = self.src[start.pos:self.peek(-1).end]
        c = A.Clause(ct.text, e, text, at=ct)
        c.loose = loose
        {"requires": req, "ensures": ens, "example": exs}[ct.text].append(c)

    def item(self):
        t = self.peek()
        pub = bool(self.accept("pub"))
        if pub:
            t = self.peek()
        node = self._item(t)
        node.pub = pub
        if isinstance(node, (A.Fn, A.Struct, A.TypeDecl)):
            node.doc = self.doc_above(t.line)
        return node

    def doc_above(self, line):
        """The // comment lines right above a declaration, as text: an MCP tool's description."""
        lines = self.src.split("\n")
        out, k = [], line - 2
        while k >= 0 and lines[k].strip().startswith("//"):
            out.insert(0, lines[k].strip().lstrip("/").strip())
            k -= 1
        return "\n".join(out).strip()

    def scenario(self, t):
        """example "title" { ...; check e; ... }: a test with steps, run by vowc test like an example."""
        self.next()
        title = self.next().val.decode()
        self.in_scenario = True
        try:
            body = self.block()
        finally:
            self.in_scenario = False
        return A.Fn(scenario_name(t), [], None, [("Alloc", t)], [], [], [], body, None, at=t, scenario=title)

    def _item(self, t):
        if self.at_scenario():
            return self.scenario(t)
        if self.accept("fn"):
            return self.fn_decl(t)
        if self.accept("extern"):
            self.expect("fn")
            return self.fn_decl(t, extern=True)
        if self.accept("import"):
            p = self.next()
            if p.kind != "str":
                self.fail("import needs a path in quotes: import \"std/json\";")
            n = A.Import(p.val.decode(), at=t)
            if self.accept("as"):
                n.alias = self.ident().text
            self.expect(";")
            return n
        if t.kind == "id" and t.text == "page" and self.peek(1).text == "uses":
            self.next(); self.next()
            uses = [self.effect(self.peek())]
            while self.accept(","):
                uses.append(self.effect(self.peek()))
            self.expect(";")
            return A.Page(uses, at=t)
        if t.kind == "id" and t.text == "page" and self.peek(1).kind == "str":     # page "call.html" uses ... calls f, g;
            self.next()
            n = A.Page([], self.next().val.decode(), [], at=t)
            if self.accept("uses"):
                n.uses.append(self.effect(self.peek()))
                while self.accept(","):
                    n.uses.append(self.effect(self.peek()))
            if self.peek().kind == "id" and self.peek().text == "calls":
                self.next()
                n.calls.append(self.ident())
                while self.accept(","):
                    n.calls.append(self.ident())
            self.expect(";")
            return n
        if t.kind == "id" and t.text in ("link", "framework") and self.peek(1).kind == "str":
            self.next()
            lib = self.next().val.decode()
            self.expect(";")
            return A.Link(t.text, lib, at=t)
        if self.accept("struct"):
            name = self.ident().text
            tps = self.tparams()
            self.expect("{")
            fields = []
            while not self.at("}"):
                f = self.ident()
                self.expect(":")
                fields.append((f.text, self.type_(), f))
                if not self.accept(","):
                    break
            self.expect("}")
            n = A.Struct(name, fields, at=t)
            n.tparams = tps
            n.invariants = []
            while self.peek().kind == "id" and self.peek().text == "invariant":
                it = self.next()
                start = self.peek()
                e = self.expr(ns=True)
                n.invariants.append(A.Clause("invariant", e, self.src[start.pos:self.peek(-1).end], at=it))
            return n
        if self.accept("union"):
            name = self.ident().text
            self.expect("{")
            vs, notes = [], {}
            while not self.at("}"):
                v = self.ident()
                tys = []
                if self.accept("("):
                    tys.append(self.type_())
                    while self.accept(","):
                        tys.append(self.type_())
                    self.expect(")")
                if self.peek().kind in ("note", "char"):         # Restyle 'they want it shown another way'
                    n = self.next()
                    notes[v.text] = (n.val if n.kind == "note" else bytes([n.val])).decode("utf-8", "replace")
                vs.append((v.text, tys))
                if not self.accept(","):
                    break
            self.expect("}")
            u = A.Union(name, vs, at=t)
            u.notes = notes
            return u
        if self.accept("const"):
            name = self.ident().text
            self.expect(":")
            ty = self.type_()
            self.expect("=")
            v = self.expr()
            self.expect(";")
            return A.Const(name, ty, v, at=t)
        if self.accept("type"):
            name = self.ident().text
            self.expect("=")
            ty = self.type_()
            self.expect(";")
            return A.TypeDecl(name, ty, at=t)
        self.fail(f"expected 'fn', 'struct', 'union', 'const' or 'type' but found '{t.text}'")

    def tparams(self):
        """Optional generic parameters: <T, U> after a declaration name."""
        if not self.at("<"):
            return []
        self.next()
        ps = [self.ident().text]
        while self.accept(","):
            ps.append(self.ident().text)
        self.expect(">")
        return ps

    def fn_decl(self, t, extern=False):
        name = self.ident().text
        tps = self.tparams()
        self.expect("(")
        params = []
        while not self.at(")"):
            pt = self.peek()
            mut = bool(self.accept("mut"))
            pn = self.ident().text
            self.expect(":")
            params.append(A.Param(mut, pn, self.type_(), at=pt))
            if not self.accept(","):
                break
        self.expect(")")
        ret = self.type_(fn_uses=False) if self.accept("->") else None
        uses, req, ens, exs = [], [], [], []
        limits = {}
        while True:
            ct = self.peek()
            if ct.kind == "id" and ct.text in ("timeout", "retries") and self.peek(1).kind == "int":
                self.next()
                limits[ct.text] = (int(self.next().text), ct)
            elif self.accept("uses"):
                uses.append(self.effect(ct))
                while self.accept(","):
                    uses.append(self.effect(self.peek(-1)))
            elif ct.kind == "kw" and ct.text in ("requires", "ensures", "example"):
                self.clause(req, ens, exs)
            else:
                break
        if extern:
            self.expect(";")
            n = A.Fn(name, params, ret, uses, req, ens, exs, None, "c", at=t)
            n.tparams = tps
            return n
        brace = self.peek()
        if exs + ens + req and not self.at("{"):
            self.fail(f"each requires/ensures/example clause is one Vow expression, and '{brace.text}' can't continue it; "
                      f"put explanations in a // comment")
        body = self.block()
        n = A.Fn(name, params, ret, uses, req, ens, exs, body, None, at=t, brace=brace)
        n.tparams = tps
        n.limits = limits         # timeout N (seconds for each network or model call), retries N (reads only)
        return n

    def type_(self, fn_uses=True):
        t = self.peek()
        if self.accept("fn"):
            return self.fn_type(t, fn_uses)
        if self.accept("["):
            if self.accept("]"):
                return A.TSlice(self.type_(), at=t)
            n = self.next()
            if n.kind != "int":
                self.fail("array length must be an integer literal")
            self.expect("]")
            return A.TArray(n.val, self.type_(), at=t)
        if self.at("("):
            self.fail("Vow has no tuples; return a struct with named fields, e.g. struct Pair { lo: i64, hi: i64, }")
        name = self.ident().text
        if self.at("[") and name not in GENERIC_TYPES:
            # a generic struct instantiation: Box[i64]; the checker validates it
            self.next()
            args = [self.type_()]
            while self.accept(","):
                args.append(self.type_())
            self.expect("]")
            return A.TGeneric(name, args, at=t)
        if name in GENERIC_TYPES and self.at("["):
            self.next()
            args = [self.type_()]
            while self.accept(","):
                args.append(self.type_())
            self.expect("]")
            if len(args) != GENERIC_TYPES[name]:
                self.d.err("E0203", t, f"{name} takes {GENERIC_TYPES[name]} type argument(s), not {len(args)}")
            return A.TGeneric(name, args, at=t)
        return A.TName(name, at=t)

    def fn_type(self, t, with_uses):
        """fn(i64, str) -> bool uses Db(read). In a function's own result type the uses clause is that
        function's, so a function type returned with effects needs a name: type Handler = fn(str) -> str uses Db;"""
        self.expect("(")
        params = []
        while not self.at(")"):
            if self.at("mut"):
                self.fail("a function type cannot take mut parameters; return the new value instead")
            if self.peek().kind == "id" and self.at(":", 1):
                self.fail("a function type lists parameter types only: fn(i64, str) -> bool")
            params.append(self.type_())
            if not self.accept(","):
                break
        self.expect(")")
        ret = self.type_(with_uses) if self.accept("->") else None
        uses = []
        if with_uses and self.accept("uses"):
            uses.append(self.effect(self.peek(-1)))
            # more effects follow a comma, unless what follows is the next parameter or field (name: type)
            while self.at(",") and self.peek(1).kind == "id" and not self.at(":", 2):
                self.next()
                uses.append(self.effect(self.peek()))
        return A.TFn(params, ret, uses, at=t)

    # -- statements
    def block(self):
        t = self.expect("{")
        stmts = []
        while not self.at("}"):
            if self.peek().kind == "eof":
                self.fail("unclosed block")
            stmts.append(self.stmt())
        self.next()
        return A.Block(stmts, at=t)

    def stmt(self):
        t = self.peek()
        if t.kind == "id" and t.text == "check" and self.peek(1).text not in ("(", ".", "[", "=", "+=", "-=", "*=", "/=", "%="):
            if not getattr(self, "in_scenario", False):
                self.fail("'check' works only inside a scenario: example \"what it shows\" { ...; check x == 1; }; "
                          "in a function header write example f(1) == 2")
            self.next()
            start = self.peek()
            e = self.expr()
            text = self.src[start.pos:self.peek(-1).end]
            self.expect(";")
            return A.Check(e, text, at=t)
        if t.kind == "kw":
            k = t.text
            if k in ("let", "var"):
                self.next()
                if self.accept("_"):            # `let _ = f();` discards a result
                    self.discards = getattr(self, "discards", 0) + 1
                    name = f"_discard{self.discards}"
                else:
                    if self.at("("):
                        self.fail("Vow has no tuples to unpack; return a struct and read its fields: let r = f(); r.lo")
                    name = self.ident().text
                ty = self.type_() if self.accept(":") else None
                if self.at(";"):
                    self.fail(f"every variable needs a starting value: {k} {name}{': ...' if ty else ''} = ...;")
                self.expect("=")
                e = self.expr()
                self.expect(";")
                return A.Let(k == "var", name, ty, e, at=t)
            if k == "if":
                return self.if_stmt()
            if k == "while":
                self.next()
                c = self.expr(ns=True)
                return A.While(c, self.block(), at=t)
            if k == "for":
                self.next()
                v = self.ident().text
                self.expect("in")
                lo = self.expr(ns=True)
                if self.accept(".."):
                    if self.at("="):
                        self.fail("Vow ranges are half-open and have no '..=': write 'a..b + 1' to include b")
                    hi = self.expr(ns=True)
                    return A.For(v, lo, hi, None, self.block(), at=t)
                return A.For(v, None, None, lo, self.block(), at=t)
            if k == "par":
                self.next()
                self.expect("for")
                v = self.ident().text
                self.expect("in")
                lo = self.expr(ns=True)
                self.expect("..")
                hi = self.expr(ns=True)
                return A.ParFor(v, lo, hi, self.block(), at=t)
            if k == "arena":
                self.next()
                return A.ArenaB(self.block(), at=t)
            if k == "match":
                self.next()
                subj = self.expr(ns=True)
                self.expect("{")
                arms = []
                while not self.at("}"):
                    at = self.peek()
                    if self.accept("_"):
                        variant, binds = None, []
                    else:
                        variant, binds = self.ident().text, []
                        if self.accept("("):
                            binds.append(self.ident().text)
                            while self.accept(","):
                                binds.append(self.ident().text)
                            self.expect(")")
                    self.expect("=>")
                    arms.append(A.Arm(variant, binds, self.block(), at=at))
                self.expect("}")
                return A.Match(subj, arms, at=t)
            if k == "return":
                self.next()
                e = None if self.at(";") else self.expr()
                self.expect(";")
                return A.Return(e, at=t)
            if k == "break":
                self.next(); self.expect(";")
                return A.Break(at=t)
            if k == "continue":
                self.next(); self.expect(";")
                return A.Continue(at=t)
        if self.at("{"):
            return self.block()
        e = self.expr()
        if self.peek().kind == "op" and self.peek().text in ASSIGN_OPS:
            op = self.next().text
            v = self.expr()
            self.expect(";")
            if not isinstance(e, (A.Name, A.Field, A.Index)):
                self.d.err("E0101", e, "the left side of an assignment must be a variable, field or element")
            return A.Assign(e, op, v, at=t)
        self.expect(";")
        if not isinstance(e, A.Call):
            self.d.err("E0101", e, "an expression used as a statement must be a call")
        return A.ExprStmt(e, at=t)

    def if_stmt(self):
        t = self.expect("if")
        c = self.expr(ns=True)
        then = self.block()
        els = None
        if self.accept("else"):
            els = self.if_stmt() if self.at("if") else self.block()
        return A.If(c, then, els, at=t)

    # -- expressions
    def expr(self, ns=False):
        start = self.peek()
        e = self.binop(1, ns)
        e.src = (start.line, start.col, self.src[start.pos:self.peek(-1).end])   # for fixes that rewrite the whole expression
        return e

    def binop(self, lvl, ns):
        if lvl == 3:
            t = self.peek()
            if self.accept("not"):
                return A.Unary("not", self.binop(3, ns), at=t)
            return self.binop(4, ns)
        if lvl == 11:
            return self.cast(ns)
        left = self.binop(lvl + 1, ns)
        while self.peek().kind in ("op", "kw") and self.peek().text in LEVELS[lvl]:
            t = self.next()
            right = self.binop(lvl + 1, ns)
            left = A.Binary(t.text, left, right, at=t)
            if lvl == 4 and self.peek().kind == "op" and self.peek().text in CMP:
                mid = left.r if isinstance(left, A.Binary) else None
                mid_txt = None
                if isinstance(mid, A.Name):
                    mid_txt = f"and {mid.id} "
                elif isinstance(mid, (A.Int, A.Float)):
                    mid_txt = f"and {mid.val} "
                fix = ({"kind": "insert_text", "line": self.peek().line, "col": self.peek().col, "text": mid_txt}
                       if mid_txt else None)
                self.d.err("E0102", self.peek(), "comparisons cannot be chained; use 'and'", fix=fix)
        return left

    def cast(self, ns):
        e = self.unary(ns)
        while self.at("as"):
            t = self.next()
            e = A.Cast(e, self.type_(), at=t)
        return e

    def unary(self, ns):
        t = self.peek()
        if self.at("try"):                     # parsed only to say so: Vow has no try
            self.next()
            msg = ("Vow has no try or exceptions: a function that can fail returns a union you match on, or use a try_ "
                   "function with a default, try_read_file(path, \"\"); panic(\"why\") stops the program")
            if self.at("{"):
                self.d.err("E0101", t, msg)
                raise ParseError()
            self.d.err("E0101", t, msg)
            return self.unary(ns)
        if t.kind == "op" and t.text in ("-", "~"):
            self.next()
            return A.Unary(t.text, self.unary(ns), at=t)
        return self.postfix(ns)

    def postfix(self, ns):
        e = self.primary(ns)
        while True:
            t = self.peek()
            if self.accept("("):
                args, type_arg = [], None
                # classify(Union, ...) names a type; classify(x) is a function of the program's own
                if isinstance(e, A.Name) and e.id in TYPE_ARG_FNS and not self.at(")") and (
                        not e.id.startswith("classify") or (self.peek().kind == "id" and self.peek().text[:1].isupper()
                                                            and self.at(",", 1))):
                    type_arg = [self.type_()]
                    for _ in range(TYPE_ARG_FNS[e.id] - 1):
                        self.expect(",")
                        type_arg.append(self.type_())
                    if not self.accept(","):
                        self.expect(")")
                        e = A.Call(e, args, type_arg, at=t)
                        continue
                while not self.at(")"):
                    args.append(self.expr())
                    if not self.accept(","):
                        break
                self.expect(")")
                e = A.Call(e, args, type_arg, at=t)
            elif self.accept("["):
                lo = self.expr()
                if self.accept(".."):
                    hi = self.expr()
                    self.expect("]")
                    e = A.SliceE(e, lo, hi, at=t)
                else:
                    self.expect("]")
                    e = A.Index(e, lo, at=t)
            elif self.at(".") and self.peek(1).kind == "id":
                self.next()
                nt = self.next()
                e = A.Field(e, nt.text, at=t, name_at=(nt.line, nt.col))
            else:
                return e

    def if_value(self, t):
        """`if c { a } else { b }` as a value: each branch is one expression, and `else` is required."""
        cond = self.expr(ns=True)
        self.expect("{")
        a = self.expr()
        self.expect("}")
        if not self.at("else"):
            self.fail("an 'if' used as a value needs an 'else' branch")
        self.next()
        if self.at("if"):
            b = self.if_value(self.next())
        else:
            self.expect("{")
            b = self.expr()
            self.expect("}")
        return A.IfE(cond, a, b, at=t)

    def primary(self, ns):
        t = self.peek()
        if t.kind == "int":
            self.next(); return A.Int(t.val, t.suffix, at=t, end_col=t.col + len(t.text))
        if t.kind == "float":
            self.next(); return A.Float(t.val, t.suffix, at=t)
        if t.kind == "str":
            self.next(); return A.Str(t.val, at=t)
        if t.kind == "fstr":
            self.next(); return self.fstring(t)
        if t.kind == "char":
            self.next(); return A.Int(t.val, "u8", at=t, char=t.text)
        if t.kind == "note":
            self.next()
            self.d.err("E0005", t, "a character literal is exactly one byte; text goes in double quotes "
                       "(single-quoted text is only a union variant's description)")
            return A.Str(t.val, at=t)
        if self.accept("true"):
            return A.Bool(True, at=t)
        if self.accept("false"):
            return A.Bool(False, at=t)
        if self.accept("("):
            e = self.expr()
            self.expect(")")
            return e
        if self.accept("["):
            if self.at("]"):
                self.fail("an empty [] has no type; check emptiness with .len == 0, or make one with list(T) or make(T, 0)")
            first = self.expr()
            if self.accept(";"):
                n = self.next()
                if n.kind != "int":
                    self.fail("array repeat count must be an integer literal")
                self.expect("]")
                return A.ArrayRep(first, n.val, at=t)
            elems = [first]
            while self.accept(","):
                if self.at("]"):
                    break
                elems.append(self.expr())
            self.expect("]")
            return A.ArrayLit(elems, at=t)
        if t.kind == "id":
            self.next()
            # where '{' could open a block (headers, if/while/for), `Name { field: ...` is still a struct
            # literal: no block can start with `name :`
            if self.at("{") and (not ns or (self.peek(1).kind == "id" and self.peek(2).text == ":")):
                self.next()
                fields = []
                while not self.at("}"):
                    f = self.ident()
                    self.expect(":")
                    fields.append((f.text, self.expr()))
                    if not self.accept(","):
                        break
                self.expect("}")
                return A.StructLit(t.text, fields, at=t)
            return A.Name(t.text, at=t)
        if self.accept("if"):
            return self.if_value(t)
        if t.kind == "kw" and t.text == "match":
            self.fail("'match' is a statement in Vow, not an expression: declare 'var x = ...;' first, then assign x in each branch")
        self.fail(f"expected an expression but found '{t.text or 'end of file'}'")


    def fstring(self, t):
        from .lexer import lex, escape, skip_quoted, unescape_braces
        raw, parts, buf, i = t.val, [], bytearray(), 0
        while i < len(raw):
            c = raw[i]
            if c == "\\" and i + 1 < len(raw):
                if raw[i + 1] in "{}":
                    buf.extend(raw[i + 1].encode()); i += 2
                    continue
                b, i, err = escape(raw, i)
                if err:
                    self.d.err("E0004", t, err + " in f-string")
                buf.extend(b)
                continue
            if c == "{" and i + 1 < len(raw) and raw[i + 1] == "{":
                buf.extend(b"{")
                i += 2
                continue
            if c == "{":
                j, depth = i + 1, 1
                while j < len(raw) and depth:
                    if raw[j] == "{":
                        depth += 1
                    elif raw[j] == "}":
                        depth -= 1
                    elif raw[j] == '"' or raw.startswith('\\"', j):
                        j = skip_quoted(raw, j)
                        continue
                    j += 1
                inner = unescape_braces(raw[i + 1:j - 1])
                digits, pad = None, None
                k = inner.rfind(":")
                m = FMT_SPEC.match(inner[k + 1:]) if k >= 0 else None
                if m and inner[k + 1:]:
                    fill, align, zero, width, prec, _ = m.groups()
                    inner = inner[:k]
                    digits = int(prec) if prec is not None else None
                    if width:
                        pad = (int(width), fill or ("0" if zero else " "), align or ("=" if zero else ""))
                if buf:
                    parts.append(bytes(buf)); buf = bytearray()
                if not inner.strip():
                    self.d.err("E0101", t, "empty {} in f-string; write {{ for a literal brace")
                    i = j
                    continue
                from .diag import Diags
                sub_d = Diags()
                sub_toks = lex(inner, t.file, sub_d)
                for st in sub_toks + sub_d.items:     # positions in the file, not in the {} text
                    st.line, st.col = t.line, t.col + 2 + i + st.col
                self.d.items += sub_d.items
                sp = Parser(sub_toks, inner, self.d)
                try:
                    ex = sp.expr()
                    if sp.peek().kind != "eof":
                        sp.fail("unexpected text inside {} in f-string")
                    parts.append((ex, digits, pad))
                except ParseError:
                    pass
                i = j
                continue
            if c == "}":
                if i + 1 < len(raw) and raw[i + 1] == "}":
                    i += 1
                buf.extend(b"}")
                i += 1
                continue
            buf.extend(c.encode("utf-8"))
            i += 1
        if buf:
            parts.append(bytes(buf))
        return A.FString(parts, at=t)


def parse(toks, src, diags):
    return Parser(toks, src, diags).program()
