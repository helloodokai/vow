# Changelog

## v0.88

- A thread that waits for the next job no longer keeps the memory the last one worked in, and `decide_all` keeps none
  either: an app that had once handled a few big answers held on to hundreds of MB. An arena's blocks of 4 MB and more now come
  from the system and go back to it, since macOS leaves memory freed the usual way counted against the program.
- `chat_stream_poll` on a stream that has ended says `done`, and `chat_stream_next` gives `""`; both ended the program, so a
  page's last poll could take an app down. A stream's number is never used again: a late poll used to be able to
  read, and use up, the text of whichever stream came next.
- `decide_timeout` (`VOW_DECIDE_TIMEOUT`, or `model_set("decide_timeout", "5")`) is a time limit for the quick questions
  alone: `classify`, `decide`, `choose` and `embed`, with their `_all` and `_start` forms. An app that waits on one in its
  only loop can give up in seconds while an answer from a slow model keeps its minutes. Without it nothing changes, but for
  this: the limit now covers a whole question, so one that a decision model took all of its time over is not asked
  again of the chat model for as long again. One it failed sooner still is.
- A model call's time limit is fixed as the call begins. A function's `timeout N` clause did nothing for `decide_start`,
  `classify_start`, `embed_start`, `ask_start` and `ask_json_start`, or for the questions in `decide_all`, since they
  run on other threads; it now holds for all of them. A `chat_stream` read the `timeout` setting when its thread got
  going, so a value set for the next call could reach it.
- `http_start` sends the body it was given. It kept only a pointer to it, so when the caller's memory was used again
  before the request went out (after an `arena { }` block, or when a `--mcp` tool call returned) the server got garbled
  bytes. The job now has its own copy, as every other job already did.

## v0.87

- `google:NAME` runs a conversation on Google's Gemini models, such as `google:gemini-helium`, with `GEMINI_API_KEY`
  from the environment, `secret()` or the keychain, and never your OpenAI key. Text, streams, typed answers, images,
  tools, embeddings and recordings work as with the others. The signature Google puts on a tool call goes back to Google
  with it, and to no other model the conversation moves to. `chat_think(chat, false)` asks Gemini for low thinking, since
  it cannot stop.
- `subq:NAME` does the same for SubQuadratic's language models, such as `subq:subq-savant-1.4`, with `SUBQ_API_KEY`, the
  key its decision models already use. `VOW_DECIDE_MODEL` names are unchanged.
- An effort for Claude in `VOW_MODEL_EXTRA` or `model_set("extra", ...)`, `{"output_config":{"effort":"high"}}`, now
  works with typed answers (`ask_json`, `chat_json`). Before, the request carried `output_config` twice.

## v0.86

- A call in a page of its own: `page "call.html" uses Microphone, Camera, Screen, WebRTC calls offer;`. The app's page
  opens it with `vowPage("call.html")` and the two send each other text; the call page has `vowMain`. Nobody sees it, and
  it captures, plays sound and keeps time while every window is hidden, so a call can begin from the menu bar. The app's
  own page keeps its sealed frame and still has no WebRTC, the call page may call only the functions its line lists, and
  `vow.policy` and the review card treat each page separately. It ends, letting go of the microphone, camera and screen,
  when either page closes it or the page that opened it reloads. macOS for now; other systems close it at once and say so.

## v0.85

- `vowSocket`: a message that arrives before the page sets `onmessage` waits for it, and so does the end for `onclose`,
  so a page may do something else first. Before, both were lost.

## v0.84

- `ws_to_page(ws)` hands a WebSocket the program opened to the app's page, where `vowSocket(number)` is used like the
  browser's own: `onmessage`, `send`, `close`, `onclose`. For live voice with a service that takes only the real key:
  the key stays in the program, the page keeps its microphone, speakers and echo cancellation, and the sealed frame
  stays. Messages never wait behind the page's function calls. macOS, Windows and Linux.
- A WebSocket message sent in many pieces is held to 8 MiB in all, as one sent whole already was.

## v0.83

- `realtime_open` and friends talk with GPT-Live from a program with no page, on macOS, Windows and Linux:
  `VOW_REALTIME_MODEL=gpt-live-1.2`. Its pieces of words are gathered into the same "heard", "reply" and "done"
  events, recordings replay the same, and closing says goodbye so the session ends cleanly. It takes speech only, so
  `realtime_say` gives false and says why.
- `VOW_REALTIME_MODEL` names the model for either protocol, and `VOW_REALTIME_EXTRA` is a JSON object of more session
  fields: a voice, or the backend a gpt-live model asks when something needs looking up. If it wants one and has
  none, the program says so once.
- `VOW_REALTIME_HEADPHONES=1` sends the microphone while a reply plays, so you can talk over the model.

## v0.82

- Video calls from an app's page, for live models like gpt-live-1.2: `page uses Microphone, Camera, Screen, WebRTC;`.
  `WebRTC` gives the page real calls, with sound and video both ways and a data channel; `Camera` and `Screen` join
  `Microphone` for `getUserMedia` and `getDisplayMedia`. Each is off unless declared, given to the app's own page
  only, held to `vow.policy`, and shown on the review card. macOS, iOS (no screen sharing there) and Windows; most
  Linux builds of WebKitGTK leave WebRTC out, and there the page is told so.
- A call can send to any address, which no page policy can limit, so the card says that in those words, and an app
  that declares WebRTC has no sealed frame. Every other app is as closed as before.
- New example `examples/live_video`: talk to GPT-Live, share the camera or the screen, and see its words. The key
  never leaves the program.
- `ws_connect_with(url, headers)` opens a WebSocket with headers such as `Authorization`. A `secret()` in a header or
  the URL goes to its own host only. On Windows a WebSocket no longer follows a redirect, and a URL with a space or
  line break in it is refused everywhere.
- `webhook_ok(secret, id, timestamp, signature, body)` checks a webhook signed the Standard Webhooks way (OpenAI,
  Resend, Svix), in constant time, and refuses one more than 5 minutes old.
- A text `const` now gets a message that says what to do; the fix it used to suggest did not compile.

## v0.81

- Different kinds of model call on the go at once. `classify_start(Union, text)` and `embed_start(text)` join
  `decide_start`: each returns an id straight away. `classify_take(Union, id, default)`, `classify_p_take`,
  `decide_take(id)` and `embed_take(id)` wait for that one answer and give it exactly as the plain call would
  (the default, -1 or an empty vector if it failed). A classify, a decide, an embed and a classify_p that take a
  test model 3 s each come back in 3 s, not 12.
- Each is asked exactly as the plain call asks it, so recordings are shared both ways and a function's examples
  are still classify_start's worked examples. Review cards still say "classifies into Mood".
- A result is taken once, by its take or by next_event. Taking it with the wrong take, twice, or with an id that
  was never started stops the program with a message saying which. ThreadSanitizer is clean.

## v0.80

- `decide_all(asks: List[Decide]) -> List[f64]` asks several yes/no questions at once, up to 8 side by side, so
  they take about as long as the slowest. `Decide { question: q, text: t, }` is one question. Answers come back
  in the same order, -1 for one that failed, as for `decide`. Each question is asked exactly as `decide` asks it,
  so a recording made with either replays with the other, and replayed tests need no key. Three questions that
  take a test model 3 s each come back in 3 s, not 9. ThreadSanitizer is clean.

## v0.79

- `<input type="file">` works in macOS apps. It opens the system's picker for one file, `multiple`, or a folder
  with `webkitdirectory`, in the page, the menu bar popover and the sealed frame. The page gets only what was
  chosen, and Cancel gives nothing. Before this it did nothing. Windows (WebView2) and Linux (WebKitGTK) already
  show their own picker.
- `key=ctrl+option+k` in `vow-menubar` makes that key work from any app: it does what a click on the item does,
  and pressing it again closes the popover. It uses the system hotkey, so no permission is asked. A malformed
  key is E0591 on every system. The menu bar item, and so the key, exist only on macOS so far.
- Probes can now check these without anyone clicking (debug builds): `VOW_APP_PICK` answers the picker unseen,
  and `_vow/click` clicks the page as a mouse would, with a real user gesture, even while the window is hidden.
  The app tests use both, and a key press is checked through the same handler the system calls.

## v0.78

- `menubar_icon("")` goes back to the icon named in `vow-menubar`. The docs now spell out that every screen's
  copy of the item changes, with the window open or closed, and that nothing takes focus.

## v0.77

- `menubar_icon(name)` (`uses Ui`) changes an app's menu bar icon while it runs: it shows another picture from
  `ui/` at once, keeping the item's template setting. It answers false for a name outside `ui/`, a file that is
  not a picture, or no menu bar item. The menu bar item exists only on macOS so far, so on Windows, Linux, iOS,
  under `--mcp` and in plain programs it answers false. The macOS app test swaps a real item's icon.

## v0.76

- W0212: a loop that takes a connection each time round (`tcp_accept`, `http_next`) with no `arena` warns
  that every request's memory is kept until the program exits. Found by sending 4,000 requests to a notes API
  written the way an agent would: memory grew to 38 MB without an arena and stayed at 2.7 MB with one. The
  server template and every example already use an arena, and none of them warn.

## v0.75

- `vowc explain E0202` explains a diagnostic, the same as `vowc doc E0202` (rustc's habit).
- An unknown command says so and names the nearest one: `vowc chek` suggests `vowc check`, `vowc compile`
  suggests `vowc build`, and `lint`, `init`, `exec` and `docs` map to Vow's names. It used to print the whole
  usage text. `vowc help` prints the usage.

## v0.74

- Lists get `xs.contains(v)`, `xs.find(v)` (the first index, -1 if absent, as for text) and `xs.reverse()`, for
  lists of numbers, bools and text. `xs.contains(3)` used to fail with "contains expects str here, not
  List[i64]".
- W0211 offers "drop 'let x = '" only when the call does something (prints, writes, runs a program...). An
  unused `var xs = list_of([1, 2])` is just "remove it".

## v0.73

- Path helpers: `path_join(dir, name)`, `path_name(p)`, `path_dir(p)` and `path_ext(p)`. They are pure text and
  give the same answers on every system: `/` and `\` both separate, `C:\` counts as a root, a join writes `/`
  (which Windows accepts), and an absolute name wins a join. Every file tool used to cut paths by hand.
- Passing a `ptr` where a handle is wanted (or the reverse) now says what handles are: "handles such as a
  database from db_open or a socket from tcp_listen and tcp_accept are i64". AGENTS.md says so too. Found
  writing a notes API the way an agent would; that, a CSV report and a folder walker otherwise worked first time.

## v0.72

- New warning W0211: a `let` or `var` that nothing reads. It is dead code, or a result that was meant to be
  checked. When the value is a call, `vowc fix` drops `let x = ` and keeps the call; name a value `_x` to keep
  it on purpose. Five such leftovers in the examples and the cookbook are gone.
- The parser crashed (a Python traceback) on a stray `example` clause after a top-level scenario. It now says a
  scenario's title goes in double quotes. Found by fuzzing the checker with every keyword and operator spliced
  into the test programs (15,000 programs, no other crash); the build fuzz (whatever the checker accepts must
  compile) and the runtime's hostile-input fuzz under AddressSanitizer found nothing.

## v0.71

More mistakes get a plain answer, and most of the mechanical ones a `vow fix`.

- Fixed automatically: a missing `;` at the end of a line, a missing `->` before a return type, `#` comments,
  `const X = 3` without a type, `"n=" + n` (becomes `f"n={n}"`), `println(a, b)` (one f-string),
  `println('x')` (single quotes make the byte 120, so this printed `120`; now an error with the fix `"x"`), and
  `s[0] == "a"` (becomes `'a'`). A char literal anywhere text is wanted gets the same error and fix.
- Explained: `for (i in ...)`, `for k, v in m`, `if c stmt` without braces, `switch`, `try`/`catch`, `?` and
  optional types, lambdas, `uses` after the body, and comparing text with a number.
- `try f()` crashed the compiler with a Python traceback: it was parsed but never checked. It is now an error
  saying Vow has no exceptions and what to use instead.

## v0.70

- A local variable no longer hides a library method of the same name: `var keys = 0; keys += m.keys().len;`
  and `var lines = 1; lines += t.lines().len;` used to fail with "'keys' is a variable, not a function".
- When a variable hides one of your own functions, the error says so and what to do: "'double' is a variable
  here, which hides the function double: rename the variable".

## v0.69

Building text in a loop is linear in every form, not just the simple one.

- v0.67 appended in place only when nothing had been allocated since the last append, so `s += f"{i},"` (the
  f-string itself is allocated first) and `s = f"{s}{name.to_upper()}"` still copied every time. The spare room
  belongs to the text whole, so later allocations do not matter: 200,000 lines with `s += f"..."` now take 28 ms.
- An `arena { ... }` block inside the loop no longer drops the fast path: a block only forgets the text (and the
  JSON lookup position from v0.68) when it frees that memory.
- `tests/ok/text_grow.vow` covers both, checked against Python and under AddressSanitizer.

## v0.68

Reading a JSON array item by item is linear.

- `json_str(doc, f"items.{i}.name")` in a loop walked the array from its start on every call, so reading every
  item took quadratic time: 16,000 items (1 MB) took 22 s. A lookup now resumes from the element the last one
  found, when it is the same text and the same array: the same loop takes 9 ms. Out-of-order and nested reads
  work as before, just without the shortcut.
- An array index too big for an integer (`items.99999999999999999999`) is "not there" instead of overflowing.
- Checked against the old runtime on 300 random documents (some cut off mid-way) with 500 paths each, and under
  AddressSanitizer. `tests/ok/json_walk.vow` keeps a smaller run.

## v0.67

Building text in a loop is linear.

- `s = f"{s}..."` and `s += t` copied the whole text every time, so a loop that built a report or a CSV line by
  line took quadratic time and memory: 40,000 lines took 1.9 s, and 160,000 used so much memory the system
  killed the program. They now append in place when nothing else has been allocated since, and otherwise copy
  into room that doubles: 40,000 lines take 2 ms, 160,000 take 14 ms.
- Earlier values stay as they were: a copy taken before the append, a slice of it, or going back to an earlier
  value and appending to that (only bytes nobody has seen are written). `tests/ok/text_grow.vow` checks this,
  and it is clean under AddressSanitizer.

## v0.66

Faster maps.

- `for k in m { ... m.get(k) ... }` finds each value with no hashing: the loop points the map's lookup cache at
  the entry it is on. Iterating 1M entries this way went from 33 ms to 2 ms (Rust's HashMap: 2.4 ms).
- `m.set(k, v)` finds the key or the slot it goes in with one probe, instead of a failed lookup and then a second
  probe to insert. The map's index takes 32-bit slots, half the memory each lookup touches. Counting 5M keys into
  1M distinct ones went from 325 ms to 235 ms; a word count over string keys is about 17% faster.
- Checked against a Python dict on 2.4M random set/remove/get/has/clear operations under AddressSanitizer,
  including the order keys come back in. `tests/ok/map_ops.vow` keeps a smaller run.

## v0.65

Found by running the library under AddressSanitizer and UBSan with hostile inputs.

- `date_valid(s)`: true if `s` is YYYY-MM-DD with a day that month has. `date_days`, `date_add_days` and
  `date_weekday` stop the program on a bad date, and there was no way to check first, so a server that read a
  date from a request could be stopped by one bad request.
- `date_days("2026-02-30")` no longer turns into 2 March: a day the month does not have (leap years counted) is
  not a date. The message now shows the text and points to `date_valid`.
- A long regex pattern (a long literal, or thousands of `a|b|...` choices) overflowed the stack and killed the
  program instead of matching. Concatenation and alternation now compile in a loop. Stacked repeats like `a***`
  are refused with a message.

## v0.64

The compiler knows the habits agents bring from other languages, says what to write instead, and `vowc fix`
rewrites them.

- `len(xs)`, `range(n)` / `range(a, b)`, `str(x)`, `int(s)`, `float(s)`, `input()`, `append(xs, v)` and similar get
  "Vow has no 'len': lengths are a field: write x.len" with a fix, instead of "unknown function" or a wrong guess
  (`int` used to suggest `print`, `str` suggested `cstr`). `sum`, `sorted`, `round`, `assert` and `printf` say what
  to write.
- Methods and fields: `.length`, `.size()`, `.count()` -> `.len`; `append`/`add` -> `push`; `toUpperCase`/`upper`,
  `toLowerCase`, `strip`, `indexOf`, `startsWith`/`startswith`, `endsWith`, `includes` -> their Vow names.
- `null`/`nil`/`None`/`undefined`, `True`/`False`, `self`/`this` name the Vow way.
- Parse errors name the habit behind them: `elif` (fixed to `else if`), `n++` (fixed to `n += 1`), tuples,
  `a if c else b` and `c ? a : b` (write `if c { a } else { b }`, which is a value).
- `m["k"]` on a map says to use `get`, `get_or`, `set` and `has`; a float literal where an integer is expected says
  to cast the integer side.

## v0.63

**Security: a frame in an app's page could call the program's functions.** Update if your app shows pages it did not write.

- On macOS, iOS and Linux, WebKit gives the page's bridge to every frame, so a script in a frame, a sandboxed one too, could
  call any `pub fn` of the app. Only the app's own page can now. Windows never had this: its frames get no bridge.
- `/_vow/sealed` is a frame made for a page the app did not write: any script runs in it, and it reaches no function, no
  network and no file. See AGENTS.md, "Showing a page the app did not write".

## v0.62

An app can see its own page: `page_picture`.

- `page_picture(width)` (Ui) gives the app's page as it looks now, a JPEG, with no screen recording permission: an app
  that shows what a model made can show the model how it came out. macOS; "" elsewhere and under `--mcp`.
- `chat_add_image` and `ask_image` in a function with `Fs(read, "folder")` checked the chat or the prompt as if it were
  the file's path, so they always stopped the program, and never looked at the path. The path is checked now.
- A link in a frame inside an app's page no longer opens the browser (macOS, iOS): a script in a sandboxed frame could press
  its own link and carry out what it had been shown in the address. Links in the app's own page open as before.
- A streamed reply from Claude may run to 32,000 tokens, twice what it could, so a long document is not cut off. A
  reply that is not streamed keeps its 16,000.

## v0.61.1

An app's front window is one with room to work in.

- An app that keeps a small button or badge floating over the screen had that taken for its front window, so
  `screen_shot`, `ui_text`, `ui_find`, `window_focus` and the rest saw 72 pixels of nothing. The first window at least
  100 by 100 is taken now; a small one only when the app has no other.

## v0.61

Escape can stop an app's work and leave the app open: `stop_events` and `control_resume`.

- After `stop_events()` (Control), pressing Escape no longer ends the program. `next_event()` gives a `"stop"` event,
  and from the moment the key is down every click, key and typed letter is refused (false), one half done included,
  until the program calls `control_resume()`. An app drops the work it had going and carries on.
- Programs that do not call it are as before: Escape ends them (exit 130).
- macOS, Windows and Linux (X11).

## v0.60

Programs can move and size windows: `window_place` and `screen_room`.

- `window_place(app, x, y, width, height) -> bool` (Control) moves and sizes an app's front ordinary window, in the
  coordinates `windows()` gives, on any screen, without bringing the app forward. A minimised, maximised or full screen
  window comes out of that first. True when it is where you asked, at that size or as near as its own size limits
  allow. `Control("App")`, `VOW_AUDIT`, `VOW_CONFIRM`, waiting for the person and the Escape stop key all apply.
- `screen_room(app) -> str` (Screen) is the usable part of the screen that window is mostly on, clear of the menu bar,
  Dock or taskbar: `{"x", "y", "width", "height"}`, or `""` when the app has no window.
- Both work on the program's own window too, by its app name, and never pick a panel or a menu bar popover.
- macOS (Accessibility, AppKit for the program's own window), Windows and Linux (X11). iOS refuses both (E0593).

## v0.58

A menu bar popover's arrow is the colour of its page; `ui_scroll` on Windows stops at the ends like elsewhere.

- On macOS the popover's arrow was drawn in the system's grey glass, while the page painted only the part below it,
  so a page with its own background had an arrow of another colour. The popover now takes the page's background
  (its `body`, else `html`) each time it opens, arrow included. A page with no background keeps the system's glass.
- `ui_scroll` on Windows stops at the top or bottom and returns true, as on macOS and Linux; before, it returned
  false when it reached either end. False still means nothing there scrolls.

## v0.57

App pages in TypeScript and React, checked against the program.

- `ui/vow.d.ts`: `vowc check`, `build` and `run` of an app (a file with `ui/index.html` beside it and pub
  functions, or `--app`) write the page's view of the program: `vow` with each pub fn typed and returning a
  Promise, the structs and named types they use as `Vow.Name`, and each function's comment, effects and examples
  as its doc comment, plus `vowSecret`, `vowCamera` and `vowWindow`. A `--web` program's `ui/vow.d.ts` types the
  `Vow` loader.
- E0599: a page call `vow.NAME(...)` to a name that is not a pub fn, or with the wrong number of arguments, in any
  .html, .js, .jsx, .ts or .tsx file of `ui/`, plain JS pages included. Comments, strings and HTML text are
  skipped. `vowc fix` renames a call that is a near miss for a pub fn.
- Pages in TypeScript and React: with `ui/src/main.tsx` (or `main.ts`, `main.jsx`), `vowc build` and `run` of an
  app or a --web program bundle it with esbuild into `ui/dist/main.js`, and `vowc run --app` rebuilds it on every save.
  tsc checks the types first; each error is E0600 at its file and line, and W0600 says when there was no tsc. Built
  apps and web folders carry `dist/`, not the sources or `node_modules`, on macOS, Windows, Linux and iOS.
- esbuild and tsc come from `ui/node_modules`, then PATH. Otherwise `VOW_FETCH_ESBUILD=1` (or a yes in a terminal) lets
  vowc download esbuild 0.28.2 from the npm registry into its cache, checked against its sha512. Nothing is downloaded
  unasked.
- `vowc new NAME --app --react`: a React + TypeScript page calling two pub functions, one returning a struct.
  `vowc new NAME --web --react`: a React page that runs the program in the browser. `cd ui && npm install` once.
- Struct and `type` declarations keep the `//` comment above them, as functions do.

## v0.56

Read and act on the app the person is using, from any app's menu bar or window.

- `front_app()` names the app the person is using. This program's own window and menu bar popover do not count, so
  an assistant opened from the menu bar sees the app the person came from.
- `ui_text(app)` reads the text of app's front window without bringing it forward: text, headings, links and the
  values of fields, in reading order, each line once, at most 60 KB, including what is scrolled out of view where
  the app exposes it. Password fields are never read. Chrome, Edge, Arc and Electron apps are asked to expose their
  web content. macOS Accessibility, Windows UI Automation, Linux AT-SPI.
- `ui_scroll(app, pages)` scrolls app's front window by pages without moving the pointer or bringing it forward
  (`uses Control(app)`; waits for the person and is audited like other Control calls). macOS: the scroll bar, else a
  scroll event sent to that app alone; Windows: ScrollPattern; Linux: AT-SPI scroll bars.
- Apps on several screens: the window stays on the screen it was last on, and opened from the menu bar (the item or
  its popover) a hidden window comes up on that screen. The popover opens under the item that was clicked. The first
  launch centres on the screen with the pointer, not the main display.

## v0.55

`vowc fix` on a module applies the fixes `vowc check` shows for it.

- `vowc fix FILE` on a module (a file with no `fn main` that a program imports) now fixes it inside its program,
  as `vowc check FILE` does. Before, it checked the file on its own, so the E0208 that `check` showed (with its `pub`
  for the file that declares the name) never got applied, and fix could rename the call to a wrong name instead.


## v0.54

Keys a person enters go straight to the system keychain, for any key, not only model keys.

- `page uses Secret("STRIPE_KEY")` lets an app's page keep that key itself: `await vowSecret.save(name, value)`
  puts it in the keychain (macOS Keychain, Windows Credential Manager, the Secret Service on Linux, the app's own
  keychain on iOS) and `vowSecret.forget(name)` takes it out. The value never passes through a `pub fn`, main's loop or
  the log, so no code in the program can leak it. A name the program did not list is refused. The review card says
  which keys the page keeps. Plain `Secret` (any key) or a bad name is E0598.
- `ask_secret(name, prompt)` asks for a key at the terminal with typing hidden and keeps it in the keychain the
  same way (`uses Secret, Io`). False with no terminal.
- `realtime_open` finds `OPENAI_API_KEY` in the keychain, like the other model calls; it only read the environment.

## v0.53

Fewer ways to get JSON and f-strings wrong, and faster tests on big programs.

- f-strings take quotes inside braces escaped all through, as other languages write them:
  `f"{s.replace(\",\", \";\")}"` now means `f"{s.replace(",", ";")}"` instead of failing to parse.
  Bare quotes work as before.
- `\u00e9` escapes a Unicode character, in strings and f-strings; a JSON-style surrogate pair
  (`\uD83D\uDE00`) is one character. Half a pair, or fewer than four hex digits, is E0004.
- `json_str` of an object or a list gives its JSON text. Before, it gave the default, so a field that
  held an object read as if it were missing. Only a missing path or `null` gives the default now.
- `json_len` of a missing path, or of a value that is not a list or object, is 0 (it was -1).
  `json_has` tells missing from empty.
- A `Json` type for text that is already JSON. `to_json` puts a `Json` field or list element in as it is,
  not as a quoted string, and `from_json` gives it back as text, so a struct with `talk: List[Json]`
  replaces JSON built by hand in an f-string. `""` is written as `null`; text that is not JSON stops the
  program. Library calls take a `Json` value where they read text.
- `vowc check FILE` and `vowc test FILE` work on one file of a program: a file with no `fn main` that a
  program in its folder imports is checked inside that program, and only its own errors are shown, with
  a count of any in other files. `vowc test FILE` runs only that file's examples, scenarios and
  deliberate changes, and writes `FILE.tested.json`.
- `vowc test` tries each deliberate change to a body only against the tests that reach that function.
  On a 31,000-line app that took the run from about 3 minutes to about 35 seconds, with the same result
  for every change.

## v0.52

An app's page shows no Write with Siri button over its text fields on macOS 27, which ignores the Writing Tools
setting the shell already turns off: the web view no longer reports where the selection sits on screen.

## v0.51

classify, decide and choose fall back to the chat model when the decision model fails, instead of giving the
default. A decision model that refuses outright (HTTP 4xx: a model the service no longer knows, a key without
access) is not asked again for the rest of the run; one that is down (5xx, no network) is tried again next time.

## v0.50

A program sets its own model settings: `model_set("model", "openai:gpt-6.2-sol")`, `model_set("url", ...)`,
and extra, timeout, embed_model, embed_url, ollama_host, ollama_cloud_url and decide_model the same way, so an app
keeps them in its own settings instead of starting with environment variables. `model_setting(name)` reads what
calls use now. A value the program set wins; otherwise the environment's is used as before, so nothing that sets
VOW_MODEL and the rest changes. Keys stay in the keychain under their own names.

## v0.49

Examples and scenarios may use randomness. `vowc test` seeds `Rand` (VOW_RANDOM_SEED, 1 unless you set it), so a function
that seals text or makes a token can carry examples like `example unseal(k, seal_note(k, "hi"), "?") == "hi"`,
and they give the same answer every run. Only debug builds read the seed: a release build always gets the
system's randomness. Before this, any function that called `seal` could have no examples at all.

## v0.48

Sealing, and model calls that wait as long as you say.

- `seal(key, text)` and `unseal(key, sealed, fallback)`: authenticated encryption (ChaCha20-Poly1305, RFC 8439) for
  data a program keeps, with a fresh random nonce each time. The key is any text, read through a `secret()`
  stand-in, so a key made with `keychain_set("VAULT_KEY", random_token(32))` never enters the program. A wrong key,
  a changed byte or text that was never sealed gives `fallback`. Written in the runtime, so it is the same on macOS,
  Linux, Windows and iOS.
- AGENTS.md shows `seal` and `verify_user`, so a model drafting a vault or a locked note uses them instead of
  inventing its own cipher.
- A function's `timeout N` clause now bounds every model call in it that waits for an answer (`chat_turn`,
  `ask_json`, `ask_image` and the rest), as it already did `ask` and `ask_system`. Before, those fell back to
  `VOW_MODEL_TIMEOUT` (120 seconds), so a slow thinking model was cut off however long the function allowed.

## v0.47

Checking it's you, and Ollama's cloud.

- `verify_user(reason)` shows the system's own fingerprint, face or password prompt, with `reason` as the
  explanation, and is true only if the person passes. Cancelling, failing, or no check being set up is false,
  with why on stderr; it never stops the program. It needs the new `Presence` effect, which review cards read as
  "asks you to prove you're there (fingerprint, face or password)". `vow.policy` must allow it, and like the
  other desktop effects a program that may use it runs without the OS sandbox.
- macOS uses Touch ID through LocalAuthentication, with the login password as the fallback, so a Mac with no
  Touch ID can still check (the password proves the same person). iOS uses Face ID or Touch ID, or the passcode.
  Windows uses Windows Hello (face, fingerprint or PIN), over the window in front. Linux uses fprintd's
  `fprintd-verify`; it has no password fallback, because polkit only has admin checks, which another person's
  admin password could pass.
- It is a local presence check, not a passkey: nothing is signed or sent anywhere.
- `VOW_PRESENCE=yes` or `no` answers without asking, for tests, in debug builds only; a release build ignores it.
  Every call is logged under `VOW_AUDIT`.
- `ollama-cloud:NAME` runs a model on Ollama's cloud (ollama.com), with `OLLAMA_API_KEY` from the environment
  or the keychain. It is never sent the OpenAI or Anthropic key, and with no key it says so and sends nothing.

## v0.46

A new docs site.

- A Language guide of six new pages, each with runnable programs that the test suite compiles and tests:
  Basics, Functions and contracts, Effects, Data, Memory and safety, and Modules and programs. Every
  output and error shown on them was produced by the compiler.
- Built with Vow: Noson, Space, Creed, kin and Airlock, each with a screenshot and lines from its own
  `vowc review`.
- A new look: a dark hero with an install line, a compile-time example, speed as bars, icons on the
  feature cards, framed code blocks with their file name, callouts with icons, styled tables, a footer
  with every section, a social preview image, and a nav row on phones.
- Doc fixes the new pages turned up: map keys are `i64` or `str` (not any integer); plain strings may span
  lines; E0002 means no closing quote before the end of the file.

## v0.45

The docs are held to the compiler.

- `tools/doc_check.py` (run by `tests/run.py`) reads every Vow snippet in README.md, AGENTS.md, the spec and
  every docs page. Each may only call library functions that exist, or functions defined on the same page (a
  snippet that leans on the reader's own functions says so in a `// defined elsewhere:` line), name effects
  that exist and use Vow syntax (no `&&`, `||`, `!x`, `++`; the errors page shows wrong code on purpose, so
  only its names are checked). Every diagnostic code the docs mention must exist, and a Markdown file with an
  unclosed code block fails.
- Every whole program on every docs page (not only the tutorial, cookbook and language tour) is compiled and its
  examples run.
- It found and fixed: a missing code fence in AGENTS.md that turned the rest of the file inside out on GitHub
  (and in every project `vowc new` made), and the spec's E0311 and E0410, two rules about declaring `Alloc` that
  went away when `Alloc` became inferred.

## v0.44

Review a pull request by its headers.

- `vowc review FILES --base REF` now shows, besides what the program may do, what each function promises:
  each requires, ensures and example added (`+`) or taken away (`-`), and signature changes. Then the bodies:
  a body that changed under the same header (its ensures and examples are what check it), and a changed or new
  body that nothing in its header checks, which the person should read. Moving or reformatting a function is not
  a change. A last line names changed functions the last `vowc test` didn't reach.
- `--markdown` writes it as a pull request comment, with the review cards of what changed.
- `review-action/`: a GitHub Action (`uses: helloodokai/vow/review-action@v0.44.0`) that runs `vowc test`, then
  posts that comment on each pull request and updates it on every push. It runs on `pull_request`, so pull
  requests from forks never get a token that can write. See Trust and policy in the docs.

## v0.43.1

- macOS: a menu bar app no longer crashes when its window is closed and opened again. The window was made in code,
  so closing it also freed it, and `vowWindow.show()` or the Dock icon then reached freed memory. The window (and the
  overlay's) now stays alive when closed. On Windows and Linux closing the window still ends the app, so nothing can
  reach a closed window there; `vowWindow.show()` does nothing.


## v0.43

An app's page has no WebRTC. v0.41 let a page with `page uses Net("host")` open a call, guarded by a script, but a
call's media goes to whatever address its offer and answer name and no Content Security Policy covers it. A hostile
page could write its own SDP, or take a fresh `RTCPeerConnection` from an empty iframe, and send the microphone
anywhere. That broke the promise that the `page` line says everything the page can reach, so WebRTC is now off in the
engine, for every frame, declared host or not.

- macOS and iOS: WebKit's own PeerConnectionEnabled switch, for every frame of the view. A WebKit without the switch
  would leave the page that way out, so the app does not open and says why.
- Linux: WebKitGTK's `enable-webrtc` is always false (Ubuntu's WebKitGTK has no WebRTC at all).
- Windows: Chromium cannot remove `RTCPeerConnection`. The page's script replaces it in every frame (WebView2 runs
  it in each, empty iframes included), and underneath a call gets no address to reach. WebView2 starts with UDP
  off for WebRTC and every TCP connection through a proxy at 127.0.0.1:1 that answers nothing; the declared host
  alone goes direct, and `<-loopback>` takes away Chromium's own exception for this machine.
- The page's `RTCPeerConnection` throws `NotSupportedError` saying to stream to the host over a WebSocket (or, with
  no host, to use `realtime_open` in the program). The CSP adds `child-src 'none'` beside `frame-src 'none'`.
- Tests: a hostile page tries the constructor, a STUN server, and a constructor from an empty, `srcdoc`, sandboxed and
  `javascript:` iframe, a worker and a popup, then connects two of whatever it finds with SDP of its own. No realm
  connects, and the CSP holds in each. Every OS in CI.
- Review cards: `page | its page talks only to api.openai.com (https and wss, no WebRTC); ...`.
- `examples/live_voice` streams the microphone to OpenAI Realtime over a WebSocket (24 kHz PCM from an AudioWorklet)
  and plays the reply as it comes; the web view's echo cancellation still lets you talk over it. CI runs its page
  against an echo server standing in for OpenAI.
- realtime: the conversation's thread reads what has arrived before it sends. A model that answered and hung up
  while the microphone still had sound queued lost its answer to the failed send (a flaky macOS test).

## v0.42

Vow's claims now match exactly what it enforces.

- Review cards no longer understate the escape hatches. `Proc` reads `runs other programs, which can do
  anything you can`, and `Ffi` and `link` read the same for C code, unless the `vow.policy` OS sandbox holds the
  program, in which case the card says what it holds them to (`reads files only under "data", no network`).
  With a `vow.policy`, main's card says whether the program runs inside the OS sandbox or without it because the
  policy allows a desktop effect. `vowc manifest` has the same words in a `may` field, and MCP tool descriptions
  use them too. `tools/explain.vow` and the viewer say the same.
- `vowc test` now runs the mutation check every time: small deliberate changes to each body (`<` to `<=`, `+` to
  `-`, a number off by one, `and` to `or`), rerunning the tests for each. Each change no test notices is a W0610
  warning naming the function, line and change, with what to do:
  "fn money line 38: changing < to <= kept every test passing; add an example or an ensures that tells them apart".
  Warnings, not failures: some changes no test can tell apart. On the 40 programs in `examples/` and the six in
  `bench/` it adds a median of about 0.05 seconds and at most 6, so the full pass is the default; `--strength`
  still prints the per-function table.
- New page: [What Vow guarantees, and what it doesn't](https://helloodokai.github.io/vow/guarantees.html), linked
  from the README and AGENTS.md. README, AGENTS.md, the spec and the docs were checked for wording that implied
  proof; contracts are checked, not proven, and integer overflow is checked in debug builds only.
- Speed claims: `sh bench/run.sh` now prints the machine, compiler versions and exact flags (Vow with `--release`,
  never `--unchecked`) with the table, and `bench/README.md` has the latest run. A fresh run on an M3 Max did not
  hold up "faster on four of six": Vow is on par with Rust on numeric code (0.96 to 1.07), about 8 times faster on
  binary_trees and 1.5 times slower on collections. The README, the FAQ, the home page and the spec say that now.

## v0.41

`page uses`: an app's page can talk to one named service and use the microphone, and nothing more. Enough for
live voice with OpenAI Realtime over WebRTC, with the real key kept in the program.

```
page uses Net("api.openai.com"), Microphone;
```

- `Net("host")` adds that one host, and only it, to the page's CSP `connect-src` (`https://host wss://host`). On
  Windows, https to that host is the only request not answered inside the process. Plain `Net`, a second host,
  wildcards, addresses, `localhost`, ports, `Net(read, ...)`, other effects or a second `page` line are E0598; the
  line must fit `vow.policy` (E0560) and is E0550 in a `--web` build.
- `Microphone` lets the page's `getUserMedia` have the microphone, granted only for the app's own page: WKWebView's
  media capture delegate on macOS and iOS, WebView2's PermissionRequested on Windows, WebKitGTK's permission-request
  on Linux (media streams switched on only when declared, WebRTC only with a host). An undeclared microphone is
  refused with `NotAllowedError` saying what to declare; the camera is always refused; every decision is a line on
  stderr. The microphone prompt text goes in the macOS and iOS bundle only when declared. Before, a Windows page
  could ask WebView2 for the microphone and get its own prompt.
- A call (`RTCPeerConnection`) needs the host and may not name STUN or TURN servers. A web view without media
  capture or WebRTC (some Linux builds of WebKitGTK) answers `NotSupportedError` saying what to do instead.
- Review cards: `page | its page talks only to api.openai.com (https and wss); its page listens through the microphone | main.vow:6`.
- Example: `examples/live_voice` talks with a realtime model from the page.

## v0.40

Realtime voice: talk with a model speech to speech. The microphone streams to it and its spoken reply plays as it
arrives, instead of the record, transcribe, chat_stream, speak loop.

```
let talk = realtime_open("You are brief.");     // Model, Speech: replies are spoken aloud
let ok = realtime_listen(talk);                 // Microphone: streams to the model
let ev = realtime_next(talk, 60000);            // RealtimeEvent: "heard", "reply", "done", "timeout", "closed"
```

- Five functions: `realtime_open`, `realtime_listen`, `realtime_say` (typed text), `realtime_next` and
  `realtime_close`. One thread per conversation owns the WebSocket; the model's turn-taking decides when you have
  stopped talking. The microphone is not sent while a reply plays, so the model does not hear itself.
- Any OpenAI-compatible realtime endpoint: `VOW_REALTIME_URL`, else OpenAI's `gpt-realtime` with `OPENAI_API_KEY`.
  The WebSocket client (`ws_connect`'s, libcurl on macOS and Linux, WinHTTP on Windows) now sends a header, so no
  new dependency.
- Sound both ways is 24 kHz mono 16-bit: AudioQueue on macOS, waveIn and waveOut on Windows, arecord and aplay on
  Linux. With no speakers the words still come; with no microphone `realtime_listen` says why.
- Review cards: a function with both Model and Microphone "may send what it hears to AI models".
- `VOW_MODEL_CASSETTE` records and replays a conversation's words, with no network, microphone or speakers, so CI
  tests it with no key. Replay waits for the program to type what was typed.
- iOS builds stop with E0597: Vow has no WebSocket client there yet.
- CI replays a conversation, runs one live against a stand-in realtime server (key, instructions and typed text
  arrive, the reply streams back, recording it replays the same), and with sound and the microphone on, checks
  nothing hangs.
- Example: `examples/realtime`.


## v0.39

Where the device is, and the person's photos. Both only read.

```
let here = location();                  // Location: a Place with ok, lat, lon, meters
let newest = photos(20);                // Photos: JSON [{"id", "name", "taken"}], newest first
let bytes = photo_data(json_str(newest, "0.id", ""));
```

- Two new effects, `Location` (`location`) and `Photos` (`photos`, `photo_data`). Review cards say "knows where
  this device is" and "reads your photos".
- macOS and iOS use CoreLocation and the Photos library (`photo_data` gives a JPEG, from iCloud if need be), with
  the words the system shows when it asks. Windows uses its location service, Linux uses GeoClue, and both read
  the Pictures folder.
- `photo_data` reads only what `photos` can give: a path outside the Pictures folder, a `..` or a file that isn't
  an image is refused. So `Photos` can't be used to read other files.
- `VOW_LOCATION="lat,lon[,meters]"` fixes the answer, for tests and machines with no location service.
- CI lists a Pictures folder newest first and reads each photo (Linux and Windows), refuses paths outside it,
  checks the real location service fails cleanly, and checks macOS says why when Photos isn't allowed. The PowerShell
  runner the voice functions use is now shared in `vow_desktop.h`.
- Example: `examples/photo_day` shows where you are and the photos you took today.


## v0.38

Talking with a model by voice: speech in, a streamed reply spoken a sentence at a time.

```
import "talk" as talk;      // examples/voice_chat/talk.vow
let reply = talk.answer_aloud(chat_add(chat, "user", transcribe(record_audio(5))));
```

- `examples/voice_chat` listens, transcribes on the device, sends only the text to the model, and speaks the reply
  as each sentence of `chat_stream` completes, so the first words come before the reply is done. Its `talk.vow`
  module (`sentence_end`, `answer_aloud`) is small enough to copy.
- `speak` now asks first under `VOW_CONFIRM`, like every other desktop action.
- CI streams a reply from a local fake model and checks each sentence is spoken in order as it arrives, and on
  Linux and Windows runs the whole loop: spoken words to text, to the model, and the reply spoken.

## v0.37.1

`--mcp` runs `fn main` as the loop, the way `--app` does. Before, `vowc run FILE --mcp` and `vowc build --mcp`
skipped main, so work a tool call started in the background never landed anywhere.

- When the file's `fn main` calls `next_event`, each `tools/call` is a `"call"` event (id, name, the arguments as
  text). `run_call(id)` runs the pub fn and answers the JSON-RPC request; `reply` and `reply_error` work too.
  `http_start`, `ask_start` and timers land in the same loop. An unknown tool or bad arguments are refused before
  main sees them.
- `page_send(text)` goes out on stdout as an MCP log message:
  `{"jsonrpc":"2.0","method":"notifications/message","params":{"level":"info","logger":"page_send","data":TEXT}}`.
  The server says `"logging":{}` in its capabilities.
- When stdin closes, `next_event` gives `"shutdown"` once every call that came in has its answer. A loop that asks
  for another event after that ends the program.
- Without `fn main`, or with one that never takes events, `--mcp` is unchanged. Mac, Linux and Windows.

## v0.37

Speech and the microphone, all on the device.

```
fn hear(seconds: i64) -> str uses Microphone, Speech, Alloc { return transcribe(record_audio(seconds)); }
let ok = speak("Done");
```

- Two new effects: `Speech` (`speak`, `speech_wav`, `transcribe`) and `Microphone` (`record_audio`). Review cards
  say "speaks, and turns speech into text, on this device" and "listens through the microphone".
- Nothing is sent anywhere. macOS and iOS use their own voice and recognizer, with on-device recognition required.
  Windows uses System.Speech and waveIn. Linux uses espeak-ng, pocketsphinx (or whisper.cpp when
  `VOW_WHISPER_MODEL` names a model) and arecord.
- WAVs come back 16 kHz, mono and 16-bit, and `transcribe` takes any PCM WAV.
- Command-line programs and apps carry the words macOS and iOS show when they ask for the microphone or speech
  recognition. `VOW_CONFIRM` asks before every recording, and `VOW_AUDIT` logs each call.
- CI turns text into a WAV and back into its words (Linux), checks recording fails cleanly with no microphone, and
  builds an iOS app that speaks, listens and records. Web pages get E0550.
- Example: `examples/voice_note` records a few seconds and adds what was said to notes.txt.

## v0.36

`Net(read)`: a function that may only read from the network. GET and HEAD, nothing that sends.

```
fn inbox(token: str) -> str uses Net(read, "gmail.googleapis.com"), Secret, Alloc { ... }
```

- `Net(read)` and `Net(read, "host", ...)` allow `http_get`, `http_get_all`, and `http_request`, `http_send`,
  `http_start` and `http_all` with GET or HEAD. `Net(write, ...)` may send too, the same as `Net` or `Net("host")`.
  A `Net(read)` function can be called from a `Net` one, not the other way round.
- Sending from a `Net(read)` function is E0596: `http_post`, sockets, servers, a literal method other than GET or
  HEAD, or a call to a `Net(write)` function. `vowc fix` widens it to `Net(write, ...)`. A method computed at run
  time is refused then (exit 101), like a host outside the list, and so is a 307 or 308 redirect that would resend
  a POST to a read-only host.
- Review cards: `network only to gmail.googleapis.com (reading only)`, or `network access (any host, reading only)`.
  Several hosts are now joined with ", ".


## v0.34.1

- Scheduled runs start in the folder `schedule_add` was called from (its real path), so relative paths like
  `app.db` mean the same as when the schedule was added. launchd gets `WorkingDirectory`, the systemd service
  `WorkingDirectory=`, the Task Scheduler action its working directory. `schedules()` gives it as `dir`.
- On macOS, `notify` from a program inside an .app bundle comes from that app: its name and icon, and a click
  opens it. That holds for a `--app` build and for a binary in `X.app/Contents/MacOS` started straight by launchd.
  It goes through UNUserNotificationCenter; the first time macOS asks the person, and `notify` waits up to a
  minute for the answer. Other programs still use osascript. Windows and Linux are unchanged.
- Local time. `now_local()` is `now_utc()` on this machine's clock. `local_time(utc)` and `utc_time(local)`
  convert "YYYY-MM-DD HH:MM" (seconds optional) with the zone's rules for that date, so a time across a
  daylight-saving change is right. A date alone comes back unchanged. A local time a clock change skips or
  repeats gets the system's usual answer (mktime with tm_isdst -1; Windows' own conversion). All use `Clock`.

## v0.34

Drawing on top of the screen, and the system's file dialogs, with a new file scope so a program can work on a file
the person picks without wider file access.

```
fn count(path: str) -> i64 uses Fs(read, picked), Alloc { return read_file(path).words().len; }
let p = pick_file("Choose a text file");          // Pick; "" if cancelled
let ok = overlay_box(120, 80, 300, 40, "here");    // Overlay; clicks pass through
```

- Two new effects: `Overlay` (`overlay_box`, `overlay_text`, `overlay_clear`) and `Pick` (`pick_file`, `pick_folder`,
  `pick_save`).
- `Fs(read, picked)` and `Fs(write, picked)` reach only what was picked, and what's inside a picked folder.
- The overlay is a see-through window that every click passes through, run in a helper copy of the program so it
  works from a plain command-line program. It's an NSWindow on macOS, a layered window on Windows, and a shaped X11
  window on Linux (no compositor needed).
- Dialogs: NSOpenPanel and NSSavePanel, the Windows file dialog, and zenity or kdialog on Linux.
- CI draws a box, checks a screenshot for it, clears it, and drives the open and save dialogs as a person would on
  Linux and Windows. iOS apps get E0595 for Overlay, and web pages E0550.
- Example: `examples/word_count_pick` counts words in a file you pick and saves the counts where you choose.


## v0.33.1

- `--app` windows no longer show Apple's Writing Tools button on text fields. WebKit ignores the page's
  `writingsuggestions`, `spellcheck` and `autocorrect` for it, so the runtime turns it off on the web view
  itself (macOS 15+, iOS 18+). Windows and Linux web views have no such button.


## v0.33

Running later, while the program is closed. A new effect, `Schedule`, with `(read)` or `(write)`. A program only
ever schedules itself, with the arguments it gives, so the effect can't be used to plant some other command.

```
fn install(file: str) -> bool uses Schedule(write), Alloc {
    return schedule_add("nightly", "daily 02:00", list_of(["copy", file]));
}
if scheduled_as() == "nightly" { ... }      // started by that schedule; "" by hand
```

- `schedule_add`, `schedule_remove`, `schedules` and `scheduled_as`. Times: "2026-12-24 09:00", "daily 09:00",
  "weekly mon 09:00", "every 15m", "every 2h" and "login".
- macOS uses a launchd agent, Linux a systemd user timer, Windows a Task Scheduler task. CI adds a real one on
  each, has the system run it, and removes it.
- `VOW_AUDIT` logs each change and `VOW_CONFIRM=1` asks first. A `vowc run` build is refused, since it's deleted
  when it ends. iOS apps get E0594 and web pages E0550.
- Example: `examples/nightly` keeps a dated copy of a file every night.


## v0.32

A contract is a contract. `requires`, `ensures` and invariants are now checked in release builds too, and a
broken one stops the program (exit 101), the same as in debug. Only `--release --unchecked` turns them back
into optimiser assumptions.

`vowc test` holds contracts to two more rules, and fails when either is broken:

- **Every contract must be reached by a test.** It counts how often each clause was checked by examples,
  scenarios and generated inputs. A clause no test reached is only a promise, so it fails. Functions using
  effects beyond what scenarios may use (`Net`, `Proc`, `Model`, `Clock`, ...) are exempt.
- **An ensures must say what the result is.** `ensures result >= lo and result <= hi` alone lets a body that
  always returns `lo` pass, so a function whose ensures only bound the result fails. Pin it
  (`ensures x < lo or x > hi or result == x`) or, when a bound is all there is, say so:

```
fn fib(n: i64) -> i64
  requires n >= 0
  ensures at least result >= 0
  example fib(10) == 55
```

`vowc test` writes what it reached to `NAME.tested.json` beside the entry file, and review cards say what
tests did with each function's contracts:

```
clip(x, lo, hi) -> i64 | pure | 1 requires, 2 ensures, 2 examples | tested: 51 calls (examples, generated) | main.vow:3
refund(order, amount) -> Refund | changes the database; network only to api.stripe.com | 1 requires | untestable: uses Net | main.vow:12
```

`untested: requires #1` (no test reached it), `untested: changed since the last vowc test`,
`weak: its ensures only bound the result` and `bound on purpose: ensures #1` are the other things a card can say.

Upgrading: run `vowc test`. Each failure names the clause; add an example that reaches it, or write
`ensures at least` where a bound is all you mean.


## v0.31

Seeing the screen and controlling the computer, so an agent can work in apps that have no API. Two new effects,
each able to name the apps it may touch: `Screen("Notes")` sees only Notes, `Control("Notes")` types and clicks
only while Notes is in front. The names are enforced at run time on every call, so a prompt cannot talk a
program into another app.

```
fn save_note(text: str) -> bool uses Screen("Notes"), Control("Notes"), Alloc {
    if not window_focus("Notes") { return false; }
    let ok = type_text(text);
    return ui_press("Notes", "Done") or press_keys("mod+s");
}
let shot = screen_shot("", 1280);        // a PNG, ready for try_ask_json_image
```

- `screen_size`, `screen_shot`, `windows` and `ui_find` (Screen); `window_focus`, `mouse_click`, `type_text`,
  `press_keys` and `ui_press` (Control).
- Built into every program: while the person uses the mouse or keyboard, actions wait until 1.5 s after they
  stop, and pressing Escape stops the program (exit 130). `VOW_AUDIT` logs each action, never the typed text;
  `VOW_CONFIRM=1` asks before each.
- macOS (ScreenCaptureKit, CGEvent, Accessibility; asks the person once for each), Windows (GDI, SendInput,
  UI Automation) and Linux on X11 (Xlib, XTest, AT-SPI, loaded at run time). Wayland says why it cannot;
  an iOS app using either effect is E0593, and a web page E0550.
- Example: `examples/screen_helper` asks a model where something is in TextEdit and clicks it.


## v0.30

Calendar, reminders and contacts, with the same safety as everything else. Three new effects, each with
`(read)` or `(write)`: `Calendar`, `Reminders` and `Contacts`. A function that only adds events says
`Calendar(write)`, and a reviewer sees exactly that on its review card.

```
let week = calendar_events("2026-12-18", "2026-12-25");      // JSON: id, title, start, end, all_day, ...
let id = calendar_add("Dentist", "2026-12-19 09:30", "2026-12-19 10:00", "");
let todo = reminders(false);
reminder_done(reminder_add("Call the bank", "2026-12-20", ""));
let ada = contacts_find("ada");
```

- On macOS and iOS these are the system's own Calendar, Reminders and Contacts (EventKit and Contacts). The
  system asks the person the first time, with words the build puts in the app's (or the program's own)
  Info.plist. A program that adds events but never reads them asks for add-only access.
- On every system, `VOW_CALENDAR_DIR`, `VOW_REMINDERS_DIR` and `VOW_CONTACTS_DIR` name folders of standard
  `.ics` and `.vcf` files: what vdirsyncer, khal and khard keep, and what calendar apps export. On Linux this is
  the way in; on Windows too for now (its own stores need a packaged app).
- Every read and change goes through `VOW_AUDIT`, which never logs an email address, phone number or notes,
  and every change through `VOW_CONFIRM`. Bad times, titles with line breaks and email addresses without `@`
  stop the program with a clear message.
- Web builds refuse the three effects (E0550). New example `examples/agenda`.
- Tested on Linux, macOS and Windows with the same folders, and in the iOS Simulator against its own stores.


## v0.29

Many slow things at once, in every kind of program. `ask_start`, `ask_json_start`, `decide_start`, `http_start`
and `redirect_wait` start their work and return an id straight away; each result arrives later as one event with
that id, from `next_event()` or, in a server, from `http_next` (which now gets timers too). A program can ask the
model five questions, fetch three pages and wait for a sign-in all at once, and still handle one thing at a time:

```
let a = ask_start("Answer briefly.", "Why is the sky blue?");
let d = http_start("GET", "https://example.com/", list(str), "");
while true {
    arena {
        let e = next_event();
        if e.id == a { println(e.text); }                    // .ok false: .text says why
        if e.id == d { println(f"status {e.code}"); }
    }
}
```

- Every check the waiting form makes happens when the job starts: a host outside the function's `Net` stops the
  program at that line. Jobs run on worker threads with their own memory; no Vow code runs there.
- `redirect_wait(port, page)` waits on 127.0.0.1 for a sign-in's redirect back, answers it with your page and
  gives the path and query as the event's text. It listens before it returns and gives up after 10 minutes.
- `timer_at("2026-12-24 09:00")`: a timer at a clock time (UTC, as `now_utc` writes it).
- Apps with `fn main`: main becomes the app's one loop. Each `vow.NAME(...)` from the page is a `"call"` event,
  answered now or later with `run_call(id)` (the pub fn the usual way), `reply(id, text)` or
  `reply_error(id, why)`. `page_send(text)` reaches the page's `vow.on(text => ...)` handlers unasked, so pages
  stop polling. `run_call` may do whatever the app's pub fns may, and the checker holds its callers to that.
  Apps without `fn main` work exactly as before. macOS, Windows, Linux and iOS.
- `LoopEvent` gains `name`, `ok` and `code`; `HttpEvent` gains `ok` and `code`.
- New example: `examples/ask_app`, several questions to the model at once, each answer filled in as it lands.


## v0.28

The desktop, and one loop for everything that happens. Programs can now use the clipboard, show notifications
and open links, documents and apps, on macOS, Windows, Linux and iOS, and each of these is an effect a reviewer sees:

```
fn main() uses Io, Alloc, Clipboard(read), Notify, Clock {
    clipboard_watch();
    while true {
        arena {
            let ev = next_event();
            if ev.kind == "clipboard" and ev.text.starts_with("https://") { let ok = notify("Link copied", ev.text); }
            if ev.kind == "shutdown" { return; }
        }
    }
}
```

- `clipboard_read`, `clipboard_write`, `clipboard_watch` (`Clipboard(read)`, `Clipboard(write)`), `notify` (`Notify`),
  `open_url`, `open_file`, `open_app` (`Open`). Review cards say "reads the clipboard", "shows notifications",
  "opens links, files and apps".
- Safe by construction: links are only http, https and mailto (no attachments); `open_file` never opens a
  program or script; `open_app` never takes a path; helpers get an argument list, never a shell.
- `VOW_AUDIT=FILE` logs every desktop action as a JSON line. `VOW_CONFIRM=1` asks on the terminal before each
  one that changes something, and says no when there is no terminal to ask on.
- `next_event()` gives one `LoopEvent` at a time (`kind`, `id`, `text`): timers (`timer_every`, `timer_after`,
  `timer_stop`), clipboard changes, `chat_stream` replies, and Ctrl-C or SIGTERM as `"shutdown"`. Everything
  runs alongside; the program stays one plain loop.
- New example: `examples/clipwatch`.

## v0.27

Classification. A union whose variants carry nothing is the set of labels, and the compiler knows every answer:

```
union Follow { Restyle 'they want it shown another way', Correct 'they say it was wrong', NewAsk 'something new', }
fn follow(text: str) -> Follow uses Model
  example follow("just the titles") == Follow.Restyle
{ return classify(Follow, text, Follow.NewAsk); }
```

- `classify(Union, text, default)`, `classify_p` (with `.p`, its probability), `decide(question, text) -> f64`
  (the probability of yes) and `choose(text, options) -> i64` (labels known only at run time). None stops the
  program: a failed call says why and gives the default or -1.
- Union variants take a note in single quotes: the model's description of each label.
- A classifying function's examples are its worked examples (each left out when its own text is asked), and
  tests: examples may now call `Model` functions, and `vowc test` replays their answers from `NAME.cassette`.
  A failing example on a label says which came back: `(got Follow.NewAsk)`.
- Decision models through one API: SubQ Snap (`VOW_DECIDE_MODEL=subq-snap-1.3`, `SUBQ_API_KEY`), TypeSafe's Jev
  (`jev-1.14`, `TYPESAFE_API_KEY`; `typesafe/jev` through AIMLAPI), or any server with the same API
  (`NAME@https://HOST/v1/systemone`). Without one, the chat model answers, limited to the labels by a JSON
  schema; with log probabilities from an OpenAI-compatible server, `.p` is the label's own probability.
- Review cards say `classifies into Follow`, `asks a model a yes-or-no question` or
  `has a model pick one of the options it is given` instead of `calls AI models`.

Also in this release:

- Fix: JSON text is always valid UTF-8. `json_quote`, model requests and `db_query` rows turn bytes that are not
  UTF-8 (a string sliced inside a character, Latin-1 text) into U+FFFD. Before, one such byte made a model
  request fail as if the model had not answered.
- Fix: `VOW_MODEL_EXTRA` no longer breaks `chat_search` with OpenAI. The Responses API takes `reasoning_effort`
  as `reasoning.effort`, so it is sent that way there; other fields go as given.
- Fix: two modules with a scenario (`example "title" { ... }`) on the same line no longer clash with E0206;
  `vowc test` runs both.
- A program sandboxed by its policy (`--mcp`, or any build with a `vow.policy`) that uses `Secret` can now keep
  and read keys in the keychain: the sandbox lets it run `/usr/bin/security` (on Linux, `secret-tool`) and
  nothing else. Before, `set_secret` stopped such a program without a word.
- A keychain helper that cannot start no longer ends the program (SIGPIPE); the write reports false.
- `try_ask_json_image(system, prompt, shape, image, default)`: `try_ask_json` with an image's bytes beside the
  prompt, so a page can hand a dropped photo straight to the model with no file and no `Fs`.

## v0.26

iPhone and iPad apps. `vowc run main.vow --app --target ios` opens the same app in the iOS Simulator, and
`vowc build main.vow --app --target ios` makes a signed `.app` for a phone, from the same page and Vow code.

- The shell is UIKit around WKWebView, the Mac one's sibling: the page on `vow://`, the same Content Security
  Policy, page calls on one Vow thread, the camera through AVFoundation, alerts as the system's own.
- The page runs edge to edge and learns the status bar and home indicator heights as `var(--vow-titlebar)` and
  `var(--vow-bottom)`; a page without a viewport gets a phone-width one.
- HTTP (and so every model call) goes through NSURLSession on iOS, with Vow's own rules unchanged: allowed
  hosts, redirects checked hop by hop, secrets bound to their host, the size limit. Plain `http://` is allowed
  to devices on the local network only. One session serves the whole run, so connections are reused.
- `HOME` is the app's Application Support folder (the top of an iPhone app's container cannot be written), so a
  program that keeps files under `HOME` works unchanged.
- iOS starts no other programs: `run()` gives "" and `last_status()` -1 there, and the build warns (W0592).
  `local_addresses()`, new everywhere, gives this machine's IPv4 addresses without a command.
- Building for a phone signs with the Apple Development identity and provisioning profile Xcode has made;
  the Simulator needs neither. `icon.png` becomes the Home Screen icon. The Info.plist asks for the camera
  and the local network only when the program's effects say it uses them.
- WebSocket clients (`ws_connect`) are not on iOS yet: it gives -1.
- The camera example fits a phone: no keyboard hints on touch screens, controls above the home indicator.
- CI builds for iOS and runs an app in the Simulator on the Mac.
- App window settings in the page: `<meta name="vow-window" content="min=360x640">` sets the smallest window;
  `vow-menubar` adds a menu bar item whose `page` opens in a popover with the same `vow` functions
  (`vowWindow.show()` brings the window back; `template=no` keeps the icon's colours). Parts marked
  `data-vow-drag` move the window. macOS for now; vowc checks the settings everywhere (E0591).
- `keychain_set` and `keychain_delete` keep a typed-in key in the system keychain (macOS, Linux Secret
  Service, Windows Credential Manager); `secret`, `has_secret` and model calls look there when the
  environment has none. On iOS it is the app's own keychain (this device only), in the Simulator too.
- Models: `chat_search` (web search through Claude's tool or OpenAI's Responses API), `chat_think(chat, false)`
  (a reasoning model answers without thinking first), `chat_stream_poll` (never waits; `thinking` while a
  reasoning model thinks) and `chat_stream_stop`; a model written `NAME@http://HOST:PORT` uses any
  OpenAI-compatible server and is sent no key.
- Fixes: a function's `timeout` no longer leaks into a model stream or other calls on another thread (it is
  per thread now); a `VOW_APP_PROBE` longer than 30 seconds is no longer cut off once the page has loaded.

Secrets a program learns as it runs:

- `secret(name, host)` takes a computed name or host. It is a warning (W0570), no longer an error (E0570), and
  the review card says "secrets named at run time, each only to the host it was first used with". The secret is
  still a stand-in and still bound to one host per run. Programs with literals behave exactly as before.
- Model calls swap the raw value of every secret read so far (4 bytes or more, as written and as JSON escapes it)
  for its stand-in, so a key an API echoes back or a user pastes into a chat never reaches a model.

## v0.25

Desktop apps on Windows and Linux. `vowc build main.vow --app` now makes the same app on all three systems,
each with its own window and engine, and the same page and Vow code unchanged.

- Windows: a Win32 window around WebView2 (the Edge engine in Windows 10 and 11), found without Microsoft's
  loader DLL, so the app is one `.exe`. Dark title bar to match the system, per-monitor DPI. The page lives at
  `https://app.vow.localhost/`, a name that never leaves the machine, and every request it makes is answered inside the app: its files, camera
  frames, and 403 for anything else. Its data folder is removed when it quits. Camera: Media Foundation.
- Linux: a GTK window around WebKitGTK (`libwebkit2gtk-4.1-dev` to build), the page on `vow://` as on the Mac,
  in a store that is gone when it quits. Camera: Video4Linux, Motion JPEG straight from the camera (with the
  standard tables put back for cameras that leave them out) or raw frames as BMP.
- On both the page is embedded in the program; `vowc run --app` reads `ui/` in place so Ctrl-R shows edits.
  `icon.png` is the window icon. Page calls run one at a time on their own thread, as on the Mac.
- macOS windows are one surface: the page runs under the traffic lights, the top strip still drags the
  window, and the page gets the title bar's height as `var(--vow-titlebar)` (0 elsewhere and in full screen).
- The camera example is redesigned: full-bleed viewfinder, glass controls, a shutter that saves photos to
  Pictures/Vow Camera through a Vow function, and a new icon drawn by `icon.swift`.
- `vow.js` speaks both engines; `vowCamera.preview` and page fetches use paths, not a scheme.
- The app tests (calls, typed results, rejections, the page reaching nothing) run on all three in CI, Linux
  under a virtual display. WebView2.h comes from Microsoft's SDK (BSD licence, `runtime/win/`).

## v0.24

Desktop apps. `vowc build main.vow --app` makes a native macOS app: a real window, menus and full screen
around the page in `ui/`, which calls the program's `pub fn`s as async JavaScript functions.

- The page and Vow talk through the same checks as MCP tools: arguments against the types, `requires` on
  every call. A panic rejects that one promise; the app goes on. Calls run one at a time on their own thread,
  so the window never waits, and each call's memory is freed when it returns.
- The page is locked down: served on the app's own `vow://` scheme with a policy that allows nothing else.
  No network, no files outside `ui/`, no storage that outlives the run; links open in the browser.
- The Camera effect: `camera_start(width, height)` and `camera_stop()`. macOS asks the person first, and the
  app's Info.plist says why. Frames go to the page as GPU-made JPEGs, each drawn once, by `vowCamera.preview`.
  `vowc review` says "uses the camera"; a web build is told to build an app instead.
- `vowc run main.vow --app` opens the window and reads `ui/` where it is, so Cmd-R shows a page edit.
  `vowc new NAME --app` starts one. An `icon.png` next to the program becomes the app's icon. Debug builds have the Web Inspector and `VOW_APP_PROBE`, which runs
  JavaScript in the page and prints the result, so tests and agents can check an app with no one clicking.
- New errors: E0590 (a function the page cannot call), E0591 (no `ui/index.html`).
- `examples/camera_app`: a live camera preview with a mirror switch and a status bar Vow writes.
- `examples/prism`: a quiet page of ideas a local model grows. Drag one idea onto another to combine them, or drag a lens over an idea and the model sees it through other eyes. Exports to PNG, SVG, MP4 and Markdown, and writes research reports with web sources, either on the Mac with Ollama's web search or through Anthropic or OpenAI. Keys and endpoints are set in the app and kept by Vow, never by the page.
- design/app-shell.md: the plan for Windows (WebView2) and Linux (WebKitGTK), more devices, and fully native
  front ends.

## v0.23.1

- `vowc` runs its own compiler from any folder. Before, `vowc.sh`, `bin/vowc` and the Windows `vowc.cmd` files
  ran `python -m vowc`, which looks in the current folder first: from a folder holding another copy of Vow
  (its `vowc` package), that older compiler ran instead. The tests now check each one from such a folder.

## v0.23

The OS sandbox from `vow.policy` now works on Linux and Windows, not just macOS.

- Linux: Landlock keeps files to the declared folders (kernel 5.13 or later; older kernels say so on stderr and
  rely on Vow's own checks), and seccomp takes away sockets when the policy allows no network. Both pass to every
  program it runs.
- Windows: the program starts again inside an AppContainer that is given each declared folder for that run
  only, with no network unless the policy allows it and no child programs without Proc. A sandboxed program
  cannot reach this machine's own addresses, and a policy that allows any file runs without the file sandbox.
- Declared write folders that don't exist yet are made at start on Linux and Windows, so the sandbox can name them.
- The language tour, Trust and policy, and The vowc command pages are rewritten as references, with a working,
  tested program for each part. The tests now check every program in the language tour too.

## v0.22

A new docs site, built to help people use Vow.

- Every page shares one layout: a sidebar, an "on this page" list, previous and next links, light and dark
  themes, copy buttons on code, and search (press `/`) over pages, every library function and every error code.
- New pages: Install (macOS, Linux, Windows), a tutorial that builds a real program, a cookbook of complete
  programs, an error code reference, and Help and FAQ. The tests check that every tutorial and cookbook program
  compiles and passes its examples, and that every link and anchor resolves.
- `vowc doc E0501` explains any error or warning code, from the same list as the website.
- `tools/site_pages.py` builds the pages (it replaces `tools/gen_stdlib_html.py`).

## v0.21

Functions as values, with no closures, so every guarantee holds.

- `fn(T, U) -> R uses E` is a type. A named function is a value of its type and can be passed, returned, kept in
  a struct, a list or a map, and called later. `type Check = fn(str) -> bool;` names one.
- Effects are part of the type. A function fits only if it does no more than the type allows, and calling a value
  needs the caller to declare the type's effects, so headers and review cards stay complete.
- Lists: `sort_by` (stable), `filter`, `map`, `any` and `all` take a function. Each call has its effects.
- Kept out on purpose: lambdas and closures (no headers, captured memory), library and generic functions as
  values, `mut` parameters in function types. Function values have no zero value, so `make` cannot hold them;
  any function value may allocate, so contracts and `par for` cannot call one.
- `examples/wordcount` ranks with `sort_by` instead of sorting packed "count|word" strings.
- Windows: a tool call that fails no longer crashes an MCP server.

## v0.20

MCP (Model Context Protocol), both ways: a Vow file becomes a tool server for Claude Code, Claude Desktop or any
MCP client, and Vow programs call other servers' tools. A new effect, `Mcp`, marks every function that does.

- `vowc build tools.vow --mcp -o tools` (or `vowc run tools.vow --mcp`) serves every `pub fn` of that file as a
  tool over stdio. The `//` comment above a function is its description, with what it may do (from its effects),
  its `requires` lines and its examples added. Parameter types become the input schema; a struct result is also
  sent as structured content with an output schema. Effects become hints: read-only for pure, `Fs(read)` and
  `Db(read)` tools, open-world for `Net`, `Model`, `Proc` and `Mcp`.
- Arguments are checked against the schema before the call. `requires` lines of tools are checked on every call,
  release builds too. A failed check or a panic (an index out of range, `panic`) is that call's error and the
  server keeps running; the details go to stderr, and the client gets the reason without local paths.
- In a tool server `println` goes to stderr (stdout carries the protocol), and a tool cannot read stdin or `exit`.
- Both protocol styles: 2026-07-28 (stateless: `server/discover`, every request carries its version in `_meta`,
  `UnsupportedProtocolVersionError`) and the older `initialize` one (2025-11-25 back to 2024-11-05).
- Calling: `mcp_start(command)` (a stdio server; `Proc`), `mcp_connect(url)` (Streamable HTTP, JSON or event-stream
  answers, the newer headers or the older session; `Net("host")`), `mcp_tools(server)` (in the form `chat_turn`
  takes), `mcp_call(server, name, args)` (an `McpResult`: `ok`, `text`, `data`; never stops the program) and
  `mcp_close`. It opens with `server/discover` and falls back to `initialize` for older servers, including ones
  that never answer the probe. `VOW_MCP_TIMEOUT` limits each request (default 60 seconds).
- E0580: a tool the protocol cannot carry (a `mut` parameter, a union or a map), or a file with no `pub` functions.
  W0580: a tool with no description.
- Every way a program stops (panics, contract failures, bounds) now goes through one place in the runtime.
- Examples: `examples/mcp_notes` (a notes server over SQLite) and `examples/mcp_agent` (an agent that uses any
  MCP server's tools; ships a cassette, so it runs with no model).

## v0.19

An AI library: large, small and vision models behind one API, with tools, structured output, embeddings and
streaming. The `Model` effect still marks every function that calls a model.

- One API for Claude, OpenAI and any OpenAI-compatible server. `VOW_MODEL` (or `chat_model` per conversation)
  picks the model: `claude-opus-5-5`, `openai:NAME`, or `ollama:NAME` for a local model with no key and no
  network. Keys stay in request headers and can come from `vow secret`.
- `ask_json(system, prompt, shape)`: a JSON object in a shape written like `name: str, age: i64?, mood: happy|sad`.
  The model gets a strict JSON schema (structured output) and the schema in the prompt; a reply that is not
  JSON is asked again once.
- Conversations as JSON text: `chat_new`, `chat_add`, `chat_add_image`, `chat_tool_result`. `chat_turn(chat, tools)`
  returns the next `ModelTurn` (text, tool calls, stop reason, the updated conversation, tokens, time) and never
  stops the program; a failure is `stop == "error"`. `tool(name, description, shape)` defines a tool. Claude
  replies, thinking blocks included, are kept exactly as sent, so long tool loops keep working.
- Vision: `ask_image(prompt, path)` and `chat_add_image` (PNG, JPEG, GIF, WebP).
- Embeddings for search: `embed`, `cosine`, `vec_json` and `json_vec` to keep vectors in SQLite.
- Streaming: `chat_stream` and `chat_stream_next`; in a server the pieces arrive from `http_next` as `model` and
  `model_end` events, so one loop serves people and models.
- `model_usage()`: calls and tokens so far. Cassettes (`VOW_MODEL_CASSETTE`) now cover every kind of call,
  so tests of AI programs run with no network.
- Claude calls use API version 2026-10-21 and default to `claude-opus-5-5`, with server-side fallbacks on
  models that support them. The old reply parsing read only the first text block; now all text is joined.
- `vowc deploy` of a program that calls models writes `VOW_MODEL`, `ANTHROPIC_API_KEY` and `OPENAI_API_KEY` into
  `secrets.env.example`, so a server can use Claude, OpenAI or a local Ollama model with no key.
- Examples: `examples/ai_agent` (tools over SQLite), `examples/ai_search` (embeddings and RAG),
  `examples/ai_chat` (streaming chat page). Each ships a cassette and runs with no key.

## v0.18

Deploying, written from what the program does.

- `vowc deploy systemd|cron|container|lambda main.vow` writes everything needed to run a program into
  `deploy/KIND/` and prints the one command that installs it. Nothing is sent anywhere.
- The sandbox comes from main's effects: no `Net` means no network, no `Proc` means no other programs, no
  file writes means a read-only system, `Fs(write, ...)` folders become the only writable ones, and each secret
  becomes a line in `secrets.env.example`. A server (`http_listen` or `tcp_listen`) gets its port.
- systemd services and timers (`--every "daily 09:30"`), cron jobs that never overlap, non-root read-only
  containers, and AWS Lambda container images with a small Vow runtime loop: the event is the JSON file
  `arg(1)` and the answer is what the program prints. `examples/lambda_greeter`.
- HTTPS: `vowc deploy systemd main.vow --domain api.example.com` adds a Caddy site. Caddy gets and renews
  the certificate; the program listens on 127.0.0.1 only, set by the new `VOW_LISTEN_HOST`. Vow carries no TLS
  server code of its own.

## v0.17

A production HTTP server with WebSockets, structured logging, and many HTTP requests at once.

- `http_listen` and `http_next`: one loop, one event at a time, while the runtime handles every connection side
  by side: keep-alive, pipelining, chunked bodies, Expect: 100-continue, any method (QUERY too), 408 for slow
  senders, size limits (`VOW_HTTP_MAX_BODY`, `VOW_HTTP_MAX_CONNS`), and SIGTERM finishing in-flight requests
  before `http_next` says "shutdown". `http_respond` takes any status and headers. Request smuggling tricks
  (Content-Length with Transfer-Encoding, repeated lengths, folded headers, no Host) get 400; a response header
  with a line break is dropped. 2000 requests took 0.31 s with 300 stalled clients connected; clean under
  AddressSanitizer with fuzzed input.
- Streaming answers: `http_stream_start/send/end` and `sse_event` for server-sent events.
- WebSockets: `ws_accept` on the server (messages arrive from `http_next`), `ws_connect` to ws:// and wss://
  as a client (checked against `Net(...)`), `ws_send`, `ws_next`, `ws_close`. Fragments, ping/pong, UTF-8
  checks and close codes are handled. `query_value` reads a query string or form body; `path_match` and
  `path_param` handle routes like `/bookmarks/:id`.
- `keep(text)`: text that outlives an `arena { }` block, so a server can keep state across requests and still
  free each request's memory. The escape error (E0420) now suggests it and `vowc fix` adds it.
- `vowc new --server` uses the new loop. `examples/chat`.
- Docs on GitHub Pages are versioned: each release under /vX.Y/ with a version picker.
- The WebSocket client on Windows receives on its own thread, so `ws_next` timeouts hold there too.

- `log_info`, `log_warn`, `log_error`, `log_debug` take one f-string: `log_info(f"order placed id={id} total={t}")`.
  `key=value` words become fields. Piped or in a container each line is JSON with numbers and true/false
  typed; on a terminal it is readable text. `VOW_LOG_LEVEL` and `VOW_LOG_FORMAT` pick the level and format.
- Text values inside a log f-string are quoted by the compiler, so a user's input cannot add fields or forge
  lines; control characters are escaped in both formats.
- `http_get_all(urls)` and `http_all(requests)` run up to 16 requests side by side and return the responses in
  request order. Every request is checked against `Net(...)`, and its secrets filled in, before any is sent.
  Checked under ThreadSanitizer. New `HttpRequest` struct.
- `HttpResponse.ms`: how long a request took, redirects and retries included. `sleep_ms(ms)`.
- `vowc fix` now adds the `as` for a named type in `let x: T = ...`, struct fields and `return`.
- `examples/status_check`.

## v0.16

Secrets that cannot leak: a new `Secret` effect.

- `secret("STRIPE_KEY", "api.stripe.com")` returns a stand-in, not the value. Printing, logging, files, child
  programs and model prompts only ever see the stand-in. The value goes in only when an HTTP request or
  `db_open` sends it to the named host; sending it anywhere else stops the program, and a redirect off that
  host is refused. The variable leaves the environment once read, and the value is wiped after each use.
- `hmac_sha256` and `secure_equal` read through stand-ins (host `""` keeps a secret local). Basic auth is
  encoded after the value goes in. A Postgres password in a `postgres://` URL works the same way.
- Name and host must be literals (E0570), so review cards say "secret STRIPE_KEY only to api.stripe.com",
  for the function and everything that calls it. `env("..._KEY")` warns (W0510). A page refuses `Secret`.
- `has_secret(name)` checks for one at startup. `examples/stripe_charge`.
- `Db(write, "t")` lets `db_exec` read `t` too, so `UPDATE t ... WHERE` no longer stops at run time.
- `vowc fix` applies the `x as Pence` conversion for a named type, wrapping the expression when needed.

## v0.15

Regular expressions, CSV, gzip and ZIP, with no library and in a page too.

- `re_test`, `re_find`, `re_find_all`, `re_groups`, `re_split`, `re_replace` and `re_valid`. Matching never
  backtracks (a Pike VM), so it takes time linear in the text for every pattern: user text or patterns cannot
  hang a server. A bad pattern stops with what is wrong; `re_valid` checks one that comes from a user.
- `csv_parse` returns the same JSON shape as `db_query`, so the same `json_*` code reads a spreadsheet export
  and a table. `csv_rows` and `csv_line` (RFC 4180 quoting). `json_str` reads numbers as text and `json_i64`/
  `json_f64` read numbers written as text.
- `gzip`/`gunzip` and `zip_write`/`zip_names`/`zip_read`. Unpacking stops at 512 MB, every CRC is checked, and
  `zip_names` leaves out entries whose names could escape a folder.
- `E0501` no longer offers an automatic fix that would widen a deliberately scoped effect such as
  `Fs(read, "data")`; it says what to narrow instead.
- `examples/sales_report`.

## v0.14

Postgres, through the same database functions as SQLite.

- `db_open("postgres://...")` connects to Postgres; everything else (`db_exec`, `db_query`, `db_last_id`,
  `db_changes`, `db_error`) is unchanged, `?` placeholders included. libpq is loaded at run time (Homebrew,
  apt or libpq.dll); nothing extra is needed to build.
- Safe defaults: a remote server must use TLS with its certificate checked (`sslmode=verify-full` on libpq 16+,
  else `require`), connections time out after 10 seconds, and the URL with its password is wiped from memory.
- `uses Db(read)` is now enforced as read-only on both databases (SQLite through its authorizer, Postgres in a
  read-only transaction). Before, a function with only `Db(read)` could still write.
- `db_error(-1)` says why `db_open` failed. SQLite BOOLEAN columns come back as JSON true/false.
- Union values compare with `==` (examples can now say `parse(s) == Shape.Empty`).
- HTTP replies carry the right reason phrase (404 Not Found, not 404 OK).
- `examples/pg_todo` runs the same code on SQLite or Postgres via DATABASE_URL.

## v0.13

Hashing, signing and encoding, and randomness that is safe for secrets.

- `sha256`, `hmac_sha256` (lower-case hex, the way webhooks send signatures) and `secure_equal`, which
  compares in time that does not depend on where two texts differ. No library needed.
- `hex_encode`/`hex_decode`, `base64_encode`, `base64url_encode` (JWT) and `base64_decode` (either alphabet,
  padding optional), `url_encode`/`url_decode`. Decoders give "" for bad input instead of stopping.
- `random_token(bytes)` and `uuid()` come from the operating system (getentropy, BCryptGenRandom, or
  crypto.getRandomValues in a page); `rand_u64` stays the seeded generator for simulations.
- `examples/webhook` verifies GitHub's X-Hub-Signature-256.
- `vowc doc` no longer lists `Alloc` among a function's effects.
- Windows: the compiler reads and writes source files as UTF-8, so a `.vow` file with non-ASCII text
  compiles the same everywhere.

## v0.12

A native HTTP client, and an API reference for the whole library.

- HTTP client, in-process: `http_request(method, url, headers, body)` returns an `HttpResponse`
  (`status`, `ok`, `body`, `headers`, `error`). TLS certificates are checked, connections are reused, gzip is
  decoded, and a failure is a value (`status` 0 and `error`) rather than a crash. libcurl is loaded at run time
  on Mac and Linux (no headers needed to build); Windows uses WinHTTP. `http_get`, `http_post`, `http_send` and
  model calls use it too, so no program runs `curl` any more.
- Security: redirects are now checked against `uses Net(...)` on every hop (before, `curl -L` followed them
  anywhere), a redirect to another host or from https to http drops your headers, and only http and https
  URLs are accepted even with plain `Net` (before, `file://` reached curl). Model API keys no longer touch a
  temporary file, and the macOS sandbox for `Net` no longer allows running `/bin/sh` or `curl`.
- Library types: `HttpResponse` is declared for every program.
- API reference from one source: every library function has named parameters, a note and, for pure
  functions, an example that the test suite runs. `vowc doc WORD` shows them; `docs/stdlib.html` is
  generated from the same table.
- `vowc fix` only applies a rename when it is near-certain: a bare union variant becomes `Union.Variant`, and a
  name is never renamed to an unrelated library function (an eval saw `Status(...)` turned into `run_status`).
- `vowc doc WORD` matches function names before notes. The guide shows how to build a union value and what
  `HttpResponse` holds.
- `examples/github_repo`: calling a real API with a token, one allowed host, errors as values.

## v0.11

Windows support, and the bugs that testing on a second C compiler turned up.

- The release download is now `vow.zip` (was `vow-mac.zip`): one source zip for every platform.

- Windows: programs build with MinGW-w64 gcc to standalone `.exe` files. `install.ps1` puts `vowc` on
  PATH. Tests run each example in its own process there too. Not yet on Windows: the OS sandbox from
  `vow.policy` (the compile-time checks still apply).
- CI runs the whole suite on macOS, Linux and Windows.
- `remove_dir(path)` removes an empty folder.
- `vowc fix` rewrites `&&`, `||` and `!x` to `and`, `or` and `not x`, and no longer crashes on errors
  whose fix is advice rather than an edit.
- Errors inside f-string braces point at the right line and column.
- Source paths with backslashes no longer break the generated C; `vowc review --base` needs no shell.
- Fixed: an array literal passed where a slice is expected could be read after its storage ended
  (worked with clang by luck, gave wrong values with gcc).

## v0.10

Running code you didn't read: a policy the OS enforces, permission diffs, tests that report their own
strength, a map of whole systems with typed calls, timeouts and data rules, and Airlock, the first app
built on all of it.

- Typed messages: `to_json(value)` and `from_json(text, default)` for numbers, bool, str, structs, lists and
  slices of those. A service's `api.vow` holds the structs; `vowc map` marks each call typed or untyped.
- `timeout N` and `retries N` in function headers: every network and model call in that function gives
  up after N seconds; reads are repeated on timeouts, refused connections and 408/429/5xx. Shown on
  review cards and the map, which also lists calls with no timeout.
- `system.policy` data rules (`never table "cards" -> Model;`, `assume "orders" stops table "cards";`),
  checked by `vowc map` along every call; a broken rule shows the path and exits 1.
- `Env` effect for `env()`. Code that declared `Proc` for it still compiles unchanged.
- examples/shop uses all of the above.
- apps/airlock: an MCP server in Vow that lets agents use your keys and files without holding them. Each
  tool's header is its review card, the policy and OS sandbox hold it there, and every call is logged and
  shown on a local page.
- `http_send(method, url, headers, body)`: any method, with headers, kept off the command line.
  `http_reply_html`, `stdin_eof()`, `now_utc()`.
- Policy `in "file"` now limits which file's code touches an effect; functions in other files may name it
  in their header to pass it through (before, the effect could only be used from main or that file).
- Fixes: a declared Fs folder that did not exist yet could never be created; network calls failed under
  the sandbox when the program started with a clean environment (macOS /bin/sh hands off to bash);
  `append_file` needs only `Fs(write)`; duplicate HTTP entries removed from the library table.

- `vowc map SERVICE_DIRS... [-o map.html]`: what a system of services may do, from their vow.policy files.
  Lists who calls whom and who can touch each table, host, folder and the model, and draws it as a page.
  Services without a policy, or that don't compile against it, are flagged. Example: examples/shop.
- Fix: `db_last_id`, `db_changes` and `db_error` can be called from a function limited to some tables.

- `vow test` tries 100 generated inputs on each pure function with an `ensures`, and shows the input that
  breaks it. A finding is a warning, so existing tests keep passing.
- `vow test --strength`: deliberate small changes to function bodies, each rerun against the examples and
  generated inputs; lists every change nothing noticed. `vowc review --strength` adds the count to each card.
- examples/keyscan and examples/viewer: two contracts were missing a `requires` that generated inputs found.
- Fix: tests/ok/effects_fine no longer depends on today's date.

- `vow.policy` next to the entry file: what the whole program may ever do. Every function's uses must fit
  inside it (E0560, bad lines E0561), `link` needs `allow link "lib"`, and on macOS the built program runs
  in an OS sandbox made from the policy, which also binds child programs and C code. No policy, no change.
- `vowc review main.vow --base REF`: only what changed in what the program may do since a git ref.
- Finer scopes: `Db(read, "orders")` (enforced through SQLite's authorizer) and `Net("host/path")`.
  Folder and path scopes now include what is below them (`Fs(read, "data")` covers `Fs(read, "data/in")`).
- Fix: `tcp_connect` now honours a function's `Net("host")` list; it could connect anywhere before.
- Fix: a file check could loop forever if the working folder could not be resolved.
- examples/habits and examples/keyscan ship with a vow.policy; habits' headers are narrowed to fit it.

- Fewer things trip up models writing Vow (measured with `bench/agent-writing`): `if` gives a value
  (`let x = if c { a } else { b };`), text compares with `<`/`>`, f-strings take Python-style widths
  (`{n:05}`, `{s:>8}`, `{x:8.2f}`), `+` and `+=` join text, `b as str` turns a byte into text, and `Alloc` is worked out by the
  compiler instead of declared (declaring it is still fine). Allocation is still refused in contracts and
  `par for`, and text literals stay read-only through an `if`. Every existing program compiles as before.

- File access limited to folders: `uses Fs(read, "data")`, `Fs(write, "out")`, or `Fs(read, args)`
  for only the paths given on the command line. Checked when compiling (a limited function can't
  call an unlimited one) and at run time (any file outside stops the program). `vowc review` says
  "reads files only under ...". `examples/keyscan` now reads only what it's asked to scan.
- `vowc review` lists every `link` line, since linked C libraries run code Vow can't check.

- Vow in the browser: `vowc run main.vow --web` builds the program as WebAssembly and opens it;
  `vowc build --web` makes a folder for any static host; `vowc new NAME --web` starts one. The
  same program runs unchanged: output shows on the page, files are the folder you drop on it.
  What a page cannot do (Proc, Net, Db, Model, Ffi) is error E0550 with what to do instead, also
  from `vowc check --web`. No libc: a small one in `runtime/wasm/`, numbers printed exactly as C does.
- `examples/repomap`: drop a TypeScript project on a page and see every file, folder and import
  cycle, analysed in the page by the madge code compiled to WebAssembly. Web builds include
  `review.txt`, the program's review cards, for a page to show.
- Dates are plain calendar maths (no `gmtime`/`timegm`); `date_weekday` is right before 1970 too.
- Named types: `type UserId = i64;`, `type Email = str;`. A `UserId` can't be passed where an
  `OrderId` or a plain `i64` is wanted; convert on purpose with `as`. They cost nothing at run time.
- Tests with steps: a top-level `example "title" { ...; check x == 1; }` builds state, calls
  several functions and checks along the way. It may use files, a database and printing, each in
  its own empty folder; `printed()` returns what it printed.
- `ensures` can use `old(x)`: a value as it was when the call began.
- Struct invariants: `struct Range { lo: i64, hi: i64, } invariant lo <= hi`, checked in debug
  builds whenever a value is built, passed in, returned, or changed through `mut`.
- Examples compare structs, arrays, lists and slices with `==`; a failing `a == b` shows what `a` was.
- A fixed array passes to a `[]T` parameter; `result` is an ordinary name outside `ensures`.
- Clearer errors for what models write (tuples, `if` as an expression, `.len()`, `m.get(k, d)`,
  clauses after the body...), most with a fix `vowc fix` applies.
- `examples/keyscan`: a secret scanner whose review cards show it only reads files and prints.
- `examples/madge`: `madge --circular` for TypeScript, same output as madge on a 6,000-file monorepo,
  16 to 24 times faster; its review cards show it only reads files and prints.
- `real_path(p)`: the absolute path with symlinks followed, "" if missing (`Fs(read)`).
- `exit` uses `Io`, not `Proc`: ending with a status is talking to the caller. Text `find` uses `memchr`.
- `examples/viewer`: browse a folder of Vow code in the browser, highlighted, each function's
  review card beside its code. `tools/highlight.vow` now shares its highlighter.
- `tcp_listen` in a function that `uses Net("127.0.0.1")` binds only to that address, so a local
  server is this machine only. `tcp_accept` takes any Net form, like the other socket calls.
- `vowc review` shows `main`'s effects in the form `main` declares them (`network only to 127.0.0.1`).
- `examples/forge`: describe a program in English and a model writes it in Vow; `bench.py` scores models.

## v0.9

- Generics: `fn first<T>(xs: List[T], def: T) -> T` and `struct Box<T> { val: T, }` —
  type parameters inferred from arguments, one specialized C function per instantiation.
- Recursive types: `struct Node { val: i64, kids: List[Node] }` — recursion through
  List, Map or slices is fine; by value is E0230.

## v0.8

- Namespaced imports: `import "../lib/geometry" as geo;` then `geo.dist2(a, b)` — the alias
exposes only that module's `pub` declarations (E0209 for a missing member, E0208 for a private one).
- `vowc review FILES`: one review card per function — signature, effects in plain English
("changes the database; network only to api.stripe.com; pure"), and contract counts. The
reviewer reads the cards, not the bodies.
- `main`'s card shows what it actually does — the entry point may use any effect, so the card
reports its real callees.

## v0.7

- Fine-grained effects: `Fs(read)`, `Fs(write)`, `Db(read)`, `Db(write)` and `Net("api.stripe.com")`.
  A function that can only read cannot write; a function that may only talk to one host cannot
talk to another (the runtime enforces it). A reviewer can rely on the header.
- HTTP server helpers: `http_read`, `http_method`, `http_path`, `http_header`, `http_body`,
  `http_reply`, `http_reply_json` - request parsing is no longer hand-rolled.
- Dates: `today_utc`, `date_days`, `date_from_days`, `date_add_days`, `date_weekday`.
- `pow_f64` and `stdin_line` (one line of input, empty at end of input).

## v0.6

- Modules: every file is a module. Declarations are private to their file unless marked
`pub`, so a module's interface is explicit and helpers stay hidden. Private use from
another file is E0208, and `vowc fix` can add the `pub` for you.

## v0.5

- `vowc fix`: the compiler applies its own suggested fixes (typos, `let` to `var`, missing
effects, integer to `.0`, chained comparisons rewritten Python-style) and re-checks until clean.
- 84 tests including six `vowc fix` scenarios; `examples/calc`, the first program written by
another agent on real hardware, merged with all 20 of its worked examples passing.

## v0.2

- C libraries: `extern fn`, `link`, `import` and the `ptr` type
- Text: f-strings, `==` on strings, and 24 text functions
- Growable lists (`List[T]`) and insertion-ordered maps (`Map[K, V]`), with the same safety rules as slices
- `wrap_add`, `wrap_sub` and `wrap_mul` for deliberate wrap-around
- A new benchmark, `collections`, covering list building, map counting and sorting (1.50 times Rust's time on the Mac).
