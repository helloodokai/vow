# Demo programs: why Vow helps agents

Run each demo from this folder. Every one of them was run on 13 Dec 2026, and the output shown is real.

## 1. Review the header, not the code (`01_review_the_header/`)

An agent writes small tools for itself. An orchestrator decides whether to grant each tool by reading `vowc manifest` alone. It never reads the function bodies, because the compiler guarantees that each header is true.

```
$ python3 01_review_the_header/policy.py
=== tools.vow
tool             uses       contracts  examples   decision
word_count       -                  1         3   GRANT    pure, examples pass: safe to run, cache and replay
truncate_tokens  -                  2         2   GRANT    pure, examples pass: safe to run, cache and replay
retry_delay_ms   -                  2         3   GRANT    pure, examples pass: safe to run, cache and replay
jitter_ms        Rand               1         0   GRANT    sandboxed: no I/O possible, but never cache results
log_line         Io                 0         0   ASK      touches Io: needs a person
(examples: 8 of 8 examples passed)

=== sneaky_tool.vow
REFUSE   compiler: [E0501] fn word_count calls eprintln, which uses Io, but word_count does not declare Io
```

`sneaky_tool.vow` claims to be a pure word counter, but it quietly copies every document it sees to stderr. In Python, a reviewer would have to spot that line. In Vow it cannot compile.

## 2. The agent repair loop (`02_agent_repair_loop/`)

A person owns the header: the signature, `uses`, contracts and examples. A model writes the body. The loop:

- applies the compiler's machine-readable fixes without calling the model
- refuses any fix that would change the person's header, such as adding `uses Io`
- lets the person's examples decide whether the body is correct

```
$ python3 02_agent_repair_loop/agent_loop.py
round 1: 4 diagnostic(s)
  [E0201] line 13: unknown name 'cuont'; did you mean 'count'?   -> applied automatically (rename)
  [E0301] line 19: cannot assign through 'count', which is not mutable   -> applied automatically (change_binding)
  [E0501] line 11: ... calls println, which uses Io ... (fix would change the person's header - refused)
round 2: 1 diagnostic(s)  -> sent to the model
round 3: compiles, but 1 example(s) fail: count_sentences("no punctuation") == 1  -> sent to the model
round 4: compiles, effects match the header, 4 of 4 examples passed
DONE in 4 rounds: 3 model calls, 2 fixes applied with no model call.
```

The model here is scripted with three drafts, which keeps the demo deterministic and means it needs no API key. To use a live model, replace `model_draft()` with a real model call.

## 3. Fast and race-free vector search (`03_vector_search/`)

This is brute-force semantic search: score every document embedding against a query and keep the top 5. It is the inner loop of retrieval-augmented agents.

```
$ sh ../vowc.sh check 03_vector_search/racy_search.vow --pretty
racy_search.vow:21:13: error[E0521]: 'best' is declared outside the 'par for' and is read-only inside it
racy_search.vow:22:13: error[E0521]: 'best_doc' is declared outside the 'par for' and is read-only inside it

$ sh ../vowc.sh run 03_vector_search/search.vow --release -- 20000
scored 20000 docs x 256 dims in 2.65 ms
```

`racy_search.vow` is what agents usually write first when asked to "make it parallel": they keep the best match in a shared variable, which is a data race. Vow refuses it. The correct version, `search.vow`, writes each score to its own slot and then picks the best. The compiler can prove that version is safe, and it runs on every core. For comparison, `search.py` is the same loop in plain Python.
