# constellation

A map of ideas that a local model grows as you touch it. Type one thought and it blooms
into a cluster of related concepts. Click a concept and press Return to grow it. Drag one
concept onto another and the model fuses them into a new idea that sits between the two,
with a line saying why it joins them. Nothing to chat with: the canvas is the conversation.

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

- Type a thought, or pick a starter. Press N (or the + button) for another thought beside the map.
- Click a concept to see why it belongs. Return grows it, Backspace removes it.
- Drag a concept onto another to fuse them.
- Drag the sky to pan, pinch or ⌘-scroll to zoom. ⌘1 fits the map, ⌘0 is 100%, ⌘K starts again.

## What it may do

```
$ vowc review main.vow
seed(thought) -> List[Star] | calls AI models | 1 requires | main.vow:11
grow(name, root, taken) -> List[Star] | calls AI models | 1 requires | main.vow:20
fuse(a, b) -> Star | calls AI models | 1 requires | main.vow:29
model_name() -> str | reads environment variables | main.vow:38
```

Those four are the page's whole API (`vow.seed`, `vow.grow`, `vow.fuse`, `vow.model_name`).
Everything else, reading the model's JSON, dropping repeats and tidying names, is pure and
pinned by examples (`vowc test main.vow`). The page itself has no network and no disk.

## Check it with no one clicking

A debug build runs JavaScript in the page once it loads and prints the result:

```
VOW_APP_PROBE='const s = await vow.seed("tides"); const f = await vow.fuse(s[0].name, s[1].name); return {seed: s.map(x => x.name), fused: f}' \
  vowc run main.vow --app
```

## Files

- `main.vow`: the prompts, the shapes the model must answer in, and the clean-up of its replies.
- `ui/index.html`, `ui/style.css`, `ui/app.js`: the canvas, physics, camera and inspector.
- `icon.png`: the app icon.
