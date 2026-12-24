from dataclasses import dataclass

KEYWORDS = set("""fn struct union const let var mut if else while for in par arena match
return break continue uses requires ensures example and or not true false as
try extern import pub type""".split())

OPS = sorted("""+ - * / % & | ^ ~ << >> == != < <= > >= = += -= *= /= -> => .. . , : ; ( ) [ ] { } _""".split(),
             key=len, reverse=True)

INT_SUFFIXES = ("i32", "i64", "u8", "u32", "u64")
FLOAT_SUFFIXES = ("f32", "f64")
ESC = {"n": 10, "t": 9, "r": 13, "\\": 92, '"': 34, "'": 39, "0": 0}


def escape(s, i):
    """The escape starting at s[i] (a backslash): (its bytes, the index after it, an error or None).
    \\n \\t \\r \\\\ \\" \\' \\0, \\xHH for one byte, and \\uHHHH for a code point as UTF-8 (a surrogate pair
    \\uD83D\\uDE00, as JSON writes them, is one code point)."""
    e = s[i + 1] if i + 1 < len(s) else ""
    if e in ESC and e:
        return bytes([ESC[e]]), i + 2, None
    if e == "x":
        try:
            return bytes([int(s[i + 2:i + 4], 16)]), i + 4, None
        except ValueError:
            return b"", i + 2, "bad \\x escape: write \\x and two hex digits, like \\x41"
    if e == "u":
        def hex4(k):
            h = s[k:k + 4]
            return int(h, 16) if len(h) == 4 and all(c in "0123456789abcdefABCDEF" for c in h) else None
        cp = hex4(i + 2)
        if cp is None:
            return b"", i + 2, "bad \\u escape: write \\u and four hex digits, like \\u00e9"
        end = i + 6
        if 0xD800 <= cp < 0xDC00 and s.startswith("\\u", end) and hex4(end + 2) is not None \
                and 0xDC00 <= hex4(end + 2) < 0xE000:
            cp, end = 0x10000 + ((cp - 0xD800) << 10) + (hex4(end + 2) - 0xDC00), end + 6
        if 0xD800 <= cp < 0xE000:
            return b"", end, "\\u escape names half of a surrogate pair; write both halves, like \\uD83D\\uDE00"
        return chr(cp).encode("utf-8"), end, None
    return b"", i + 2, f"unknown escape '\\{e}'"


def unescape_braces(inner):
    """The text in an f-string's {} as Vow reads it. Written with bare quotes it is taken as it is; written
    escaped all through, as other languages put an expression in a string (no bare quote, only \\"), one level of
    escaping comes off: \\" is a quote and \\\\ a backslash, so {f(\\"a\\")} means {f("a")}."""
    bare = any(c == '"' and (k == 0 or inner[k - 1] != "\\") for k, c in enumerate(inner))
    if bare or '\\"' not in inner:
        return inner
    out, k = [], 0
    while k < len(inner):
        if inner[k] == "\\" and k + 1 < len(inner) and inner[k + 1] in '"\\':
            out.append(inner[k + 1]); k += 2
        else:
            out.append(inner[k]); k += 1
    return "".join(out)


def skip_quoted(s, i):
    """Inside an f-string's {}: the index just after the text literal starting at s[i]. It starts with a quote,
    or with \\" when the whole f-string's braces are written escaped, like f"{s.replace(\\",\\", \\";\\")}"."""
    n = len(s)
    if s.startswith('\\"', i):
        j = i + 2
        while j < n and not s.startswith('\\"', j) and s[j] != "\n":
            j += 4 if s.startswith('\\\\\\"', j) else 2 if s.startswith("\\\\", j) else 1
        return min(j + 2, n)
    j = i + 1
    while j < n and s[j] not in '"\n':
        j += 2 if s[j] == "\\" else 1
    return min(j + 1, n)


@dataclass
class Tok:
    kind: str        # id kw int float str char op eof
    text: str
    val: object
    file: str
    line: int
    col: int
    pos: int
    end: int
    suffix: str = None


def lex(src, file, diags):
    toks, i, n, line, ls = [], 0, len(src), 1, 0

    def tok(kind, start, val=None, suffix=None):
        toks.append(Tok(kind, src[start:i], val, file, line, start - ls + 1, start, i, suffix))

    while i < n:
        c = src[i]
        if c == "\n":
            i += 1; line += 1; ls = i; continue
        if c in " \t\r":
            i += 1; continue
        if src.startswith("//", i):
            while i < n and src[i] != "\n":
                i += 1
            continue
        start = i
        if c == "f" and i + 1 < n and src[i + 1] == '"':
            # f-string: keep the raw text; the parser splits literal parts and {expressions}
            i += 2
            depth = 0
            while i < n:
                ch = src[i]
                if ch == "\\" and depth == 0:
                    i += 2
                    continue
                if depth == 0 and src.startswith("{{", i) or depth == 0 and src.startswith("}}", i):
                    i += 2
                    continue
                if ch == "{":
                    depth += 1
                elif ch == "}" and depth > 0:
                    depth -= 1
                elif ch == '"' and depth == 0:
                    break
                elif depth > 0 and (ch == '"' or src.startswith('\\"', i)):
                    i = skip_quoted(src, i)
                    continue
                i += 1
            if i >= n or src[i] != '"':
                diags.err("E0002", (file, line, start - ls + 1), "unterminated f-string")
                tok("fstr", start, src[start + 2:i])
            else:
                i += 1
                tok("fstr", start, src[start + 2:i - 1])
            k = src.rfind("\n", start, i)
            if k >= 0:
                line += src.count("\n", start, i); ls = k + 1
            continue
        if c.isalpha() or (c == "_" and i + 1 < n and (src[i + 1].isalnum() or src[i + 1] == "_")):
            while i < n and (src[i].isalnum() or src[i] == "_"):
                i += 1
            w = src[start:i]
            tok("kw" if w in KEYWORDS else "id", start, w)
            continue
        if c.isdigit():
            is_float, base = False, 10
            if src.startswith(("0x", "0X"), i):
                base, i = 16, i + 2
                while i < n and (src[i] in "0123456789abcdefABCDEF_"):
                    i += 1
            elif src.startswith(("0b", "0B"), i):
                base, i = 2, i + 2
                while i < n and src[i] in "01_":
                    i += 1
            else:
                while i < n and (src[i].isdigit() or src[i] == "_"):
                    i += 1
                if i + 1 < n and src[i] == "." and src[i + 1].isdigit():
                    is_float = True; i += 1
                    while i < n and (src[i].isdigit() or src[i] == "_"):
                        i += 1
                if i < n and src[i] in "eE":
                    j = i + 1
                    if j < n and src[j] in "+-":
                        j += 1
                    if j < n and src[j].isdigit():
                        is_float, i = True, j
                        while i < n and src[i].isdigit():
                            i += 1
            body = src[start:i].replace("_", "")
            suffix = None
            for s in INT_SUFFIXES + FLOAT_SUFFIXES:
                if src.startswith(s, i) and not (i + len(s) < n and (src[i + len(s)].isalnum() or src[i + len(s)] == "_")):
                    suffix = s; i += len(s); break
            if suffix in FLOAT_SUFFIXES and base == 10:
                is_float = True
            elif suffix in FLOAT_SUFFIXES:
                diags.err("E0003", (file, line, start - ls + 1), "float suffix on a hex or binary literal")
            try:
                if is_float:
                    if suffix in INT_SUFFIXES:
                        diags.err("E0003", (file, line, start - ls + 1), "integer suffix on a float literal")
                    tok("float", start, float(body), suffix)
                else:
                    v = int(body[2:] if base != 10 else body, base)
                    tok("int", start, v, suffix)
            except ValueError:
                diags.err("E0003", (file, line, start - ls + 1), f"bad number literal '{src[start:i]}'")
                tok("int", start, 0)
            continue
        if c in "\"'":
            q, i, out = c, i + 1, bytearray()
            while i < n and src[i] != q and (q == '"' or src[i] != "\n"):
                if src[i] == "\\" and i + 1 < n:
                    b, j, err = escape(src, i)
                    if err:
                        diags.err("E0004", (file, line, i - ls + 1), err)
                    out.extend(b); i = j
                else:
                    out.extend(src[i].encode("utf-8")); i += 1
            if i >= n or src[i] != q:
                diags.err("E0002", (file, line, start - ls + 1), "unterminated string or character literal")
            else:
                i += 1
            if q == '"':
                tok("str", start, bytes(out))
                k = src.rfind("\n", start, i)
                if k >= 0:
                    line += src.count("\n", start, i); ls = k + 1
            elif len(out) == 1:
                tok("char", start, out[0])
            else:            # a note ('they say the answer was wrong'): only a union variant takes one
                tok("note", start, bytes(out))
            continue
        bad = next((b for b in ("&&", "||") if src.startswith(b, i)), None)
        if bad:
            word = "and" if bad == "&&" else "or"
            pad = (" " if i and not src[i - 1].isspace() else "") + word + ("" if src[i + 2:i + 3].isspace() else " ")
            diags.err("E0001", (file, line, i - ls + 1), f"'{bad}' is not Vow syntax: write '{word}'",
                      {"kind": "rename", "old": bad, "new": pad})
            i += 2; tok("kw", start, word); continue
        if c == "!" and not src.startswith("!=", i):
            pad = (" " if i and (src[i - 1].isalnum() or src[i - 1] in "_)") else "") + "not "
            diags.err("E0001", (file, line, i - ls + 1), "'!' is not Vow syntax: write 'not x'",
                      {"kind": "rename", "old": "!", "new": pad})
            i += 1; tok("kw", start, "not"); continue
        for op in OPS:
            if src.startswith(op, i):
                i += len(op); tok("op", start, op); break
        else:
            if c == "#":                 # a comment from Python or shell: say so, then read it as one
                diags.err("E0001", (file, line, i - ls + 1), "'#' does not start a comment in Vow: write //",
                          {"kind": "rename", "old": "#", "new": "//"})
                while i < n and src[i] != "\n":
                    i += 1
                continue
            if c == "?":
                diags.err("E0001", (file, line, i - ls + 1),
                          "'?' is not Vow syntax: there is no null or optional type (use a union, has() and get_or(), "
                          "or a try_ function with a default) and no 'c ? a : b' (write if c { a } else { b })")
                i += 1
                continue
            diags.err("E0001", (file, line, i - ls + 1), f"unexpected character '{c}'")
            i += 1
    toks.append(Tok("eof", "", None, file, line, i - ls + 1, i, i))
    return toks
