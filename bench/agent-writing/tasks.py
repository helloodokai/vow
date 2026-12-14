"""20 small, realistic programs. Each reads all of standard input and prints to standard output.
A Python reference makes the expected output; the first two inputs are shown to the model,
the rest are hidden and only used for scoring."""
import json, re
from collections import Counter, OrderedDict
from datetime import date, timedelta

T = []


def task(name, spec, inputs):
    def wrap(ref):
        T.append({"name": name, "spec": spec, "inputs": inputs, "ref": ref})
        return ref
    return wrap


@task("wordfreq", "Print the 3 most common words, lower-cased, as `word count`, one per line. Words are runs of "
      "letters a-z (case-insensitive); everything else separates words. Ties: alphabetical. Fewer than 3 distinct "
      "words: print what there is.",
      ["the cat and the hat\nThe end", "b a b a c", "Hello, hello! HELLO? world.", "", "x y z w", "a-b a_b A.B"])
def wordfreq(s):
    c = Counter(re.findall(r"[a-z]+", s.lower()))
    return "".join(f"{w} {n}\n" for w, n in sorted(c.items(), key=lambda x: (-x[1], x[0]))[:3])


@task("csvsum", "Input is CSV with a header line `name,pence`. Print each name once, alphabetically, with the total "
      "pence as pounds to 2 decimals: `name £X.YY`. Skip blank lines.",
      ["name,pence\nann,150\nbob,5\nann,1000\n", "name,pence\nz,1\n", "name,pence\n\nc,99\nc,1\na,0\n",
       "name,pence\nann,123456\n", "name,pence\nb,7\na,70\nb,700\n"])
def csvsum(s):
    tot = {}
    for line in s.splitlines()[1:]:
        if not line.strip(): continue
        n, p = line.split(",")
        tot[n] = tot.get(n, 0) + int(p)
    return "".join(f"{n} £{v // 100}.{v % 100:02d}\n" for n, v in sorted(tot.items()))


@task("roman", "Each line holds an integer from 1 to 3999. Print its Roman numeral, one per line.",
      ["1\n4\n9", "3999\n2024", "14\n40\n90\n400", "1994\n58\n3", "3888\n500\n1000"])
def roman(s):
    vals = [(1000, "M"), (900, "CM"), (500, "D"), (400, "CD"), (100, "C"), (90, "XC"), (50, "L"), (40, "XL"),
            (10, "X"), (9, "IX"), (5, "V"), (4, "IV"), (1, "I")]
    out = []
    for line in s.split():
        n, r = int(line), ""
        for v, sym in vals:
            while n >= v: r += sym; n -= v
        out.append(r)
    return "".join(x + "\n" for x in out)


@task("brackets", "Each line is a string of brackets ()[]{} and other characters. Print `yes` if the brackets are "
      "balanced and correctly nested, else `no`, one per line. Other characters are ignored.",
      ["([]{})\n([)]", "\n(((\n)", "a(b[c]d)e\n{x}}", "[[[]]]\n][", "({[]})({})\n(]"])
def brackets(s):
    out = []
    for line in s.split("\n"):
        st, ok = [], True
        for ch in line:
            if ch in "([{": st.append(ch)
            elif ch in ")]}":
                if not st or "([{"[")]}".index(ch)] != st.pop(): ok = False; break
        out.append("yes" if ok and not st else "no")
    if s.endswith("\n"): out = out[:-1]
    return "".join(x + "\n" for x in out)


@task("rle", "Run-length encode each line: `aaabccdddd` becomes `3a1b2c4d`. Print one encoded line per input line.",
      ["aaabccdddd\nabc", "zzzzzzzzzzzz", "aabbaa\nx", "  !!", "abba\nmmmmmmmmmmmmmmmmmmmmmmmmm"])
def rle(s):
    out = []
    for line in s.split("\n"):
        r, i = "", 0
        while i < len(line):
            j = i
            while j < len(line) and line[j] == line[i]: j += 1
            r += f"{j - i}{line[i]}"; i = j
        out.append(r)
    if s.endswith("\n"): out = out[:-1]
    return "".join(x + "\n" for x in out)


@task("adults", "Input is a JSON array of objects with `name` (string) and `age` (integer). Print the names of "
      "everyone aged 18 or over, sorted alphabetically, one per line.",
      ['[{"name":"Bo","age":17},{"name":"Al","age":30}]', '[]',
       '[{"name":"Zed","age":18},{"name":"Amy","age":18},{"name":"Kit","age":5}]',
       '[ {"age": 40, "name": "Lee"} ]', '[{"name":"A b","age":99},{"name":"A a","age":19}]'])
def adults(s):
    return "".join(n + "\n" for n in sorted(p["name"] for p in json.loads(s) if p["age"] >= 18))


@task("adddays", "Each line is `YYYY-MM-DD N`. Print the date N days later (N may be negative) as YYYY-MM-DD.",
      ["2024-02-28 1\n2023-12-31 1", "2024-03-01 -1", "2000-01-01 366\n1999-12-31 -365", "2026-12-14 30",
       "2024-01-31 29\n2100-02-28 1"])
def adddays(s):
    out = []
    for line in s.split("\n"):
        if not line.strip(): continue
        d, n = line.split()
        out.append((date.fromisoformat(d) + timedelta(days=int(n))).isoformat())
    return "".join(x + "\n" for x in out)


@task("loglevels", "Each line looks like `[LEVEL] message`. Count the lines per level and print `LEVEL count` for "
      "every level seen, most common first, ties alphabetical. Ignore lines that don't start with `[`.",
      ["[INFO] up\n[ERROR] bad\n[INFO] ok", "junk\n[WARN] x", "[A] 1\n[B] 2\n[B] 3\n[C] 4\n[A] 5",
       "", "[DEBUG] a b c\n[DEBUG]\nDEBUG nope"])
def loglevels(s):
    c = Counter()
    for line in s.split("\n"):
        if line.startswith("[") and "]" in line: c[line[1:line.index("]")]] += 1
    return "".join(f"{k} {v}\n" for k, v in sorted(c.items(), key=lambda x: (-x[1], x[0])))


@task("transpose", "Input is rows of space-separated integers, all rows the same length. Print the transpose in the "
      "same format.", ["1 2 3\n4 5 6", "7", "1 2\n3 4\n5 6", "-1 0\n10 -20", "1 2 3 4 5"])
def transpose(s):
    rows = [l.split() for l in s.split("\n") if l.strip()]
    return "".join(" ".join(r[i] for r in rows) + "\n" for i in range(len(rows[0])))


@task("caesar", "The first line is a shift (an integer, may be negative or above 26). Shift every letter of the "
      "remaining lines by it, keeping case; other characters stay the same. Print the shifted lines.",
      ["3\nHello, World!", "-1\nabc XYZ", "29\nzZ", "0\nsame", "52\nRound trip\nsecond line"])
def caesar(s):
    lines = s.split("\n"); k = int(lines[0]) % 26
    def sh(c):
        if "a" <= c <= "z": return chr((ord(c) - 97 + k) % 26 + 97)
        if "A" <= c <= "Z": return chr((ord(c) - 65 + k) % 26 + 65)
        return c
    rest = lines[1:]
    if s.endswith("\n"): rest = rest[:-1]
    return "".join("".join(map(sh, l)) + "\n" for l in rest)


@task("dedupe", "Print the input lines with duplicates removed, keeping the first occurrence of each, in order.",
      ["a\nb\na\nc\nb", "x", "1\n1\n1", "q\nw\ne\nw\nq", "Ab\nab\nAB\nab"])
def dedupe(s):
    lines = s.split("\n")
    if s.endswith("\n"): lines = lines[:-1]
    return "".join(l + "\n" for l in OrderedDict.fromkeys(lines))


@task("anagrams", "Each line is a word. Group words that are anagrams of each other. Print each group on one line, "
      "its words sorted and space-separated; order the groups by their first word.",
      ["listen\nsilent\nenlist\ncat\nact", "a", "ab\nba\nabc\ncab\nbca\nzz", "dog\ngod\ndog", "one\ntwo"])
def anagrams(s):
    g = {}
    for w in s.split():
        g.setdefault("".join(sorted(w)), []).append(w)
    groups = sorted(sorted(v) for v in g.values())
    return "".join(" ".join(x) + "\n" for x in groups)


@task("stats", "Input is integers separated by spaces or newlines. Print four lines: `min N`, `max N`, "
      "`mean N.NN` (2 decimals, rounded half up), `median N.N` (1 decimal; average of the two middle values when "
      "the count is even).",
      ["1 2 3 4", "5", "10\n-10\n3", "2 2 2 9 100", "7 8"])
def stats(s):
    xs = sorted(int(x) for x in s.split())
    n = len(xs)
    mean_c = (sum(xs) * 100 * 2 + n) // (2 * n)  # mean in hundredths, half up
    sign = "-" if mean_c < 0 else ""
    mc = abs(mean_c)
    med10 = xs[n // 2] * 10 if n % 2 else (xs[n // 2 - 1] + xs[n // 2]) * 5
    ms = "-" if med10 < 0 else ""
    return (f"min {xs[0]}\nmax {xs[-1]}\nmean {sign}{mc // 100}.{mc % 100:02d}\n"
            f"median {ms}{abs(med10) // 10}.{abs(med10) % 10}\n")


@task("query", "Each line is a URL query string like `a=1&b=hello%20there&c`. Print each key=value pair on its own "
      "line as `key: value`, decoding %XX escapes and `+` as a space. A key with no `=` has an empty value. Print a "
      "line `---` after each input line.",
      ["a=1&b=hello%20there", "c", "x=a+b&y=%41%42", "k=&m=50%25", "name=J%C3%B6rg&q=1%2B1"])
def query(s):
    from urllib.parse import unquote_plus
    out = []
    for line in s.split("\n"):
        if not line: continue
        for part in line.split("&"):
            k, _, v = part.partition("=")
            out.append(f"{unquote_plus(k)}: {unquote_plus(v)}")
        out.append("---")
    return "".join(x + "\n" for x in out)


@task("inventory", "Each line is a command: `add ITEM N`, `remove ITEM N` (never below 0; remove what there is) or "
      "`show`. For `show`, print every item with a count above 0 as `ITEM N`, alphabetically, then `--`.",
      ["add apple 3\nadd pear 1\nremove apple 1\nshow", "show", "add a 1\nremove a 5\nshow\nadd b 2\nshow",
       "add x 10\nadd x 5\nremove x 3\nshow", "add z 1\nadd a 1\nshow\nremove z 1\nshow"])
def inventory(s):
    inv, out = {}, []
    for line in s.split("\n"):
        p = line.split()
        if not p: continue
        if p[0] == "add": inv[p[1]] = inv.get(p[1], 0) + int(p[2])
        elif p[0] == "remove": inv[p[1]] = max(0, inv.get(p[1], 0) - int(p[2]))
        elif p[0] == "show":
            out += [f"{k} {v}" for k, v in sorted(inv.items()) if v > 0] + ["--"]
    return "".join(x + "\n" for x in out)


@task("ledger", "Each line is `deposit N`, `withdraw N` or `balance` (N in pence). A withdrawal larger than the "
      "balance is refused: print `refused`. For `balance`, print the balance in pence.",
      ["deposit 100\nwithdraw 30\nbalance", "withdraw 1\nbalance", "deposit 5\nwithdraw 5\nwithdraw 1\nbalance",
       "balance\ndeposit 10\nbalance\nwithdraw 11\nbalance", "deposit 1000000\nwithdraw 999999\nbalance"])
def ledger(s):
    b, out = 0, []
    for line in s.split("\n"):
        p = line.split()
        if not p: continue
        if p[0] == "deposit": b += int(p[1])
        elif p[0] == "withdraw":
            if int(p[1]) > b: out.append("refused")
            else: b -= int(p[1])
        elif p[0] == "balance": out.append(str(b))
    return "".join(x + "\n" for x in out)


@task("wrap", "The first line is a width W. Word-wrap the rest of the input (all words, in order) greedily so no "
      "line is longer than W, words separated by single spaces. A word longer than W goes on its own line.",
      ["10\nthe quick brown fox jumps over the lazy dog", "5\nabcdefgh hi", "20\none\ntwo three",
       "3\na b c d e f g", "12\nsupercalifragilistic is long\nok"])
def wrap(s):
    lines = s.split("\n"); w = int(lines[0]); words = " ".join(lines[1:]).split()
    out, cur = [], ""
    for word in words:
        if not cur: cur = word
        elif len(cur) + 1 + len(word) <= w: cur += " " + word
        else: out.append(cur); cur = word
    if cur: out.append(cur)
    return "".join(x + "\n" for x in out)


@task("longestrun", "Input is integers separated by spaces. Print the length of the longest run of strictly "
      "increasing consecutive values, then the run itself on the next line (the first such run if there are ties).",
      ["1 2 3 1 2", "5", "3 2 1", "1 3 5 2 4 6 8 0", "1 2 2 3 4"])
def longestrun(s):
    xs = [int(x) for x in s.split()]
    best, start, i = (1, 0), 0, 1
    for i in range(1, len(xs) + 1):
        if i == len(xs) or xs[i] <= xs[i - 1]:
            if i - start > best[0]: best = (i - start, start)
            start = i
    n, st = best
    return f"{n}\n{' '.join(map(str, xs[st:st + n]))}\n"


@task("toc", "Input is a Markdown document. For each heading line (`#` to `###` followed by a space), print a table "
      "of contents line: two spaces of indent per level below 1, then `- `, then the heading text.",
      ["# Title\ntext\n## Part\n### Sub", "no headings", "## Two\n# One\n#notheading\n#### four", "### deep",
       "# A\n## B\n## C\n# D"])
def toc(s):
    out = []
    for line in s.split("\n"):
        m = re.match(r"^(#{1,3}) (.*)$", line)
        if m: out.append("  " * (len(m.group(1)) - 1) + "- " + m.group(2))
    return "".join(x + "\n" for x in out)


@task("cart", "Each line is `ITEM QTY PENCE` (unit price). Print the total in pence after these rules, as one "
      "number: 3-for-2 on any item with QTY >= 3 (every third unit free); then if the total is at least 5000, take "
      "10% off, rounding the discount down.",
      ["tea 3 100\ncake 1 250", "tv 1 49999", "pen 7 10", "a 2 2500", "x 6 1000\ny 1 1"])
def cart(s):
    t = 0
    for line in s.split("\n"):
        p = line.split()
        if not p: continue
        q, pr = int(p[1]), int(p[2])
        t += (q - q // 3) * pr
    if t >= 5000: t -= t // 10
    return f"{t}\n"


for t in T:
    t["expected"] = [t["ref"](i) for i in t["inputs"]]
