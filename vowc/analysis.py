"""Aliasing rule (section 7) and length facts for bounds-check removal (section 9.3)."""
from . import ast as A
from .types import SliceT, ArrayT, is_int


def children(n):
    for f in n._fields:
        v = getattr(n, f)
        if isinstance(v, A.Node):
            yield v
        elif isinstance(v, list):
            for x in v:
                if isinstance(x, A.Node):
                    yield x
                elif isinstance(x, tuple):
                    for y in x:
                        if isinstance(y, A.Node):
                            yield y


def walk(n):
    yield n
    for c in children(n):
        yield from walk(c)


def root_var(e):
    while isinstance(e, (A.Field, A.Index, A.SliceE)):
        e = e.base
    return getattr(e, "var", None) if isinstance(e, A.Name) else None


# ---------------- aliasing
def check_aliasing(fn, checker, d):
    origins = {}
    for info in fn.sig.infos:
        origins[info.uid] = {info.uid}
    assigns = []
    for n in walk(fn.body):
        if isinstance(n, A.Let) and getattr(n, "var", None):
            assigns.append((n.var, n.init))
        elif isinstance(n, A.Assign) and isinstance(n.target, A.Name) and getattr(n.target, "var", None):
            assigns.append((n.target.var, n.value))
        elif isinstance(n, A.For) and n.iter is not None and getattr(n, "info", None):
            assigns.append((n.info, n.iter))
        elif isinstance(n, A.Match):
            for arm in n.arms:
                for b in getattr(arm, "bind_infos", []):
                    assigns.append((b, n.subject))

    def origin(e):
        if not checker.carries_slice(e.ty):
            r = root_var(e)
            return {("store", r.uid)} if r else {("fresh", id(e))}
        if isinstance(e, A.Name) and getattr(e, "var", None):
            return origins.get(e.var.uid, {e.var.uid})
        if isinstance(e, (A.Field, A.Index, A.SliceE)):
            return origin(e.base) if checker.carries_slice(e.base.ty) else {("fresh", id(e))}
        if isinstance(e, A.StructLit):
            return set().union({("fresh", id(e))}, *[origin(v) for _, v in e.fields])
        if isinstance(e, A.ArrayLit):
            return set().union({("fresh", id(e))}, *[origin(v) for v in e.elems])
        if isinstance(e, A.Call) and getattr(e, "kind", "") == "variant":
            return set().union({("fresh", id(e))}, *[origin(v) for v in e.args])
        return {("fresh", id(e))}

    for info, _ in assigns:
        origins.setdefault(info.uid, set())
    changed = True
    while changed:
        changed = False
        for info, e in assigns:
            o = origin(e) if checker.carries_slice(info.ty) else {("store", info.uid)}
            if not o <= origins[info.uid]:
                origins[info.uid] |= o
                changed = True

    def arg_origin(a):
        if not checker.carries_slice(a.ty):
            r = root_var(a)
            return {("store", r.uid)} if r else {("fresh", id(a))}
        return origin(a)

    for n in walk(fn.body):
        if isinstance(n, A.Call) and getattr(n, "kind", None) == "user":
            ps = n.sig.params
            for i, a in enumerate(n.args[:len(ps)]):
                if not ps[i][2]:
                    continue
                oi = arg_origin(a)
                for j, b in enumerate(n.args[:len(ps)]):
                    if j == i or not isinstance(ps[j][1], (SliceT, ArrayT)) and not checker.carries_slice(ps[j][1]) \
                            and type(ps[j][1]).__name__ not in ("StructT", "UnionT"):
                        continue
                    if oi & arg_origin(b):
                        d.err("E0701", b, f"argument '{ps[j][0]}' of {n.sig.name} may share memory with '{ps[i][0]}', "
                              f"which is passed mut; pass separate data or copy it first")


def nonneg(e, bounds):
    """True when e is provably >= 0: literals, outer loop counters with known bounds, and + or * of those."""
    if isinstance(e, A.Int):
        return e.val >= 0
    if isinstance(e, A.Name) and getattr(e, "var", None) is not None:
        return e.var.uid in bounds
    if isinstance(e, A.Binary) and e.op in ("+", "*"):
        return nonneg(e.l, bounds) and nonneg(e.r, bounds)
    return False


# ---------------- length facts
def find_facts(fn):
    parent = {}

    def find(t):
        parent.setdefault(t, t)
        while parent[t] != t:
            parent[t] = parent[parent[t]]
            t = parent[t]
        return t

    def union(a, b):
        if a and b:
            parent[find(a)] = find(b)

    def imm(info):
        return info is not None and info.immutable

    def term(e):
        if isinstance(e, A.Int):
            return ("c", e.val)
        if isinstance(e, A.Name) and imm(getattr(e, "var", None)) and is_int(e.ty):
            return ("n", e.var.uid)
        if isinstance(e, A.Field) and e.name == "len" and isinstance(e.base, A.Name):
            v = getattr(e.base, "var", None)
            if v and isinstance(v.ty, ArrayT):
                return ("c", v.ty.n)
            if imm(v):
                return ("len", v.uid)
        return None

    upper = []

    def add_req(e):
        if isinstance(e, A.Binary):
            if e.op == "and":
                add_req(e.l); add_req(e.r)
                return
            a, b = term(e.l), term(e.r)
            if not (a and b):
                return
            if e.op == "==":
                union(a, b)
            elif e.op in ("<=", "<"):
                upper.append((a, b))
            elif e.op in (">=", ">"):
                upper.append((b, a))

    for c in fn.requires:
        add_req(c.e)
    for n in walk(fn.body):
        if isinstance(n, A.Let) and not n.is_var and getattr(n, "var", None):
            init = n.init
            if is_int(n.var.ty):
                union(("n", n.var.uid), term(init))
            elif isinstance(n.var.ty, SliceT) and isinstance(init, A.Call) and getattr(init, "bname", None) == "make" and init.args:
                union(("len", n.var.uid), term(init.args[0]))

    def bounded(b, L):
        fb, fl = find(b), find(L)
        if fb == fl:
            return True
        if b[0] == "c" and fl[0] == "c":
            return b[1] <= fl[1]
        return any(find(x) == fb and find(y) == fl for x, y in upper)

    bounds = {}
    for n in walk(fn.body):
        if isinstance(n, (A.For, A.ParFor)) and n.lo is not None and getattr(n, "info", None):
            if nonneg(n.lo, bounds):
                b = term(n.hi)
                if b:
                    bounds[n.info.uid] = b
    for n in walk(fn.body):
        if not isinstance(n, A.Index):
            continue
        bt = n.base.ty
        if isinstance(bt, ArrayT) and isinstance(n.idx, A.Int) and 0 <= n.idx.val < bt.n:
            n.safe = True
            continue
        if not (isinstance(n.idx, A.Name) and getattr(n.idx, "var", None) and n.idx.var.uid in bounds):
            continue
        b = bounds[n.idx.var.uid]
        if isinstance(bt, ArrayT):
            if bounded(b, ("c", bt.n)):
                n.safe = True
        elif isinstance(bt, SliceT) and isinstance(n.base, A.Name) and imm(getattr(n.base, "var", None)):
            if bounded(b, ("len", n.base.var.uid)):
                n.safe = True


def analyse(checker, d):
    for fn in checker.fn_decls + checker.scenario_decls:
        if not hasattr(fn, "vars") or getattr(fn, "extern", None):
            continue
        check_aliasing(fn, checker, d)
        find_facts(fn)


def mentions_result(e):
    return any(isinstance(n, A.Name) and n.id == "result" for n in walk(e))


def pins_result(e):
    """True when the clause says what the result is somewhere (`result == x`, `result.lo == a`), not only
    how big it may be: an `==` with `result` on exactly one side."""
    return any(isinstance(n, A.Binary) and n.op == "==" and mentions_result(n.l) != mentions_result(n.r)
               for n in walk(e))


def weak_ensures(f):
    """A function returning a value whose ensures only bound the result: a wrong body (always the lower
    bound, say) would keep them. `ensures at least ...` says the author knows, and is not weak."""
    if not f.sig.ret or not f.ensures:
        return False
    return not any(pins_result(c.e) or getattr(c, "loose", False) for c in f.ensures)
