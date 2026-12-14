"""Benchmark a model on writing Vow, through a running Forge server.

Start Forge with the model to test, then run this:
    sh run.sh local &                          # or: VOW_MODEL=llama3.2 sh run.sh local
    python3 bench.py --label gemma4-12b

Each task gets up to --attempts write-or-fix steps. Results go to forge-work/bench-LABEL.jsonl
and a summary table is printed: how many tasks came out clean, after how many attempts, and
which compiler errors the model hit most.
"""
import argparse, json, random, string, time, urllib.request, urllib.error
from collections import Counter
from pathlib import Path

TASKS = [
    ("fizzbuzz", "Print FizzBuzz for 1 to 30, one value per line."),
    ("max", "Find the largest and smallest numbers in a list of 8 integers and print both."),
    ("reverse", "Reverse a string and check whether each of five words is a palindrome."),
    ("caesar", "Caesar cipher: encrypt and decrypt a sentence with shift 3, showing it round-trips."),
    ("wordfreq", "Count word frequencies in a fixed paragraph and print the five most common words with counts."),
    ("primes", "Sieve of Eratosthenes: print the primes below 200 in rows of 10, then how many there are."),
    ("roman", "Convert numbers to Roman numerals and back, and show it round-trips for 1 to 3999."),
    ("brackets", "Check whether bracket strings like \"([]{})\" and \"([)]\" are balanced, using a stack; test six strings."),
    ("rle", "Run-length encode and decode text like \"aaabccdddd\" -> \"3a1b2c4d\", with a round-trip check."),
    ("life", "Conway's Game of Life on a 12x12 board seeded with a glider; print 4 generations as ASCII."),
]


def post(base, path, body, timeout):
    req = urllib.request.Request(base + path, json.dumps(body).encode(), {"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return json.load(r)
    except urllib.error.HTTPError as e:
        return json.load(e)


def errors(log):
    """(code, message) for each compiler error in a check log."""
    out = []
    for line in log.splitlines():
        if line.startswith("{"):
            try:
                d = json.loads(line)
            except ValueError:
                continue
            if d.get("severity") == "error":
                out.append((d.get("code", "?"), d.get("msg", "")))
    return out


def run_task(base, name, text, attempts, timeout):
    job = "".join(random.choices(string.ascii_lowercase + string.digits, k=10))
    steps = []
    for n in range(1, attempts + 1):
        t0 = time.time()
        r = post(base, "/api/step", {"job": job, "task": text}, timeout)
        if "error" in r:
            steps.append({"n": n, "error": r["error"], "secs": round(time.time() - t0, 1)})
            break
        errs = errors(r["log"])
        steps.append({"n": n, "stage": r["stage"], "ok": r["ok"], "errors": [c for c, _ in errs],
                      "messages": [m for _, m in errs], "fails": [l for l in r["log"].splitlines() if l.startswith("FAIL")],
                      "passed": r["passed"], "total": r["total"], "fixes": r.get("fixes", 0), "secs": round(time.time() - t0, 1),
                      "runnable": r["runnable"]})
        if r["ok"]:
            break
    last = steps[-1]
    return {"task": name, "job": job, "ok": bool(last.get("ok")), "attempts": len(steps),
            "secs": round(sum(s["secs"] for s in steps), 1), "steps": steps}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--label", required=True)
    ap.add_argument("--base", default="http://127.0.0.1:8092")
    ap.add_argument("--attempts", type=int, default=6)
    ap.add_argument("--timeout", type=int, default=900)
    ap.add_argument("--only", help="comma-separated task names")
    args = ap.parse_args()
    tasks = [t for t in TASKS if not args.only or t[0] in args.only.split(",")]
    out = Path(__file__).parent / "forge-work" / f"bench-{args.label}.jsonl"
    out.parent.mkdir(exist_ok=True)
    results = []
    with out.open("w") as f:
        for name, text in tasks:
            r = run_task(args.base, name, text, args.attempts, args.timeout)
            results.append(r)
            f.write(json.dumps(r) + "\n")
            f.flush()
            trail = " ".join("clean" if s.get("ok") else s.get("error", s.get("stage")) + (f"({len(s['errors'])})" if s.get("errors") else "")
                             for s in r["steps"])
            print(f"{name:10} {'CLEAN' if r['ok'] else 'fail ':5} {r['attempts']} tries {r['secs']:6.1f}s  {trail}", flush=True)
    clean = [r for r in results if r["ok"]]
    first = [r for r in clean if r["attempts"] == 1]
    errs = Counter(c for r in results for s in r["steps"] for c in s.get("errors", []))
    print(f"\n{args.label}: {len(clean)}/{len(results)} clean, {len(first)} first try, "
          f"{sum(r['secs'] for r in results):.0f}s total")
    print("top errors:", ", ".join(f"{c} x{n}" for c, n in errs.most_common(8)) or "none")
    print(f"results: {out}")


if __name__ == "__main__":
    main()
