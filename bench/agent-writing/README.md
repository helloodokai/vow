# Agent writing benchmark

Can a model write correct Vow as easily as it writes TypeScript? This measures it.

Each of 20 small command-line tasks (word counts, CSV sums, roman numerals, a ledger, a shopping
cart...) is given to a model, which writes the whole program. The program is type-checked
(`vowc check` or `tsc --strict`), built, and run on two visible examples. Any errors or wrong
output go back to the model, for up to 4 attempts. The final program is then scored on hidden
inputs against a Python reference. Vow attempts get `AGENTS.md` as their guide; TypeScript
attempts get nothing, since models already know it.

## Results

Two runs per task per model, 40 attempts in each cell.

| | TypeScript | Vow before | Vow after |
|---|---|---|---|
| **GPT-5.4 mini** passed hidden tests | 100% | 92% | 100% |
| right first time | 100% | 27% | 77% |
| average tries | 1.0 | 2.15 | 1.23 |
| input tokens per task | ~200 | ~11,900 | ~6,400 |
| **GLM 5.3** passed hidden tests | 100% | 97% | 100% |
| right first time | 100% | 77% | 87% |
| average tries | 1.0 | 1.20 | 1.12 |
| input tokens per task | ~200 | ~6,300 | ~5,900 |

"Before" is the compiler at the start. The commonest errors were all habits from other
languages, not mistakes in the program:

- `let x = if c { a } else { b };` (if as a value)
- `a < b` on text
- f-string formats like `{n:05}` or `{s:>8}`
- `b as str` for a byte
- forgetting to declare `Alloc`
- `a + b` on text

"After" is the compiler with all six accepted. `Alloc` is now worked out by the compiler, since
it only ever meant "uses memory" and never touches anything outside the program. Every effect a
reviewer cares about (files, network, processes, database, models) must still be declared.
`results/after-five-fixes` holds an in-between GPT run without `+` on text: 60% right first time.

Nothing existing broke: all tests pass, and every example and demo gives the same errors,
warnings and review lines under both compilers.

## Honest limits

- Vow still loses on first-try success and on tokens, mostly because the guide is sent with
  every attempt. A shorter guide and prompt caching would cut tokens; neither is in these numbers.
- Small tasks only (20 to 80 lines). Larger programs are untested.
- Two models. A local Gemma 4 12B run was started but is too slow to finish here.
- The fixes were chosen from the same tasks they were measured on. A fresh task set would show
  whether the gain holds.
- This measures writing, not reviewing. What Vow is for is what a reviewer can trust; this only
  shows that asking models to write it costs little extra.

## Run it

```bash
bun install
python3 harness.py gpt-5.4-mini --runs 2
python3 report.py latest
```

`report.py before` and `report.py after` show the recorded runs, including per-task results and
the commonest errors.
