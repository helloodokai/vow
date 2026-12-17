"""Hold the docs to the compiler: every Vow snippet in README.md, AGENTS.md, CLAUDE.md, the spec and docs/*.html
may only call library functions that exist (or functions it, or its page, defines), may only name effects that
exist, and may only use Vow syntax; every diagnostic code the docs mention must exist. Whole programs on the docs
pages (<pre class="vow" data-file=...>) are compiled and tested by tests/run.py.

    python3 tools/doc_check.py     one line per problem; exit 1 if there is any (tests/run.py runs it)

A page that shows wrong code on purpose (errors.html, the mistakes lists) is checked for names, not syntax."""
import html as H, re, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT))
from vowc.stdlib import STD, STRUCTS                    # noqa: E402
from vowc.check_expr import BUILTINS, LIST_FNS          # noqa: E402
from vowc.lexer import KEYWORDS                         # noqa: E402
from vowc.types import EFFECTS                          # noqa: E402
from vowc.errors_docs import BY_CODE                    # noqa: E402

MARKDOWN = ("README.md", "AGENTS.md", "CLAUDE.md", "vow-language-spec.md")
WRONG_ON_PURPOSE = {"docs/errors.html"}                 # shows the code each diagnostic is about
SPECIAL = {"old", "keep", "len", "map", "list", "sizeof"}   # forms the checker reads itself
SHELL = re.compile(r"^\s*(\$|vowc|vow |sh |cd |brew|sudo|git |curl|pip|python|npm|export |#|\.\/)")


def md_blocks(path):
    """(line, code) of each fenced block that holds Vow: tagged vow, or untagged and Vow-looking."""
    lines = path.read_text(encoding="utf-8").splitlines()
    i = 0
    while i < len(lines):
        m = re.match(r"^\s*```(\w*)\s*$", lines[i])
        if m:
            j = i + 1
            while j < len(lines) and not re.match(r"^\s*```\s*$", lines[j]):
                j += 1
            code = "\n".join(lines[i + 1:j])
            if m.group(1) == "vow" or (not m.group(1) and looks_like_vow(code)):
                yield i + 2, code
            i = j
        i += 1


def looks_like_vow(code):
    real = [l for l in code.splitlines() if l.strip() and not l.strip().startswith("//")]
    if not real or SHELL.match(real[0]):
        return False
    return bool(re.search(r"\b(fn|let|var)\b|;\s*(//.*)?$", code, re.M))


def html_blocks(path):
    """(line, code, whole) of each <pre class="vow">; whole when it is a complete file (data-file)."""
    text = path.read_text(encoding="utf-8")
    for m in re.finditer(r'<pre class="vow"([^>]*)>(.*?)</pre>', text, re.S):
        body = re.sub(r'<span class="codelabel">.*?</span>', "", m.group(2), flags=re.S)
        yield text[:m.start()].count("\n") + 1, H.unescape(re.sub(r"<[^>]+>", "", body)), "data-file" in m.group(1)


def strip(code):
    """The code without comments and string contents, so words in them are not read as calls."""
    code = re.sub(r"//[^\n]*", "", code)
    return re.sub(r'"(?:\\.|[^"\\\n])*"', '""', code)


def defined(code):
    """Names a snippet (or its page) defines: functions, types, union variants, constants, bindings."""
    c = strip(code)
    names = set(re.findall(r"\bfn\s+([A-Za-z_]\w*)", c)) | set(re.findall(r"\b(?:struct|union|type|const)\s+([A-Za-z_]\w*)", c))
    names |= set(re.findall(r"\b(?:let|var)\s+([A-Za-z_]\w*)", c))
    for params in re.findall(r"\bfn\s+\w+\s*(?:<[^>]*>)?\(([^)]*)\)", c):    # parameters (some are functions)
        names |= set(re.findall(r"(?:mut\s+)?([A-Za-z_]\w*)\s*:", params))
    for line in re.findall(r"//\s*defined elsewhere:\s*([^\n]*)", code):     # a snippet's stated placeholders
        names |= set(re.findall(r"[A-Za-z_]\w*", line))
    for body in re.findall(r"\bunion\s+\w+(?:\[[^\]]*\])?\s*\{([^}]*)\}", c):
        names |= set(re.findall(r"([A-Za-z_]\w*)\s*(?:\(|,|$)", body, re.M))
    return names


KNOWN = set(STD) | set(BUILTINS) | set(LIST_FNS) | set(STRUCTS) | KEYWORDS | SPECIAL | set(EFFECTS)


def snippet_problems(code, local, syntax=True):
    """Each problem in one snippet: (line offset, message)."""
    out = []
    c = strip(code)
    for k, line in enumerate(c.splitlines()):
        for m in re.finditer(r"(?<![\w.])([a-z_][a-z0-9_]*)\s*\(", line):
            n = m.group(1)
            if n not in KNOWN and n not in local:
                out.append((k, f"calls {n}(), which is not a library function and is not defined here"))
        for m in re.finditer(r"\buses\s+([^{;]+)", line):
            for e in re.findall(r"\b([A-Z][A-Za-z]*)\b(?:\*)?", re.sub(r"\([^)]*\)", "", m.group(1))):
                if e not in EFFECTS and e not in local:
                    out.append((k, f"names the effect {e}, which does not exist"))
        if syntax:
            for bad, say in (("&&", "and"), ("||", "or"), ("++", "+= 1")):
                if bad in line:
                    out.append((k, f"'{bad}' is not Vow syntax: write '{say}'"))
            if re.search(r"(?<![!=<>\w)\]])!\s*[A-Za-z_(]", line):
                out.append((k, "'!x' is not Vow syntax: write 'not x'"))
    return out


def problems(root=ROOT):
    """(file, line, message) for every problem in the docs."""
    found = []
    docs = [(name, list(md_blocks(root / name))) for name in MARKDOWN if (root / name).exists()]
    docs += [(f"docs/{p.name}", [(l, c) for l, c, _ in html_blocks(p)]) for p in sorted((root / "docs").glob("*.html"))]
    for name, blocks in docs:
        local = set().union(*(defined(c) for _, c in blocks)) if blocks else set()
        for line, code in blocks:
            for k, msg in snippet_problems(code, local, syntax=name not in WRONG_ON_PURPOSE):
                found.append((name, line + k, msg))
    for name in MARKDOWN:
        p = root / name
        fences = [k for k, l in enumerate(p.read_text(encoding="utf-8").splitlines(), 1)
                  if l.strip().startswith("```")] if p.exists() else []
        if len(fences) % 2:
            found.append((name, fences[-1], f"has {len(fences)} code fences, an odd number: one block is never "
                                            "opened or closed, so the rest of the file shows code as text"))
    for name in [*MARKDOWN, *(f"docs/{p.name}" for p in (root / "docs").glob("*.html"))]:
        p = root / name
        if not p.exists():
            continue
        for k, line in enumerate(p.read_text(encoding="utf-8").splitlines(), 1):
            for code in re.findall(r"\b([EW]\d{4})\b", re.sub(r"[EW]\d{4}\s*[–-]\s*[EW]\d{4}", "", line)):
                if code not in BY_CODE:
                    found.append((name, k, f"mentions {code}, which is not a diagnostic vowc has"))
    return found


if __name__ == "__main__":
    bad = problems()
    for f, l, m in bad:
        print(f"{f}:{l}: {m}")
    sys.exit(1 if bad else 0)
