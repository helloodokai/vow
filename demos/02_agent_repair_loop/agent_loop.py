"""A write-check-fix loop driven by vowc's machine-readable diagnostics.

The person owns the header (signature, uses, contracts, examples). The model writes the body.
The "model" here is scripted - three drafts typical of a small model - so the demo is
deterministic and needs no API key. Swap `model_draft()` for a real model call to use it live.

What the loop shows:
  1. Most compile errors carry a `fix` the loop applies mechanically - no model call spent.
  2. A fix that would change the person's header (e.g. adding `uses Io`) is refused;
     the model is told to change the body instead.
  3. Once it compiles, the person's examples decide whether the body is right.
"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
VOWC = ["sh", str(HERE.parent.parent / "vowc.sh")]

HEADER = """fn count_sentences(text: str) -> i64
  ensures result >= 0
  example count_sentences("Hi. How are you? Fine!") == 3
  example count_sentences("Wait... what?") == 2
  example count_sentences("no punctuation") == 1
  example count_sentences("") == 0
"""

# Three bodies a small model might plausibly produce, in order.
DRAFTS = [
    # draft 1: debug print left in, a typo, and `let` where it needs `var`
    """{
    let count = 0;
    var in_text = false;
    for c in text {
        println(c as i64);
        if c == '.' or c == '?' or c == '!' {
            if in_text { cuont += 1; }
            in_text = false;
        } else if c != ' ' {
            in_text = true;
        }
    }
    if in_text { count += 1; }
    return count;
}
""",
    # draft 2: print removed, but "..." counts once per dot -> example 2 fails? (no: in_text guards it)
    # instead the model forgets the trailing-text case
    """{
    var count = 0;
    var in_text = false;
    for c in text {
        if c == '.' or c == '?' or c == '!' {
            if in_text { count += 1; }
            in_text = false;
        } else if c != ' ' {
            in_text = true;
        }
    }
    return count;
}
""",
    # draft 3: correct
    """{
    var count = 0;
    var in_text = false;
    for c in text {
        if c == '.' or c == '?' or c == '!' {
            if in_text { count += 1; }
            in_text = false;
        } else if c != ' ' {
            in_text = true;
        }
    }
    if in_text { count += 1; }
    return count;
}
""",
]
_draft = iter(DRAFTS)


def model_draft(feedback):
    """Stand-in for an LLM call. `feedback` is what a real model would be sent."""
    return next(_draft)


def vowc(*args):
    return subprocess.run(VOWC + list(args), capture_output=True, text=True)


def apply_fix(src, fix):
    """Apply one machine-readable fix. Returns new source, or None if not applicable."""
    lines = src.split("\n")
    k = fix["kind"]
    if k in ("rename", "change_binding"):
        i, c = fix["line"] - 1, fix["col"] - 1
        old, new = fix["old"], fix["new"]
        if lines[i][c:c + len(old)] != old:
            return None
        lines[i] = lines[i][:c] + new + lines[i][c + len(old):]
        return "\n".join(lines)
    if k == "insert_text":
        i, c = fix["line"] - 1, fix["col"] - 1
        lines[i] = lines[i][:c] + fix["text"] + lines[i][c:]
        return "\n".join(lines)
    return None


def header_lines():
    return HEADER.count("\n")


def loop():
    body = model_draft("write the body")
    model_calls, auto_fixes = 1, 0
    for rnd in range(1, 10):
        src = HEADER + body
        with tempfile.NamedTemporaryFile("w", suffix=".vow", delete=False) as fh:
            fh.write(src)
            path = fh.name
        chk = vowc("check", path)
        diags = [json.loads(l) for l in chk.stderr.splitlines() if l.startswith("{")]
        if diags:
            print(f"\nround {rnd}: {len(diags)} diagnostic(s)")
            fixed, ask_model = src, []
            for dg in diags:
                fix = dg.get("fix")
                touches_header = fix and (fix["kind"] == "add_clause" or fix.get("line", 99) <= header_lines())
                if fix and not touches_header:
                    new = apply_fix(fixed, fix)
                    if new is not None:
                        fixed = new
                        auto_fixes += 1
                        print(f"  [{dg['code']}] line {dg['line']}: {dg['msg']}\n      -> applied automatically ({fix['kind']})")
                        continue
                why = " (fix would change the person's header - refused)" if touches_header else ""
                print(f"  [{dg['code']}] line {dg['line']}: {dg['msg']}{why}\n      -> sent to the model")
                ask_model.append(dg)
            if ask_model:
                body = model_draft(json.dumps(ask_model))
                model_calls += 1
                print("  model returned a new body")
            else:
                body = fixed[len(HEADER):]
            continue
        test = vowc("test", path)
        fails = [l for l in test.stdout.splitlines() if l.startswith("FAIL")]
        if fails:
            print(f"\nround {rnd}: compiles, but {len(fails)} example(s) fail")
            for l in fails:
                print("  " + l)
            body = model_draft("\n".join(fails))
            model_calls += 1
            print("  -> sent to the model; it returned a new body")
            continue
        print(f"\nround {rnd}: compiles, effects match the header, {test.stdout.strip().splitlines()[-1]}")
        print(f"\nDONE in {rnd} rounds: {model_calls} model calls, {auto_fixes} fixes applied with no model call.")
        print("\nAccepted body:\n" + body)
        return 0
    print("gave up")
    return 1


sys.exit(loop())
