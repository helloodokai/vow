from dataclasses import dataclass, replace


@dataclass(frozen=True)
class Prim:
    name: str
    alias: str = ""       # set for a named type such as `type UserId = i64;`

    def __str__(self):
        return self.alias or self.name


@dataclass(frozen=True)
class SliceT:
    elem: object
    alias: str = ""       # set for a named text type such as `type Email = str;`

    def __str__(self):
        return self.alias or ("str" if self.elem == U8 else f"[]{self.elem}")


@dataclass(frozen=True)
class ArrayT:
    n: int
    elem: object

    def __str__(self):
        return f"[{self.n}]{self.elem}"


@dataclass(frozen=True)
class StructT:
    name: str
    args: tuple = ()      # type arguments when the struct is generic

    def __str__(self):
        return self.name if not self.args else f"{self.name}[{', '.join(str(a) for a in self.args)}]"


@dataclass(frozen=True)
class UnionT:
    name: str

    def __str__(self):
        return self.name


@dataclass(frozen=True)
class ListT:
    elem: object

    def __str__(self):
        return f"List[{self.elem}]"


@dataclass(frozen=True)
class MapT:
    key: object
    val: object

    def __str__(self):
        return f"Map[{self.key}, {self.val}]"


@dataclass(frozen=True)
class FnT:              # a function value's type: fn(Item, Item) -> bool uses Db(read)
    params: tuple
    ret: object         # None when it returns nothing
    uses: frozenset     # its effects, Alloc aside: any function value may allocate

    def __str__(self):
        return (f"fn({', '.join(str(p) for p in self.params)})" + (f" -> {self.ret}" if self.ret else "")
                + (f" uses {', '.join(sorted(self.uses))}" if self.uses else ""))


@dataclass(frozen=True)
class TypeRef:          # a union's name used as a prefix: Shape.Circle
    ty: object

    def __str__(self):
        return f"type {self.ty}"


@dataclass(frozen=True)
class TypeVar:          # a generic parameter: T in fn first<T>(...)
    name: str

    def __str__(self):
        return self.name


def subst(t, env):
    """Replace TypeVars in t using env (name -> concrete type)."""
    if isinstance(t, TypeVar):
        return env.get(t.name, t)
    if isinstance(t, SliceT):
        return SliceT(subst(t.elem, env))
    if isinstance(t, ArrayT):
        return ArrayT(t.n, subst(t.elem, env))
    if isinstance(t, ListT):
        return ListT(subst(t.elem, env))
    if isinstance(t, MapT):
        return MapT(subst(t.key, env), subst(t.val, env))
    if isinstance(t, StructT) and t.args:
        return StructT(t.name, tuple(subst(a, env) for a in t.args))
    if isinstance(t, TypeRef):
        return TypeRef(subst(t.ty, env))
    if isinstance(t, FnT):
        return FnT(tuple(subst(p, env) for p in t.params), t.ret and subst(t.ret, env), t.uses)
    return t


def has_tvar(t):
    if isinstance(t, TypeVar):
        return True
    if isinstance(t, (SliceT, ArrayT, ListT)):
        return has_tvar(t.elem)
    if isinstance(t, MapT):
        return has_tvar(t.key) or has_tvar(t.val)
    if isinstance(t, StructT):
        return any(has_tvar(a) for a in t.args)
    if isinstance(t, TypeRef):
        return has_tvar(t.ty)
    if isinstance(t, FnT):
        return any(has_tvar(p) for p in t.params) or (t.ret is not None and has_tvar(t.ret))
    return False


def mangle(t):
    """A short safe name for a type, for C identifiers."""
    if isinstance(t, Prim):
        return t.alias or t.name
    if isinstance(t, SliceT):
        return t.alias or "s" + mangle(t.elem)
    if isinstance(t, ArrayT):
        return f"a{t.n}_" + mangle(t.elem)
    if isinstance(t, ListT):
        return "l" + mangle(t.elem)
    if isinstance(t, MapT):
        return "m" + mangle(t.key) + mangle(t.val)
    if isinstance(t, (StructT, UnionT)):
        return t.name + ("".join("$" + mangle(a) for a in t.args) if getattr(t, "args", ()) else "")
    if isinstance(t, TypeVar):
        return t.name
    if isinstance(t, TypeRef):
        return "r" + mangle(t.ty)
    if isinstance(t, FnT):
        return "f" + "".join(mangle(p) for p in t.params) + "_" + (mangle(t.ret) if t.ret else "v")
    return "x"


def unify(param, arg, env):
    """First-order unification: bind TypeVars in param to match arg.

    Returns None on success (env updated in place) or a message string
    describing the conflict.
    """
    if isinstance(param, TypeVar):
        if param.name in env:
            return None if same(env[param.name], arg) else \
                f"'{param.name}' is {env[param.name]} here but {arg} there"
        env[param.name] = arg
        return None
    if isinstance(param, SliceT) and isinstance(arg, SliceT):
        return unify(param.elem, arg.elem, env)
    if isinstance(param, ArrayT) and isinstance(arg, ArrayT):
        return None if param.n == arg.n else unify(param.elem, arg.elem, env)
    if isinstance(param, ListT) and isinstance(arg, ListT):
        return unify(param.elem, arg.elem, env)
    if isinstance(param, MapT) and isinstance(arg, MapT):
        return unify(param.key, arg.key, env) or unify(param.val, arg.val, env)
    if isinstance(param, StructT) and isinstance(arg, StructT) and param.name == arg.name:
        if len(param.args) != len(arg.args):
            return f"{param} does not match {arg}"
        for p, a in zip(param.args, arg.args):
            m = unify(p, a, env)
            if m:
                return m
        return None
    if isinstance(param, FnT) and isinstance(arg, FnT):
        if len(param.params) != len(arg.params) or (param.ret is None) != (arg.ret is None):
            return f"{arg} does not match {param}"
        for p, a in zip(param.params + ((param.ret,) if param.ret else ()), arg.params + ((arg.ret,) if arg.ret else ())):
            m = unify(p, a, env)
            if m:
                return m
        extra = sorted(u for u in arg.uses if not satisfies(u, param.uses))
        return f"{arg} uses {', '.join(extra)}, which {param} does not allow" if extra else None
    if param == ERR or arg == ERR:
        return None
    return None if param == arg else f"{param} does not match {arg}"


def fits(got, want):
    """May a function of type got be used where want is expected? Same parameters and result, and every
    effect it has is one want allows (Fs(read) fits a type that says Fs)."""
    return (isinstance(got, FnT) and isinstance(want, FnT) and got.params == want.params and got.ret == want.ret
            and all(satisfies(u, want.uses) for u in got.uses))


VOID, BOOL, ERR = Prim("void"), Prim("bool"), Prim("<error>")
I32, I64, U8, U32, U64, F32, F64 = (Prim(n) for n in ("i32", "i64", "u8", "u32", "u64", "f32", "f64"))
PTR = Prim("ptr")
PRIMS = {p.name: p for p in (BOOL, I32, I64, U8, U32, U64, F32, F64, PTR)}
INTS = {"i32", "i64", "u8", "u32", "u64"}
FLOATS = {"f32", "f64"}
STR = SliceT(U8)
EFFECTS = ("Io", "Fs", "Net", "Proc", "Env", "Alloc", "Clock", "Rand", "Par", "Ffi", "Ui", "Db", "Model", "Secret", "Mcp", "Camera", "Clipboard", "Notify", "Open", "Calendar", "Reminders", "Contacts", "Screen", "Control", "Schedule", "Overlay", "Pick", "Speech", "Microphone", "Location", "Photos", "Presence")
PAGE_EFFECTS = ("WebRTC",)     # what only an app's page may use: page uses WebRTC, and allow WebRTC in vow.policy

def eff_base(e):
    b = e.split("(", 1)[0]
    return b[:-1] if b.endswith("*") else b

def eff_args(e):
    return tuple(e[e.index("(") + 1:-1].split(",")) if "(" in e else None

FS_MODES = ("read", "write")
SCOPE_MODES = {"Fs": FS_MODES, "Db": FS_MODES, "Net": FS_MODES, "Clipboard": FS_MODES, "Calendar": FS_MODES, "Reminders": FS_MODES, "Contacts": FS_MODES, "Schedule": FS_MODES,
               "Screen": (), "Control": ()}     # Screen and Control are scoped to named apps


def scope_parts(e):
    """Scoped effects: modes (read/write, both if none named) and scopes. Fs scopes are "folders" or args,
    Db scopes are "tables", Net scopes are hosts with an optional path (api.x.com/v1). No scope means anywhere.
    Library calls require 'X*...': any scope, which the runtime then enforces."""
    allm = SCOPE_MODES[eff_base(e)]
    args = eff_args(e) or ()
    modes = {a for a in args if a in allm} or set(allm)
    if eff_base(e) == "Net" and "write" in modes:
        modes.add("read")       # Net(write) may send, and reading comes with it; Net(read) is GET and HEAD only
    return modes, {a for a in args if a not in allm}


fs_parts = scope_parts


def covers(base, d, r):
    """Does declared scope d include required scope r? Folders and URL paths include what is below them."""
    if d == r:
        return True
    if base in ("Db", "Clipboard", "Calendar", "Reminders", "Contacts", "Schedule", "Screen", "Control"):
        return False
    if base == "Fs":
        if not (d.startswith('"') and r.startswith('"')):
            return False
        d, r = d[1:-1].removeprefix("./"), r[1:-1].removeprefix("./")
        if d in ("", "."):
            return not r.startswith(("/", ".."))
    return r.startswith(d.rstrip("/") + "/")


def scoped_satisfies(required, declared):
    base = eff_base(required)
    if required == base + "*":
        return any(eff_base(d) == base for d in declared)
    any_scope = required.startswith(base + "*")
    r_modes, r_scopes = scope_parts(required)
    for d in declared:
        if eff_base(d) != base:
            continue
        d_modes, d_scopes = scope_parts(d)
        if not r_modes <= d_modes:
            continue
        if not d_scopes or any_scope or (r_scopes and all(any(covers(base, x, y) for x in d_scopes) for y in r_scopes)):
            return True
    return False


def satisfies(required, declared):
    """True if the declared effect set covers this requirement.

    Forms: 'Fs' unrestricted, 'Fs(read)' parameterised, 'Fs*' any form.
    A parameterised requirement is met by the unrestricted declaration or by
    a declaration whose argument set is a superset. 'X*' is met by any 'X'.
    """
    if eff_base(required) in SCOPE_MODES:
        return scoped_satisfies(required, declared)
    if required in declared:
        return True
    if eff_base(required) == "Env" and any(eff_base(d) == "Proc" for d in declared):
        return True     # env() needed Proc before Env existed; Proc still covers it
    b = eff_base(required)
    if required == b + "*":
        return any(eff_base(d) == b for d in declared)
    if required == b:
        return False
    a = eff_args(required)
    for d in declared:
        if eff_base(d) != b:
            continue
        da = eff_args(d)
        if da is None or set(a) <= set(da):
            return True
    return False

INT_RANGE = {"i32": (-(2 ** 31), 2 ** 31 - 1), "i64": (-(2 ** 63), 2 ** 63 - 1), "u8": (0, 255),
             "u32": (0, 2 ** 32 - 1), "u64": (0, 2 ** 64 - 1)}


def is_int(t):
    return isinstance(t, Prim) and t.name in INTS


def is_float(t):
    return isinstance(t, Prim) and t.name in FLOATS


def is_num(t):
    return is_int(t) or is_float(t)


def is_signed(t):
    return is_int(t) and t.name.startswith("i")


def plain(t):
    """The type underneath a named type: UserId -> i64, Email -> str. Other types are their own."""
    if isinstance(t, (Prim, SliceT)) and t.alias:
        return replace(t, alias="")
    return t


def same(a, b):
    return a == b or a == ERR or b == ERR


def is_aggregate(t):
    return isinstance(t, (SliceT, ArrayT, StructT, UnionT))


def is_handle(t):
    return isinstance(t, (ListT, MapT))


class VarInfo:
    _uid = 0

    def __init__(self, name, ty, kind, node, cname):
        VarInfo._uid += 1
        self.uid = VarInfo._uid
        self.name, self.ty, self.kind, self.node, self.cname = name, ty, kind, node, cname
        self.mut = False            # mut parameter
        self.writable = False       # slice elements may be written
        self.arena_depth = 0
        self.par_level = 0
        self.split = False          # slice passed as _ptr/_len pair
        self.by_ptr = False         # mut aggregate parameter passed by pointer

    @property
    def immutable(self):
        return self.kind in ("let", "param", "loop", "bind")


class FnSig:
    def __init__(self, name, params, ret, uses, decl):
        self.name, self.params, self.ret, self.uses, self.decl = name, params, ret, uses, decl
        self.infos = []             # VarInfo per parameter, filled by the checker
