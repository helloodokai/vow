"""Typed AST -> one C translation unit (spec section 11)."""
from pathlib import Path
from . import ast as A
from .types import *
from .analysis import walk
from .cgen_expr import ExprGen, CPRIM, c_str

GEN_INPUTS = 100     # made-up inputs per function with an ensures, in vowc test


class CGen(ExprGen):
    def __init__(self, ck, release=False, test_mode=False, mutate=False, mcp=None, unchecked=False):
        self.ck, self.release, self.debug, self.test_mode = ck, release, not release, test_mode
        # contracts (requires, ensures, invariants) are checked in every build; --unchecked --release
        # turns them into optimiser assumptions instead
        self.contracts = not (release and unchecked)
        self.mcp = mcp              # vowc --mcp: {"tools": JSON, "name": server name, "fns": tool names}
        self.mutate, self.mut_on, self.mutants = mutate, False, []   # vowc test --strength
        self.reach_fns = []           # mutated functions, in order: each test run records which it entered
        self.cover = [] if test_mode and not mutate else None    # vowc test: (fn, kind, k) of each clause counted
        self.json_protos, self.json_defs = {}, {}      # to_json/from_json helpers, one per type
        self.classified = set()                         # unions a model classifies into: a label table each
        self.types = {}             # c name -> type, in first-use order
        self.fn_types = {}          # (params, ret) -> C name of its function pointer type
        self.fn_helpers = {}        # thunks and sort_by helpers, made on first use
        self.split_override = set()
        self.in_const = False
        self.tmpn = 0

    # ---------- types
    def mangle(self, t):
        if isinstance(t, Prim):
            return t.name
        if isinstance(t, ListT):
            return f"L_{self.mangle(t.elem)}"
        if isinstance(t, MapT):
            return f"M_{self.mangle(t.key)}_{self.mangle(t.val)}"
        return self.cty(t)

    def cty(self, t):
        if isinstance(t, FnT):
            # every function value is called the same way: the caller's arena, then whole values
            key = (t.params, t.ret)
            if key not in self.fn_types:
                ps = ", ".join(["VowArena *"] + [self.cty(p) for p in t.params])
                ret = self.cty(t.ret) if t.ret else "void"
                self.fn_types[key] = (f"VF_{len(self.fn_types) + 1}", f"{ret} (*{{}})({ps})")
            return self.fn_types[key][0]
        if isinstance(t, Prim):
            return CPRIM.get(t.name, "int64_t")
        if isinstance(t, ListT):
            self.cty(t.elem)
            return "VowList *"
        if isinstance(t, MapT):
            self.cty(t.key); self.cty(t.val)
            return "VowMap *"
        if isinstance(t, SliceT):
            n = f"VS_{self.mangle(t.elem)}"
        elif isinstance(t, ArrayT):
            n = f"VA_{t.n}_{self.mangle(t.elem)}"
        elif isinstance(t, StructT):
            n = f"S_{t.name}"
            if t.args:
                n += "__" + "_".join(self.mangle(a) for a in t.args)
        else:
            n = f"U_{t.name}"
        if n not in self.types:
            self.types[n] = t
            if isinstance(t, (SliceT, ArrayT)):
                self.cty(t.elem)
        return n

    def value_deps(self, t):
        if isinstance(t, ArrayT):
            return [self.cty(t.elem)] if is_aggregate(t.elem) else []
        if isinstance(t, StructT):
            return [self.cty(ft) for _, ft in self.ck.inst_fields(t) if is_aggregate(ft)]
        if isinstance(t, UnionT):
            return [self.cty(x) for _, tys in self.ck.unions[t.name] for x in tys if is_aggregate(x)]
        return []

    def type_defs(self):
        for name in list(self.ck.structs):
            if name not in self.ck.struct_tparams:
                self.cty(StructT(name))
        for name in list(self.ck.unions):
            self.cty(UnionT(name))
        self.cty(STR)
        self.cty(SliceT(F64))          # the runtime's vector functions (embed, cosine) use []f64
        defs = {}
        while len(defs) < len(self.types):
            for n, t in list(self.types.items()):
                if n in defs:
                    continue
                if isinstance(t, SliceT):
                    defs[n] = f"struct {n} {{ {self.cty(t.elem)} *ptr; int64_t len; }};"
                elif isinstance(t, ArrayT):
                    defs[n] = f"struct {n} {{ {self.cty(t.elem)} e[{t.n}]; }};"
                elif isinstance(t, StructT):
                    fs = " ".join(f"{self.cty(ft)} {fn};" for fn, ft in self.ck.inst_fields(t))
                    defs[n] = f"struct {n} {{ {fs or 'char _empty;'} }};"
                else:
                    parts = []
                    for vn, tys in self.ck.unions[t.name]:
                        if tys:
                            parts.append(f"struct {{ {' '.join(f'{self.cty(x)} f{i};' for i, x in enumerate(tys))} }} {vn};")
                    defs[n] = f"struct {n} {{ uint32_t tag; union {{ {' '.join(parts) or 'char _none;'} }} u; }};"
        out = [f"typedef struct {n} {n};" for n in self.types]
        out += [f"typedef {shape.format(n)};" for n, shape in self.fn_types.values()]
        out += [defs[n] for n, t in self.types.items() if isinstance(t, SliceT)]
        done, order = set(), []

        def visit(n):
            if n in done:
                return
            done.add(n)
            for d in self.value_deps(self.types[n]):
                visit(d)
            order.append(n)
        for n, t in self.types.items():
            if not isinstance(t, SliceT):
                visit(n)
        out += [defs[n] for n in order if not isinstance(self.types[n], SliceT)]
        return out

    # ---------- program
    def program(self):
        fns = [f for f in self.ck.fn_decls if not getattr(f, "extern", None)
               and not getattr(f, "tparams", None)]
        if self.test_mode:
            fns += self.ck.scenario_decls
        insts = [r["node"] for r in getattr(self.ck, "inst_order", [])]
        protos, bodies = [], []
        for f in self.ck.fn_decls:
            if getattr(f, "extern", None):
                ps = ", ".join(self.cty(t) for _, t, _ in f.sig.params) or "void"
                ret = self.cty(f.sig.ret) if f.sig.ret else "void"
                protos.append(f'extern {ret} v_{f.name}({ps}) __asm__(VOW_SYM("{f.name}"));')
        invs = list(self.ck.invariants.values()) if self.contracts else []
        for s in invs:
            protos.append(self.inv_signature(s) + ";")
        for f in fns:
            protos.append(self.signature(f) + ";")
        for f in insts:
            protos.append(self.signature(f) + ";")
        consts = []
        self.in_const = True
        for c in self.ck.const_decls:
            consts.append(f"#define v_{c.name} (({self.cty(c.ty)})({self.g(c.value)}))")
        self.in_const = False
        for s in invs:
            bodies.append(self.inv_function(s))
        for f in fns:
            bodies.append(self.function(f))
        for f in insts:
            bodies.append(self.function(f))
        self.one_fn = []
        # --mcp with a fn main that takes events: main is the one loop and tool calls reach it as "call" events
        self.mcp_loop = bool(self.mcp and not self.mcp.get("app") and not self.test_mode and "main" in self.ck.fns
                             and any("vow_next_event(" in b for b in bodies))
        main = self.test_main() if self.test_mode else self.real_main()
        main = self.one_fn + main
        labels, shots = self.label_tables(fns)
        head = ["/* generated by vowc - do not edit */", '#include "vow_rt.h"', ""]
        json = list(self.json_protos.values()) + [""] + list(self.json_defs.values())
        loop = ["#define VOW_MCP_LOOP 1"] if self.mcp_loop else []
        return "\n".join(head + self.type_defs() + loop + ['#include "vow_std.h"', ""] + protos + [""] + consts + [""] + json
                         + [""] + labels + [""] + list(self.fn_helpers.values()) + [""] + bodies + shots + main) + "\n"

    def label_tables(self, fns):
        """For each union a model classifies into: its labels and their notes, and a function that makes its worked
        examples by calling each `f(...) == Union.Label` example of a function that classifies into it (and uses
        nothing but Model): classify notes the text it would have sent instead of calling the model."""
        heads, bodies = [], []
        for u in sorted(self.classified):
            vs = [v for v, _ in self.ck.unions[u]]
            notes = self.ck.union_notes.get(u, {})
            names = ", ".join(f'"{c_str(v.encode())}"' for v in vs)
            descs = ", ".join(f'"{c_str(notes[v].encode())}"' if v in notes else "NULL" for v in vs)
            cases = []
            for f in fns:
                if u not in getattr(f.sig, "classifies", ()) or f.sig.uses - {"Alloc", "Model"}:
                    continue
                for c in f.examples:
                    x = c.e
                    if not (isinstance(x, A.Binary) and x.op == "=="):
                        continue
                    call, lab = (x.l, x.r) if isinstance(x.l, A.Call) else (x.r, x.l)
                    v = getattr(lab, "variant", None)
                    if not (isinstance(call, A.Call) and isinstance(call.fn, A.Name) and call.fn.id == f.name
                            and v and v[0] == u):
                        continue
                    self.fn_sig, self.lines, self.ind, self.tmpn = None, [], 1, 0
                    cases.append(f'    {{ VowShotCap cap = {{ "{c_str(u.encode())}", {{0}}, false }}; vow_shot_cap = &cap; '
                                 f'(void)({self.g(call)}); vow_shot_cap = NULL; vow_shot_add(&b, &cap, "{c_str(vs[v[1]].encode())}"); }}')
            shots = "NULL"
            if cases:
                shots = f"vow_shots_{u}"
                heads.append(f"static VS_u8 {shots}(void);")
                bodies += [f"static VS_u8 {shots}(void) {{",
                           "    static VS_u8 out; static int made; static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;",
                           "    static VowArena keep; VowArena *arena = &keep;",
                           "    pthread_mutex_lock(&mu);",
                           "    if (!made) {",
                           "        made = 1; keep = vow_arena_new();",
                           "        VowMB b = {0}; vmb_put(&b, \"\", 0);"] + ["    " + c for c in cases] + [
                           "        out = (VS_u8){ (uint8_t *)b.p, (int64_t)b.n };",
                           "    }",
                           "    pthread_mutex_unlock(&mu);",
                           "    return out;",
                           "}", ""]
            heads += [f"static const char *const vow_labelnames_{u}[] = {{ {names} }};",
                      f"static const char *const vow_labelnotes_{u}[] = {{ {descs} }};",
                      f'static const VowLabels vow_labels_{u} = {{ "{c_str(u.encode())}", {len(vs)}, vow_labelnames_{u}, '
                      f"vow_labelnotes_{u}, {shots} }};"]
        return heads, bodies

    def real_main(self):
        from .policy import sandbox_profile, sandbox_spec
        pol = getattr(self.ck, "policy", None)
        prof = sandbox_profile(pol.sandbox_effects()) if pol is not None else None
        sandbox = [] if prof is None else [f'    vow_sandbox("{c_str(prof.encode())}", "{c_str(sandbox_spec(pol.sandbox_effects()).encode())}");']
        if self.mcp and self.mcp.get("app"):
            app = self.mcp["app"]
            from .app import embedded
            from .page import PageReach
            page = getattr(self.ck, "page", None) or PageReach()
            sides = getattr(self.ck, "side_pages", [])
            files, icon = embedded(app)
            table = ",\n".join(f'    {{"{c_str(p.encode())}", (const unsigned char *)"{c_str(d)}", {len(d)}}}' for p, d in files)
            return ["typedef struct { const char *path; const unsigned char *data; unsigned long len; } VowAppFile;",
                    "const VowAppFile vow_app_files[] = {\n" + (table or "    {0, 0, 0}") + "\n};",
                    f"const unsigned long vow_app_nfiles = {len(files)};",
                    f'const unsigned char vow_app_icon[] = "{c_str(icon)}";',
                    f"const unsigned long vow_app_icon_len = {len(icon)};",
                    f'const char vow_app_js[] = "{c_str(app["js"].encode())}";',
                    f'const char vow_app_ui[] = "{c_str(app["ui"].encode())}";',
                    f'const char vow_app_chrome[] = "{c_str(app["chrome"].encode())}";',
                    f"const bool vow_app_debug = {'false' if self.release else 'true'};",
                    # page uses ...: the one host its CSP lets it connect to, and whether getUserMedia may have the microphone
                    f'const char vow_app_host[] = "{c_str(page.host.encode())}";',
                    f'const char vow_app_connect[] = "{c_str(page.connect_src().encode())}";',
                    f"const bool vow_app_mic = {str(page.mic).lower()};",
                    f"const bool vow_app_cam = {str(page.cam).lower()};",
                    f"const bool vow_app_screen = {str(page.screen).lower()};",
                    f"const bool vow_app_rtc = {str(page.rtc).lower()};",
                    # page "call.html" uses ...: each second page, with a script, a host, devices and functions of its own
                    f"const bool vow_app_side_mic = {str(any(p.mic for p in sides)).lower()};",
                    "typedef struct { const char *name, *js, *connect, *calls; bool mic, cam, screen, rtc; } VowAppPage;",
                    "const VowAppPage vow_app_pages[] = {\n" + ",\n".join(
                        [f'    {{"{c_str(p.name.encode())}", "{c_str(app["side_js"][p.name].encode())}", "{c_str(p.connect_src().encode())}", '
                         f'",{"".join(c + "," for c in p.calls)}", {", ".join(str(b).lower() for b in (p.mic, p.cam, p.screen, p.rtc))}}}'
                         for p in sides] + ["    {0}"]) + "\n};",
                    f"const unsigned long vow_app_npages = {len(sides)};",
                    f'const char vow_app_secrets[] = "{page.secrets_c()}";',
                    "static VS_u8 vow_mcp_tool_call(VowArena *arena, VS_u8 name, VS_u8 args) {",
                    "    return v_mcp_dispatch(arena, name.ptr, name.len, args.ptr, args.len);",
                    "}",
                    # with fn main, main is the app's one loop and page calls reach it as events
                    *(["static void vow_app_main_fn(void) { VowArena t_arena = vow_arena_new(); v_main(&t_arena); }"]
                      if "main" in self.ck.fns else []),
                    "int main(int argc, char **argv) {",
                    "    vow_argc = argc; vow_argv = argv; vow_args_ready();",
                    f'    return vow_app_start("{c_str(self.mcp["tools"].encode())}", "{c_str(app["title"].encode())}", vow_mcp_tool_call, '
                    f'{"vow_app_main_fn" if "main" in self.ck.fns else "NULL"});',
                    "}"]
        if self.mcp:
            tools, name = c_str(self.mcp["tools"].encode()), c_str(self.mcp["name"].encode())
            serve = (f'    return vow_mcp_serve_loop(&t_arena, "{tools}", "{name}", vow_mcp_tool_call, vow_mcp_main_fn);'
                     if self.mcp_loop else f'    return vow_mcp_serve(&t_arena, "{tools}", "{name}", vow_mcp_tool_call);')
            return ["static VS_u8 vow_mcp_tool_call(VowArena *arena, VS_u8 name, VS_u8 args) {",
                    "    return v_mcp_dispatch(arena, name.ptr, name.len, args.ptr, args.len);",
                    "}",
                    *(["static void vow_mcp_main_fn(void) { VowArena m_arena = vow_arena_new(); v_main(&m_arena); }"]
                      if self.mcp_loop else []),
                    "int main(int argc, char **argv) {",
                    "    vow_argc = argc; vow_argv = argv; vow_args_ready();"] + sandbox + [
                    "    VowArena t_arena = vow_arena_new();",
                    serve,
                    "}"]
        return ["int main(int argc, char **argv) {",
                "    vow_argc = argc; vow_argv = argv; vow_args_ready();"] + sandbox + [
                "    VowArena t_arena = vow_arena_new();",
                "    VowArena *arena = &t_arena;",
                "    v_main(arena);",
                "    vow_flush();",
                "    return 0;",
                "}"]

    def focused(self, file):
        """vowc test on one module of a program: only that file's tests and changes run."""
        focus = getattr(self.ck, "focus", None)
        return focus is None or Path(file).resolve() == focus

    def test_main(self):
        out = ["int main(int argc, char **argv) {",
               "    vow_argc = argc; vow_argv = argv; vow_args_ready();",
               "    VowArena t_arena = vow_arena_new();",
               "    VowArena *arena = &t_arena;",
               "    int fails = 0, total = 0, gfails = 0, gtotal = 0;",
               '    { const char *m = getenv("VOW_MUT"); if (m) vow_mut = atoi(m); }',
               "    VOW_COVER_OPEN",
               "    vow_child_entry(vow_one, arena);   /* on Windows, when this process is one example's child */",
               "    (void)arena;"]
        self.fn_sig, self.result_name, self.lines, self.ind = None, None, [], 1
        fns = [f for f in self.ck.fn_decls if not getattr(f, "extern", None)
               and not getattr(f, "tparams", None)]
        runs = []
        for f in fns + [r["node"] for r in getattr(self.ck, "inst_order", [])]:
            for c in [x for x in f.examples if self.focused(x.file)]:
                self.tmpn = 0
                label = c_str(f"{c.file}:{c.line}  {c.text}".encode())
                runs.append((label, " ".join(self.verdict(c.e, label, False)) + " _exit(ok ? 0 : 1);", False))
        for s in self.ck.scenario_decls:
            if not self.focused(s.file):
                continue
            runs.append((self.scenario_label(s), f"vow_sandbox_enter(dir); v_{s.name}(arena); _exit(0);", True))
        for f in fns:
            if self.generatable(f) and self.focused(f.file):
                label = c_str(f"{f.file}:{f.line}  {f.name}: {GEN_INPUTS} generated inputs".encode())
                runs.append((label, self.generated_run(f), None))
        # each run is one case of vow_one, done in a child process: a crash, a trap or a hang there is one
        # failed example, not the end of the run (fork where there is fork; Windows runs this program again)
        one = ["static void vow_one(int k, VowArena *arena, const char *dir) {", "    (void)arena; (void)dir;",
               "    switch (k) {"]
        g = 0
        for k, (label, child, sandbox) in enumerate(runs, 1):
            gen = sandbox is None
            g += gen
            src = 2 if gen else 1 if sandbox else 0      # example, scenario, generated inputs
            one.append(f"    case {k}: {{ vow_cover_src = {src}; vow_reach_k = {k}; {child} }} break;")
            cnt, fl = ("gtotal", "gfails") if gen else ("total", "fails")
            out += [f"    if (vow_run_on({k})) {{" if not gen else f"    if (vow_run_on({k}) && !vow_gen_skipped({g})) {{",
                    f"        fflush(stdout); {cnt}++;",
                    "        char dir[1024];" if sandbox else "",
                    "        vow_sandbox_dir(dir, sizeof dir);" if sandbox else "",
                    f"        int code = vow_child(vow_one, {k}, arena, {'dir' if sandbox else 'NULL'});",
                    "        vow_sandbox_remove(dir);" if sandbox else "",
                    f'        if (code == 0) printf("PASS %s\\n", "{label}");',
                    f'        else if (code == 3) printf("SLOW %s\\n", "{label}");' if gen else "",
                    (f'        else if (code != 2) {{ {fl}++; printf("WARN %s%s\\n", "{label}", code == 101 ? "  (trapped)" : '
                     f'"  (crashed: stack overflow or similar)"); }}' if gen else
                     f'        else if (code != 2) {{ {fl}++; printf("FAIL %s%s\\n", "{label}", code == 101 ? "  (trapped)" : ""); }}'),
                    f"        else {fl}++;",
                    "        if (vow_mut && (fails || gfails)) return 1;   /* --strength: one catch is enough */",
                    "    }"]
        self.one_fn = one + ["    }", "}", ""]
        out[out.index("    VOW_COVER_OPEN")] = f"    vow_cover_open({len(self.cover or [])}, {len(runs)}, {len(self.reach_fns)});"
        out += ["    vow_cover_write();",
                '    printf("%d of %d examples passed\\n", total - fails, total);',
                '    if (gtotal) printf("%d of %d functions held up on generated inputs\\n", gtotal - gfails, gtotal);',
                "    return fails || (vow_mut && gfails) ? 1 : 0;", "}"]
        return out

    def generatable(self, f):
        """Generated inputs check functions that state a property (ensures), touch nothing outside,
        and take only values that can be made up: numbers, bools, text, and slices or lists of those."""
        if f.name == "main" or not f.ensures or getattr(f, "scenario", None) or f.sig.uses - {"Alloc"}:
            return False
        return all(not mut and self.gen_kind(t) for _, t, mut in f.sig.params)

    def gen_kind(self, t):
        t = plain(t)
        if is_num(t) or t == BOOL or t == STR:
            return "value"
        if isinstance(t, (SliceT, ListT)) and (is_num(plain(t.elem)) or plain(t.elem) in (BOOL, STR)):
            return "seq"
        return None

    def gen_value(self, t):
        """C expression making one value of scalar type t."""
        t = plain(t)
        if t == STR:
            return "vow_gen_str(arena)"
        if t == BOOL:
            return "vow_gen_bool()"
        if is_float(t):
            return f"(({self.cty(t)})vow_gen_f64())"
        lo, hi = INT_RANGE[t.name]
        return f"(({self.cty(t)})vow_gen_i64({max(lo, -2_000_000)}LL, {min(hi, 2_000_000)}LL))"

    def generated_run(self, f):
        """C body of the child that calls f with GEN_INPUTS made-up inputs. Inputs that fail a requires are
        skipped; a broken ensures or any trap stops the child, which then shows the input that did it."""
        self.fn, self.fn_sig, self.tmpn = f, f.sig, 0
        decl, make, show, args = [], [], [], []
        b = "t_show"
        for (pn, t, _), info in zip(f.sig.params, f.sig.infos):
            cn = info.cname
            show.append(f'vow_sb_add(&{b}, (const uint8_t *)"{", " if show else ""}{pn}=", {len(pn) + (3 if show else 1)});')
            if self.gen_kind(t) == "value":
                if isinstance(plain(t), SliceT):        # text
                    decl.append(f"VS_u8 {cn}_s; const uint8_t *{cn}_ptr; int64_t {cn}_len;")
                    make.append(f"{cn}_s = {self.gen_value(t)}; {cn}_ptr = {cn}_s.ptr; {cn}_len = {cn}_s.len;")
                    show.append(f"vow_sb_add(&{b}, (const uint8_t *)\"\\\"\", 1); vow_sb_str(&{b}, {cn}_s); "
                                f"vow_sb_add(&{b}, (const uint8_t *)\"\\\"\", 1);")
                    args += [f"{cn}_ptr", f"{cn}_len"]
                else:
                    decl.append(f"{self.cty(t)} {cn};")
                    make.append(f"{cn} = {self.gen_value(t)};")
                    show.append(self.sb_add(b, t, cn))
                    args.append(cn)
                continue
            et = plain(t).elem
            ec = self.cty(et)
            decl.append(f"{ec} *{cn}_e; int64_t {cn}_n;")
            make.append(f"{cn}_n = vow_gen_len(); {cn}_e = ({ec} *)vow_arena_alloc(arena, {cn}_n + 1, sizeof({ec}), \"generated input\", 0); "
                        f"for (int64_t i = 0; i < {cn}_n; i++) {cn}_e[i] = {self.gen_value(et)};")
            el = f"{cn}_e[i]"
            show.append(f"vow_sb_add(&{b}, (const uint8_t *)\"[\", 1); for (int64_t i = 0; i < {cn}_n; i++) {{ "
                        f"if (i) vow_sb_add(&{b}, (const uint8_t *)\", \", 2); "
                        + (f"vow_sb_add(&{b}, (const uint8_t *)\"\\\"\", 1); vow_sb_str(&{b}, {el}); vow_sb_add(&{b}, (const uint8_t *)\"\\\"\", 1); "
                           if plain(et) == STR else self.sb_add(b, et, el) + " ")
                        + f"}} vow_sb_add(&{b}, (const uint8_t *)\"]\", 1);")
            if isinstance(plain(t), ListT):
                decl.append(f"VowList *{cn};")
                make.append(f"{cn} = vow_list_from(arena, {cn}_e, {cn}_n, sizeof({ec}), \"generated input\", 0);")
                args.append(cn)
            else:
                decl.append(f"const {ec} *{cn}_ptr; int64_t {cn}_len;")
                make.append(f"{cn}_ptr = {cn}_e; {cn}_len = {cn}_n;")
                args += [f"{cn}_ptr", f"{cn}_len"]
        guards = " ".join(f"if (!({self.g(c.e)})) continue;" for c in f.requires)
        name = getattr(f.sig, "cname", None) or f"v_{f.sig.name}"
        call = f"{name}({', '.join((['arena'] if 'Alloc' in f.sig.uses else []) + args)})"
        self.fn, self.fn_sig = None, None
        fname = c_str(f.name.encode())
        return (f"vow_alarm(5, vow_gen_slow); atexit(vow_gen_report); {' '.join(decl)} "
                f"for (int k = 0; k < {GEN_INPUTS}; k++) {{ vow_gen_seed((uint64_t)k); {' '.join(make)} {guards} "
                f'VowSB {b} = vow_sb_new(); vow_sb_add(&{b}, (const uint8_t *)"{fname}(", {len(f.name) + 1}); '
                f"{' '.join(show)} vow_sb_add(&{b}, (const uint8_t *)\")\", 2); "
                f"vow_gen_input = (const char *){b}.p; (void){call}; vow_gen_input = NULL; }} _exit(0);")

    def scenario_label(self, s):
        return c_str(f'{s.file}:{s.line}  "{s.scenario}"'.encode())

    def verdict(self, e, label, report):
        """C statements setting `ok` to the bool e. A failing `left == right` on numbers, bools or text
        prints FAIL label (got left) and exits 2; any other failure does too when report is set.
        Each side is evaluated once, so a check like `withdraw(a, 5) == Done` changes state once."""
        if isinstance(e, A.Binary) and e.op == "==" and (plain(e.l.ty) in (STR, BOOL) or is_num(e.l.ty)):
            t, a, b, sb = plain(e.l.ty), self.tmp(), self.tmp(), self.tmp()
            if t == STR:     # quoted and escaped, so a newline in the text stays on the FAIL line
                shown = f"VS_u8 g = vow_json_quote(arena, {a}, {self.loc(e)});"
            else:
                shown = (f"VowSB {sb} = vow_sb_new(); {self.sb_add(sb, t, a)} "
                         f"VS_u8 g = vow_sb_finish(&{sb}, arena, {self.loc(e)});")
            return [f"{self.cty(t)} {a} = {self.g(e.l)};", f"{self.cty(t)} {b} = {self.g(e.r)};",
                    f"bool ok = {self.equal(t, a, b)};",
                    f"if (!ok) {{ {shown} "
                    f'printf("FAIL %s  (got %.*s)\\n", "{label}", (int)g.len, (const char *)g.ptr); fflush(stdout); _exit(2); }}']
        lt = e.l.ty if isinstance(e, A.Binary) else None
        if (isinstance(e, A.Binary) and e.op == "==" and isinstance(lt, UnionT) and self.ck.unions.get(lt.name)
                and not any(tys for _, tys in self.ck.unions[lt.name])):     # a label: say which one came back
            a, b = self.tmp(), self.tmp()
            names = ", ".join(f'"{c_str(v.encode())}"' for v, _ in self.ck.unions[lt.name])
            return [f"U_{lt.name} {a} = {self.g(e.l)};", f"U_{lt.name} {b} = {self.g(e.r)};",
                    f"bool ok = {a}.tag == {b}.tag;",
                    f"if (!ok) {{ static const char *const nm[] = {{ {names} }}; "
                    f'printf("FAIL %s  (got {lt.name}.%s)\\n", "{label}", nm[{a}.tag]); fflush(stdout); _exit(2); }}']
        out = [f"bool ok = {self.g(e)};"]
        if report:
            out.append(f'if (!ok) {{ printf("FAIL %s\\n", "{label}"); fflush(stdout); _exit(2); }}')
        return out

    def s_Check(self, s):
        sc = self.fn
        label = c_str(f'{sc.file}:{s.line}  "{sc.scenario}": check {s.text}'.encode())
        self.emit("{")
        for line in self.verdict(s.e, label, True):
            self.emit("    " + line)
        self.emit("}")

    def signature(self, f):
        sig = f.sig
        name = getattr(sig, "cname", None) or f"v_{sig.name}"
        ret = self.cty(sig.ret) if sig.ret else "void"
        ps = []
        if "Alloc" in sig.uses:
            ps.append("VowArena *restrict arena")
        for pn, t, mut in sig.params:
            cn = f"v_{pn}"
            if isinstance(t, SliceT):
                et = self.cty(t.elem)
                ps.append(f"{'' if mut else 'const '}{et} *restrict {cn}_ptr, int64_t {cn}_len")
            elif mut:
                ps.append(f"{self.cty(t)} *restrict {cn}")
            else:
                ps.append(f"{self.cty(t)} {cn}")
        return f"static {ret} {name}({', '.join(ps) or 'void'})"

    # ---------- struct invariants (debug builds)
    def inv_signature(self, s):
        return f"static void vow_inv_{s.name}({self.cty(StructT(s.name))} s, const char *vf_, int vl_)"

    def inv_function(self, s):
        """Checks every invariant of struct s on value s; vf_/vl_ say where the check happened.
        `busy` stops an invariant that calls a function taking the same struct from recursing."""
        self.fn, self.fn_sig, self.tmpn, self.result_name = None, None, 0, None
        out = [self.inv_signature(s) + " {", "    static bool busy;", "    if (busy) return;", "    busy = true;"]
        out += [f"    {self.cty(info.ty)} {info.cname} = s.{fname}; (void){info.cname};" for fname, info in s.inv_fields]
        for k, c in enumerate(s.invariants, 1):
            out.append(f'    if (!{self.g(c.e)}) vow_invariant_fail({k}, "{s.name}", "{c_str(c.file.encode())}", {c.line}, vf_, vl_);')
        return "\n".join(out + ["    busy = false;", "}", ""])

    def has_inv(self, t):
        return self.contracts and isinstance(t, StructT) and not t.args and t.name in self.ck.invariants

    def inv_check(self, t, value, file, line):
        return f'vow_inv_{t.name}({value}, "{c_str(str(file).encode())}", {line});'

    def mut_inv_params(self):
        """(C value, type) of each mut struct parameter whose invariants must hold when the function ends."""
        return [(f"(*{info.cname})", t) for (pn, t, mut), info in zip(self.fn_sig.params, self.fn_sig.infos)
                if mut and self.has_inv(t)]

    def exit_checked(self):
        return self.contracts and (self.fn.ensures or self.has_inv(self.fn_sig.ret) or self.mut_inv_params())

    # ---------- functions
    def emit(self, s):
        self.lines.append("    " * self.ind + s)

    def function(self, f):
        self.fn, self.fn_sig, self.tmpn, self.parn = f, f.sig, 0, 0
        self.lines, self.ind, self.lifted = [], 1, []
        self.arena_marks, self.loop_marks, self.result_name = [], [], None
        for (pn, t, mut), info in zip(f.sig.params, f.sig.infos):
            if self.has_inv(t):
                self.emit(self.inv_check(t, f"(*{info.cname})" if mut else info.cname, f.file, f.line))
        for k, c in enumerate(f.requires, 1):
            if self.mcp and f.name in self.mcp["fns"]:
                # an MCP tool's input comes from outside: always checked, and a failure is the call's error
                why = c_str(f"{f.name} needs {c.text}".encode())
                self.emit(f'if (!{self.g(c.e)}) vow_panic("{why}", "{c_str(c.file.encode())}", {c.line});')
            elif self.contracts:
                self.emit(self.cover_hit(f.name, "requires", k)
                          + f'if (!{self.g(c.e)}) vow_contract_fail("requires", {k}, "{f.name}", "{c_str(c.file.encode())}", {c.line});')
            else:
                self.emit(f"VOW_ASSUME({self.g(c.e)});")
        if self.contracts:
            olds = [n for c in f.ensures for n in walk(c.e) if isinstance(n, A.Call) and getattr(n, "kind", None) == "old"]
            for k, n in enumerate(olds):
                n.old_name = f"old_{k}"
                self.emit(f"{self.cty(n.ty)} old_{k} = {self.g(n.args[0])};")
        self.mut_on = self.mutate and f.name != "main" and not getattr(f, "scenario", None) and bool(f.examples or f.ensures) \
            and self.focused(f.file)
        if self.mut_on:
            if f.name not in self.reach_fns:
                self.reach_fns.append(f.name)
            self.emit(f"vow_reach_hit({self.reach_fns.index(f.name)});")
        for s in f.body.stmts:
            self.stmt(s)
        self.mut_on = False
        if not f.sig.ret and self.exit_checked():
            self.ensures_checks(None, f)
        body = self.lines
        return "\n".join(self.lifted + [self.signature(f) + " {"] + body + ["}", ""])

    def cover_hit(self, fn, kind, k):
        """vowc test: count each time a clause is checked, so the test record can say which ones tests reached."""
        if self.cover is None:
            return ""
        key = (fn, kind, k)
        if key not in self.cover:
            self.cover.append(key)
        return f"vow_cover_hit({self.cover.index(key)}); "

    def ensures_checks(self, result, at):
        """Checks as the function ends, at node `at`: invariants of mut parameters and the result, then ensures."""
        if not self.contracts:
            return
        mut_on, self.mut_on = self.mut_on, False      # the contract itself is never changed
        self.ensures_checks_(result, at)
        self.mut_on = mut_on

    def ensures_checks_(self, result, at):
        for v, t in self.mut_inv_params():
            self.emit(self.inv_check(t, v, at.file, at.line))
        if result is not None and self.has_inv(self.fn_sig.ret):
            self.emit(self.inv_check(self.fn_sig.ret, result, at.file, at.line))
        saved = self.result_name
        self.result_name = result
        for k, c in enumerate(self.fn.ensures, 1):
            self.emit(self.cover_hit(self.fn.name, "ensures", k)
                      + f'if (!{self.g(c.e)}) vow_contract_fail("ensures", {k}, "{self.fn.name}", "{c_str(c.file.encode())}", {c.line});')
        self.result_name = saved

    def block(self, b):
        self.ind += 1
        for s in b.stmts:
            self.stmt(s)
        self.ind -= 1

    def stmt(self, s):
        getattr(self, "s_" + type(s).__name__)(s)

    def s_Block(self, s):
        self.emit("{")
        self.block(s)
        self.emit("}")

    def s_ExprStmt(self, s):
        self.emit(self.g(s.e) + ";")

    def s_Let(self, s):
        self.emit(f"{self.cty(s.var.ty)} {s.var.cname} = {self.g(s.init)};")

    def s_Assign(self, s):
        t = s.target.ty
        if s.op == "=" and self.self_append(s):          # s = f"{s}...": append in place (vow_str_grow)
            tgt = self.g(s.target)
            b, out = self.fstring_sb(s.value.parts[1:])
            self.emit("{ " + " ".join(out) + f" {tgt} = vow_str_grow_sb(arena, {tgt}, &{b}, {self.loc(s)}); }}")
            return
        if s.op == "=":
            self.emit(f"{self.g(s.target)} = {self.g(s.value)};")
            return
        if getattr(s, "concat", False):
            tgt, v = self.g(s.target), self.tmp()
            self.emit(f"{{ VS_u8 {v} = {self.g(s.value)}; {tgt} = vow_str_grow(arena, {tgt}, {v}.ptr, {v}.len, {self.loc(s)}); }}")
            return
        op = s.op[0]
        if is_int(t) and (op == "/" or self.debug):
            p = self.tmp()
            self.emit(f"{{ {self.cty(t)} *{p} = &{self.g(s.target)}; *{p} = {self.arith(op, '*' + p, self.g(s.value), t, s)}; }}")
        else:
            self.emit(f"{self.g(s.target)} {s.op} {self.g(s.value)};")

    def self_append(self, s):
        """s = f"{s}...": a text variable given an f-string that starts with the variable itself, unformatted."""
        v = s.value
        if not (isinstance(s.target, A.Name) and plain(s.target.ty) == STR and isinstance(v, A.FString) and v.parts):
            return False
        first = v.parts[0]
        if isinstance(first, bytes) or first[1] is not None or first[2] is not None or not isinstance(first[0], A.Name):
            return False
        return self.g(first[0]) == self.g(s.target)

    def s_If(self, s, prefix="if"):
        self.emit(f"{prefix} ({self.g(s.cond)}) {{")
        self.block(s.then)
        if isinstance(s.els, A.If):
            self.lines.append("    " * self.ind + "} else")
            self.s_If(s.els)
            return
        if s.els is not None:
            self.emit("} else {")
            self.block(s.els)
        self.emit("}")

    def loop(self, head, body, pre=None):
        self.emit(head)
        self.loop_marks.append(len(self.arena_marks))
        self.ind += 1
        for p in pre or []:
            self.emit(p)
        self.ind -= 1
        self.block(body)
        self.loop_marks.pop()
        self.emit("}")

    def s_While(self, s):
        self.loop(f"while ({self.g(s.cond)}) {{", s.body)

    def s_For(self, s):
        info = s.info
        if s.iter is None:
            ct, end = self.cty(info.ty), self.tmp()
            self.loop(f"for ({ct} {info.cname} = {self.g(s.lo)}, {end} = {self.g(s.hi)}; {info.cname} < {end}; {info.cname}++) {{", s.body)
            return
        k, it = self.tmp(), s.iter.ty
        if isinstance(it, MapT):
            M, j = self.tmp(), self.tmp()
            kt = self.cty(it.key)
            kc = "*(const VS_u8 *)" if plain(it.key) == STR else f"({kt})*(const int64_t *)"
            self.emit("{")
            self.ind += 1
            self.emit(f"VowMap *{M} = {self.g(s.iter)};")
            self.loop(f"for (int64_t {j} = 0; {j} < {M}->n; {j}++) {{", s.body,
                      [f"if (!{M}->alive[{j}]) continue;",
                       f"const {kt} {info.cname} = {kc}VOW_MAP_KEY({M}, {j});",
                       # the map's one-entry lookup cache (a hint: every lookup checks the key) points at this
                       # entry, so m.get(k) in the body finds it with no hashing
                       f"{M}->last = {j};"])
            self.ind -= 1
            self.emit("}")
            return
        if isinstance(it, (ListT, MapT)):
            L, n = self.tmp(), self.tmp()
            self.emit("{")
            self.ind += 1
            self.emit(f"VowList *{L} = {self.g(s.iter)};" if isinstance(it, ListT)
                      else f"VowList *{L} = vow_map_keylist({self.g(s.iter)});")
            et = self.cty(it.elem if isinstance(it, ListT) else it.key)
            self.loop(f"for (int64_t {k} = 0, {n} = {L}->len; {k} < {n} && {k} < {L}->len; {k}++) {{", s.body,
                      [f"const {et} {info.cname} = (({et} *){L}->ptr)[{k}];"])
            self.ind -= 1
            self.emit("}")
            return
        et = self.cty(it.elem)
        if isinstance(it, ArrayT):
            a = self.tmp()
            self.emit("{")
            self.ind += 1
            self.emit(f"const {self.cty(it)} {a} = {self.g(s.iter)};")
            self.loop(f"for (int64_t {k} = 0; {k} < {it.n}; {k}++) {{", s.body, [f"const {et} {info.cname} = {a}.e[{k}];"])
            self.ind -= 1
            self.emit("}")
            return
        if self.simple(s.iter):
            p, l = self.ptr_len(s.iter)
            self.loop(f"for (int64_t {k} = 0; {k} < {l}; {k}++) {{", s.body, [f"const {et} {info.cname} = {p}[{k}];"])
            return
        a = self.tmp()
        self.emit("{")
        self.ind += 1
        self.emit(f"const {self.cty(it)} {a} = {self.g(s.iter)};")
        self.loop(f"for (int64_t {k} = 0; {k} < {a}.len; {k}++) {{", s.body, [f"const {et} {info.cname} = {a}.ptr[{k}];"])
        self.ind -= 1
        self.emit("}")

    def s_ArenaB(self, s):
        m = self.tmp()
        self.emit("{")
        self.ind += 1
        self.emit(f"VowMark {m} = vow_arena_mark(arena);")
        self.arena_marks.append(m)
        self.ind -= 1
        self.block(s.body)
        self.ind += 1
        self.arena_marks.pop()
        self.emit(f"vow_arena_reset(arena, {m});")
        self.ind -= 1
        self.emit("}")

    def resets(self, down_to=0):
        for m in reversed(self.arena_marks[down_to:]):
            self.emit(f"vow_arena_reset(arena, {m});")

    def s_Return(self, s):
        if s.e is None:
            if self.exit_checked():
                self.ensures_checks(None, s)
            self.resets()
            self.emit("return;")
            return
        if self.exit_checked() or self.arena_marks:
            t = self.tmp()
            self.emit(f"{{ {self.cty(self.fn.sig.ret)} {t} = {self.g(s.e)};")
            self.ind += 1
            self.ensures_checks(t, s)
            self.resets()
            self.emit(f"return {t}; }}")
            self.ind -= 1
        else:
            self.emit(f"return {self.g(s.e)};")

    def s_Break(self, s):
        self.resets(self.loop_marks[-1] if self.loop_marks else 0)
        self.emit("break;")

    def s_Continue(self, s):
        self.resets(self.loop_marks[-1] if self.loop_marks else 0)
        self.emit("continue;")

    def s_Match(self, s):
        m = self.tmp()
        u = s.subject.ty.name
        variants = self.ck.unions[u]
        self.emit("{")
        self.ind += 1
        self.emit(f"const U_{u} {m} = {self.g(s.subject)};")
        arms = [a for a in s.arms if a.idx is not None] + [a for a in s.arms if a.idx is None]
        has_default = any(a.idx is None for a in arms)
        for i, a in enumerate(arms):
            last = i == len(arms) - 1
            kw = "if" if i == 0 else "} else if"
            if a.idx is None or (last and not has_default):
                head = "{" if i == 0 else "} else {"
            else:
                head = f"{kw} ({m}.tag == {a.idx}) {{"
            self.emit(head)
            self.ind += 1
            if a.idx is not None:
                vname, tys = variants[a.idx]
                for k, info in enumerate(a.bind_infos):
                    self.emit(f"const {self.cty(info.ty)} {info.cname} = {m}.u.{vname}.f{k};")
            self.ind -= 1
            self.block(a.body)
        self.emit("}")
        self.ind -= 1
        self.emit("}")

    # ---------- par for (spec 11.5)
    def s_ParFor(self, s):
        self.parn += 1
        name = f"p_{self.fn.name}_{self.parn}"
        inside = {s.info.uid}
        for n in walk(s.body):
            if isinstance(n, A.Let) and getattr(n, "var", None):
                inside.add(n.var.uid)
            elif isinstance(n, A.For) and getattr(n, "info", None):
                inside.add(n.info.uid)
            elif isinstance(n, A.Arm):
                inside.update(b.uid for b in getattr(n, "bind_infos", []))
        caps, seen = [], set()
        for n in walk(s.body):
            if isinstance(n, A.Name) and getattr(n, "var", None) and n.var.uid not in inside and n.var.uid not in seen:
                seen.add(n.var.uid)
                caps.append(n.var)
        fields, inits, decls = ["int64_t lo, hi, nchunks;"], [], []
        for info in caps:
            cn, t = info.cname, info.ty
            if isinstance(t, SliceT):
                et = self.cty(t.elem)
                q = "" if info.writable else "const "
                fields += [f"{q}{et} *{cn}_ptr;", f"int64_t {cn}_len;"]
                if self.is_split(info):
                    inits += [f".{cn}_ptr = {cn}_ptr", f".{cn}_len = {cn}_len"]
                else:
                    inits += [f".{cn}_ptr = {cn}.ptr", f".{cn}_len = {cn}.len"]
                decls += [f"{q}{et} *restrict {cn}_ptr = c->{cn}_ptr;", f"const int64_t {cn}_len = c->{cn}_len;"]
            elif info.by_ptr:
                fields.append(f"{self.cty(t)} *{cn};")
                inits.append(f".{cn} = {cn}")
                decls.append(f"{self.cty(t)} *restrict {cn} = c->{cn};")
            else:
                fields.append(f"{self.cty(t)} {cn};")
                inits.append(f".{cn} = {cn}")
                decls.append(f"const {self.cty(t)} {cn} = c->{cn};")
        # lifted function, generated with its own line buffer
        saved = (self.lines, self.ind, self.arena_marks, self.loop_marks, set(self.split_override))
        self.lines, self.ind, self.arena_marks, self.loop_marks = [], 1, [], []
        self.split_override |= {i.uid for i in caps if isinstance(i.ty, SliceT)}
        self.emit(f"{name}_ctx *c = ({name}_ctx *)vc;")
        self.emit("int64_t a, b;")
        self.emit("vow_split(c->lo, c->hi, c->nchunks, (int64_t)chunk, &a, &b);")
        for d in decls:
            self.emit(d)
        ct = self.cty(s.info.ty)
        self.loop(f"for ({ct} {s.info.cname} = ({ct})a; {s.info.cname} < ({ct})b; {s.info.cname}++) {{", s.body)
        lifted = ([f"typedef struct {{ {' '.join(fields)} }} {name}_ctx;",
                   f"static void {name}(void *vc, size_t chunk) {{"] + self.lines + ["}", ""])
        self.lines, self.ind, self.arena_marks, self.loop_marks, self.split_override = saved
        self.lifted.extend(lifted)
        lo, hi, c = self.tmp(), self.tmp(), self.tmp()
        self.emit("{")
        self.ind += 1
        self.emit(f"int64_t {lo} = (int64_t)({self.g(s.lo)}), {hi} = (int64_t)({self.g(s.hi)});")
        init = ", ".join([f".lo = {lo}", f".hi = {hi}", f".nchunks = vow_nchunks({lo}, {hi})"] + inits)
        self.emit(f"{name}_ctx {c} = {{{init}}};")
        self.emit(f"vow_par_run(&{c}, (size_t){c}.nchunks, {name});")
        self.ind -= 1
        self.emit("}")
