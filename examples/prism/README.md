# Prism

One thought in, many ways of seeing it out. A quiet page of ideas that a local model grows as you touch it. Type one thought and related
ideas settle around it. Drag one idea onto another and the model combines them into a new one.
Drag the lens over any idea and the model sees it through other eyes (a child, the year 2100,
its opposite, a poet, a skeptic, deep time, or your own); click the lens to keep what it saw. Nothing to chat with: you move
things and the model answers in place.

```
vowc run main.vow --app
```

## Start the model

It runs against a model on this machine through Ollama, with no key and no network:

```
ollama serve                       # if it isn't already running
ollama pull gemma4:12b-mlx         # once, only if `ollama list` doesn't show it
export VOW_MODEL=ollama:gemma4:12b-mlx
export VOW_MODEL_EXTRA='{"reasoning_effort":"none"}'
vowc run main.vow --app
```

`VOW_MODEL_EXTRA` turns off Gemma's thinking. With it a bloom takes about 3 seconds on an
M-series Mac; without it the same call wrote about 3000 tokens of reasoning and took a minute.
Any model works: `ollama:llama3.2` is smaller and quicker, and `VOW_MODEL_URL` points at any
other OpenAI-compatible server (an `mlx_lm.server`, LM Studio). `VOW_MODEL_TIMEOUT` sets the
limit in seconds.

If the model isn't running the app keeps going and says so in a toast; every call uses
`try_ask_json`, so a failure is an empty answer, never a crash.

## Using it

- Type a thought, or pick a starter. N types another one beside the rest.
- Click an idea to see why it's there. Return grows it, Backspace removes it, L puts the lens on it.
- Drag an idea onto another to combine them.
- Drag the lens over an idea. 1 to 6 (or the menu in the dock) change what it sees through; click it or press Space to keep the result.
- Drag the background to pan, pinch or ⌘-scroll to zoom. ⌘1 fits everything, ⌘0 is 100%, ⌘K starts again.
- ⌘E exports the map to Downloads/Prism: an image (PNG), a vector drawing (SVG), a film of the map
  growing idea by idea (MP4, recorded by the window itself), or an outline (Markdown). The page draws
  each one; Vow's `save_export` picks the file name and is the only code that writes to disk.
- Report (R) writes a research report on everything on the map, with sources from the web. The gear beside it
  picks who writes it, and so where the map's words may go. Save as Markdown puts it in Downloads/Prism too.

## Research reports

Three ways to write one, picked in the gear menu:

- This Mac: the local model turns the map into four search queries, `ollama.com/api/web_search` answers them,
  and the local model writes the report from those results, citing them as [1], [2]. Only the queries leave
  the Mac. It needs a free key from ollama.com/settings/keys in `OLLAMA_API_KEY`; without one the model writes
  from what it knows and says so.
- Anthropic: Claude searches and writes the report at `api.anthropic.com` (`ANTHROPIC_API_KEY`).
- OpenAI: an OpenAI model searches and writes it at `api.openai.com` (`OPENAI_API_KEY`).

Keys are read with `secret(...)`, so the page never sees one and each key can only be sent to its own host;
the gear menu just says whether each is set. Set them before opening Prism:

```
export OLLAMA_API_KEY=...          # and/or ANTHROPIC_API_KEY, OPENAI_API_KEY
vowc run main.vow --app
```

`vow.policy` beside `main.vow` fixes what the whole program may ever do: the model, environment variables,
secrets, files, and the network only to those three addresses, from `research.vow` alone. A function that
tried to send anything elsewhere would not compile. A report takes a minute or so; growing and the lens wait
until it is done, because the page's calls into Vow run one at a time.

## What it may do

```
$ vowc review main.vow
seed(thought) -> List[Idea] | calls AI models | 1 requires | main.vow:12
grow(name, root, taken) -> List[Idea] | calls AI models | 1 requires | main.vow:21
fuse(a, b) -> Idea | calls AI models | 1 requires | main.vow:30
reframe(name, lens) -> Idea | calls AI models | 1 requires | main.vow:39
model_name() -> str | reads environment variables | main.vow:48
research(way, model, map) -> Report | reads environment variables; calls AI models; network only to ollama.com/api/web_search,api.anthropic.com/v1/messages,api.openai.com/v1/responses; secret ANTHROPIC_API_KEY only to api.anthropic.com; secret OLLAMA_API_KEY only to ollama.com; secret OPENAI_API_KEY only to api.openai.com | 2 requires | main.vow:56
research_keys() -> Keys | reads secrets (each can only be sent to its own host) | main.vow:67
outline(nodes) -> str | allocates; otherwise pure | main.vow:79
save_export(name, ext, base64) -> str | reads environment variables; reads files; writes, creates or deletes files | 1 requires | main.vow:92
```

Those nine are the page's whole API (`vow.seed`, `vow.grow`, `vow.fuse`, `vow.reframe`, `vow.model_name`,
`vow.research`, `vow.research_keys`, `vow.outline`, `vow.save_export`). Only `research` reaches the network, and
only `save_export` touches files. Its effect is plain `Fs(write)`, since
Downloads is not a fixed folder; the code keeps it there by cutting every name down to letters, digits and dashes.
Everything else, reading the model's JSON, dropping repeats and tidying names, is pure and
pinned by examples (`vowc test main.vow`, `vowc test research.vow`), including the readers for each service's reply. The page itself has no network and no disk.

## Check it with no one clicking

A debug build runs JavaScript in the page once it loads and prints the result:

```
VOW_APP_PROBE='const s = await vow.seed("tides"); const f = await vow.fuse(s[0].name, s[1].name); const r = await vow.reframe(s[2].name, "the eyes of a child"); return {seed: s.map(x => x.name), fused: f, child: r}' \
  vowc run main.vow --app
```

## Files

- `main.vow`: the prompts, the shapes the model must answer in, and the clean-up of its replies.
- `research.vow`: the three ways to write a report, and the readers for what each service sends back.
- `vow.policy`: everything Prism may ever do.
- `ui/index.html`, `ui/style.css`, `ui/app.js`: the page, its physics, the lens and the card. Words, hairlines
  and space; the only colour is a moving gradient on whatever the model is working on.
- `icon.png`: drawn by `swift icon.swift icon.png`.
