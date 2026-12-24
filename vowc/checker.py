"""Name resolution, type checking, mutability, effects, par rules and the escape rule."""
import copy
import difflib
import os
from . import ast as A
from .types import *
from .check_expr import ExprMixin


def suggest(name, options):
    m = difflib.get_close_matches(name, list(options), n=1)
    return m[0] if m else None


# what a scenario may touch: each runs in a fresh folder with stdin empty and output captured
SCENARIO_EFFECTS = ("Alloc", "Fs", "Db", "Io", "Rand")   # Rand is seeded under vowc test
RW_EFFECTS = ("Clipboard", "Calendar", "Reminders", "Contacts", "Schedule")     # take read or write, or neither for both
MODEL_USES = {"decide": "asks a model a yes-or-no question", "choose": "has a model pick one of the options it is given"}

# what a web page cannot do (vowc build --web), with what to do instead. Files work: they are
# the ones the user drops on the page. Par runs on one core.
WEB_HINTS = {
    "Proc": "a page cannot run other programs; keep this in the native build",
    "Env": "a page has no environment variables; pass settings in another way",
    "Net": "a page cannot open sockets or wait on a request; fetch in the page's JavaScript and pass the data in as a file",
    "Db": "a page has no SQLite; read the data from a file the user drops on the page instead",
    "Model": "a page cannot wait on a model call; keep this in the native build",
    "Mcp": "a page cannot reach MCP servers; keep this in the native build",
    "Ffi": "a page cannot load C libraries; keep this in the native build",
    "Secret": "a page cannot keep a secret: everything in it is visible to the user; call the API from a server",
    "Camera": "a page cannot open the camera; build it as an app (vowc build --app) instead",
    "Clipboard": "a page reaches the clipboard through the browser's own copy and paste; keep this in the native build",
    "Notify": "a page cannot show system notifications; keep this in the native build",
    "Open": "a page cannot open other apps; use a link in the page instead",
    "Calendar": "a page cannot reach the calendar; keep this in the native build",
    "Reminders": "a page cannot reach reminders; keep this in the native build",
    "Contacts": "a page cannot reach contacts; keep this in the native build",
    "Screen": "a page cannot see the screen or other apps; keep this in the native build",
    "Control": "a page cannot control the computer; keep this in the native build",
    "Schedule": "a page cannot run itself later; schedule the native build",
    "Overlay": "a page draws in itself; it cannot draw over other apps",
    "Pick": "a page lets the person choose files with <input type=file>",
    "Speech": "a page speaks and listens through the browser's own speechSynthesis",
    "Microphone": "a page records through getUserMedia, which the browser asks about",
    "Location": "a page asks the browser with navigator.geolocation",
    "Photos": "a page lets the person choose photos with <input type=file accept=image/*>",
    "Presence": "a page cannot show the system's fingerprint or face check; keep this in the native build",
    "Ui": "page calls and page_send are for apps (vowc build --app); a web page answers its own events",
}

class Checker(ExprMixin):
    def __init__(self, items, diags, web=False):
        self.items, self.d, self.web = items, diags, web
        self.structs, self.unions, self.fns, self.consts = {}, {}, {}, {}
        self.struct_decls, self.union_decls, self.const_decls, self.fn_decls = [], [], [], []
        self.named_fn = {}              # type Handler = fn(str) -> str uses Db;  name -> its declaration
        self.named = {}                 # type UserId = i64;  name -> its type, i64 with the name attached
        self.named["Json"] = replace(STR, alias="Json")   # JSON text: to_json puts it in as it is
        self.scenario_decls = []        # top-level `example "title" { ... }`: checked like fns, never callable
        self.decl_pub, self.decl_file, self.decl_node = {}, {}, {}
        # generics
        self.tvars = {}          # active substitution while checking (T -> concrete type)
        self.struct_tparams = {}  # generic struct name -> [T, U, ...]
        self.union_notes = {}     # union name -> {variant: its description}, what a model reads to classify
        self.insts = {}           # (fn name, mangled arg types) -> record
        self.inst_order = []      # records in creation order (cgen emits these)
        self.inst_pending = []    # worklist of bodies still to check
        self.alloc_direct, self.alloc_edges, self.alloc_deferred = set(), [], []  # Alloc is inferred

    def _vis(self, name, node):
        """E0208: a declaration of another file is visible only if pub."""
        if name not in self.decl_pub or self.decl_pub[name]:
            return
        cf = getattr(self, "_cfile", None)
        if cf == self.decl_file.get(name) or cf == "<mcp>":    # vowc --mcp's wrappers stand in for the entry file
            return
        dn = self.decl_node.get(name)
        self.d.err("E0208", node,
                   f"'{name}' is private to another file; add 'pub' to its declaration to use it here",
                   fix={"kind": "insert_text", "line": dn.line, "col": dn.col, "text": "pub ", "file": dn.file} if dn else None)

    def module_ok(self, alias, name, node):
        """E0209/E0208: 'geo.fn' must be a pub member of the module imported as geo."""
        target = getattr(self, "module_aliases", {}).get(alias)
        if name not in self.decl_file or os.path.normpath(
                os.path.abspath(self.decl_file[name])) != target:
            self.d.err("E0209", node, f"module '{alias}' has no pub '{name}'")
            return False
        if not self.decl_pub.get(name):
            dn = self.decl_node.get(name)
            self.d.err("E0208", node,
                       f"'{name}' is private to module '{alias}'; add 'pub' to use it here",
                       fix={"kind": "insert_text", "line": dn.line, "col": dn.col, "text": "pub ", "file": dn.file} if dn else None)
            return False
        return True

    # ---------- declarations
    def declare_named(self, d):
        """type UserId = i64; gives a distinct type with i64's values and operations. Mixing it with
        i64 or another named type is an error until converted with 'as'."""
        n = d.tyx
        if isinstance(n, A.TFn):
            self.named_fn[d.name] = d          # resolved on first use, once the structs it may name are known
            return
        if not (isinstance(n, A.TName) and (n.name in PRIMS or n.name == "str") and n.name != "ptr"):
            self.d.err("E0202", d, f"type {d.name} must be built on a number type, bool or str, "
                                   f"such as type {d.name} = i64; (use a struct to group values)")
            return
        base = STR if n.name == "str" else PRIMS[n.name]
        self.named[d.name] = replace(base, alias=d.name)

    def run(self):
        seen = {}
        for it in self.items:
            if it.name in seen:
                self.d.err("E0206", it, f"'{it.name}' is already defined at line {seen[it.name].line}")
                continue
            seen[it.name] = it
            self.decl_pub[it.name] = bool(getattr(it, "pub", False))
            self.decl_file[it.name] = it.file
            self.decl_node[it.name] = it
            if getattr(it, "scenario", None) is not None:
                self.scenario_decls.append(it)
                continue
            if isinstance(it, A.TypeDecl):
                self.declare_named(it)
                continue
            {A.Struct: self.struct_decls, A.Union: self.union_decls,
             A.Const: self.const_decls, A.Fn: self.fn_decls}[type(it)].append(it)
        from .stdlib import STRUCTS, GENERIC_STRUCTS
        for name, fields in STRUCTS.items():
            self.structs[name] = list(fields)
        for name, (tps, fields) in GENERIC_STRUCTS.items():
            self.structs[name], self.struct_tparams[name] = list(fields), list(tps)
        for s in self.struct_decls:
            if s.name in STRUCTS or s.name in GENERIC_STRUCTS:
                self.d.err("E0206", s, f"{s.name} is a library type; give your struct another name")
                continue
            self.structs[s.name] = None
        for u in self.union_decls:
            self.unions[u.name] = None
        for s in self.struct_decls:
            if s.name in STRUCTS or s.name in GENERIC_STRUCTS:
                continue
            self._cfile = s.file
            tps = getattr(s, "tparams", None)
            if tps:
                self.struct_tparams[s.name] = tps
                self.tvars = {tp: TypeVar(tp) for tp in tps}
            names, fields = set(), []
            for fname, tyx, tok in s.fields:
                if fname in names:
                    self.d.err("E0206", tok, f"field '{fname}' appears twice in struct {s.name}")
                names.add(fname)
                fields.append((fname, self.resolve(tyx)))
            self.structs[s.name] = fields
            self.tvars = {}
        for u in self.union_decls:
            self._cfile = u.file
            self.unions[u.name] = [(v, [self.resolve(t) for t in tys]) for v, tys in u.variants]
            self.union_notes[u.name] = getattr(u, "notes", {})
        self.check_recursive()
        for f in self.fn_decls:
            self._cfile = f.file
            self.declare_fn(f)
        self.invariants = {}            # struct name -> its decl, for structs with invariants
        for s in self.struct_decls:
            if s.invariants:
                self._cfile = s.file
                self.check_invariants(s)
        for c in self.const_decls:
            self._cfile = c.file
            self.scopes, self.ctx, self.fn = [{}], "const", None
            t = self.resolve(c.tyx)
            if not (isinstance(t, Prim) and t != VOID):
                self.d.err("E0202", c, "a const is a number or a bool, not text or a struct: write the value where it is used, or return it from a fn")
            vt = self.check(c.value, t)
            if not same(vt, t):
                self.d.err("E0202", c, f"constant {c.name} is {t} but its value is {vt}" + self.cast_hint(t, vt))
            self.consts[c.name] = t
            c.ty = t
        for f in self.fn_decls:
            self._cfile = f.file
            if getattr(f, "tparams", None):
                continue          # generic fns are checked per instantiation, below
            self.check_fn(f)
        for f in self.scenario_decls:
            self._cfile = f.file
            f.sig = FnSig(f.name, [], None, {"Alloc"}, f)
            f.sig.scenario = f.scenario
            self.check_fn(f)
        # generic instantiations: check each body with concrete types until stable
        guard = 0
        while self.inst_pending:
            guard += 1
            if guard > 500:
                self.d.err("E0211", self.fn_decls[0] if self.fn_decls else None,
                           "too many generic instantiations (over 500); recursive generics?")
                break
            rec = self.inst_pending.pop(0)
            saved = self.tvars
            self.tvars = dict(rec["env"])
            self._cfile = rec["node"].file
            self.check_fn(rec["node"])
            self.tvars = saved
        self.infer_alloc()
        return self

    def inst_fields(self, t):
        """Fields of a struct type, with type parameters substituted when instantiated."""
        if not t.args:
            return self.structs[t.name]
        env = dict(zip(self.struct_tparams[t.name], t.args))
        return [(fn, subst(ft, env)) for fn, ft in self.structs[t.name]]

    def cur_file(self):
        return getattr(self, "_cfile", None)

    def instantiate(self, f, env):
        """Create (or fetch) a concrete instantiation of generic fn f with env."""
        key = (f.name, tuple(sorted((tp, mangle(env.get(tp, TypeVar(tp)))) for tp in f.tparams)))
        if key in self.insts:
            return self.insts[key]["sig"]
        sig2 = FnSig(f.name,
                     [(pn, subst(pt, env), pm) for (pn, pt, pm) in f.sig.params],
                     subst(f.sig.ret, env) if f.sig.ret is not None else None,
                     set(f.sig.uses), f)
        sig2.generic = False
        sig2.tparams = list(f.tparams)
        sig2.cname = f"v_{f.name}__" + "_".join(mangle(env[tp]) for tp in f.tparams)
        node = copy.deepcopy(f)
        node.sig = sig2
        node.tparams = None            # the copy is concrete: check it like a plain fn
        self.insts[key] = {"node": node, "env": env, "sig": sig2, "fn": f}
        self.inst_order.append(self.insts[key])
        self.inst_pending.append(self.insts[key])
        return sig2

    def resolve(self, tyx):
        if isinstance(tyx, A.TGeneric):
            args = [self.resolve(x) for x in tyx.args]
            if tyx.name == "List" and len(args) == 1:
                return ListT(args[0])
            if tyx.name == "Map" and len(args) == 2:
                k = args[0]
                if plain(k) not in (STR, I64, ERR):
                    self.d.err("E0202", tyx, f"map keys must be str or i64, not {k}" + (" (convert with 'as i64')" if is_int(k) else ""))
                return MapT(k, args[1])
            if tyx.name in self.struct_tparams:
                tps = self.struct_tparams[tyx.name]
                if len(args) != len(tps):
                    self.d.err("E0202", tyx, f"struct {tyx.name} takes {len(tps)} type argument(s), not {len(args)}")
                    return ERR
                return StructT(tyx.name, tuple(args))
            self.d.err("E0201", tyx, f"type '{tyx.name}' is not available")
            return ERR
        if isinstance(tyx, A.TFn):
            return self.fn_type(tyx)
        if isinstance(tyx, A.TSlice):
            return SliceT(self.resolve(tyx.elem))
        if isinstance(tyx, A.TArray):
            if tyx.n <= 0:
                self.d.err("E0202", tyx, "array length must be positive")
            return ArrayT(tyx.n, self.resolve(tyx.elem))
        n = tyx.name
        if n in PRIMS:
            return PRIMS[n]
        if n == "str":
            return STR
        if n in self.tvars:
            return self.tvars[n]
        if n in self.named:
            self._vis(n, tyx)
            return self.named[n]
        if n in self.named_fn:
            self._vis(n, tyx)
            d = self.named_fn[n]
            if getattr(d, "busy", False):
                self.d.err("E0202", d, f"type {n} refers to itself")
                return ERR
            if getattr(d, "fn_ty", None) is None:
                d.busy = True
                d.fn_ty = self.resolve(d.tyx)
                d.busy = False
            return d.fn_ty
        if n in self.structs:
            self._vis(n, tyx)
            if n in self.struct_tparams:
                self.d.err("E0202", tyx, f"generic struct {n} needs type arguments, like {n}[i64]")
                return ERR
            return StructT(n)
        if n in self.unions:
            self._vis(n, tyx)
            return UnionT(n)
        s = suggest(n, list(PRIMS) + ["str"] + list(self.named) + list(self.named_fn) + list(self.structs) + list(self.unions))
        self.d.err("E0201", tyx, f"unknown type '{n}'",
                   {"kind": "rename", "line": tyx.line, "col": tyx.col, "old": n, "new": s} if s else None)
        return ERR

    def contained(self, t):
        if isinstance(t, ArrayT):
            return self.contained(t.elem)
        if isinstance(t, StructT):
            return [t.name]
        if isinstance(t, UnionT):
            return [t.name]
        return []

    def check_recursive(self):
        graph = {}
        for name, fields in self.structs.items():
            graph[name] = [n for _, t in fields for n in self.contained(t)]
        for name, vs in self.unions.items():
            graph[name] = [n for _, tys in vs for t in tys for n in self.contained(t)]
        state = {}

        def dfs(n):
            state[n] = 1
            for m in graph.get(n, []):
                if state.get(m) == 1:
                    return True
                if m not in state and dfs(m):
                    return True
            state[n] = 2
            return False
        decl = {d.name: d for d in self.struct_decls + self.union_decls}
        for n in graph:
            if n not in state and dfs(n):
                self.d.err("E0230", decl[n], f"'{n}' contains itself by value; use indices into a slice instead")
                for k in graph:
                    graph[k] = []

    def carries_slice(self, t, seen=None):
        seen = seen or set()
        if isinstance(t, (SliceT, ListT, MapT)):
            return True
        if isinstance(t, ArrayT):
            return self.carries_slice(t.elem, seen)
        if isinstance(t, (StructT, UnionT)) and t.name not in seen:
            seen.add(t.name)
            if isinstance(t, StructT):
                return any(self.carries_slice(ft, seen) for _, ft in self.structs.get(t.name) or [])
            return any(self.carries_slice(x, seen) for _, tys in self.unions.get(t.name) or [] for x in tys)
        return False

    def declare_fn(self, f):
        tps = getattr(f, "tparams", None)
        if tps:
            self.tvars = {tp: TypeVar(tp) for tp in tps}
        params, names = [], set()
        for p in f.params:
            if p.name in names:
                self.d.err("E0206", p, f"parameter '{p.name}' appears twice")
            names.add(p.name)
            params.append((p.name, self.resolve(p.tyx), p.mut))
        ret = self.resolve(f.ret) if f.ret else None
        uses = set()
        for eff, tok in f.uses:
            self.check_effect(eff, tok)
            uses.add(eff)
        for k, (n, tok) in getattr(f, "limits", {}).items():
            top = 3600 if k == "timeout" else 10
            if not 1 <= n <= top and not (k == "retries" and n == 0):
                self.d.err("E0505", tok, f"{k} must be between 1 and {top}" + (" (seconds)" if k == "timeout" else ""))
            elif not any(eff_base(e) in ("Net", "Model") for e, _ in f.uses):
                self.d.warn("W0505", tok, f"{k} applies to this function's own network and model calls, and {f.name} has none")
        if getattr(f, "extern", None):
            uses.add("Ffi")
            for name, t, mut in params:
                if not isinstance(t, Prim) or t == VOID or mut:
                    self.d.err("E0250", f, f"extern fn {f.name}: parameter '{name}' is {t}; C functions take only "
                               "numbers, bool and ptr (pass text with cstr(s))")
            if ret is not None and not isinstance(ret, Prim):
                self.d.err("E0250", f, f"extern fn {f.name} returns {ret}; C functions return only numbers, bool "
                           "and ptr (read C text with from_cstr(p))")
        pol = getattr(self, "policy", None)
        if f.name == "main":
            if params or ret:
                self.d.err("E0203", f, "fn main takes no parameters and returns nothing")
            uses = set(EFFECTS)
            if pol is not None:
                f.policy_uses = sorted(pol.allowed(f.file) | {"Alloc"})
        elif pol is not None and not getattr(f, "scenario", None):
            # a header may name anything the policy allows somewhere: passing an effect through to a function in
            # the file that may use it is fine. What a body does itself is checked against its own file later.
            anywhere = pol.sandbox_effects()
            for eff in sorted(uses):
                if eff != "Alloc" and not satisfies(eff, anywhere):
                    tok = next((t for u, t in f.uses if u == eff), f)
                    self.d.err("E0560", tok, f"fn {f.name} uses {eff}, which vow.policy does not allow")
        for name, t, mut in params:
            if mut and not (is_aggregate(t) or isinstance(t, (ListT, MapT))):
                self.d.err("E0202", f, f"only slices, arrays, lists, maps, structs and unions can be 'mut' parameters ('{name}' is {t})")
        self.fns[f.name] = FnSig(f.name, params, ret, uses, f)
        f.sig = self.fns[f.name]
        if tps:
            f.sig.generic = True
            f.sig.tparams = tps
            self.tvars = {}

    def check_effect(self, eff, tok):
        base = eff_base(eff)
        if base in PAGE_EFFECTS:
            self.d.err("E0201", tok, f"{base} belongs to an app's page, not to a function: declare page uses {base}; at the top of the program")
            return
        if base not in EFFECTS:
            s = suggest(base, EFFECTS)
            self.d.err("E0201", tok, f"unknown effect '{base}'; the effects are {', '.join(EFFECTS)}",
                       {"kind": "rename", "line": tok.line, "col": tok.col, "old": base, "new": s} if s else None)
            return
        a = eff_args(eff)
        if base == "Fs" and a is not None and not all(x in ("read", "write", "args", "picked") or x.startswith('"') for x in a):
            self.d.err("E0504", tok, 'effect Fs takes read, write, args (paths given on the command line), '
                       'picked (files the person chose with pick_file, pick_folder or pick_save) and "folder" scopes')
        elif base == "Db" and a is not None and not all(x in ("read", "write") or x.startswith('"') for x in a):
            self.d.err("E0504", tok, 'effect Db takes read, write and "table" names')
        elif base in RW_EFFECTS and a is not None and not all(x in ("read", "write") for x in a):
            self.d.err("E0504", tok, f"effect {base} takes read or write")
        elif base in ("Screen", "Control") and a is not None and not all(x.strip('"').strip() and x.strip('"') not in ("read", "write") for x in a):
            self.d.err("E0504", tok, f'effect {base} takes the names of apps, like {base}("Notes")')
        elif a is not None and base not in ("Fs", "Db", "Net", "Screen", "Control") + RW_EFFECTS:
            self.d.err("E0504", tok, f"effect {base} takes no arguments")

    def fn_type(self, tyx):
        """fn(T, U) -> R uses E: the effects are part of the type, so a call through a value is checked
        like a direct call. Alloc is left out: any function value may allocate."""
        params = tuple(self.resolve(p) for p in tyx.params)
        ret = self.resolve(tyx.ret) if tyx.ret else None
        uses = set()
        for eff, tok in tyx.uses:
            self.check_effect(eff, tok)
            if eff != "Alloc":
                uses.add(eff)
        return FnT(params, ret, frozenset(uses))

    def has_fn(self, t, seen=()):
        """Does a value of type t hold a function? Such values must always be built from real functions,
        so they cannot be made zero-filled (make)."""
        if isinstance(t, FnT):
            return True
        if isinstance(t, (SliceT, ArrayT, ListT)):
            return self.has_fn(t.elem, seen)
        if isinstance(t, MapT):
            return self.has_fn(t.val, seen)
        if isinstance(t, StructT) and t not in seen and t.name in self.structs and self.structs[t.name] is not None:
            return any(self.has_fn(ft, seen + (t,)) for _, ft in self.inst_fields(t))
        if isinstance(t, UnionT) and self.unions.get(t.name):
            return any(self.has_fn(x, seen + (t,)) for _, tys in self.unions[t.name] for x in tys)
        return False

    # ---------- scopes
    def lookup(self, name):
        for s in reversed(self.scopes):
            if name in s:
                s[name].read = True
                return s[name]
        return None

    def declare(self, name, ty, kind, node):
        if name in self.scopes[-1]:
            self.d.err("E0206", node, f"'{name}' is already declared in this block")
        k = self.cname_counts.get(name, 0) + 1
        self.cname_counts[name] = k
        info = VarInfo(name, ty, kind, node, f"v_{name}" if k == 1 else f"v_{name}_{k}")
        info.arena_depth, info.par_level = self.arena_depth, len(self.par_stack)
        self.scopes[-1][name] = info
        self.fn_vars.append(info)
        return info

    def note_alloc(self, where, callee, callee_sig):
        """Allocation is inferred, never declared: record who allocates and who calls whom, and defer
        the context rules (pure contracts, no allocation in 'par for') for user calls until it is known."""
        if self.ctx in ("requires", "ensures", "invariant"):
            if callee_sig is None:
                self.d.err("E0530", where, f"contracts may only call pure functions; {callee} uses Alloc")
            else:
                self.alloc_deferred.append((callee_sig, "E0530", where,
                                            f"contracts may only call pure functions; {callee} allocates"))
        elif self.ctx == "const":
            self.d.err("E0202", where, "constant initialisers cannot call functions")
        elif self.ctx == "body" and self.fn is not None:
            if self.par_stack:
                if callee_sig is None:
                    self.d.err("E0520", where, f"{callee} allocates, which is not allowed inside 'par for'")
                else:
                    self.alloc_deferred.append((callee_sig, "E0520", where,
                                                f"{callee} allocates, which is not allowed inside 'par for'"))
            if callee_sig is None:
                self.alloc_direct.add(self.fn)
            else:
                self.alloc_edges.append((self.fn, callee_sig))
            self.used.setdefault("Alloc", (where, callee))

    def infer_alloc(self):
        sigs = list(self.fns.values()) + [r["sig"] for r in self.inst_order] + [f.sig for f in self.scenario_decls]
        allocs = {s for s in sigs if "Alloc" in s.uses} | self.alloc_direct
        changed = True
        while changed:
            changed = False
            for caller, callee in self.alloc_edges:
                if callee in allocs and caller not in allocs:
                    allocs.add(caller)
                    changed = True
        for s in allocs:
            s.uses.add("Alloc")
        for callee, code, where, msg in self.alloc_deferred:
            if callee in allocs:
                self.d.err(code, where, msg)

    def use_effects(self, effects, where, callee, callee_sig=None):
        if getattr(self, "collect", None) is not None:  # what a let's value does, for W0211
            self.collect |= set(effects)
        if callee in ("tcp_accept", "http_next") and getattr(self, "loop_watch", None):
            self.loop_watch[-1]["accept"] = self.loop_watch[-1]["accept"] or (where, callee)
        if callee_sig is not None or "Alloc" in effects:
            self.note_alloc(where, callee, callee_sig)
        if callee_sig is not None and "Secret" in effects and self.ctx == "body" and self.fn is not None:
            self.fn.secret_calls = getattr(self.fn, "secret_calls", set()) | {callee_sig}   # for review cards
        if "Model" in effects and self.ctx == "body" and self.fn is not None:     # for review cards: what the model does
            if callee_sig is not None:
                self.fn.model_calls = getattr(self.fn, "model_calls", set()) | {callee_sig}
            elif callee not in ("classify", "classify_p", "classify_start", "classify_take", "classify_p_take"):
                self.fn.model_uses = getattr(self.fn, "model_uses", set()) | {MODEL_USES.get(callee, "calls AI models")}
        for eff in sorted(effects):
            if eff == "Alloc":
                continue
            if self.ctx in ("requires", "ensures", "invariant"):
                self.d.err("E0530", where, f"contracts may only call pure functions; {callee} uses {eff}")
            elif self.ctx == "example":
                if eff not in ("Model", "Rand"):   # vow test replays model answers from a cassette and seeds randomness
                    self.d.err("E0540", where, f"examples may only call pure functions (Alloc, Model and Rand allowed: "
                                               f"model answers replay from a cassette, randomness is seeded); {callee} uses {eff}",
                              "test a pure helper instead, or check this behaviour from main")
            elif self.ctx == "const":
                self.d.err("E0202", where, "constant initialisers cannot call functions")
            else:
                if self.par_stack:
                    self.d.err("E0520", where, f"{callee} uses {eff}, which is not allowed inside 'par for'")
                self.used.setdefault(eff, (where, callee))
                if callee_sig is None:
                    self.used_direct.setdefault(eff, (where, callee))

    def check_invariants(self, s):
        """invariant clauses read the struct's fields by name; like contracts they may call only pure functions."""
        if getattr(s, "tparams", None):
            self.d.err("E0202", s.invariants[0], f"invariants on generic structs are not supported yet (struct {s.name})")
            return
        self.fn, self.scopes, self.cname_counts, self.fn_vars = None, [{}], {}, []
        self.arena_depth, self.par_stack, self.loop_depth, self.par_base = 0, [], 0, 0
        self.used, self.used_direct, self.ctx = {}, {}, "invariant"
        s.inv_fields = [(fname, self.declare(fname, ft, "param", s)) for fname, ft in self.structs[s.name]]
        for c in s.invariants:
            if not same(self.check(c.e, BOOL), BOOL):
                self.d.err("E0202", c, f"an invariant must be a bool, such as invariant lo <= hi")
        self.ctx = "body"
        self.invariants[s.name] = s

    # ---------- functions
    def check_fn(self, f):
        sig = f.sig
        self.fn, self.scopes, self.cname_counts, self.fn_vars = sig, [{}], {}, []
        self.arena_depth, self.par_stack, self.loop_depth, self.par_base = 0, [], 0, 0
        self.used, self.used_direct, self.ctx = {}, {}, "body"
        for p, (name, t, mut) in zip(f.params, sig.params):
            info = self.declare(name, t, "param", p)
            info.mut, info.writable = mut, mut
            info.split = isinstance(t, SliceT)
            info.by_ptr = mut and not isinstance(t, SliceT)
            sig.infos.append(info)
        for kind, clauses in (("requires", f.requires), ("ensures", f.ensures)):
            for c in clauses:
                self.ctx = kind
                if not same(self.check(c.e, BOOL), BOOL):
                    self.d.err("E0202", c, f"a {kind} clause must be a bool")
        self.ctx = "body"
        if getattr(f, "extern", None):
            f.vars = self.fn_vars
            return
        self.block(f.body)
        if sig.ret and not self.returns(f.body):
            self.d.err("E0207", f, f"fn {f.name} must end with a return of {sig.ret}")
        f.vars = self.fn_vars
        if getattr(f, "scenario", None) is not None:
            for eff, (where, callee) in sorted(self.used.items()):
                if eff_base(eff) not in SCENARIO_EFFECTS:
                    self.d.err("E0540", where, f"scenarios may use Alloc, Fs, Db, Io and Rand (in their own folder, with "
                                               f"output captured); {callee} uses {eff_base(eff)}",
                               "test a pure helper instead, or check this from main")
        elif f.name == "main" and getattr(f, "policy_uses", None) is not None:
            # functions main calls were checked against the policy for their own file
            for eff, (where, callee) in sorted(self.used_direct.items()):
                if eff != "Alloc" and not satisfies(eff, set(f.policy_uses)):
                    shown = eff.replace("*", "")
                    self.d.err("E0560", where, f"main calls {callee}, which uses {shown}, but vow.policy does not allow {shown}")
        elif f.name != "main":
            pol = getattr(self, "policy", None)
            if pol is not None and not getattr(f, "scenario", None):
                here = pol.allowed(f.file)
                for eff, (where, callee) in sorted(self.used_direct.items()):
                    if eff != "Alloc" and satisfies(eff, sig.uses) and not satisfies(eff, here):
                        shown = eff.replace("*", "")
                        self.d.err("E0560", where, f"{callee} uses {shown}, which vow.policy allows only in "
                                   + ", ".join(sorted({x for e, x in pol.entries if x and satisfies(eff, {e})})))
            for eff, (where, callee) in sorted(self.used.items()):
                if eff == "Alloc":
                    continue
                if not satisfies(eff, sig.uses):
                    shown = eff.replace("*", "")
                    msg = f"fn {f.name} calls {callee}, which uses {shown}, but {f.name} does not declare {shown}"
                    narrower = sorted(u for u in sig.uses if eff_base(u) == eff_base(eff))
                    reads = [(u, t) for u, t in f.uses if eff_base(u) == "Net" and "write" not in scope_parts(u)[0]]
                    widened = {u.replace("Net(read", "Net(write", 1) for u in sig.uses}
                    if eff_base(eff) == "Net" and reads and satisfies(eff, widened):
                        u, t = reads[0]
                        self.d.err("E0596", where, f"fn {f.name} calls {callee}, which sends on the network, but {f.name} "
                                   f"declares {u}: it may only read (GET and HEAD)",
                                   {"kind": "rename", "line": t.line, "col": t.col, "old": "Net(read", "new": "Net(write", "search": True})
                    elif narrower:    # a deliberate limit: widening it is the reviewer's call, not an automatic fix
                        self.d.err("E0501", where, msg, f"{f.name} is limited to {', '.join(narrower)}: narrow {callee} "
                                   f"to fit inside that, or widen {f.name} on purpose")
                    else:
                        self.d.err("E0501", where, msg, {"kind": "add_clause", "fn": f.name, "text": f"uses {shown}"})
            for eff in sorted(sig.uses - set(self.used)):
                if eff == "Alloc":
                    continue  # inferred; declaring it is allowed and never needed
                if any(satisfies(u, {eff}) for u in self.used):
                    continue  # e.g. declared `Fs` covers a used `Fs(read)`
                if eff_base(eff) == "Net" and any(eff_base(u) == "Net" for u in self.used):
                    continue  # used, but to send: E0596 says so
                self.d.warn("W0502", f, f"fn {f.name} declares {eff} but never uses it")
        if self.web and getattr(f, "scenario", None) is None:
            for eff, (where, callee) in sorted(self.used.items()):
                user_fn = callee in self.fns and not getattr(self.fns[callee].decl, "extern", None)
                if eff_base(eff) in WEB_HINTS and not user_fn:
                    self.d.err("E0550", where, f"{callee} uses {eff_base(eff)}, which a web page cannot do",
                               WEB_HINTS[eff_base(eff)])
        sig.used = set(self.used)
        for c in f.examples:
            self.scopes, self.ctx = [{}], "example"
            if not same(self.check(c.e, BOOL), BOOL):
                self.d.err("E0202", c, "an example must be a bool expression")
        self.ctx = "body"

    def returns(self, s):
        if isinstance(s, A.Return):
            return True
        if isinstance(s, A.Block):
            return any(self.returns(x) for x in s.stmts)
        if isinstance(s, A.If):
            return s.els is not None and self.returns(s.then) and self.returns(s.els)
        if isinstance(s, A.Match):
            return getattr(s, "exhaustive", False) and all(self.returns(a.body) for a in s.arms)
        if isinstance(s, A.ExprStmt):
            return isinstance(s.e.fn, A.Name) and s.e.fn.id == "panic"
        if isinstance(s, A.While):
            return isinstance(s.cond, A.Bool) and s.cond.val and not self.has_break(s.body)
        return False

    def has_break(self, s):
        if isinstance(s, A.Break):
            return True
        if isinstance(s, (A.While, A.For, A.ParFor)):
            return False
        for k in ("stmts", "then", "els", "body"):
            v = getattr(s, k, None)
            if isinstance(v, list) and any(self.has_break(x) for x in v):
                return True
            if isinstance(v, A.Node) and self.has_break(v):
                return True
        if isinstance(s, A.Match):
            return any(self.has_break(a.body) for a in s.arms)
        return False

    # ---------- statements
    def block(self, b, pre=None):
        self.scopes.append({})
        if pre:
            pre()
        for s in b.stmts:
            self.stmt(s)
        for info in self.scopes.pop().values():         # a local nothing reads is dead code, or a forgotten use
            if info.kind in ("let", "var") and not getattr(info, "read", False) and not info.name.startswith("_"):
                n = info.node
                if isinstance(getattr(n, "init", None), A.Call) and getattr(n, "tyx", None) is None \
                        and getattr(n, "init_effects", None):
                    kw = "var" if n.is_var else "let"
                    self.d.warn("W0211", n, f"'{info.name}' is never used: a call can stand alone, so drop "
                                            f"'{kw} {info.name} = ' (or name it _{info.name} to keep it on purpose)",
                                {"kind": "rename", "line": n.line, "col": n.col, "old": f"{kw} {info.name} = ", "new": "",
                                 "search": True})
                else:
                    self.d.warn("W0211", n, f"'{info.name}' is never used: remove it, or name it "
                                            f"_{info.name} if it is kept on purpose")

    def stmt(self, s):
        getattr(self, "s_" + type(s).__name__)(s)

    def s_Block(self, s):
        self.block(s)

    def s_Check(self, s):
        if not same(self.check(s.e, BOOL), BOOL):
            self.d.err("E0202", s, "check needs a bool, such as check total == 3")

    def s_ExprStmt(self, s):
        self.check(s.e)

    def s_Let(self, s):
        dt = self.resolve(s.tyx) if s.tyx else None
        outer, self.collect = getattr(self, "collect", None), set()
        t = self.check(s.init, dt)
        s.init_effects, self.collect = self.collect - {"Alloc"}, outer
        if outer is not None:
            outer |= s.init_effects
        if dt and not same(t, dt):
            self.d.err("E0202", s.init, f"'{s.name}' is declared {dt} but the value is {t}" + self.cast_hint(dt, t),
                       fix=self.cast_fix(s.init, dt, t))
        ty = dt or t
        if ty == VOID or isinstance(ty, TypeRef):
            self.d.err("E0202", s, f"'{s.name}' cannot be bound to a value of type {ty}")
            ty = ERR
        info = self.declare(s.name, ty, "var" if s.is_var else "let", s)
        # A var may start as a text literal: it can be reassigned, but its bytes stay read-only.
        info.lit_ro = s.is_var and self.has_text_literal(s.init)
        if isinstance(ty, SliceT):
            info.writable = self.writable(s.init)
        if self.par_stack and self.carries_slice(ty):
            r = self.root_info(s.init)
            if r is not None and r.par_level < len(self.par_stack):
                if self.is_row_view(s.init):
                    info.writable = self.writable(s.init)
                else:
                    info.par_level = r.par_level
        s.var = info

    def is_row_view(self, e):
        if not isinstance(e, A.SliceE) or not isinstance(e.base, A.Name):
            return False
        loop = self.par_stack[-1]

        def is_k(k):
            if isinstance(k, A.Int):
                return ("int", k.val)
            if isinstance(k, A.Name) and getattr(k, "var", None) and k.var.kind in ("let", "param") \
                    and k.var.par_level < len(self.par_stack):
                return ("var", k.var.uid)
            return None

        def mul(x):
            if isinstance(x, A.Binary) and x.op == "*" and isinstance(x.l, A.Name) and getattr(x.l, "var", None) is loop:
                return is_k(x.r)
            return None
        lo = mul(e.lo)
        if lo is None or not (isinstance(e.hi, A.Binary) and e.hi.op == "+"):
            return False
        return mul(e.hi.l) == lo and is_k(e.hi.r) == lo

    def s_Assign(self, s):
        tt = self.check(s.target)
        vt = self.check(s.value, tt)
        if not same(vt, tt):
            self.d.err("E0202", s.value, f"cannot assign {vt} to a place of type {tt}")
        if s.op == "+=" and plain(tt) == STR:
            s.concat = True
            self.use_effects({"Alloc"}, s, "+=")
        elif s.op != "=" and not is_num(tt) and tt != ERR:
            self.d.err("E0202", s, f"'{s.op}' needs a number, but the target is {tt}")
        root = self.root_info(s.target)
        if root is None:
            self.d.err("E0301", s.target, "this value cannot be assigned to")
            return
        if isinstance(s.target, A.Field) and isinstance(s.target.base.ty, (SliceT, ArrayT, ListT, MapT)):
            self.d.err("E0301", s.target, "'len' is read-only")
            return
        if getattr(root, "lit_ro", False) and self.slice_index_in(s.target):
            self.d.err("E0310", s.target, f"'{root.name}' started as a text literal, so its bytes are read-only; "
                       "build new text with an f-string or concat, or start from make(u8, n)")
            return
        if not self.place_mutable(s.target):
            code = "E0310" if self.slice_index_in(s.target) else "E0301"
            fix = None
            if root.kind == "let":
                fix = {"kind": "change_binding", "line": root.node.line, "col": root.node.col, "old": "let", "new": "var"}
            self.d.err(code, s.target, f"cannot assign through '{root.name}', which is not mutable"
                       + (" (its slice is read-only)" if code == "E0310" else ""), fix)
        if self.par_stack and root.par_level < len(self.par_stack):
            t = s.target
            loop = self.par_stack[-1]
            ok = (isinstance(t, A.Index) and isinstance(t.base, A.Name) and t.base.var is root
                  and isinstance(t.base.ty, SliceT) and isinstance(t.idx, A.Name) and getattr(t.idx, "var", None) is loop)
            if not ok:
                if self.slice_index_in(t):
                    self.d.err("E0522", t, f"inside 'par for', outer slice '{root.name}' may only be written at [{loop.name}] "
                               f"or through a row view 'let row = {root.name}[{loop.name} * K .. {loop.name} * K + K];'")
                else:
                    self.d.err("E0521", t, f"'{root.name}' is declared outside the 'par for' and is read-only inside it")
        if self.arena_depth and self.carries_slice(vt) and root.arena_depth < self.arena_depth \
                and not (s.op == "=" and self.durable(s.value)):
            self.d.err("E0420", s, f"a slice made inside this arena block would escape into '{root.name}'"
                       + self.keep_hint(vt), self.keep_fix(s.value, vt))

    def durable(self, e):
        """a value that outlives the current arena block: kept, a literal, or read from outside the block."""
        if isinstance(e, A.Str) or not self.carries_slice(getattr(e, "ty", None) or ERR):
            return True
        if isinstance(e, A.Call) and isinstance(e.fn, A.Name) and e.fn.id == "keep":
            return True
        if isinstance(e, A.StructLit):
            return all(self.durable(x) for _, x in e.fields)
        root = self.root_info(e) if isinstance(e, (A.Name, A.Field, A.Index)) else None
        return root is not None and root.arena_depth < self.arena_depth

    def keep_hint(self, t):
        if plain(t) == STR:
            return "; to hold on to text across iterations, store keep(text)"
        return ("; keep(text) for the text fields, or hold the state in a database (db_open(\":memory:\"))"
                if isinstance(t, (StructT, ListT, MapT)) else "")

    def keep_fix(self, e, t):
        src = getattr(e, "src", None)
        if plain(t) != STR or not src:
            return None
        return {"kind": "change_binding", "line": src[0], "col": src[1], "old": src[2], "new": f"keep({src[2]})"}

    def mut_handle(self, a, callee, value_t=None, values=()):
        """a list/map argument that callee changes: it must be reachable through a var or mut param."""
        root = self.root_info(a)
        if root is None:
            return
        if not self.root_mutable(a):
            fix = None
            if root.kind == "let":
                fix = {"kind": "change_binding", "line": root.node.line, "col": root.node.col, "old": "let", "new": "var"}
            how = "declare it with 'var'" if root.kind != "param" else "mark the parameter 'mut'"
            self.d.err("E0301", a, f"{callee} changes '{root.name}', which is not mutable here; {how}", fix)
        if self.par_stack and root.par_level < len(self.par_stack):
            self.d.err("E0522", a, f"inside 'par for', '{root.name}' is shared between threads and cannot be changed")
        if value_t is not None and self.arena_depth and self.carries_slice(value_t) and root.arena_depth < self.arena_depth \
                and not all(self.durable(v) for v in values):
            bad = next((v for v in values if not self.durable(v)), None)
            self.d.err("E0420", bad or a, f"a value made inside this arena block would escape into '{root.name}'"
                       + self.keep_hint(value_t), self.keep_fix(bad, bad.ty) if bad is not None and getattr(bad, "ty", None) else None)

    def slice_index_in(self, e):
        while isinstance(e, (A.Field, A.Index, A.SliceE)):
            if isinstance(e, (A.Index, A.SliceE)) and isinstance(e.base.ty, SliceT):
                return e
            e = e.base
        return None

    def root_info(self, e):
        while isinstance(e, (A.Field, A.Index, A.SliceE)):
            e = e.base
        return getattr(e, "var", None) if isinstance(e, A.Name) else None

    def root_mutable(self, e):
        r = self.root_info(e)
        return r is not None and (r.kind == "var" or (r.kind == "param" and r.mut))

    def has_text_literal(self, e):
        if isinstance(e, A.IfE):
            return self.has_text_literal(e.a) or self.has_text_literal(e.b)
        return isinstance(e, A.Str)

    def writable(self, e):
        if isinstance(e, A.Str):
            return False
        if isinstance(e, A.Name):
            return bool(getattr(e, "var", None) and e.var.writable)
        if isinstance(e, A.SliceE):
            return self.writable(e.base) if isinstance(e.base.ty, SliceT) else self.root_mutable(e.base)
        if isinstance(e, A.Call):
            return True
        if isinstance(e, (A.Field, A.Index)):
            return self.root_mutable(e)
        return False

    def place_mutable(self, t):
        si = self.slice_index_in(t)
        if si is not None:
            return self.writable(si.base)
        r = self.root_info(t)
        if r is None:
            return False
        if r.kind == "var":
            return True
        return r.kind == "param" and r.mut and not isinstance(r.ty, SliceT)

    def check_mut_arg(self, a, pt, callee):
        if not isinstance(a, (A.Name, A.Field, A.Index, A.SliceE)):
            self.d.err("E0310", a, f"an argument passed to a 'mut' parameter of {callee} must be a variable, field, element or slice",
                       "store the value in a 'var' first and pass that variable")
            return
        root = self.root_info(a)
        if isinstance(pt, SliceT):
            if not self.writable(a):
                self.d.err("E0310", a, f"{callee} writes to this slice, but it is read-only here")
        elif not self.place_mutable(a):
            self.d.err("E0301", a, f"{callee} modifies this argument, but it is not mutable here")
        if root and self.par_stack and root.par_level < len(self.par_stack):
            self.d.err("E0522", a, f"inside 'par for', '{root.name}' cannot be passed to a 'mut' parameter")
        content = pt.elem if isinstance(pt, SliceT) else pt
        if root and self.arena_depth and root.arena_depth < self.arena_depth and self.carries_slice(content):
            self.d.err("E0420", a, f"passing '{root.name}' as mut inside an arena block could let a slice escape")

    def s_If(self, s):
        if not same(self.check(s.cond, BOOL), BOOL):
            self.d.err("E0202", s.cond, "an 'if' condition must be a bool")
        self.block(s.then)
        if s.els is not None:
            self.stmt(s.els)

    def s_While(self, s):
        if not same(self.check(s.cond, BOOL), BOOL):
            self.d.err("E0202", s.cond, "a 'while' condition must be a bool")
        self.loop_depth += 1
        self.watched(lambda: self.block(s.body))
        self.loop_depth -= 1

    def watched(self, body):
        """W0212: a loop outside any arena that takes connections keeps every request's memory until exit."""
        if self.arena_depth:
            return body()
        self.loop_watch = getattr(self, "loop_watch", [])
        self.loop_watch.append({"accept": None, "arena": False})
        body()
        w = self.loop_watch.pop()
        if w["accept"] and not w["arena"]:
            where, callee = w["accept"]
            self.d.warn("W0212", where, f"this loop takes a connection with {callee} each time round but has no "
                                        "arena, so every request's memory is kept until the program exits; "
                                        "wrap the loop body in arena { ... }")

    def range_types(self, lo, hi):
        lt, ht = self.operands(lo, hi, None)
        if not (same(lt, ht) and (is_int(lt) or lt == ERR)):
            self.d.err("E0202", lo, f"a range needs two integers of the same type, not {lt} and {ht}")
        return lt

    def s_For(self, s):
        if s.iter is None:
            vt = self.range_types(s.lo, s.hi)
            writable = False
        else:
            it = self.check(s.iter)
            if isinstance(it, (SliceT, ArrayT, ListT)):
                vt = it.elem
            elif isinstance(it, MapT):
                vt = it.key
            else:
                if it != ERR:
                    self.d.err("E0202", s.iter, f"cannot loop over a value of type {it}")
                vt = ERR
            writable = self.writable(s.iter)
        self.loop_depth += 1

        def pre():
            info = self.declare(s.var, vt, "loop", s)
            info.writable = writable
            s.info = info
        self.watched(lambda: self.block(s.body, pre))
        self.loop_depth -= 1

    def s_ParFor(self, s):
        if self.par_stack:
            self.d.err("E0520", s, "'par for' cannot be nested")
        self.use_effects({"Par"}, s, "par for")
        vt = self.range_types(s.lo, s.hi)
        saved = (self.loop_depth, self.par_base)

        def pre():
            info = self.declare(s.var, vt, "loop", s)
            self.par_stack.append(info)
            info.par_level = len(self.par_stack)
            s.info = info
        self.loop_depth += 1
        self.par_base = self.loop_depth
        self.block(s.body, pre)
        self.par_stack.pop()
        self.loop_depth, self.par_base = saved

    def s_ArenaB(self, s):
        for w in getattr(self, "loop_watch", []):
            w["arena"] = True
        self.use_effects({"Alloc"}, s, "arena")
        self.arena_depth += 1
        self.block(s.body)
        self.arena_depth -= 1

    def s_Match(self, s):
        st = self.check(s.subject)
        if not isinstance(st, UnionT):
            if st != ERR:
                self.d.err("E0202", s.subject, f"'match' needs a union value, not {st}")
            for a in s.arms:
                self.block(a.body)
            return
        variants = self.unions[st.name]
        names = [v for v, _ in variants]
        seen, has_default = set(), False
        for a in s.arms:
            tys = []
            if a.variant is None:
                has_default = True
                a.idx = None
            elif a.variant not in names:
                sg = suggest(a.variant, names)
                self.d.err("E0602", a, f"{st.name} has no variant '{a.variant}'",
                           {"kind": "rename", "line": a.line, "col": a.col, "old": a.variant, "new": sg} if sg else None)
                a.idx = None
            else:
                if a.variant in seen:
                    self.d.err("E0602", a, f"variant '{a.variant}' is matched twice")
                seen.add(a.variant)
                a.idx = names.index(a.variant)
                tys = variants[a.idx][1]
                if len(a.binds) != len(tys):
                    self.d.err("E0603", a, f"{a.variant} has {len(tys)} payload value(s) but the pattern binds {len(a.binds)}")
            a.bind_infos = []

            def pre(a=a, tys=tys):
                for i, b in enumerate(a.binds):
                    info = self.declare(b, tys[i] if i < len(tys) else ERR, "bind", a)
                    info.writable = self.writable(s.subject)
                    a.bind_infos.append(info)
            self.block(a.body, pre)
        s.exhaustive = has_default or seen == set(names)
        if not s.exhaustive:
            missing = [n for n in names if n not in seen]
            self.d.err("E0601", s, f"match on {st.name} does not cover {', '.join(missing)}; add those arms or '_ => {{ }}'")

    def s_Return(self, s):
        if self.par_stack:
            self.d.err("E0523", s, "'return' cannot leave a 'par for' body")
        ret = self.fn.ret
        if s.e is None:
            if ret:
                self.d.err("E0202", s, f"fn {self.fn.name} must return a {ret}")
            return
        t = self.check(s.e, ret)
        if not ret:
            self.d.err("E0202", s, f"fn {self.fn.name} has no return type, so 'return' takes no value")
        elif not same(t, ret):
            self.d.err("E0202", s.e, f"fn {self.fn.name} returns {ret} but this value is {t}" + self.cast_hint(ret, t),
                       fix=self.cast_fix(s.e, ret, t))
        if self.arena_depth and self.carries_slice(t):
            self.d.err("E0420", s, "a slice cannot be returned from inside an arena block")

    def s_Break(self, s):
        self.loop_exit(s, "break")

    def s_Continue(self, s):
        self.loop_exit(s, "continue")

    def loop_exit(self, s, word):
        if self.loop_depth == 0:
            self.d.err("E0101", s, f"'{word}' outside a loop")
        elif self.par_stack and self.loop_depth == self.par_base:
            self.d.err("E0523", s, f"'{word}' cannot leave a 'par for' body")
