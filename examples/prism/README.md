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

## What it may do

```
$ vowc review main.vow
seed(thought) -> List[Idea] | calls AI models | 1 requires | main.vow:11
grow(name, root, taken) -> List[Idea] | calls AI models | 1 requires | main.vow:20
fuse(a, b) -> Idea | calls AI models | 1 requires | main.vow:29
reframe(name, lens) -> Idea | calls AI models | 1 requires | main.vow:38
model_name() -> str | reads environment variables | main.vow:47
outline(nodes) -> str | allocates; otherwise pure | main.vow:59
save_export(name, ext, base64) -> str | reads environment variables; reads files; writes, creates or deletes files | 1 requires | main.vow:72
```

Those seven are the page's whole API (`vow.seed`, `vow.grow`, `vow.fuse`, `vow.reframe`, `vow.model_name`,
`vow.outline`, `vow.save_export`). Only `save_export` touches files. Its effect is plain `Fs(write)`, since
Downloads is not a fixed folder; the code keeps it there by cutting every name down to letters, digits and dashes.
Everything else, reading the model's JSON, dropping repeats and tidying names, is pure and
pinned by examples (`vowc test main.vow`). The page itself has no network and no disk.

## Check it with no one clicking

A debug build runs JavaScript in the page once it loads and prints the result:

```
VOW_APP_PROBE='const s = await vow.seed("tides"); const f = await vow.fuse(s[0].name, s[1].name); const r = await vow.reframe(s[2].name, "the eyes of a child"); return {seed: s.map(x => x.name), fused: f, child: r}' \
  vowc run main.vow --app
```

## Files

- `main.vow`: the prompts, the shapes the model must answer in, and the clean-up of its replies.
- `ui/index.html`, `ui/style.css`, `ui/app.js`: the page, its physics, the lens and the card. Words, hairlines
  and space; the only colour is a moving gradient on whatever the model is working on.
- `icon.png`: drawn by `swift icon.swift icon.png`.
