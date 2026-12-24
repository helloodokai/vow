"""Habits from other languages, and the Vow way to write each one.

An agent that has written a lot of Python, JavaScript, Rust or Go reaches for len(xs), str(n) or s.length first.
A plain "unknown function" (or a near-miss suggestion such as int -> print) costs it a round trip, so these
tables name the Vow way and, where the rewrite is mechanical, carry the fix that `vowc fix` applies.
"""
from . import ast as A


def src(e):
    """Source text for a simple expression (a name, a field chain or a literal); None for anything else."""
    if isinstance(e, A.Name):
        return e.id
    if isinstance(e, A.Field):
        b = src(e.base)
        return f"{b}.{e.name}" if b else None
    if isinstance(e, A.Int) and not e.suffix:
        return str(e.val)
    if isinstance(e, A.Str):
        v = e.val.decode("utf-8", "replace") if isinstance(e.val, bytes) else e.val
        if isinstance(v, str) and not any(c in v for c in '"\\\n{}'):
            return f'"{v}"'
    return None


# a library function from another language: name -> (what to write, rewrite of the call from its argument texts)
CALLS = {
    "len": ("lengths are a field: write x.len", lambda a: len(a) == 1 and f"{a[0]}.len"),
    "length": ("lengths are a field: write x.len", lambda a: len(a) == 1 and f"{a[0]}.len"),
    "range": ("count with a range: for i in 0..n { ... } (or a..b)",
              lambda a: (len(a) == 1 and f"0..{a[0]}") or (len(a) == 2 and f"{a[0]}..{a[1]}")),
    "str": ("make text with an f-string: f\"{x}\"", lambda a: len(a) == 1 and f'f"{{{a[0]}}}"'),
    "string": ("make text with an f-string: f\"{x}\"", lambda a: len(a) == 1 and f'f"{{{a[0]}}}"'),
    "to_string": ("make text with an f-string: f\"{x}\"", lambda a: len(a) == 1 and f'f"{{{a[0]}}}"'),
    "String": ("make text with an f-string: f\"{x}\"", lambda a: len(a) == 1 and f'f"{{{a[0]}}}"'),
    "int": ("read a number with parse_i64(s, default); is_i64(s) says whether it is one",
            lambda a: len(a) == 1 and f"parse_i64({a[0]}, 0)"),
    "parseInt": ("read a number with parse_i64(s, default); is_i64(s) says whether it is one",
                 lambda a: len(a) == 1 and f"parse_i64({a[0]}, 0)"),
    "atoi": ("read a number with parse_i64(s, default); is_i64(s) says whether it is one",
             lambda a: len(a) == 1 and f"parse_i64({a[0]}, 0)"),
    "float": ("read a number with parse_f64(s, default); to turn an integer into a float, write n as f64",
              lambda a: len(a) == 1 and f"parse_f64({a[0]}, 0.0)"),
    "parseFloat": ("read a number with parse_f64(s, default)", lambda a: len(a) == 1 and f"parse_f64({a[0]}, 0.0)"),
    "input": ("read a line of input with stdin_line() (\"\" at the end of input)", lambda a: not a and "stdin_line()"),
    "readline": ("read a line of input with stdin_line() (\"\" at the end of input)", lambda a: not a and "stdin_line()"),
    "read_line": ("read a line of input with stdin_line() (\"\" at the end of input)", lambda a: not a and "stdin_line()"),
    "printf": ("print with println(f\"...\"); f-strings format values, {x:.2} for 2 decimals", None),
    "puts": ("print with println(text)", lambda a: len(a) == 1 and f"println({a[0]})"),
    "append": ("add to a list with xs.push(v) (xs must be a var)", lambda a: len(a) == 2 and f"{a[0]}.push({a[1]})"),
    "sorted": ("sort in place: var ys = copy(xs); ys.sort();", None),
    "sum": ("add them up in a loop: var t = 0; for x in xs { t += x; }", None),
    "round": ("round with floor(x + 0.5), then cast: floor(x + 0.5) as i64", None),
    "assert": ("state it in the header with requires or ensures; inside a body, if not ok { panic(\"why\"); }", None),
    "type": ("types are known when the program compiles; match on a union to tell its variants apart", None),
    "typeof": ("types are known when the program compiles; match on a union to tell its variants apart", None),
}

# a name from another language
NAMES = {
    "null": ("Vow has no null: use a union for a value that may be missing, get_or on maps, or a try_ function with a default", None),
    "nil": ("Vow has no null: use a union for a value that may be missing, get_or on maps, or a try_ function with a default", None),
    "None": ("Vow has no null: use a union for a value that may be missing, get_or on maps, or a try_ function with a default", None),
    "undefined": ("Vow has no null: use a union for a value that may be missing, get_or on maps, or a try_ function with a default", None),
    "NULL": ("Vow has no null; a C pointer that is null is 0 as ptr", None),
    "True": ("write true", "true"),
    "False": ("write false", "false"),
    "TRUE": ("write true", "true"),
    "FALSE": ("write false", "false"),
    "self": ("Vow has no methods with self: write a function that takes the struct, fn area(s: Shape) -> f64", None),
    "this": ("Vow has no methods with this: write a function that takes the struct, fn area(s: Shape) -> f64", None),
}

# a method from another language, called on a value: name -> (what to write, the Vow name or None)
METHODS = {
    "length": ("lengths are a field: .len without ()", ".len"),
    "size": ("lengths are a field: .len without ()", ".len"),
    "count": ("lengths are a field: .len without ()", ".len"),
    "append": ("add to a list with .push(v)", "push"),
    "add": ("add to a list with .push(v)", "push"),
    "push_back": ("add to a list with .push(v)", "push"),
    "upper": ("write .to_upper()", "to_upper"),
    "toUpperCase": ("write .to_upper()", "to_upper"),
    "uppercase": ("write .to_upper()", "to_upper"),
    "lower": ("write .to_lower()", "to_lower"),
    "toLowerCase": ("write .to_lower()", "to_lower"),
    "lowercase": ("write .to_lower()", "to_lower"),
    "strip": ("write .trim()", "trim"),
    "trim_space": ("write .trim()", "trim"),
    "indexOf": ("write .find(x), -1 if absent", "find"),
    "index": ("write .find(x), -1 if absent", "find"),
    "startsWith": ("write .starts_with(x)", "starts_with"),
    "startswith": ("write .starts_with(x)", "starts_with"),
    "endsWith": ("write .ends_with(x)", "ends_with"),
    "endswith": ("write .ends_with(x)", "ends_with"),
    "includes": ("write .contains(x)", "contains"),
    "toString": ("make text with an f-string: f\"{x}\"", None),
    "to_string": ("make text with an f-string: f\"{x}\"", None),
    "toFixed": ("format with an f-string: f\"{x:.2}\" for 2 decimals", None),
}

# a field from another language
FIELDS = {"length": "len", "size": "len", "count": "len", "Length": "len"}
