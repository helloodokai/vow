"""An orchestrator grants agent-written tools by reading `vowc manifest` - never the code.

Policy:
  pure + has examples + examples pass   -> GRANT automatically
  uses only Rand / Clock                -> GRANT, sandboxed (non-deterministic, so never cached)
  uses Io or anything else              -> ASK A HUMAN
  does not compile                      -> REFUSE (the header would be a lie)
"""
import json
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
VOWC = ["sh", str(HERE.parent.parent / "vowc.sh")]


def vowc(*args):
    return subprocess.run(VOWC + list(args), capture_output=True, text=True)


def review(path):
    print(f"\n=== {path.name}")
    chk = vowc("check", str(path))
    if chk.returncode != 0:
        for line in chk.stderr.splitlines():
            dg = json.loads(line)
            print(f"REFUSE   compiler: [{dg['code']}] {dg['msg']}")
        return
    tools = json.loads(vowc("manifest", str(path)).stdout)
    test = vowc("test", str(path))
    failing = test.returncode != 0
    print(f"{'tool':<17}{'uses':<10}{'contracts':>10}{'examples':>10}   decision")
    for t in tools:
        uses = set(t["uses"])
        contracts = len(t["requires"]) + len(t["ensures"])
        if t["pure"] and t["examples"] and not failing:
            decision = "GRANT    pure, examples pass: safe to run, cache and replay"
        elif t["pure"]:
            decision = "ASK      pure but untested: add examples to auto-grant"
        elif uses <= {"Rand", "Clock"}:
            decision = "GRANT    sandboxed: no I/O possible, but never cache results"
        else:
            decision = f"ASK      touches {', '.join(sorted(uses))}: needs a person"
        print(f"{t['name']:<17}{','.join(t['uses']) or '-':<10}{contracts:>10}{len(t['examples']):>10}   {decision}")
    print(f"(examples: {test.stdout.strip().splitlines()[-1]})")


for f in sys.argv[1:] or ["tools.vow", "sneaky_tool.vow"]:
    review(HERE / f)
