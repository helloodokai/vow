"""Summarise results/<run>/*.jsonl (python3 report.py before|after): one row per model and language, then per-task detail and Vow's commonest errors."""
import json, re, sys
from collections import Counter, defaultdict
from pathlib import Path

rows = [json.loads(l) for f in sorted((Path(__file__).parent / "results" / (sys.argv[1] if len(sys.argv) > 1 else "before")).glob("*.jsonl"))
        for l in f.read_text().splitlines()]
by = defaultdict(list)
for r in rows:
    by[(r["model"], r["lang"])].append(r)

print("| model | language | runs | pass (all hidden tests) | first try | avg tries when passing | "
      "tokens in / out per run |")
print("|---|---|---|---|---|---|---|")
for (m, l), rs in sorted(by.items()):
    n = len(rs)
    ok = [r for r in rs if r["pass"]]
    first = sum(r["pass"] and r["attempts"] == 1 for r in rs)
    tries = sum(r["attempts"] for r in ok) / len(ok) if ok else 0
    tin = sum(r["in_tok"] for r in rs) // n
    tout = sum(r["out_tok"] for r in rs) // n
    print(f"| {m} | {l} | {n} | {len(ok)} ({100 * len(ok) // n}%) | {first} ({100 * first // n}%) | "
          f"{tries:.1f} | {tin:,} / {tout:,} |")

print("\nPer task (passing runs out of total):\n")
models = sorted({r["model"] for r in rows})
print("| task | " + " | ".join(f"{m} vow | {m} ts" for m in models) + " |")
print("|---|" + "---|" * (2 * len(models)))
cell = defaultdict(lambda: [0, 0])
for r in rows:
    c = cell[(r["task"], r["model"], r["lang"])]
    c[0] += r["pass"]; c[1] += 1
for t in sorted({r["task"] for r in rows}):
    print(f"| {t} | " + " | ".join(f"{cell[(t, m, 'vow')][0]}/{cell[(t, m, 'vow')][1]} | "
                                   f"{cell[(t, m, 'ts')][0]}/{cell[(t, m, 'ts')][1]}" for m in models) + " |")

codes = Counter()
for r in rows:
    if r["lang"] == "vow":
        for e in r["errors"]:
            m = re.search(r'"code": "(E\d+)".*?"msg": "([^"]{0,70})', e)
            if m: codes[f"{m.group(1)} {m.group(2)}"] += 1
print("\nCommonest Vow compiler errors fed back to models:\n")
for k, v in codes.most_common(12):
    print(f"- {v} x {k}")
