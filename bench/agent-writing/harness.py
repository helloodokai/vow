"""Same task, same model, same budget, in Vow and in TypeScript.

Each attempt: the model writes the whole program; it is type-checked (vowc check / tsc --strict),
built, and run on the two visible examples. Errors or wrong output go back to the model.
After the last attempt (or the first that passes the visible examples) it is scored on all inputs.

    bun install                      # once: typescript and @types/node for the TS side
    python3 harness.py MODEL [--runs N] [--lang vow|ts] [--tasks a,b] [--jobs J]
    python3 report.py latest         # summary table from results/latest/*.jsonl
                                     # (before, after, after-five-fixes hold the recorded runs)

Keys: OPENAI_API_KEY for gpt-*, OLLAMA_API_KEY for Ollama Cloud models, a local Ollama for gemma.
"""
import argparse, json, os, re, subprocess, sys, tempfile, threading, time, urllib.request
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import tasks as TASKS

ROOT = HERE.parents[1]
VOWC = str(ROOT / "bin/vowc")
TSENV = HERE
TSC = str(TSENV / "node_modules/.bin/tsc")
ATTEMPTS = 4

MODELS = {
    "gpt-5.4-mini": ("https://api.openai.com/v1/chat/completions", "OPENAI_API_KEY", "gpt-5.4-mini",
                     {"reasoning_effort": "low"}),
    "glm-5.3": ("https://ollama.com/v1/chat/completions", "OLLAMA_API_KEY", "glm-5.3", {}),
    "gemma4-12b": ("http://127.0.0.1:11434/v1/chat/completions", None, "gemma4:12b-mlx", {}),
}

VOW_GUIDE = (ROOT / "AGENTS.md").read_text()
SYSTEM = {
    "vow": VOW_GUIDE + "\n\n---\nYou write programs in Vow, described above. Write one complete file, main.vow. "
           "Read all of standard input with read_stdin(). Reply with only the code, in one ```vow block.",
    "ts": "You write TypeScript, run with Bun (`bun main.ts`) and type-checked with `tsc --strict`. Write one "
          "complete file, main.ts. Read all of standard input with "
          "`import { readFileSync } from \"node:fs\"; const input = readFileSync(0, \"utf8\");`. "
          "Reply with only the code, in one ```ts block.",
}


def fence(s):
    return "```\n" + s + ("" if s.endswith("\n") or not s else "\n") + "```"


def task_prompt(t):
    ex = []
    for i in range(2):
        ex.append(f"Example {i + 1} input:\n{fence(t['inputs'][i])}\nExpected output:\n{fence(t['expected'][i])}")
    return (f"Task: {t['spec']}\n\nThe program reads all of standard input and prints to standard output.\n\n"
            + "\n\n".join(ex))


def chat(model, messages):
    url, keyenv, mid, extra = MODELS[model]
    body = {"model": mid, "messages": messages, **extra}
    headers = {"Content-Type": "application/json"}
    if keyenv:
        headers["Authorization"] = "Bearer " + os.environ[keyenv]
    for tries in range(4):
        try:
            req = urllib.request.Request(url, json.dumps(body).encode(), headers)
            with urllib.request.urlopen(req, timeout=600) as r:
                d = json.load(r)
            u = d.get("usage") or {}
            return d["choices"][0]["message"]["content"] or "", u.get("prompt_tokens", 0), u.get("completion_tokens", 0)
        except Exception as e:  # rate limits and timeouts: back off and retry
            err = e
            time.sleep(10 * (tries + 1))
    raise RuntimeError(f"model call failed: {err}")


def extract(text, lang):
    blocks = re.findall(r"```[a-zA-Z]*\n(.*?)```", text, re.S)
    return max(blocks, key=len) if blocks else text


def norm(s):
    return "\n".join(l.rstrip() for l in s.rstrip("\n").split("\n"))


def run_prog(cmd, inp, cwd):
    try:
        r = subprocess.run(cmd, input=inp.encode(), capture_output=True, cwd=cwd, timeout=10)
        return r.stdout.decode(errors="replace"), r.stderr.decode(errors="replace"), r.returncode
    except subprocess.TimeoutExpired:
        return "", "timed out after 10s", -1


def build(lang, code, d):
    """Returns (command to run, None) or (None, error text for the model)."""
    if lang == "vow":
        (d / "main.vow").write_text(code)
        r = subprocess.run([VOWC, "check", "main.vow"], cwd=d, capture_output=True, text=True)
        errs = [l for l in r.stderr.splitlines() if '"severity": "error"' in l]
        if errs or r.returncode != 0:
            return None, "\n".join(errs or [r.stderr[-3000:]])
        r = subprocess.run([VOWC, "build", "main.vow", "-o", "prog"], cwd=d, capture_output=True, text=True)
        if r.returncode != 0:
            return None, r.stderr[-3000:]
        return [str(d / "prog")], None
    (d / "main.ts").write_text(code)
    (d / "tsconfig.json").write_text(json.dumps({"compilerOptions": {
        "strict": True, "noEmit": True, "target": "es2022", "module": "nodenext", "moduleResolution": "nodenext",
        "types": ["node"], "typeRoots": [str(TSENV / "node_modules/@types")], "skipLibCheck": True},
        "files": ["main.ts"]}))
    r = subprocess.run([TSC, "-p", "."], cwd=d, capture_output=True, text=True)
    if r.returncode != 0:
        return None, (r.stdout + r.stderr)[-3000:]
    return ["bun", "main.ts"], None


def attempt_feedback(t, cmd, d):
    """None if both visible examples pass, else the text to send back."""
    for i in range(2):
        out, err, code = run_prog(cmd, t["inputs"][i], d)
        if norm(out) != norm(t["expected"][i]):
            return (f"Example {i + 1} gave the wrong output.\nInput:\n{fence(t['inputs'][i])}\nExpected:\n"
                    f"{fence(t['expected'][i])}\nGot (exit code {code}):\n{fence(out)}"
                    + (f"\nError output:\n{fence(err[-1500:])}" if err.strip() else ""))
    return None


def solve(model, lang, t, run):
    msgs = [{"role": "system", "content": SYSTEM[lang]}, {"role": "user", "content": task_prompt(t)}]
    rec = {"model": model, "lang": lang, "task": t["name"], "run": run, "attempts": 0, "in_tok": 0, "out_tok": 0,
           "compiled": False, "visible_ok": False, "hidden": 0, "total": len(t["inputs"]), "errors": []}
    t0 = time.time()
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        cmd = None
        for n in range(1, ATTEMPTS + 1):
            text, it, ot = chat(model, msgs)
            rec["attempts"], rec["in_tok"], rec["out_tok"] = n, rec["in_tok"] + it, rec["out_tok"] + ot
            code = extract(text, lang)
            cmd, err = build(lang, code, d)
            if err is None:
                rec["compiled"] = True
                err = attempt_feedback(t, cmd, d)
                if err is None:
                    rec["visible_ok"] = True
                    break
                rec["errors"].append("wrong output")
            else:
                rec["compiled"] = False
                rec["errors"].append(err[:300])
                cmd = None
            msgs += [{"role": "assistant", "content": text},
                     {"role": "user", "content": "That didn't work:\n" + err + "\n\nReply with the whole corrected "
                      "program in one code block."}]
        if cmd:
            rec["hidden"] = sum(norm(run_prog(cmd, i, d)[0]) == norm(e) for i, e in zip(t["inputs"], t["expected"]))
        rec["code"] = code
    rec["secs"] = round(time.time() - t0, 1)
    rec["pass"] = rec["hidden"] == rec["total"]
    return rec


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("model", choices=MODELS)
    ap.add_argument("--runs", type=int, default=1)
    ap.add_argument("--lang", default="vow,ts")
    ap.add_argument("--tasks", default="")
    ap.add_argument("--jobs", type=int, default=4)
    a = ap.parse_args()
    ts = [t for t in TASKS.T if not a.tasks or t["name"] in a.tasks.split(",")]
    out = HERE / "results" / "latest" / f"{a.model}.jsonl"
    out.parent.mkdir(parents=True, exist_ok=True)
    done = set()
    if out.exists():
        for l in out.read_text().splitlines():
            r = json.loads(l); done.add((r["lang"], r["task"], r["run"]))
    jobs = [(l, t, r) for r in range(1, a.runs + 1) for t in ts for l in a.lang.split(",")
            if (l, t["name"], r) not in done]
    lock = threading.Lock()

    def one(j):
        l, t, r = j
        try:
            rec = solve(a.model, l, t, r)
        except Exception as e:
            print(f"{a.model} {l} {t['name']} run {r}: {e}", file=sys.stderr, flush=True)
            return
        with lock:
            with out.open("a") as f:
                f.write(json.dumps(rec) + "\n")
            print(f"{a.model:13} {l:3} {t['name']:10} run {r}  {'PASS' if rec['pass'] else 'fail'} "
                  f"{rec['hidden']}/{rec['total']} in {rec['attempts']} tries", flush=True)

    with ThreadPoolExecutor(a.jobs) as ex:
        list(ex.map(one, jobs))


if __name__ == "__main__":
    main()
