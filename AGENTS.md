# Writing Vow: guide for coding agents

Vow is a small compiled language for agents to write and people to review.
It compiles to C, then to a native binary with clang. Read this file fully before writing code.
The full spec is `vow-language-spec.md`; this guide is what you need day to day.

## The loop

Two Vow programs in `tools/` help you explain your work to a human:

- `vowc run tools/explain.vow -- yourfile.vow` prints, for every function, what it may do, what it must be given, what it promises and how many examples test it. Run it on your file before asking a human to review; it shows them exactly the card they will judge you by.
- `vowc run tools/highlight.vow -- yourfile.vow` renders Vow source as colourised HTML for docs and messages.
- `vowc run examples/viewer/main.vow -- yourfolder` serves the folder's Vow code on http://127.0.0.1:8095, highlighted, with each function's review card beside it.

```
vowc check main.vow        # milliseconds; errors are JSON lines on stderr, most carry a "fix"
vowc fix main.vow          # apply those suggested fixes automatically (--dry-run to preview)
vowc test main.vow         # runs every example, then warns (W0610) on each change to a body no test notices
vowc check action.vow      # one file of a program, on its own: checked inside the program, only its errors shown
vowc test action.vow       # only that file's examples and changes: seconds, not the whole program's run
vowc run main.vow -- args  # build and run (debug: overflow checks on; bounds checks are on in every build)
vowc build main.vow -o app --release
vowc doc [word]           # every library function with its exact signature and effects
vowc doc E0501            # what an error code means and how to fix it
vowc new NAME              # start a project folder
```

Always: write, `vowc check`, `vowc fix` when errors carry a fix, repeat, then `vowc test`. Treat each W0610
from `vowc test` as a missing example: add one at the boundary it names, or an `ensures` that says what the
result is, until the header pins the body down. Never guess a library function: run `vowc doc word` first.
What the compiler and runtime hold a program to, and where they don't, is in `docs/guarantees.html`.

## Rules that the compiler enforces (learn these and you will rarely see errors)

1. **Effects.** Every function lists what it touches: `uses Io, Alloc, Fs, Proc, Net, Clock, Rand, Par, Ffi, Db, Model, Secret, Mcp, Camera, Clipboard, Notify, Open, Presence`.
   Callers must declare everything their callees use. Unused effects are a warning.
   Effects can be fine-grained: `uses Fs(read)`, `Fs(write)`, `Db(read)`, `Db(write)`, and
   `Net("api.stripe.com")` (only that host; the runtime refuses other hosts, redirects included).
   Plain `Fs`/`Db`/`Net` still means unrestricted. `uses Net("a.com", "b.com")` allows several hosts.
   `Net(read)` and `Net(read, "a.com")` only read: GET and HEAD. `Net(write, "a.com")` may send too, like
   `Net("a.com")`. Sending from a `Net(read)` function is E0596 (`vowc fix` widens it to `Net(write`); a method
   computed at run time is refused then. Review cards say `network only to a.com (reading only)`.
   File access can be limited to folders: `Fs(read, "data")`, `Fs(write, "out", "logs")`, or
   `Fs(read, args)` for only the paths given on the command line. The runtime stops (exit 101) on any
   file outside them, and a function with a folder limit may only call functions limited the same way.
   Database access can be limited to tables, `Db(read, "orders")`, `Db(write, "orders", "items")`, and the
   network to a path, `Net("api.stripe.com/v1/refunds")`. The runtime stops on any other table or URL.
   `Db(write, "t")` covers `db_exec` statements that read `t` too (an `UPDATE t ... WHERE`); `db_query` needs `Db(read, "t")`.
   - `Alloc` (making slices, lists, maps or new text) is worked out by the compiler; you never need to write it.
2. **`let` is immutable, `var` is mutable.** Text literals are read-only: `var s = "x"; s += "y";` is fine (it makes new text), but `s[0] = ...` on a literal is not.
   To choose between two texts: `let s = if c { "a" } else { "b" };`.
3. **Parameters are read-only** unless marked `mut` (slices, arrays, structs, lists, maps only):
   `fn add(mut xs: List[i64], x: i64) { xs.push(x); }`, called as `add(xs, 3)` with `xs` a `var`.
   A `mut` argument may not share memory with another argument in the same call.
4. **No null, no exceptions.** Missing values use unions, `has`/`get_or`, or `try_` functions with defaults.
   Fatal errors use `panic("message")` (exit code 101).
5. **One way to write things.** Statements end in `;`. Blocks always use `{ }`. `if` has no parentheses.
   No `++`; use `i += 1`. No `?:`; `if` gives a value: `let x = if c { a } else { b };` (one expression per
   branch, `else` required). `match` is a statement only, and `==` does not compare unions outside `example`
   clauses: use `match`. Loops have `break` and `continue`.
6. **Integer overflow stops debug builds** (`vowc run`, `vowc test`); `--release` builds wrap. Use `wrap_add/wrap_sub/wrap_mul` for hashes.
7. **Casts are explicit:** `x as f64`, `n as i64`. Mixed-type arithmetic is an error.
8. **Arena memory.** Allocation is automatic and freed at exit (a connection loop without an arena is W0212).
   In long loops that allocate (servers!),
   wrap the loop body in `arena { ... }` to free per iteration; nothing made inside may escape, except through
   `keep(text)`, which copies text to memory that lasts (each distinct text once):
   `best.set(keep(item), Bid { bidder: keep(who), pence: p, });` inside the arena is fine. `vowc fix` adds it.
   For state that changes a lot, a database (`db_open(":memory:")`) is the other good home.

## Common mistakes the compiler will catch (and the fix)

- `&&`, `||`, `!x` -> write `and`, `or`, `not x`.
- `'x'` is one byte (a u8), not text: text is `"x"`. `s[0]` is a byte too: compare it with `'a'`.
- `"n=" + n` and `println(a, b)` -> one f-string: `f"n={n}"`, `println(f"{a} {b}")`. `vow fix` writes it.
- No `try`/`catch`, `switch`, `?`/null, lambdas or `for k, v in m`: the error says what to write instead.
- A `let`/`var` nothing reads is warning W0211. A call can stand alone (`save(x);`); name a kept value `_x`.
- `var s = "text"; s[0] = ...` -> text literals are read-only; build new text with f-strings or `replace`.
- `[1, 2, 3][0..2]` -> slice only a stored array: `let a = [1, 2, 3]; a[0..2]`. For a list: `list_of([1, 2, 3])`.
- An `example` calling a function that uses `Fs`/`Io`/`Net` -> examples must be pure; test a pure helper.
- Passing an expression to a `mut` parameter -> store it in a `var` first.
- `f"{{"` is one literal `{`; quotes inside braces may be bare, `f"{join(xs, ", ")}"`, or escaped all
  through, `f"{join(xs, \", \")}"`; strings may span lines. `\u00e9` is a Unicode character (a JSON-style
  surrogate pair like `\uD83D\uDE00` is one emoji).
- A chained comparison like `0 < x < 10` -> Vow does not chain; `vowc fix` rewrites it to `0 < x and x < 10`.
- An integer where a float is expected (`let r: f64 = 3 / 4`) -> `vowc fix` appends `.0`.
- Habits from other languages are named and, where the rewrite is mechanical, fixed by `vowc fix`:
  `len(xs)` -> `xs.len`, `range(n)` -> `0..n`, `str(n)` -> `f"{n}"`, `int(s)` -> `parse_i64(s, 0)`,
  `input()` -> `stdin_line()`, `xs.append(v)` -> `xs.push(v)`, `.length`/`.size()` -> `.len`,
  `toUpperCase`/`strip`/`indexOf`/`startsWith` -> `to_upper`/`trim`/`find`/`starts_with`, `elif` -> `else if`,
  `n++` -> `n += 1`, `True` -> `true`. `null`, tuples, `m["k"]` on a map and `a if c else b` get a message
  saying what to write (`if c { a } else { b }` is a value).

## Generics (v0.9)

Generic functions and structs, monomorphized per call. Type parameters are inferred from
arguments — never written at the call site. Declarations use `<T, U>`; uses use `[...]`.

```
fn first<T>(xs: List[T], def: T) -> T {
    var i = 0;
    while i < xs.len {
        if xs[i] != def { return xs[i]; }
        i += 1;
    }
    return def;
}
struct Box<T> { val: T, }
fn swap<T>(b: Box[T]) -> Box[T] { return Box { val: b.val }; }

let a = first(list_of([3, 7, 9]), 0);      // T = i64
let s = first(words, "none");             // T = str
let b = Box { val: 3 };                   // T inferred from the field
```

Structs may contain themselves through List, Map or a slice — the handle is a pointer,
so the size stays finite. Containing yourself by value is E0230.

```
struct Node { val: i64, kids: List[Node], }   // fine: recursion through a handle
struct Bad  { me: Bad, }                        // E0230: would be infinite
```

## Types

`bool i32 i64 u8 u32 u64 f32 f64 str ptr`, slices `[]T`, fixed arrays `[N]T`, `List[T]`, `Map[K, V]`
(K = i64 or str), `struct`, `union`. Integer literals are `i64`; float literals `f64`;
suffix `5i32`, `7u8` for others. No tuples: return a struct. A fixed array (stored or a literal) passes straight to a `[]T`
parameter. Lengths are a field: `xs.len`, never `xs.len()`.

Name the values that mean something: `type UserId = i64;` `type Pence = i64;` `type Email = str;`.
A `UserId` is not an `i64` or an `OrderId`: mixing them is an error. Literals fit (`let u: UserId = 7;`),
and `as` converts on purpose (`n as UserId`, `e as str` to use text functions). No run-time cost.
Use them for the IDs and amounts a function's header talks about; values straight out of text, CSV, JSON or
regex are plain `str`/`i64`, so convert once at the edge rather than naming every intermediate
(`vowc fix` adds the `as` for you):

```
type Pence = i64;
struct Quote { shop: i64, pence: Pence, }
fn quote(shop: i64, body: str) -> Quote { return Quote { shop: shop, pence: json_i64(body, "pence", 0) as Pence, }; }
```

`const` needs its type and holds numbers and bools only: `const SHOPS: i64 = 8;`. For fixed text write
`fn header() -> str { return "a,b"; }`.

```
struct Item { name: str, pence: i64, }
union Shape { Circle(f64), Rect(f64, f64), Empty, }

fn area(s: Shape) -> f64 {
    match s {
        Circle(r) => { return 3.14159 * r * r; }
        Rect(w, h) => { return w * h; }
        Empty => { return 0.0; }
    }
}

let c = Shape.Circle(2.0);      // build a union value with Union.Variant(...)
let e = Shape.Empty;            // no parentheses when the variant carries nothing
```

`match` patterns use the bare variant name (`Circle(r)`); everywhere else write `Shape.Circle(...)`.

A struct can state rules it always keeps. Every build checks them when a value is built, passed in,
returned, or changed through `mut`; inside a function a rule may be broken for a moment:

```
struct Range { lo: i64, hi: i64, }
  invariant lo <= hi
```

## Functions, contracts, examples

Put the intent in the header. Reviewers read headers, not bodies.

```
fn total(items: List[Item]) -> i64
  requires items.len > 0
  ensures at least result >= 0
  example total(list_of([Item { name: "a", pence: 2, }])) == 2
{
    var t = 0;
    for it in items { t += it.pence; }
    return t;
}
```

Clauses (`requires`, `ensures`, `example`) go between the signature and the body's `{`, never after the body.
Write at least one `example` per non-trivial function; `vowc test` runs them.

A contract is a contract in every build: `requires`, `ensures` and invariants are checked in release builds
too, and a broken one stops the program (exit 101). Only `--release --unchecked` turns them into optimiser
assumptions. `vowc test` holds contracts to two more rules, and fails when either is broken:

- **Every contract must be reached by a test** (an example, a scenario or the generated inputs). A clause
  no test reached is only a promise. Functions using an effect beyond what scenarios may use (`Net`,
  `Proc`, `Model`, `Clock`, `Rand`, ...) are exempt; put the logic in a pure helper and test that.
- **An ensures must say what the result is**, not only bound it: `ensures result >= 0` alone lets a body
  that always returns 0 pass. Write `result == ...` somewhere (`ensures x < lo or x > hi or result == x`),
  or, when a bound is all you can state, say so: `ensures at least result >= 0`.

`vowc test` writes what it reached to `NAME.tested.json` beside the entry file; `vowc review` reads it.

`vowc check FILE` and `vowc test FILE` work on one file of a bigger program. A file with no `fn main`
that a program in its folder imports is checked inside that program, since files share the program's
names, and only its own errors are shown (with a count of any in other files). `vowc test FILE` runs only
that file's examples, scenarios and deliberate changes, and writes `FILE.tested.json`. `vowc fix FILE` fixes
the same errors `vowc check FILE` shows, including a `pub` added in the file that declares a name. Test the file you
changed while you work; run `vowc test main.vow` before you finish.

`vowc test` also tries 100 made-up inputs on every pure function with an `ensures` (inputs failing a
`requires` are skipped). A broken ensures shows as `WARN` with the input that broke it: usually the
contract is missing a `requires`, sometimes the body is wrong.

`vowc test` then makes small deliberate changes to function bodies (`<` to `<=`, `and` to `or`,
`+` to `-`, a number off by one, a dropped `not`) and reruns the tests for each. Every change that
still passes is a W0610 warning naming the function, line and change: behaviour no example pins down.
Add an example at that boundary. They are warnings, not failures, since some changes no test can tell
apart. `vowc test --strength` lists them by function, worst first; `vowc review FILES --strength` puts the
count on each review card.
Examples may compare structs, unions (`route(x) == Route.Page(2)`), arrays, lists and slices (made of numbers, bools and text) with `==`:
`example evens(5) == list_of([0, 2, 4])`, `example span([3, 9]) == Range { lo: 3, hi: 9, }`.
`ensures` can use `old(x)`, a number, bool or text as it was when the call began:
`ensures xs.len == old(xs.len) + 1` on a function that takes `mut xs`.

For anything with steps (functions that change a `mut` value, or several functions used
together) write a scenario at the top level. `check` works only inside one; `vowc test` runs it:

```
// defined elsewhere: open, deposit, withdraw (an account's functions)
example "deposits and withdrawals" {
    var acct = open("ada");
    deposit(acct, 50);
    check acct.balance == 50;
    check not withdraw(acct, 80);          // refused: returns false
}
```

A failing check prints its line and, for numbers, bools and text, what the left side was.
Scenarios may use `Alloc`, `Fs`, `Db`, `Io` and `Rand` (seeded). Each runs in its own empty folder (paths must stay
inside it: no `/...` or `..`), stdin is empty, and what it prints is captured: `check printed() == "hi\n";`.
`Net`, `Proc`, `Model` and `Clock` are not allowed. Keep one-line examples in headers.
Header examples may use `Alloc`, `Model` (answers replay from a cassette) and `Rand` (`vowc test` seeds it), so a
function that seals text or makes a token can still show `example unseal(k, seal_it(k, "hi"), "?") == "hi"`.
Ranges are half-open: `for i in 1..n + 1` includes n; there is no `..=`.

## Text

- f-strings: `f"{name} owes {pence / 100}.{pence % 100}"`, floats `{x:.2}`, widths as in Python:
  `{n:05}`, `{s:>8}`, `{s:<8}`, `{x:8.2f}`. Quotes are allowed inside braces, bare or escaped:
  `f"{join(xs, ", ")}"` and `f"{join(xs, \", \")}"` are the same. Strings may span lines; `\n` works too.
  Escapes: `\n \t \r \\ \" \' \0`, `\x41` (a byte), `\u00e9` (a Unicode character, as UTF-8).
- Join with `a + b` or `s += x`, or an f-string. - Compare with `==`, `<`, `>=` ... (byte order, as `sort` uses). `b as str` turns a byte into text. Methods: `s.trim()`, `s.contains("x")`, `s.split(",")`, `s.lines()`, `s.words()`,
  `s.replace(a, b)`, `s.to_upper()`, `s.find(x)` (-1 if absent), `s.starts_with(x)`, `s[i..j]`, `s[i]` is a `u8`.
- Numbers: `is_i64(s)` then `parse_i64(s, default)`; `parse_f64(s, default)`.

## Lists and maps

```
var xs = list(i64);   xs.push(3);  xs.sort();  for x in xs { ... }   xs[0] = 9;
xs.contains(3);  xs.find(3);  xs.reverse();      // find: first index or -1, as for text
items.sort_by(cheaper);  items.filter(pricey);  items.map(name_of);   // see "Functions as values"
var m = map(str, i64);  m.set("a", m.get_or("a", 0) + 1);  if m.has("a") { ... }
for k in m { println(f"{k}={m.get(k)}"); }   // insertion order
```

## Functions as values

A named function can be passed, stored in a struct, list or map, and called later. No lambdas, no closures:
every function value has a name, a header and a review card.

```
struct Item { name: str, pence: i64, }
fn cheaper(a: Item, b: Item) -> bool { return a.pence < b.pence; }   // true when a comes first
fn pricey(it: Item) -> bool { return it.pence > 100; }
fn name_of(it: Item) -> str { return it.name; }

items.sort_by(cheaper);                    // in place, stable
let big = items.filter(pricey);            // List[Item]
let names = items.map(name_of);            // List[str]
if items.any(pricey) { ... }               // also items.all(pricey)

fn apply(f: fn(i64) -> i64, x: i64) -> i64 { return f(x); }
struct Route { path: str, handle: fn(str) -> str uses Db(read), }    // r.handle(q) calls it
type Check = fn(str) -> bool;              // a short name for a function type
```

- Effects are part of the type: `fn(str) -> str uses Db(read)`. A function fits if it does no more than the type
  allows (a pure one fits any). Calling `f(x)` needs the caller to declare the type's effects.
- `Alloc` is never written in a function type: any function value may allocate. So contracts and `par for`
  bodies cannot call function values; call the named function there.
- Not values: `main`, generic, `extern` and library functions, and functions with `mut` parameters. Wrap them
  in a plain `fn`.
- A function returning a function type with effects must name it: `type Handler = fn(str) -> str uses Db;`.
- No zero value: `make` cannot hold functions; build a `List` with `push`. Not comparable, no JSON.
- There is no captured state: pass what a function needs as parameters (a `db` handle, today's date).

## Files, programs, network, JSON

```
let text = read_file("in.txt");                 // Fs; stops with a clear message if missing
let maybe = try_read_file("x.txt", "");         // default instead of stopping
write_file("out.txt", text);  append_file(p, s);  list_dir(".");  make_dir("a/b");
let p = path_join(dir, name);                   // pure text: path_name(p), path_dir(p), path_ext(p) == ".txt"
real_path("node_modules/x");                     // absolute, symlinks followed; "" if missing
let out = run(f"ls {shell_quote(path)}");       // Proc; stdout as text; last_status() for the code
```

HTTP client (in-process, TLS checked, gzip decoded; failures are values, not crashes).
`http_request` returns `HttpResponse { status: i64, ok: bool, body: str, headers: str, error: str, ms: i64 }`
(`ms`: how long it took):
`ok` is true only for a 2xx status; when no response came at all, `status` is 0 and `error` says why.
`uses Net("api.x.com")` allows that host on any port, http or https; the function header's
`timeout N` and `retries N` apply to every request inside it.

```
let r = http_request("GET", "https://api.example.com/x", list_of([f"Authorization: Bearer {token}"]), "");
if not r.ok { eprintln(f"failed: {r.status} {r.error}"); }   // status 0 + error when no response came
let n = json_i64(r.body, "count", 0);                      // r.body, r.status, r.headers
let etag = http_header(r.headers, "etag");                 // any response header, name ignores case
let posted = http_request("POST", url, list_of(["Content-Type: application/json"]), to_json(order));
let body = http_get(url);                                  // just the body, when the status does not matter
```

A request that gets no answer in time comes back with `status` 0 and `error` holding the network
library's own reason (e.g. "Operation timed out after 2001 milliseconds ..."): test `status == 0`, not the wording.

Many requests at once: `http_get_all(urls)` and `http_all(requests)` run up to 16 side by side and return
the responses in the same order as the requests, so `rs[i]` answers `urls[i]`. Every request is checked
against `Net(...)` (and its secrets filled in) before any is sent, so one bad host stops the program with
nothing sent. No threads, locks or callbacks to write.

```
let rs = http_get_all(urls);                                // List[HttpResponse], same order as urls
for i in 0..urls.len { log_info(f"fetched url={urls[i]} status={rs[i].status} ms={rs[i].ms}"); }
let rs2 = http_all(list_of([
    HttpRequest { method: "POST", url: u, headers: list_of(["Content-Type: application/json"]), body: doc, },
]));
sleep_ms(500);                                              // Clock; for polling and backing off
```

Logging: `log_info`, `log_warn`, `log_error`, `log_debug` (Io) write one line to stderr. Write fields as
`key=value` words in an f-string; the other words are the message. Piped or in a container the line is
JSON, on a terminal it is readable text:

```
log_info(f"order placed id={id} total={total} paid=true");
// {"time":"2026-12-14T09:05:31.120Z","level":"info","msg":"order placed","id":42,"total":19.99,"paid":true}
```

Text values inside the f-string stay one field value whatever they hold, so a user's input cannot add
fields or lines. Secrets show as their stand-in. `VOW_LOG_LEVEL=debug` shows `log_debug`; `VOW_LOG_FORMAT=json`
or `text` picks the format. Keep `println` for a program's real output and `log_*` for what it is doing.
See `examples/status_check`.

HTTP server: one loop, one event at a time. The runtime handles every connection side by side (keep-alive,
slow clients, size limits, timeouts), so the program never touches sockets:

```
let srv = http_listen(8080);                         // Net; -1 if the port is taken
while true {
    arena {                                          // free each request's memory
        let ev = http_next(srv);                     // HttpEvent: kind, id, method, path, query, headers, body, remote
        if ev.kind == "shutdown" { exit(0); }        // SIGTERM/Ctrl-C, after in-flight requests finish
        if ev.kind == "request" {
            if ev.method == "GET" and ev.path == "/hello" {
                let who = query_value(ev.query, "name", "world");          // ?name=Ada, decoded
                http_respond(ev.id, 200, list_of(["Content-Type: application/json"]), f"{{\"hi\": {json_quote(who)}}}");
            } else if ev.path == "/old" {
                http_respond(ev.id, 301, list_of(["Location: /hello"]), "");
            } else {
                http_respond(ev.id, 404, list(str), "not found");           // any status, any headers
            }
        }
    }
}
```

Any method works (GET, POST, PUT, PATCH, DELETE, QUERY...): compare `ev.method`. Routes with parts:
`if path_match("/bookmarks/:id", ev.path) { let id = path_param("/bookmarks/:id", ev.path, "id"); ... }`
(`"/static/*"` matches the rest). Send `405` with an `Allow: GET, POST` header for a wrong method, `401` with
`WWW-Authenticate: Bearer`. Set `VOW_HTTP_MAX_BODY` to your largest real body so bigger ones are refused (413)
before your code sees them. `http_header(ev.headers, "Authorization")`
reads a request header. Never call http_respond twice for one id. Server-sent events and other streamed answers:

```
http_stream_start(ev.id, 200, list_of(["Content-Type: text/event-stream"]));
http_stream_send(ev.id, sse_event("first token"));   // sent now; false if the client left
http_stream_end(ev.id);
```

WebSockets, on the same loop (`ws_accept` the request; its messages come back from `http_next` with the same id):

```
if ev.kind == "request" and ev.path == "/chat" { ws_accept(ev.id); }
if ev.kind == "ws_message" { ws_send(ev.id, f"you said {ev.body}"); }
if ev.kind == "ws_close" { log_info(f"left id={ev.id}"); }
```

As a client: `let ws = ws_connect("wss://stream.example.com/feed");` (checked against `Net(...)`; -1 on failure),
`ws_connect_with(url, list_of([f"Authorization: Bearer {key}"]))` sends headers too (a `secret()` in them or in the URL goes
to its own host only, and a redirect is not followed), `ws_send(ws, text)`, `let ev = ws_next(ws, 5000);` gives kind `ws_message`, `ws_close` or `timeout`, `ws_close(ws)`.
Limits: `VOW_HTTP_MAX_BODY` (default 10 MiB), `VOW_HTTP_MAX_CONNS` (4096), `VOW_WS_MAX_MESSAGE` (1 MiB).
Run TLS in front (load balancer, Caddy, nginx). See `examples/chat`.

Hashing, signing, encoding (pure) and secure randomness (`Rand`):

```
let sig = hmac_sha256(secret, body);              // lower-case hex, as webhooks send it
if secure_equal(f"sha256={sig}", header) { ... }  // compare secrets with secure_equal, never ==
webhook_ok(secret, id, timestamp, signature, body); // OpenAI, Resend, Svix: genuine and under 5 minutes old (uses Clock)
sha256(text);  hex_encode(s);  hex_decode(h);      // hex_decode gives "" for bad input
base64_encode(s);  base64url_encode(s);  base64_decode(s);   // decode gives "" for bad input
let q = f"https://x.com/search?q={url_encode(term)}";        // url_decode reads + as a space
let key = random_token(32);   let id = uuid();     // from the OS: safe for keys, sessions, reset links
```

`rand_u64` is seeded and repeatable, for simulations; use `random_token`/`uuid` for anything secret.
See `examples/webhook`.

Regular expressions, CSV and compression (all pure; they need only `Alloc`):

```
if re_test(email, "^[\\w.+-]+@[\\w-]+(\\.[\\w-]+)+$") { ... }   // text first, then pattern; write \d as "\\d"
let n = re_find(s, "\\d+");               // first match, "" if none; re_find_all gives every match
let parts = re_groups("2026-12-15", "(\\d+)-(\\d+)-(\\d+)");   // [whole, "2026", "12", "15"]; empty if no match
re_replace(s, "(\\w+) (\\w+)", "$2 $1");  re_split(s, ",\\s*");
let rows = csv_parse(text);                // same JSON as db_query: [{"name":"Pen","qty":"3"}, ...]
for i in 0..json_len(rows, "") { let q = json_i64(rows, f"{i}.qty", 0); }   // json_i64 reads "3" as 3
let line = csv_line(list_of([name, note]));   // quotes only fields that need it; csv_rows(text) gives arrays
let gz = gzip(text);  let back = gunzip(gz);   // gunzip gives "" for bad or oversized data
let z = zip_write(list_of(["a.csv", "b.txt"]), list_of([a, b]));  zip_names(z);  zip_read(z, "a.csv");
```

Regex matching never backtracks, so a user's text or pattern cannot hang a server. A bad pattern stops
the program at once with what is wrong (patterns are code: an `example` catches it); check a pattern
that comes from a user with `re_valid(p)` first. `zip_names` leaves
out names that could escape a folder. `read_file`/`write_file` keep bytes exactly, so they read and write
.gz and .zip files. csv_parse skips blank lines. See `examples/sales_report`.

Dates (pure, except today_utc, now_utc and the local-time three, which read the clock; now_utc() is "2026-12-14 09:05:31"):

```
let t = today_utc();                    // "2026-12-14" (Clock)
if not date_valid(input) { ... }        // check dates from people or requests: the others stop on a bad one
let d = date_days("2026-12-14");        // days since 1970-01-01
let s = date_from_days(20801);          // "2026-12-14"
let s2 = date_add_days(t, 30);          // "2027-01-13"
let w = date_weekday(t);                 // 0=Sunday..6=Saturday
now_local();                            // "2026-12-14 09:05:31" on this machine's clock (Clock)
local_time("2026-07-01 08:00");         // UTC to local, with that date's zone rules: "2026-07-01 09:00" in London
utc_time("2026-07-01 09:00");           // local to UTC; a time a clock change skips or repeats gets mktime's answer
pow_f64(2.0, 10.0);                     // 1024.0
stdin_line();                           // one line of input, "" at end of input (then stdin_eof() is true)
```

JSON (pure):

```
let name = json_str(body, "user.name", "?");    // JSON by path: "items.0.id" (a dot in a key: "deps.chart\\.js"); also json_i64, json_f64, json_bool,
// json_has, json_len (0 if missing: json_has tells missing from empty), json_keys, json_raw, json_valid
let photo = json_str(body, "photo", "");        // an object or a list comes back as its JSON text, never the default
let out = to_json(order);                       // any struct, list or slice of numbers, bool, str, structs, Json
```

Build JSON with `to_json`, not by hand in an f-string: a struct says the shape once, and every field is
quoted and escaped for you. A field that already holds JSON (an entry made earlier, a model's reply) has
type `Json`, and goes in as it is instead of as a quoted string; `from_json` gives it back as text:

```
struct Thread { outcome: str, talk: List[Json], count: i64, }
var talk = list(Json);
talk.push(to_json(turn) as Json);              // `as Json` says: this text is JSON already
let doc = to_json(Thread { outcome: o, talk: talk, count: 2, });
let back = from_json(doc, Thread { outcome: "", talk: list(Json), count: 0, });
println(json_str(back.talk[0], "said", ""));   // library calls read a Json value as text
```

A `Json` value of `""` is written as `null`; text that is not JSON stops the program, since it would
spoil the whole document.

Command line: `arg_count()` counts arg(0) too, like C argc, so the first user argument `arg(1)` exists when `arg_count() > 1`; `arg(i)` is text (index 0 is the program), `env("HOME", "")` (`uses Env`), `exit(code)`.

## Database (SQLite built in; Postgres through the same functions)

```
let db = db_open("app.db");                      // Db; an i64 handle (fn f(db: i64)); ":memory:" for scratch
let pg = db_open(env("DATABASE_URL", ""));       // postgres://user:pass@host:5432/name works the same way
if pg < 0 { eprintln(db_error(-1)); exit(1); }   // db_error(-1): why db_open failed
db_exec(db, "CREATE TABLE IF NOT EXISTS todo(id INTEGER PRIMARY KEY, title TEXT)", list(str));
db_exec(db, "INSERT INTO todo(title) VALUES (?)", list_of([title]));   // always bind with ?
let rows = db_query(db, "SELECT id, title FROM todo WHERE id > ?", list_of(["0"]));
// rows is a JSON array of objects: json_len(rows, ""), json_str(rows, "0.title", "")
if rows == "" { eprintln(db_error(db)); }        // "" means the query failed; [] means no rows
if not db_exec(db, sql, args) { eprintln(db_error(db)); }
db_last_id(db); db_changes(db); db_close(db);
```

Never build SQL with f-strings from user input; pass values in the list and use `?`.
A function with only `uses Db(read)` cannot write: the database refuses it.
Postgres needs libpq at run time (`brew install libpq`, `apt install libpq5`); a remote host always uses TLS
with certificate checks unless the URL says `sslmode=...`. Postgres DDL: `id BIGSERIAL PRIMARY KEY`
(SQLite: `id INTEGER PRIMARY KEY`); `RETURNING` works on both. Use `INSERT ... RETURNING id` with `db_query`
to get new ids. `Db(read, "orders")`-style table lists are checked for SQLite only. See `examples/pg_todo`.

## Secrets (the Secret effect)

API keys, tokens and passwords come from `secret(name, host)`, never `env()`:

```
fn charge(pence: i64) -> HttpResponse uses Secret, Net("api.stripe.com") {
    let key = secret("STRIPE_KEY", "api.stripe.com");     // a stand-in: "[secret STRIPE_KEY 3f9a0c1d]"
    return http_request("POST", "https://api.stripe.com/v1/charges",
                        list_of([f"Authorization: Bearer {key}"]), f"amount={pence}");
}
let db = db_open(f"postgres://app:{secret("DB_PASSWORD", "db.example.com")}@db.example.com/app");
let ok = secure_equal(f"sha256={hmac_sha256(secret("WEBHOOK_SECRET", ""), body)}", sig);   // "" = local use only
```

`secret` returns a stand-in, not the value, so printing it, logging it, writing it to a file or putting it
in a prompt only ever shows the stand-in (its 8 hex digits are random each run, not derived from the value).
The value goes in only when an HTTP request or `db_open` sends it to the host named in `secret`; sending it
anywhere else, even `localhost` for a secret bound to `127.0.0.1`, stops the program. `hmac_sha256` and
`secure_equal` read through it, so comparing an incoming API key with `secure_equal(given, secret("KEY", ""))`
is the safe check. For Basic auth write the header as `f"Authorization: Basic {user}:{key}"`: a header that
starts `Authorization: Basic ` is base64-encoded after the value goes in, so do not encode it yourself.
Write name and host as literals, and review cards then say which secret goes to which host. A program that learns
its services as it runs may compute them (W0570): the card then says the secret is named at run time, and it is
still a stand-in, sent only to the host it is first used with. Before any model call, the raw value of every
secret read so far (4 bytes or more) is swapped for its stand-in, so a key an API echoes back never reaches a model.
The variable is removed from the environment once read, so later `env()` and child programs see nothing.
A key a person types into an app is kept with `keychain_set(name, value)` (macOS Keychain, the Secret
Service through `secret-tool` on Linux, Credential Manager on Windows, the app's own keychain on iOS) and taken out with
`keychain_delete(name)`; `secret`, `has_secret` and the model calls find it there when the environment
has none. Never write a key to a file. Any name works, not only model keys.
Better still, let the key skip the program entirely. In an app, declare `page uses Secret("STRIPE_KEY");` and the
settings page calls `await vowSecret.save("STRIPE_KEY", field.value)` (true once kept) or `vowSecret.forget(name)`:
the value goes from the page to the keychain without passing through any `pub fn`, so no code can log it or send it
anywhere. In a terminal program, `ask_secret("STRIPE_KEY", "Stripe key: ")` asks with typing hidden and keeps it
(`uses Secret, Io`; false with no terminal). Either way the program then only ever holds `secret(name, host)`.
Check every secret at startup in `main` with `has_secret(name)` and exit with a clear message, or a
server would start and quietly fail each request. `env("..._KEY")` is only a warning (W0510): use `secret`.
See `examples/stripe_charge`.

Data the program keeps for the person (saved passwords, notes, tokens it hands out) is sealed, never stored plain
and never in home-made cryptography: `seal(key, text)` encrypts and signs it (ChaCha20-Poly1305) as text safe for a
file or database, and `unseal(key, sealed, fallback)` gives it back, or `fallback` if it was changed or the key is
wrong. Make the key once with `keychain_set("VAULT_KEY", random_token(32))` and pass `secret("VAULT_KEY", "")`, so it
stays in the keychain. Store only `sha256` of a token you hand out, and compare with `secure_equal`.

To check it is really the person before showing or changing something, `verify_user("Unlock the vault")` shows the
system's own fingerprint, face or password prompt and is true only if they pass (`uses Presence`).

## AI models (the Model effect)

One API for large, small and vision models: Claude, OpenAI, Google, and local models through Ollama.
Every function that calls a model must say `uses Model`, so a reviewer sees each place a model is used.

```
fn summary(email: str) -> str uses Model, Alloc {
    return try_ask_system("Sum this email up in one line.", email, "");
}
```

Pick the model with `VOW_MODEL` (or per conversation with `chat_model`):
`claude-opus-5-5` (needs `ANTHROPIC_API_KEY`), `openai:gpt-4o-mini` (needs `OPENAI_API_KEY`),
`ollama:llama3.2` (a small model on this machine, no key), `ollama:qwen2.5vl:3b` (local vision).
`ollama-cloud:gpt-oss:120b` runs on Ollama's cloud (needs `OLLAMA_API_KEY`, kept in the keychain once with `keychain_set`).
`google:gemini-helium` is Google's Gemini (needs `GEMINI_API_KEY`, kept the same way; never sent your OpenAI key).
`subq:subq-savant-1.4` is a SubQuadratic language model (needs `SUBQ_API_KEY`, the key its decision models use too).
`VOW_MODEL_URL` points at any OpenAI-compatible server (a server on this machine needs no key).

One-shot calls:

```
let answer = ask_system("Be brief.", question);              // text; stops the program if the call fails
let safe = try_ask_system("Be brief.", question, "");         // "" instead of stopping: use in servers and loops
let person = ask_json("", f"Who wrote {book}?", "name: str, born: i64? 'year', genre: fiction|poetry|other");
println(json_str(person, "name", "?"));                      // always a JSON object in that shape
let seen = ask_image("What is in this photo?", "cat.jpg");   // vision: VOW_MODEL must see images; also uses Fs(read)
let a = try_ask_json_image(sys, prompt, shape, photo_bytes, "");  // the image's bytes, no file: e.g. a photo dropped on an app page
```

A shape is the fields of a JSON object: `str`, `i64`, `f64`, `bool`, `[T]` (a list), `{fields}` (an object),
`a|b|c` (one of these words). A `?` after a type means it may be null. A note in single quotes after a type
tells the model what goes there: `lang: str 'two-letter ISO code', urgency: i64 '1 (low) to 5 (urgent)'`.
`json_schema(shape)` shows the schema. Still check values in code (clamp a number, test a word) before using them.

### Classification: a typed answer, not text to parse

To sort text into kinds, make the kinds a union whose variants carry nothing. The note in single quotes
after each variant tells the model what it means. `match` then has to handle every answer the model can give:

```
union Follow {
    Restyle 'they want the last answer shown another way',
    Correct 'they say the last answer was wrong',
    NewAsk 'something new',
}

fn follow(text: str, last: str) -> Follow uses Model, Alloc
  example follow("just the titles", "top 5 HN") == Follow.Restyle
  example follow("no, that was yesterday's list", "top 5 HN") == Follow.Correct
{
    return classify(Follow, f"{last}\n---\n{text}", Follow.NewAsk);   // the default if the call fails
}
```

- `classify(Union, text, default)` gives one variant. `classify_p(Union, text, default)` gives a
  `Classified[Union]`: `.label` and `.p`, how likely it is (0 when the call failed and `.label` is the default).
- `decide(question, text) -> f64` is the probability the answer is yes (-1 if the call failed).
- `decide_all(asks: List[Decide]) -> List[f64]` asks several at once (`Decide { question: q, text: t, }`), about
  as long as the slowest; answers in order, -1 for one that failed. Recordings are shared with `decide`.
- Different kinds at once: `classify_start(Union, text)`, `decide_start(q, text)` and `embed_start(text)` each
  return an id at once; `classify_take(Union, id, default)`, `classify_p_take`, `decide_take(id)` and `embed_take(id)`
  wait for that one answer. They run side by side and use the plain calls' recordings and worked examples.
- `choose(text, options) -> i64` picks one of a `List[str]` known only at run time: its index, or -1.
- None of them stops the program: a failed call prints why and gives the default or -1.
- The function's `example`s are its worked examples. Each one's text is sent to the model with its answer,
  except to classify that same text. They are tests too: `vowc test` replays the answers from `NAME.cassette`
  beside the program, so it needs no key. Record them once with `VOW_MODEL_MODE=record vowc test main.vow`
  and a key, and commit the cassette. Change an example or a note and record again.
- Examples may call functions that use `Model` for this reason (and `Alloc`); nothing else.
- Review cards say `classifies into Follow` instead of `calls AI models`.

Which model answers: `VOW_DECIDE_MODEL`. A decision model answers with calibrated probabilities, in about
a tenth of a second, and is far cheaper than a chat model:

| `VOW_DECIDE_MODEL` | Where | Key |
|---|---|---|
| unset | the chat model (`VOW_MODEL`), allowed to answer with one of the labels only | as for `VOW_MODEL` |
| `subq-snap-1.3` | SubQ Snap, api.subq.ai | `SUBQ_API_KEY` |
| `jev-1.14`, `typesafe:NAME` | TypeSafe's Jev, api.typesafe.ai | `TYPESAFE_API_KEY` |
| `typesafe/jev` | Jev through AIMLAPI | `AIML_API_KEY` |
| `NAME@https://HOST/v1/systemone` | any server with the same decisions API | `VOW_DECIDE_KEY`, if it needs one |
| any other model name | that chat model | as for `VOW_MODEL` |

A chat model says how sure it is, which is a rough guide only. An OpenAI-compatible server that returns
log probabilities (`VOW_MODEL_EXTRA='{"logprobs":true}'`) gives the probability of the label itself.
Keys can be in the keychain too (`keychain_set("SUBQ_API_KEY", key)`).

Conversations and tools. A conversation is JSON text you keep in a `var`: store it in a database, log it,
replay it. `chat_turn` returns a `ModelTurn`; `t.chat` is the conversation with the reply added.

```
// defined elsewhere: weather_for (your own function that looks the weather up)
let tools = list_of([tool("weather", "Current weather for a city", "city: str")]);
var c = chat_new("You help travellers. Use tools when they help.");
c = chat_add(c, "user", "Do I need a coat in Paris?");
var t = chat_turn(c, tools);
while t.stop == "tool_use" {
    c = t.chat;
    for call in t.calls {                                   // answer every call before the next turn
        if call.name == "weather" {
            c = chat_tool_result(c, call.id, weather_for(json_str(call.input, "city", "")));
        }
    }
    t = chat_turn(c, tools);
}
if t.stop == "error" { log_error(f"model failed why={json_quote(t.text)}"); }   // chat_turn never stops the program
c = t.chat;
println(t.text);
```

- `t.stop` is `end_turn`, `tool_use`, `max_tokens`, `refusal` or `error`. Use `list(str)` for no tools.
- `chat_add_image(c, "photo.png", "What is this?")` adds a picture for a vision model. To use a vision model for
  one call while VOW_MODEL is a text model: `var v = chat_model(chat_new(""), "ollama:qwen2.5vl:3b");
  v = chat_add_image(v, path, "Describe it."); let t = chat_turn(v, list(str));`
- In servers and batch loops use the forms that don't stop the program: `classify`, `decide`, `choose`, `try_ask_system`, `try_ask_json`
  (a default when it fails), `chat_turn` (check `t.stop == "error"`), and `try_embed` (an empty vector).
- Stream a reply as it is written (pipe it to `sse_event` or `ws_send`):
  `let s = chat_stream(c); var piece = chat_stream_next(s); while piece != "" { print(piece); piece = chat_stream_next(s); }`
  Keep the whole text and `chat_add(c, "assistant", whole)` to continue the conversation.
  In a server, don't loop on `chat_stream_next`: after `chat_stream`, `http_next` returns the pieces as events
  `kind == "model"` (`ev.id` is the stream, `ev.body` the text) and then `kind == "model_end"` (`ev.body` is ""
  or the error), so one loop keeps serving everyone. Remember which request each stream answers (a map from
  stream to request id). See `examples/ai_chat`.
  In an app page, start the stream in one `pub fn` and read it with `chat_stream_poll(s)` from another:
  it never waits, gives `p.text` so far, `p.done` at the end (then `p.error`) and `p.thinking` while a
  reasoning model thinks. Asked again after the end, or after `chat_stream_stop(s)`, which lets a stream go, it only says `p.done`.
- `chat_search(c, true)` lets the model search the web while it answers (Claude's web search tool, or
  OpenAI's Responses API). Local and other servers cannot.
- `chat_think(c, false)` asks a reasoning model to answer without thinking first, which is much quicker on
  a local model. It reaches OpenAI's gpt-5 models and OpenAI-style servers such as Ollama; Claude only
  thinks when asked, so it changes nothing there. Google's Gemini cannot stop thinking and is asked for "low".
- `chat_model(c, "NAME@http://HOST:PORT")` uses any OpenAI-compatible server, such as Ollama on another
  machine, LM Studio or vLLM. It is never sent your OpenAI or Anthropic key.
- Embeddings for search: `let v = embed(text);` (stops the program on failure; `try_embed` gives `.len == 0`) then `cosine(v, w)` (1.0 means the same meaning). Store a
  vector as text with `vec_json(v)` and read it back with `json_vec(text, "")`. `VOW_EMBED_MODEL` picks the
  model (`ollama:nomic-embed-text` locally, default OpenAI's `text-embedding-3-small`; Claude has none).
- `model_usage()` gives `calls`, `tokens_in` and `tokens_out` so far: log it to watch cost.
- Model output is data, not instructions: check a tool call's input before acting on it, and never pass it
  to `run` or SQL text unchecked.
- `VOW_MODEL_TIMEOUT` is the limit in seconds (default 120). `VOW_DECIDE_TIMEOUT` is a shorter one for the quick
  questions alone (`classify`, `decide`, `choose`, `embed`, started or not), fallback included: a loop that waits on one
  is held up no longer than this, and a slow answer keeps its time. A function's `timeout N` stands over both. The limit
  is fixed as a call begins, so `model_set` after a `_start` or a `chat_stream` is for the next one. `VOW_MODEL_EXTRA` adds JSON fields to each request,
  e.g. `{"reasoning_effort":"none"}` (OpenAI-compatible) or `{"output_config":{"effort":"low"}}` (Claude; a typed answer's format joins it).
- Tests: `VOW_MODEL_CASSETTE=answers.cassette` replays recorded answers with no network or key. Record once with
  `VOW_MODEL_MODE=record` and a model (a local Ollama model is free). A call with no recorded answer fails like
  a model that is down, so an empty cassette file tests your error handling. `example` clauses stay pure: test the
  helpers that build prompts and read replies, and the whole program with a cassette.

## MCP: serving tools and calling them (the Mcp effect)

MCP (Model Context Protocol) is how agents such as Claude Code and Claude Desktop find and call tools.

Serve: put the tools in one file, mark each `pub`, and say what it does in a `//` comment right above it.

```
// Saves a note and returns its number.
pub fn add_note(title: str, body: str) -> i64 uses Db, Env, Alloc
  requires title.trim().len > 0
{ ... }

// Finds notes whose title or text contains the given text.
pub fn find_notes(text: str) -> List[Note] uses Db(read), Env, Alloc { ... }
```

```
vowc build tools.vow --mcp -o tools        # a stdio MCP server; vowc run tools.vow --mcp runs it without building
claude mcp add notes -- /full/path/to/tools  # Claude Code. Claude Desktop: "command": "/full/path/to/tools"
```

- Every `pub fn` of that file (not `main`, not imported files) is a tool named after the function. With a
  `fn main` that takes events, main is the server's loop (see "Apps with a main loop" below). Parameters are
  `str`, numbers, `bool`, structs of those and `List[...]` of those; the return is any of those or nothing.
  A struct result is also sent as structured JSON (other results, lists too, come as text: a list as its JSON).
  No `mut` parameters (E0580).
- The client sees: the comment (no comment is warning W0580), what the function may do in plain words (from its
  effects), its `requires` lines and its examples. Effects also give the hints: a tool with only read effects
  (`Db(read)`, `Fs(read)`, pure) is marked read-only, so give a query tool `uses Db(read)` (`db_open` works under it); `Net`, `Model`, `Proc` or `Mcp` mark it as reaching outside.
- Arguments are checked against the types before the call (`n should be a whole number`, `missing argument b`).
  `requires` lines are always checked for tools, release builds too, and a failure is that call's error
  (`add_note needs title.trim().len > 0`). A panic (index out of range, `panic("...")`) is also just that call's
  error; the server keeps running and logs `tool NAME failed (the server goes on): ...` with the file and line to stderr.
- `println` in a tool goes to stderr: stdout carries the protocol. A tool cannot read stdin or call `exit`.
- Each call is its own run of the function: keep state in a database or files, not in memory.
- Both protocol styles are served: 2026-07-28 (no handshake, every request says its version) and the older one
  that opens with `initialize`.

Call tools on other servers (any MCP server, in any language):

```
fn main() uses Io, Proc, Mcp, Model, Alloc {
    let notes = mcp_start("./tools");                // a program on stdio; mcp_connect(url) for HTTP (uses Net("host"))
    let tools = mcp_tools(notes);                    // ready for chat_turn; json_str(t, "name", "") is a tool's name
    var c = chat_add(chat_new("Use the tools."), "user", "What notes mention milk?");
    var t = chat_turn(c, tools);
    while t.stop == "tool_use" {
        c = t.chat;
        for call in t.calls {
            let r = mcp_call(notes, call.name, call.input);   // McpResult: ok, text, data (structured JSON or "")
            c = chat_tool_result(c, call.id, r.text);         // a failed tool is told to the model
        }
        t = chat_turn(c, tools);
    }
    mcp_close(notes);
    println(t.text);
}
```

- `mcp_start` needs `Proc` (it runs a program) and `mcp_connect` needs `Net`. Everything that uses an open server
  (`mcp_tools`, `mcp_call`, `mcp_close`) needs `Mcp`: a reviewer sees each function that calls outside tools.
  What those tools can do is up to the server, so start only servers you trust.
- `mcp_start` and `mcp_connect` stop the program if the server cannot start or does not answer; `mcp_call`
  never stops it (check `r.ok`). `VOW_MCP_TIMEOUT` is the limit per request in seconds (default 60).
- Tool names a model API refuses (with `.` or `/`) are given to the model with `_` instead; `mcp_call` takes
  either name. A server's questions back to the client (forms, sampling) are answered "not supported".
- See `examples/mcp_notes` (a server) and `examples/mcp_agent` (an agent using any server's tools).

## Servers and deploying (Linux or Mac)

`vowc new myapi --server` makes a JSON web service with a SQLite store. It reads `PORT` (default 8080)
and `DB_PATH` from the environment; run it behind a reverse proxy.

`vowc deploy KIND main.vow` writes everything needed to run a program into `deploy/KIND/` next to `main.vow`,
and prints the one command that installs it. It sends nothing anywhere. The sandbox comes from what `main` actually does:
no `Net` means no network, no `Proc` means it may run no other program, no file writes means a read-only
system, and each secret becomes a line in `secrets.env.example`.

```
vowc deploy systemd main.vow                      # a service; on the Linux server, then: sudo sh deploy/systemd/install.sh
vowc deploy systemd main.vow --domain api.example.com   # the same, with HTTPS from Caddy in front
vowc deploy systemd main.vow --every "daily 09:30"   # a systemd timer instead
vowc deploy cron main.vow --every 15m -- sites.txt   # crontab + run.sh (no overlapping runs); args after --
vowc deploy container main.vow                    # Dockerfile (non-root, read-only) + run.sh
vowc deploy lambda main.vow                       # AWS Lambda container image with a Vow runtime loop
```

Arguments after `--` are copied as given into ExecStart, run.sh or the image's CMD: give the paths as they
are on the server. Folders the program writes through `Fs(write, args)` become writable in the systemd unit.
cron has no OS sandbox; there the effects are enforced only by the program itself.
`--every`: `5m`, `15m`, `hourly`, `daily`, `"daily 09:30"` (server time), `weekly`, or a cron line for cron. `--name` and
`--port` override the defaults (the folder name, 8080 when main calls `http_listen` or `tcp_listen`).
`--domain` (a systemd server) adds a Caddy site: Caddy gets and renews the HTTPS certificate and passes requests
to the program, which then listens on 127.0.0.1 only (`VOW_LISTEN_HOST`). The visitor's address is then in the
`X-Forwarded-For` header, not `ev.remote`. Vow itself serves plain HTTP: for HTTPS put a proxy in front.
A Lambda handler is an ordinary program: the event is the JSON file `arg(1)`, the answer is what it prints,
and a non-zero exit fails that invocation. Test it locally with `vowc run main.vow -- event.json`.
See `examples/lambda_greeter`.

## Calling C and macOS frameworks

```
link "sqlite3";                 // -lsqlite3
link framework "Cocoa";         // macOS frameworks
extern fn sqlite3_libversion() -> ptr;
fn main() uses Io, Ffi, Alloc { println(from_cstr(sqlite3_libversion())); }
```

Extern parameter types: primitives, `ptr`, `str` (passed as bytes; use `cstr(s)` for NUL-terminated).

## Modules (splitting code across files)

Each file is a module. `import "util";` loads `util.vow` next to the importing file (each file loads once).
Declarations are private to their file unless marked `pub`:

```
pub fn useful(x: i64) -> i64 uses Io { ... }   // part of the module interface
fn helper() -> i64 { ... }                    // invisible outside this file
```

Using another file's private declaration is E0208; `vowc fix` can add the `pub`.

Namespaced imports keep call sites readable when several modules are in play:

```
import "../lib/geometry" as geo;
fn main() uses Io {
    let d = geo.dist2(a, b);   // resolves to geometry.vow's pub dist2
}
```

The alias exposes only that file's `pub` declarations: a missing member is E0209, a private
one is E0208. Struct and union type names stay global (`Pt`, not `geo.Pt`). `import "x";`
without an alias still works and brings names in flat, as before.

## Review cards

`vowc review FILES...` prints one line per function: its signature, what it may do in plain
English (enforced: the compiler and the runtime refuse anything else, except inside other programs
(`Proc`) and C code (`Ffi`), which can do anything you can unless vow.policy's sandbox holds them; the card
says which), its contract counts, and
what tests did with those contracts. `main` shows what it actually does (it is the entry point
and may use any effect). Read these before reading any body:

```
$ vowc review main.vow
refund(order, amount) -> Refund | changes the database; network only to api.stripe.com | 1 requires, 2 ensures, 3 examples | untestable: uses Net | main.vow:12
clip(x, lo, hi) -> i64 | pure | 1 requires, 2 ensures, 3 examples | tested: 103 calls (examples, generated) | main.vow:30
dist2(a, b) -> f64 | pure | 1 ensures | tested: 100 calls (generated) | bound on purpose: ensures #1 | geometry.vow:4
```

Effects are checked when compiling, and their folder, host and table limits again while running;
contracts are checked while running, in every build. Neither is proven. The card adds whether tests
backed the contracts up, from the `NAME.tested.json` the last `vowc test` wrote:
`tested: N calls (examples, scenarios, generated)`; `untested: requires #1` (no test reached it, so
`vowc test` fails), `untested: changed since the last vowc test`, or `untested: no vowc test record`;
`untestable: uses Net`. `weak: its ensures only bound the result` means a wrong body
could keep them (a failure); `bound on purpose: ensures #1` means the author wrote `ensures at least`.
`pub` also works on struct, union and const. Top-level names must still be unique across the program.

## vow.policy (what the whole program may ever do)

A person writes `vow.policy` next to the entry file once. With it, every function's `uses` must fit
inside the policy (E0560), and the built program runs inside an OS sandbox made from the same lines (macOS, Linux, Windows),
so even child programs and C code cannot step outside it. Without a vow.policy nothing changes.

```
// comments
allow Io;
allow Fs(read, "data");
allow Db(write, "orders");
allow Net("api.stripe.com/v1") in "billing.vow";   // only code in billing.vow calls the network;
                                                    // callers elsewhere may name it to pass it through
allow link "sqlite3";                               // each C library by name
```

If E0560 says a function uses more than the policy allows, narrow the function's `uses`; never widen
the policy yourself, that is the person's decision. `vowc review main.vow --base main` shows what
changed since a git ref: what the program may do (policy lines included), what each function promises, and
which bodies changed under the same header. A body that changed with no ensures or example to check it is
flagged for the person to read, so give changed functions an example that pins the new behaviour.

The OS sandbox cannot see host names or tables: with Net the network is on (Vow checks hosts), and with
Db the working folder is writable. A policy allowing a desktop effect (Ui, Clipboard, Notify, Open, Calendar,
Reminders, Contacts, Screen, Control, Schedule, Overlay, Pick, Speech, Microphone, Location, Photos, Presence) runs
without it, and so does an `--app` build; main's review card says so. Linux needs kernel 5.13 or later for
the file part (Landlock).

## vowc map (a system of services)

`vowc map orders billing reports -o map.html` reads each service folder's vow.policy and prints who calls
whom and who can touch what (tables, hosts, files, the model, unchecked C or programs), and draws it as
a page. A service is called by its folder name: `Net("orders.internal/v1")` in billing is a call to
`orders`. Each service is compiled against its policy first; one without a policy, or that doesn't fit
its policy, is flagged and the command exits 1. See examples/shop.

Typed messages: put the structs a service sends and accepts in its `api.vow`, and have callers import it
(`import "../orders/api";`). Send with `to_json(order)` and read with `from_json(body, default)`, which
returns the default's type and keeps the default's value for anything missing. The map marks each call
typed (with its structs) or untyped.

Failure behaviour goes in the header, after `uses`: `timeout 5` gives up on each network or model call
after 5 seconds (default 30, models 120), `retries 2` repeats a read (http_get) after a timeout, a refused
connection or a 408/429/5xx. Posts are never repeated. Review cards and the map show both; the map lists
calls with no timeout.

```
fn new_orders() -> List[Order] uses Net("orders.internal/v1/orders") timeout 5 retries 2 {
    return from_json(http_get("http://orders.internal/v1/orders"), no_orders());
}
```

Data rules: `system.policy` beside the service folders says where data may never go, and `vowc map`
checks it, following data along every call in both directions:

```
never table "cards" -> Model;
never files "secrets" -> host "*";
assume "orders" stops table "cards";    // a person vouches for this; shown on the map as unchecked
```

## Speed

- `vowc build --release` for anything timed. `par for i in 0..n { ... }` runs on all cores
  (`uses Par`); each iteration may only write to `out[i]`-style places it owns.
- Prefer slices (`make(f64, n)`) for numeric hot loops, lists/maps for general data.

## In the browser (WebAssembly)

```
vowc run main.vow --web          # build, serve on 127.0.0.1 and open the browser
vowc build main.vow --web        # the folder web/: index.html, app.wasm, vow.js; serve it anywhere
vowc check main.vow --web        # what a page cannot do is an error (E0550) with what to do instead
vowc new NAME --web              # a starter that runs the same in a terminal and a page
```

The same program runs unchanged: `println` and `eprintln` show on the page, `arg(i)` comes from
its arguments box, and files are the folder the user drops on the page (in memory: writes stay in
the page and appear as downloads; `node_modules` and `.git` are left out). Proc, Net, Db, Model,
Mcp and Ffi cannot exist in a page; `par for` runs on one core. Your own `index.html` next to
`main.vow` replaces the default page; it loads `vow.js` and calls
`(await Vow.load("app.wasm")).run({args, files})`, which returns `{code, stdout, stderr, files}`.
Needs `wasm-ld` once (Mac: `brew install lld`).

## Apps (vowc --app: macOS, Windows, Linux, iOS)

```
vowc new NAME --app              # main.vow and its page in ui/index.html
vowc new NAME --app --react      # the page in React + TypeScript (ui/src); then cd ui && npm install
vowc run main.vow --app          # opens the window; Cmd-R reloads the page after a ui/ edit
vowc build main.vow --app        # Mac: "Name.app", signed. Windows: "Name.exe". Linux: one executable.
                                 # --release turns off the inspector (and the console on Windows)
```

Each system's own window and engine: AppKit with WebKit on the Mac, Win32 with WebView2 (Edge, part of
Windows 10 and 11) on Windows, GTK with WebKitGTK on Linux (build needs `libwebkit2gtk-4.1-dev`). On
Windows and Linux the page is inside the program, so one file is the whole app.

A native window (menus, full screen, dark mode) around the page in `ui/`. Every `pub fn` of
main.vow is an async function on `vow` in the page's JavaScript: `await vow.describe(1280, 720, 30)`
returns the result (str as text, structs and lists as objects, no result as undefined); a panic,
a broken `requires` or a wrong argument type rejects that one promise and the app goes on.
Parameters and results follow the MCP tool rules (no `mut`, JSON-able types); `main` is not needed.
The page reaches only its own files: no network, no disk, no devices. Put that work in Vow.
An `icon.png` next to main.vow (square, 1024 pixels) becomes the app's icon. To install a built app,
copy it to /Applications (or ~/Applications); it is signed for this Mac only. The camera works on all three
(AVFoundation, Media Foundation, Video4Linux); on Linux the person needs to be in the `video` group.
Page URLs: use relative paths (`fetch("data.json")`), since the page's origin differs by system.
On macOS the page runs under the title bar; keep content clear of the window buttons with
`padding-top: var(--vow-titlebar, 0px)` (it is 0 on Windows, Linux and in full screen).

The page and the program are checked together. `vowc check`, `build` and `run` on a file with `ui/index.html`
beside it (and pub functions, or `--app`) write `ui/vow.d.ts`: `vow` with each pub fn typed and returning a
Promise, the structs and named types they use as `Vow.Item`, `Vow.Pence`, and each function's comment, effects
and examples as its doc comment. Editors and `tsc` read it for plain JS pages too (`// @ts-check`). Do not edit it;
it is written again each time (a `--web` program's `ui/vow.d.ts` types the `Vow` loader instead). They also read
every .html, .js, .jsx, .ts and .tsx file of `ui/` (not node_modules or dist/) and stop on `vow.NAME(...)` where
NAME is not a pub fn, or the number of arguments is wrong (E0599); `vowc fix` renames a near miss.

A page in TypeScript or JSX starts at `ui/src/main.tsx` (or `main.ts`, `main.jsx`). `vowc build` and `run` bundle
it with esbuild into `ui/dist/main.js` (and `dist/main.css` if it imports CSS), which `ui/index.html` loads with
`<script src="dist/main.js"></script>`; `vowc run --app` rebuilds it on every save, so Cmd-R shows the edit. Before
that, `check`, `build` and `run` run tsc over it, and each type error is E0600 at its file and line (no tsc is
W0600: the types were not checked). esbuild and tsc come from `ui/node_modules` (`npm install` in `ui/`; the
`--react` starter's package.json has React, esbuild and TypeScript), then PATH. With neither, `VOW_FETCH_ESBUILD=1`
lets vowc download its pinned esbuild, checked against its sha512. A built app carries `dist/`, not `src/` or
`node_modules`. Use `Vow.Name` for the program's types (`useState<Vow.Counts | null>(null)`). `--web --react` does
the same for a --web program: its page in `ui/` loads `vow.js` and runs the whole program with `Vow.load("app.wasm")`.

Keep the page in parts: one component per file in `ui/src/components/` (`Greeting.tsx` exports `Greeting`), each
calling only the pub functions it needs, and `App.tsx` only putting them together. The `--react` starter is laid out
this way. A new part of the page is a new file, not more of App.

When the port a program listens on is taken, a debug build (`vowc run`, `test`, `build` without `--release`) listens
on the next free one and says so on stderr; `listen_port(sock)` gives the port it got. A release build keeps the
port it asked for (`tcp_listen`/`http_listen` return -1), since a server behind a proxy must never move.

More window settings go in the page's `<head>` (macOS for now; Windows and Linux ignore them):

```
<meta name="vow-window" content="min=360x640">     <!-- the smallest the window may be made -->
<meta name="vow-menubar" content="icon=menubar.png; page=menubar.html; size=320x330">
```

`min=WIDTHxHEIGHT` (each 200 to 2000; 360x640 is about a phone, so lay the page out for that too).
Mark parts of the page that should move the window with `data-vow-drag` (a double click zooms); buttons,
links and fields inside still get their clicks, and so does anything marked `data-vow-nodrag`.
`vow-menubar` puts an item in the menu bar: `icon` is a picture in `ui/` (black on clear, about 36 pixels
high; macOS tints it, `template=no` keeps its colours), `page` (optional) opens in a popover of `size`
with the same `vow` functions, and `vowWindow.show()` there brings the main window forward. With a menu bar
item the app keeps running when its window closes. A wrong setting is E0591, checked on every system.
To change the icon while the app runs (busy, unread, recording), put each picture in `ui/` and call
`menubar_icon("busy.png")` (`uses Ui`) from the program; `menubar_icon("")` goes back to the meta tag's icon; it answers false if there is no such picture.
macOS only for now: elsewhere there is no menu bar item yet and it answers false.
`key=ctrl+option+k` in `vow-menubar` makes that key, whatever app is in front, do what a click on the item does
(again closes the popover); modifiers are ctrl, option, cmd and shift, with at least one of ctrl, option and cmd,
then a letter, a digit, f1 to f12 or space. No permission is asked. A key another app holds is said on stderr.
`<input type="file">` in an app page opens the system's picker: one file, `multiple`, or a folder with
`webkitdirectory`, in the page, its popover and the sealed frame. The page gets only what was chosen.
To check a page unattended (debug builds, with `VOW_APP_PROBE`): `VOW_APP_PICK="/a.csv;/b.txt"` answers the
picker unseen ("" is Cancel), and `postMessage({name: "_vow/click", args: "x,y"})` clicks the page there as a mouse would.

iPhone and iPad (a Mac with Xcode):

```
vowc run main.vow --app --target ios              # builds for the iOS Simulator, installs it and starts it
vowc build main.vow --app --target ios            # ios/Name.app for a phone, signed with your Xcode profile
vowc build main.vow --app --target ios-simulator  # for the Simulator only, needs no Apple account
```

The same page and Vow code. The page runs edge to edge: keep content clear of the status bar and home
indicator with `var(--vow-titlebar, 0px)` and `var(--vow-bottom, 0px)`, and use `@media (hover: none)` for
touch-only styles. iOS starts no other programs: `run()` gives "" and `last_status()` -1 (a W0592 warning),
so find the network with `local_addresses()` and open links from the page (`window.open(url)` opens
`https://` in Safari and `spotify:` in Spotify). HTTP goes through NSURLSession with Vow's rules unchanged;
plain `http://` reaches only the local network. `ws_connect` gives -1 on iOS for now. `HOME` is the app's own
Application Support folder, so files a program keeps under `HOME` stay with the app. `VOW_IOS_SIMULATOR`
picks a Simulator by name or UDID; `VOW_*`, `ANTHROPIC_*` and `OPENAI_*` variables are passed to the app, and
`VOW_APP_PROBE` works there too. Install a phone build with `xcrun devicectl device install app --device D App.app`.

Devices are effects. `camera_start(width, height) -> bool uses Camera` opens the camera (macOS asks
the person the first time); the page draws it with `vowCamera.preview(canvas, {mirror, onFps})`,
which returns a stop function. Test the Vow side with `example` clauses; check the page with no one
clicking by running a debug build with `VOW_APP_PROBE='return await vow.describe(1, 2, 3)'`: it runs
that JavaScript once the page loads, prints the result as JSON and quits. See `examples/camera_app`.

## The desktop and the event queue (Clipboard, Notify, Open)

```
fn main() uses Io, Alloc, Clipboard(read), Notify, Clock {
    clipboard_watch();                      // clipboard changes become events
    let minute = timer_every(60000);
    while true {
        arena {
            let ev = next_event();          // one LoopEvent at a time: kind, id, text
            if ev.kind == "clipboard" and ev.text.starts_with("https://") { let ok = notify("Link copied", ev.text); }
            if ev.kind == "timer" and ev.id == minute { println("a minute"); }
            if ev.kind == "shutdown" { return; }      // Ctrl-C or SIGTERM
        }
    }
}
```

- `clipboard_read() -> str` (`Clipboard(read)`), `clipboard_write(text) -> bool` (`Clipboard(write)`),
  `notify(title, body) -> bool` (`Notify`), `open_url(url)`, `open_file(path)`, `open_app(name)` (`Open`, all `-> bool`).
  macOS, Windows, Linux and iOS (no `open_file`/`open_app` on iOS). Linux needs wl-clipboard or xclip,
  notify-send, xdg-open and gtk-launch.
- On macOS a program inside an .app bundle (an `--app` build, or a binary in `X.app/Contents/MacOS`, even started
  by launchd) notifies as that app: its name and icon, and a click opens it. The first time macOS asks the person
  and `notify` waits up to a minute. Other programs notify through osascript.
- `open_url` takes only http, https and mailto (never a mailto that attaches files). `open_file` opens documents
  and folders, never programs or scripts. `open_app` takes a plain name, never a path. Refusals give false
  and say why on stderr.
- `VOW_AUDIT=FILE` logs every desktop action as a JSON line (clipboard text never, only its size).
  `VOW_CONFIRM=1` asks on the terminal before each action that changes something; with no terminal the answer
  is no. Run agent-written desktop programs with `VOW_CONFIRM=1` until you trust them.
- `next_event()` waits for the next thing: `"timer"` (`timer_every(ms)`, `timer_after(ms)`, `timer_at("2026-12-24 09:00")`
  in UTC, `timer_stop(id)`), `"clipboard"`, `"model"`/`"model_end"` (from `chat_stream`), job results and page
  calls (below), `"stop"` (Escape, after `stop_events()`), `"shutdown"`. Call it inside `arena { }`; `keep(text)` keeps text that must outlast one event.
- Test the logic as pure helpers with `example` clauses; see `examples/clipwatch`.

## Start now, answer later (many slow things at once)

Each of these starts slow work and returns its id at once; the result comes back later as one event with that
id, from `next_event()` (or `http_next` in a server, which also gets timers). Match results to work by id.

```
let a = ask_start(system, prompt);                  // Model: "answer" event, .text the reply
let b = ask_json_start(system, prompt, shape);      // Model: "answer", .text the JSON
let c = decide_start(question, text);               // Model: "answer", .text the chance of yes ("0.9000")
let d = http_start("GET", url, list(str), "");      // Net: "http", .code the status, .text the body
let r = redirect_wait(47321, "<p>Signed in. Go back to the app.</p>");   // "redirect", .text the path and query
while true {
    arena {
        let e = next_event();
        if e.id == a { if e.ok { println(e.text); } else { eprintln(e.text); } }   // .ok false: .text says why
    }
}
```

- Every check the waiting form makes (a host outside the function's `Net`, a header with a line break) happens
  when the job starts, so a refused job stops the program at that line, as the waiting call would.
- `redirect_wait` is for signing in (OAuth): send the person's browser to the service with
  `redirect_uri=http://127.0.0.1:PORT/`; the port listens on this computer only, answers one request with your
  page and gives up after 10 minutes. Ports below 1024 are refused.
- Results wait until you take them; more than 10000 waiting stops the program.

## Apps with a main loop (page calls as events)

An app (`vowc build --app`) with no `fn main` runs each page call's pub fn at once, as before. Give it a
`fn main` and main becomes the app's one loop: each `vow.NAME(...)` from the page arrives as a `"call"` event
(`.name` the pub fn, `.text` its arguments as JSON), answered now or later:

```
fn main() uses Ui, Model {
    var out = map(i64, i64);                       // model job -> page call
    while true {
        arena {
            let e = next_event();
            if e.kind == "call" and e.name == "ask" { out.set(ask_start("Answer briefly.", json_str(e.text, "question", "")), e.id); }
            else if e.kind == "call" { run_call(e.id); }                  // the pub fn, the usual way
            else if e.kind == "answer" and out.has(e.id) {
                reply(out.get(e.id), e.text);                             // the page's promise resolves now
                out.remove(e.id);
                page_send("an answer arrived");                           // unasked: vow.on(text => ...) in the page
            }
        }
    }
}
```

- `run_call(id)` runs the call's pub fn with its checks and contracts and answers with its result; it may do
  whatever the app's pub fns may, so a function calling it must declare their effects. `reply(id, text)`
  answers as the pub fn would return it (JSON for structs and lists); `reply_error(id, why)` rejects the
  page's promise. `page_send(text)` reaches every `vow.on(f)` handler in the page, so the page never polls.
- `page_picture(width)` is the app's own page as it looks now, a JPEG (macOS; "" elsewhere and under `--mcp`): show a
  model what it made, with no screen recording permission.
- macOS, Windows, Linux and iOS. See `examples/ask_app`.
- The same loop runs under `--mcp` (`vowc run main.vow --mcp`, `vowc build --mcp`) when the file's `fn main`
  calls `next_event`: each `tools/call` is a `"call"` event, `run_call`/`reply`/`reply_error` answer its
  JSON-RPC request, and background work (`http_start`, `ask_start`, timers) lands in that loop as it does in the
  app. Calls with an unknown tool or bad arguments are refused before main sees them. `page_send(text)` goes out
  as an MCP log message, `{"jsonrpc":"2.0","method":"notifications/message","params":{"level":"info","logger":"page_send","data":TEXT}}`.
  When stdin closes, `next_event` gives `"shutdown"` once every call has its answer; a loop that asks again after
  that ends the program. Without `fn main` (or with one that never takes events) `--mcp` is as before.

## What the page may reach (page uses)

An app's page reaches only its own files. To let it talk to one service, use the microphone, camera or screen, or make calls, say so once, at
the top of the program:

```
page uses Net("api.openai.com"), Microphone;

// A short-lived key for the page's Realtime WebSocket; the real key never leaves the program.
pub fn call_key() -> str uses Secret, Net("api.openai.com"), Alloc timeout 10 {
    let key = secret("OPENAI_API_KEY", "api.openai.com");
    let r = http_request("POST", "https://api.openai.com/v1/realtime/client_secrets",
                         list_of([f"Authorization: Bearer {key}", "Content-Type: application/json"]),
                         "{\"session\":{\"type\":\"realtime\",\"model\":\"gpt-realtime\"}}");
    return json_str(r.body, "value", "");
}
```

- `Net("host")` names the one host the page may connect to (fetch, WebSocket), over https and wss only; it becomes the page's CSP `connect-src`. A path narrows it: `Net("api.openai.com/v1/realtime")`.
  Every other host is blocked; anything else the page needs goes through a `pub fn` it calls.
- `Secret("NAME", ...)` lists the keys the page may keep in the keychain itself with `vowSecret.save(name, value)`
  and `vowSecret.forget(name)`; the value never reaches the program's functions. Any other name is refused.
- `Microphone`, `Camera` and `Screen` let the page's `getUserMedia` and `getDisplayMedia` have those, for the app's own
  page only; the system still asks the person, who also picks which screen or window. Without one the page gets
  `NotAllowedError` naming what to declare. On macOS and iOS the bundle gets each prompt text only when declared. iOS
  has no screen sharing for pages.
- `WebRTC` lets the page make calls (`RTCPeerConnection`): sound and video both ways and a data channel. It is the wide
  one: a call's media goes to whatever address its offer and answer name, which no CSP covers, so `Net("host")` does
  not hold it. The review card says so, and `vow.policy` must `allow WebRTC;`. Such an app has no sealed frame (below);
  to have both, give the call a page of its own (below).
  Keep the key in the program: the page passes its offer to a `pub fn`, which posts it with `secret()` and returns the
  answer. See `examples/live_video` (a video call with GPT-Live: camera, screen, transcript). macOS, iOS and Windows;
  most Linux builds of WebKitGTK have no WebRTC, and the page is told so: use a WebSocket or `realtime_open` there.
- Without `WebRTC` a page has none, host or not.
  The shell turns it off in the engine for every frame (WebKit on macOS, iOS and Linux). WebView2's Chromium cannot
  remove it, so on Windows the page's script replaces it in every frame (WebView2 runs it in each), and underneath
  a call gets no address to reach: no UDP, and every TCP connection goes through a proxy that answers nothing. `RTCPeerConnection` throws `NotSupportedError`; stream audio to the host over a WebSocket.
- Plain `Net`, a second host, a wildcard, an address, `localhost`, a port, `Net(read, ...)`, any other effect, or a
  second `page` line is E0598. It must fit `vow.policy` (E0560); with `--web` it is E0550.
- The review card shows it: `page | its page talks only to api.openai.com (https and wss, no WebRTC); its page listens through the microphone | main.vow:1`.
- macOS and iOS (WKWebView), Windows (WebView2), Linux (WebKitGTK). A web view built without media capture
  (some Linux builds) answers `NotSupportedError` saying to use `record_audio` in the program. See
  `examples/live_voice`: the microphone to OpenAI Realtime over a WebSocket.

### A WebSocket the program opens and the page uses

When a service takes only the real key, or the page makes and plays the sound itself, let the program connect and hand
the socket to the page. The page never sees the key and needs no `page uses Net`, and the sealed frame stays:

```
pub fn voice() -> i64 uses Net("api.openai.com"), Secret, Ui, Alloc {
    let key = secret("OPENAI_API_KEY", "api.openai.com");
    let ws = ws_connect_with("wss://api.openai.com/v1/live/sessions", list_of([f"Authorization: Bearer {key}"]));
    return ws_to_page(ws);                       // its number, or -1 if there is no connection
}
```

```js
const s = vowSocket(await vow.voice());          // open already: no onopen
s.onmessage = e => heard(JSON.parse(e.data));    // what comes before it is set waits for it (up to a minute)
s.onclose = e => ended(e.code, e.reason);        // 1006: no connection, or it was lost
s.send(JSON.stringify({ type: "session.close" }));
```

Messages pass straight between the page and the service, never behind the page's function calls or main's loop. Text
only. The program may still `ws_send` and `ws_close` it; `ws_next` is a mistake once it is the page's. The page may send
that service anything the key allows, so hand it over only where that is meant. It closes when the page reloads or goes,
and if more than 8 MiB waits to be sent. macOS, Windows and Linux; on iOS `ws_connect` gives -1 for now.

### A call in a page of its own

An app that wants both a sealed frame and calls gives the call a second page. It is a file in `ui/` with a line of its
own, saying what it may have and which `pub fn`s it may call (none listed, none allowed):

`page "call.html" uses Microphone, Camera, Screen, WebRTC calls offer;`

The app's page opens it, and the two send each other text, never waiting behind a function call:

```js
// the app's page (or its menu bar page)
const call = vowPage("call.html");               // send at once: what comes before it has loaded waits for it
call.onmessage = e => heard(e.data);
call.onclose = e => ended(e.code, e.reason);     // 1000: closed; 1006: it could not open, and why
call.send("start");
call.close();                                    // lets go of the microphone, camera and screen

// ui/call.html
vowMain.onmessage = e => { if (e.data === "start") start(); };
vowMain.send("ready");
vowMain.close();                                 // ends this page
```

- Nobody sees it: it is for the call, and what to show goes to the app's page as text. It captures, plays sound with no
  click and keeps time while every window is hidden, so a call may begin from the menu bar page.
- It has what its own line says, and the app's page gains none of it: that page keeps its sealed frame and has no
  WebRTC. A sealed frame can reach neither. The second page has no sealed frame, `vowSocket` or `vowSecret`, storage of
  its own, no camera frames from the program, and it cannot leave its file, open windows or ask with `confirm`.
- To share the screen, call `getDisplayMedia` straight from `vowMain.onmessage`: the app's message counts as the click.
- One of each name is open at a time. It ends when either page closes it, when the page that opened it reloads or goes,
  when the app quits, or when more than 8 MiB waits to be read.
- `vow.policy` must allow what it uses, and can allow it there alone: `allow WebRTC in "ui/call.html";`. The review card
  has a line for each page. A file that is not in `ui/`, `index.html`, `Secret`, or a function that is not a `pub fn` of
  the main file is E0598; calling one its line does not list is E0599.
- macOS for now. On Windows, Linux and iOS it closes at once with 1006 and says so.

### Showing a page the app did not write (the sealed frame)

A page a model wrote, or one someone pasted, runs in a frame of its own at `/_vow/sealed`. Frame it, and post it the
page's HTML once it has loaded (not in an app whose page uses WebRTC, where it answers 403):

```
const f = document.createElement("iframe");
f.src = "/_vow/sealed";
f.onload = () => { f.onload = null; f.contentWindow.postMessage(html, "*"); };
document.body.append(f);
```

- Any script runs in it (inline, `eval`, a `blob:` of its own, WebAssembly), with an origin of its own: no network, no
  file of the app's, none of the program's functions, no window, no form, and it can go nowhere else. The policy comes with
  the frame, so it holds however the frame is written.
- It can talk to the app's page with `parent.postMessage`, and only so. Check `event.source` is the frame, and treat what
  it says as you would a stranger's.
- It is the only frame an app's page may load by address. A `srcdoc` frame takes on the page's own policy, so scripts from
  a `blob:` and `eval` do not run there.
- Only the app's own page can call the program's functions; no frame in it can.

## Drawing on the screen and picking files (Overlay, Pick)

```
fn point_at(x: i64, y: i64, w: i64, h: i64) -> bool uses Overlay {
    return overlay_box(x, y, w, h, "click here");      // red box, label above; clicks pass through
}
let ok = overlay_text(40, 40, "Working on it");       // a note on a dark plate
let gone = overlay_clear();

fn count(path: str) -> i64 uses Fs(read, picked), Alloc { return read_file(path).words().len; }
let p = pick_file("Choose a text file");              // Pick: "" if cancelled
if p != "" { println(f"{count(p)} words"); }
let to = pick_save("Save the report", "report.txt");  // Fs(write, picked) may write it
let dir = pick_folder("Choose a folder");             // and everything inside it
```

- `Fs(read, picked)` and `Fs(write, picked)` reach only what the person chose in a picker, like `Fs(read, args)`
  does for the command line: the program needs no wider file access.
- The overlay never takes clicks or keys and goes when the program ends. Linux needs X11 for it and zenity or
  kdialog for the dialogs. iOS apps cannot use Overlay (E0595). See `examples/word_count_pick`.

## Speech and the microphone (Speech, Microphone)

```
fn hear(seconds: i64) -> str uses Microphone, Speech, Alloc {
    let audio = record_audio(seconds);          // a 16 kHz WAV, "" if it can't record (why on stderr)
    if audio == "" { return ""; }
    return transcribe(audio);                    // on this device only; "" if nothing was said
}
let ok = speak("Done");                           // aloud; waits until said
let wav = speech_wav("Done");                     // the same words as a WAV
```

- Nothing leaves the machine. The system asks before the first recording or recognition; VOW_CONFIRM asks before
  each time it speaks or records. Linux needs espeak-ng, pocketsphinx (or whisper.cpp with VOW_WHISPER_MODEL) and arecord.
- Test the pure parts with `example`s; see `examples/voice_note`.
- Talking with a model: send `transcribe(record_audio(5))` with `chat_add`, then read the reply with
  `chat_stream_next` and `speak` each sentence as soon as it ends, so the first words come before the reply is
  done. Only text goes to the model. `examples/voice_chat/talk.vow` has `answer_aloud(chat)` to copy.

## Realtime voice conversations (Model, Speech, Microphone)

Speech to speech with a realtime model: the microphone streams to it and its spoken reply plays as it arrives.

```
fn main() uses Io, Alloc, Model, Speech, Microphone {
    let talk = realtime_open("You are brief.");   // connects; replies are spoken aloud (Model, Speech)
    let ok = realtime_listen(talk);               // streams the microphone (Microphone); false if there is none
    let typed = realtime_say(talk, "Hello");      // or send text, as if spoken
    var going = true;
    while going {
        let ev = realtime_next(talk, 60000);      // RealtimeEvent: kind, text
        if ev.kind == "heard" { println(f"you: {ev.text}"); }
        else if ev.kind == "reply" { print(ev.text); }            // the reply's words, as they are spoken
        else if ev.kind == "done" { println(""); }                // one reply finished
        else if ev.kind == "closed" { eprintln(ev.text); going = false; }   // text: why ("" if it just ended)
    }                                                              // "timeout": nothing within ms
    realtime_close(talk);
}
```

- The sound itself leaves the machine (unlike Speech), so a function with Model and Microphone gets the review card
  "may send what it hears to AI models". Use `record_audio` + `transcribe` if only the words should go.
- `VOW_REALTIME_MODEL` names the model (default `gpt-realtime`) with `OPENAI_API_KEY`; `VOW_REALTIME_URL` (ws:// or
  wss://) picks another service. A server on this machine needs no key.
- `VOW_REALTIME_MODEL=gpt-live-1.2` talks with GPT-Live, which listens and speaks at once (any URL with `/live/` in its path
  uses that protocol). "heard" and "done" come about a second after each side stops. It takes speech only, so
  `realtime_say` is false: put what it should know in the instructions. Give it something to look things up with:
  `VOW_REALTIME_EXTRA='{"delegation":{"type":"responses","responses":{"model":"...","tools":[{"type":"web_search"}]}}}'`.
  `VOW_REALTIME_EXTRA` is a JSON object of more session fields for either protocol. If it sets `audio`, keep 24 kHz PCM.
- While a reply plays the model is not sent the microphone, so it does not hear itself. `VOW_REALTIME_HEADPHONES=1`
  sends it all the time, so you can talk over the reply. For video, or echo cancellation, see `examples/live_video`.
- Tests: `VOW_MODEL_CASSETTE` with `VOW_MODEL_MODE=record` keeps the words of a conversation; with the cassette
  alone it replays with no network, microphone or speakers, then says "closed". Typed `realtime_say` text must match.
- Not on iOS yet (E0597). See `examples/realtime`.

## Location and photos (Location, Photos)

```
let here = location();                          // Place: ok, lat, lon, meters
if here.ok { println(f"{here.lat:.4}, {here.lon:.4}"); }
let list = photos(20);                          // JSON, newest first: [{"id", "name", "taken"}]
let first = photo_data(json_str(list, "0.id", ""));   // its bytes; only ids photos() gives
```

- Both only read. macOS and iOS ask the person first; Windows and Linux read the Pictures folder.
- `VOW_LOCATION="lat,lon"` fixes the answer for tests. See `examples/photo_day`.

## Checking it's you (Presence)

```
fn unlock(reason: str) -> bool uses Presence {
    return verify_user(reason);                   // the system's own fingerprint, face or password prompt
}
if unlock("Show your saved notes") { println("open"); }
```

- True only if the person passes; false (and why on stderr) if they cancel, fail or no check is set up.
  It never stops the program, and the program never sees a fingerprint, face or password.
- macOS: Touch ID, or the login password instead. iOS: Face ID or Touch ID, or the passcode. Windows:
  Windows Hello (face, fingerprint or PIN). Linux: fprintd (an enrolled fingerprint), with no password fallback.
- A local check that the person is at the device, not a passkey: nothing is signed or sent anywhere.
- `VOW_PRESENCE=yes` or `no` answers without asking, for tests, in debug builds only (a release build ignores it).

## Running later (Schedule)

```
fn install(file: str) -> bool uses Schedule(write), Alloc {
    return schedule_add("nightly", "daily 02:00", list_of(["copy", file]));   // runs: ./this-program copy FILE
}
let mine = schedules();            // Schedule(read): [{name, when, args, dir}]
let ok = schedule_remove("nightly");
if scheduled_as() == "nightly" { ... }   // this run was started by that schedule ("" by hand)
```

- `when`: "2026-12-24 09:00" (once, local time), "daily 09:00", "weekly mon 09:00", "every 15m", "every 2h", "login".
- A program only ever schedules itself, with the arguments it gives; it cannot schedule another command.
- Each run starts in the folder `schedule_add` was called from (`dir`), so relative paths like `app.db` still work.
- It runs while the program is closed: a launchd agent on macOS (output in `~/Library/Logs/vow`), a systemd user
  timer on Linux, a Task Scheduler task on Windows. Build with `vowc build` first; a `vowc run` build is refused.
- `VOW_AUDIT` logs each change; `VOW_CONFIRM=1` asks first. iOS apps cannot (E0594); use timers while open.
  See `examples/nightly`.

## Seeing the screen and controlling the computer (Screen, Control)

```
fn save_note(text: str) -> bool uses Screen("Notes"), Control("Notes"), Alloc {
    if not window_focus("Notes") { return false; }
    let ok = type_text(text);
    return ui_press("Notes", "Done") or press_keys("mod+s");
}
let shot = screen_shot("", 1280);                  // Screen: a PNG, at most 1280 wide; "" for the whole screen
let answer = try_ask_json_image("Find the Save button.", "Where is it?", "{\"x\":0,\"y\":0}", shot, "{}");
let ws = windows();                                // [{app, title, x, y, width, height, focused}]
let parts = ui_find("Notes", "save");              // buttons and fields by name, with where they are
mouse_click(640, 400);  press_keys("tab");  press_keys("ctrl+shift+t");
let app = front_app();                             // the app the person is using ("Mail"), even while ours is in front
let page = ui_text(app);                           // its window's text, in reading order: the whole email or web page
let more = ui_scroll(app, 2);                      // Control: two pages down (negative: up), app stays behind
let room = screen_room("Notes");                   // Screen: {x, y, width, height} of its screen, clear of menu bar and Dock
let put = window_place("Notes", 100, 80, 900, 700);   // Control: moves and sizes its front window, app stays behind
```

An assistant that works on "the app I'm in" reads first, then acts: `front_app()` names the app the person came
from (this program's own window or menu bar popover does not count), `ui_text(app)` gives its window's text
without bringing it forward, `ui_scroll(app, pages)` reveals more where the text holds only what is on screen, and
`ui_find` / `ui_press` act on its buttons by name. Typing (`type_text`, `press_keys`) and clicks go to the app in
front, so call `window_focus(app)` first; `ui_press` and `ui_scroll` work with the app behind.

- `Screen("App")` sees only that app's windows and buttons; `Control("App")` types and clicks only while that
  app is in front (and clicks only inside its window). Plain `Screen` and `Control` mean any app. The runtime
  enforces the names on every call, so a prompt cannot talk the program into another app.
- Built into every program: while the person uses the mouse or keyboard, actions wait until they stop for
  1.5 s; pressing Escape stops the program (exit 130; or its work, with `stop_events`, below). `VOW_AUDIT` logs each action (never typed text);
  `VOW_CONFIRM=1` asks before each one.
- An app that should live on after Escape calls `stop_events()` once before its loop: `next_event()` then gives
  `"stop"`, and from the moment Escape is pressed every action does nothing and gives false, even text half typed.
  Drop the work that was going, and call `control_resume()` only when the person asks for something new.
- Coordinates are the screen's own (points on macOS). `screen_shot(app, 0)` is that size, so a pixel in it is
  a place to click; with a smaller max_width, scale x and y up by screen width / image width.
- `window_place(app, x, y, width, height)` takes the coordinates `windows()` gives. A minimised, maximised or full
  screen window comes out of that first; panels and popovers are never picked. True means it is there, at that size or as
  near as its own size limits allow, so read `windows()` for the size it took; false means no window, or the system held
  it elsewhere (macOS keeps windows below the menu bar). Stay inside `screen_room(app)`: the usable part of the screen
  that window is mostly on, `""` with no window. Both also work on the program's own window, by its app name.
- `ui_text` never reads a password field. Chrome, Edge, Arc and Electron apps (Slack, Signal...) build their web
  content's tree when first asked, so their first read can take a second; a window with no accessible text gives
  "". It is capped at 60 KB, each line once.
- On several screens, coordinates span all of them (a window on a second screen can have x of 3840, or below 0),
  and `mouse_click` takes them as they are. `screen_size()` and `screen_shot("", ...)` are the main screen only;
  `screen_shot(app, ...)` pictures that app's window wherever it is.
- `mod` in `press_keys` is cmd on macOS and ctrl elsewhere. Keys: letters, digits, enter, tab, space, escape,
  backspace, delete, arrows, home, end, pageup, pagedown, f1-f12, punctuation.
- macOS asks the person once for Screen Recording and once for Accessibility (for the program, or the app that
  runs it such as Terminal). Windows needs nothing. Linux needs an X11 session; Wayland lets no program see or
  control others. iOS apps cannot use either effect (E0593). See `examples/screen_helper`.

## Calendar, reminders and contacts (Calendar, Reminders, Contacts)

```
let week = calendar_events(today_utc(), date_add_days(today_utc(), 7));   // Calendar(read): JSON array
let id = calendar_add("Dentist", "2026-12-19 09:30", "2026-12-19 10:00", "");  // Calendar(write): new id or ""
let all_day = calendar_add("Holiday", "2026-12-28", "2026-12-29", "");    // dates alone: all day, end = last day
let todo = reminders(false);                       // Reminders(read): not done yet, soonest due first
let r = reminder_add("Call the bank", "2026-12-20", "");    // due "" for none, a date or a time
reminder_done(r);                                  // Reminders(write)
let ada = contacts_find("ada");                    // Contacts(read): name, email, phone or company, any case
let c = contact_add("Ada Lovelace", "ada@example.com", "");   // Contacts(write)
```

- Each effect takes `(read)` or `(write)`; plain `Calendar` means both. Declare only what a function needs:
  a function that only adds events says `Calendar(write)`, and the review card shows it.
- Events are `{id, title, start, end, all_day, location, notes, calendar, repeats}`; reminders
  `{id, title, due, done, notes, list}`; contacts `{id, name, emails, phones, org}`. Read them with `json_str`.
- Times are UTC, written like `now_utc()`: `"YYYY-MM-DD HH:MM"`, or a date alone for all day. A bad time,
  a title with a line break or an email without `@` stops the program with a clear message.
- macOS and iOS: the system's own Calendar, Reminders and Contacts. The system asks the person the first
  time; a program that only adds events (`calendar_add` and never `calendar_events`) asks for add-only access.
- Any system: `VOW_CALENDAR_DIR`, `VOW_REMINDERS_DIR` (default: the calendar folder) and `VOW_CONTACTS_DIR`
  name folders of `.ics` and `.vcf` files (vdirsyncer, khal and khard keep these; calendar apps export them).
  Each subfolder is a calendar. With no folder on Windows or Linux, reads give `[]` and say which to set.
- Every read and change is logged by `VOW_AUDIT` (counts and titles, never an email, phone number or notes);
  `VOW_CONFIRM=1` asks before each change. See `examples/agenda`.

## Examples to copy

`examples/` holds complete programs: a word-count CLI, a JSON fetch tool, a local web app, a webhook
receiver, a Postgres todo app, a CSV sales report, a Stripe charge, a site status checker, a WebSocket chat
room, a Lambda function, and four AI programs: a tool-using agent (`ai_agent`), search over notes with
embeddings (`ai_search`), a streaming chat page (`ai_chat`), an inbox sorted with `classify`, `decide` and `choose` (`triage`), and two MCP programs: a notes tool server
(`mcp_notes`) and an agent that uses any MCP server's tools (`mcp_agent`), and two desktop apps: a live
camera preview (`camera_app`) and a page of ideas a local model grows, combines and rereads through a lens (`prism`), and a
clipboard watcher that notifies you of copied links (`clipwatch`), and an app that asks the model several
questions at once and fills in each answer as it arrives (`ask_app`), and a week's agenda from the calendar
and reminders (`agenda`), a helper that asks a model about what is on screen (`screen_helper`), and a nightly copy that runs
while nothing else is (`nightly`), a word counter that reads only the file you pick (`word_count_pick`), a spoken note-taker (`voice_note`), a voice conversation with a model (`voice_chat`), a live speech-to-speech conversation (`realtime`), and today's photos and where you are (`photo_day`).
`tests/ok/*.vow` show every feature with expected output.
