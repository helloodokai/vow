"""Print named methods/functions from compiler files: python3 tools/show.py file.py name1 name2 ..."""
import sys, re

path = sys.argv[1]
lines = open(path).read().split("\n")
for name in sys.argv[2:]:
    pat = re.compile(r"^(\s*)def " + re.escape(name) + r"\(")
    for i, l in enumerate(lines):
        m = pat.match(l)
        if not m:
            continue
        ind = len(m.group(1))
        j = i + 1
        while j < len(lines):
            s = lines[j]
            if s.strip() and (len(s) - len(s.lstrip())) <= ind and not s.lstrip().startswith(("#", ")", "]")):
                break
            j += 1
        print(f"## {path}:{i+1} {name}")
        print("\n".join(lines[i:j]).rstrip())
        break
    else:
        print(f"## {name}: not found in {path}")
