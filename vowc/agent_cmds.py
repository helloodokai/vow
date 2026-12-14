"""Agent-facing commands: `vowc doc` (every library function, one per line) and
`vowc new NAME` (a ready-to-build project folder)."""
import os
import sys

from .stdlib import STD

BUILTINS = [
    ("make(T, n: i64) -> []T", "Alloc", "zeroed slice in the arena"),
    ("list(T) -> List[T]", "Alloc", "empty growable list"),
    ("list_of(xs: []T) -> List[T]", "Alloc", "list copied from a slice"),
    ("map(K, V) -> Map[K, V]", "Alloc", "empty insertion-ordered map; K is an integer type or str"),
    ("xs.push(v) / xs.pop() -> T / xs.last() -> T", "", "list end operations (xs must be var or mut)"),
    ("xs.insert(i, v) / xs.remove_at(i) -> T / xs.clear()", "", "list edits"),
    ("xs.extend(ys) / xs.sort() / xs.to_slice() -> []T", "", "sort works on numbers and str"),
    ("m.set(k, v) / m.get(k) -> V / m.get_or(k, d) -> V", "", "get stops the program on a missing key"),
    ("m.has(k) -> bool / m.remove(k) -> bool / m.clear()", "", ""),
    ("m.keys() -> List[K] / m.values() -> List[V]", "Alloc", "insertion order"),
    ("x.len", "", "length of a slice, str, list or map"),
    ("copy(mut dst: []T, src: []T) / fill(mut dst: []T, v: T)", "", ""),
    ("print(x) / println(x) / println()", "Io", "x: str, bool or integer; use f-strings for anything else"),
    ("print_f64(x: f64, digits: i64)", "Io", ""),
    ("write_bytes(s: []u8)", "Io", "raw bytes to stdout"),
    ("arg_count() -> i64 / arg_i64(k) -> i64", "Io", "command-line arguments (arg(k) gives text)"),
    ("now_ns() -> i64", "Clock", "monotonic nanoseconds"),
    ("rand_u64() -> u64 / rand_seed(s: u64)", "Rand", ""),
    ("sqrt sin cos exp log floor ceil fabs (f64) -> f64", "", ""),
    ("min(a, b) / max(a, b) / abs(a) / fma(a, b, c)", "", "both arguments the same numeric type"),
    ("wrap_add / wrap_sub / wrap_mul (a, b)", "", "integer arithmetic that wraps instead of stopping"),
    ("panic(msg: str)", "", "stop with exit code 101"),
]


def doc(filter_word=None):
    rows = []
    for sig, eff, note in BUILTINS:
        rows.append((sig, eff, note))
    for name, (params, ret, effs, _c) in STD.items():
        sig = f"{name}({', '.join(str(p) for p in params)})" + (f" -> {ret}" if ret is not None else "")
        rows.append((sig, ", ".join(sorted(effs)), ""))
    for sig, eff, note in rows:
        line = f"{sig:58} uses {eff or '-':12} {note}".rstrip()
        if not filter_word or filter_word in line:
            print(line)
    return 0


MAIN = '''// {name}: replace this with what the program does, in one line.
// Build:  vow run main.vow        Test the examples:  vow test main.vow

fn greeting(who: str) -> str
  uses Alloc
  requires who.len > 0
  example greeting("Ada") == "Hello, Ada!"
{{
    return f"Hello, {{who}}!";
}}

fn main() uses Io, Alloc {{
    let who = if_empty(arg(1), "world");
    println(greeting(who));
}}

fn if_empty(s: str, d: str) -> str {{
    if s.len == 0 {{ return d; }}
    return s;
}}
'''


def new(name):
    if os.path.exists(name):
        print(f"{name} already exists", file=sys.stderr)
        return 1
    os.makedirs(name)
    with open(os.path.join(name, "main.vow"), "w") as f:
        f.write(MAIN.format(name=os.path.basename(name)))
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    guide = os.path.join(here, "CLAUDE.md")
    if os.path.exists(guide):
        with open(guide) as src, open(os.path.join(name, "CLAUDE.md"), "w") as dst:
            dst.write(src.read())
    print(f"created {name}/main.vow and {name}/CLAUDE.md")
    return 0
