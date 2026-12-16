from dataclasses import dataclass

KEYWORDS = set("""fn struct union const let var mut if else while for in par arena match
return break continue uses requires ensures example and or not true false as
try extern import pub type""".split())

OPS = sorted("""+ - * / % & | ^ ~ << >> == != < <= > >= = += -= *= /= -> => .. . , : ; ( ) [ ] { } _""".split(),
             key=len, reverse=True)

INT_SUFFIXES = ("i32", "i64", "u8", "u32", "u64")
FLOAT_SUFFIXES = ("f32", "f64")
ESC = {"n": 10, "t": 9, "r": 13, "\\": 92, '"': 34, "'": 39, "0": 0}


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
                elif ch == '"':
                    if depth == 0:
                        break
                    j = i + 1
                    while j < n and src[j] not in '"\n':
                        j += 2 if src[j] == "\\" else 1
                    i = j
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
                    e = src[i + 1]
                    if e in ESC:
                        out.append(ESC[e]); i += 2
                    elif e == "x" and i + 3 < n:
                        try:
                            out.append(int(src[i + 2:i + 4], 16)); i += 4
                        except ValueError:
                            diags.err("E0004", (file, line, i - ls + 1), "bad \\x escape"); i += 2
                    else:
                        diags.err("E0004", (file, line, i - ls + 1), f"unknown escape '\\{e}'"); i += 2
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
            diags.err("E0001", (file, line, i - ls + 1), f"unexpected character '{c}'")
            i += 1
    toks.append(Tok("eof", "", None, file, line, i - ls + 1, i, i))
    return toks
