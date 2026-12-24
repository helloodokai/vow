# Vow — Language Specification v0.1

**Audience:** an AI coding model that will build the compiler. Read section 18 (Rules for the implementer) before writing any code.

**What Vow is:** a small, statically typed, compiled language. Every program becomes one C file, which `clang` compiles for Apple Silicon. People own the function *headers* (effects, contracts, examples). Models write the *bodies*. The compiler checks the body against the effects; contracts are checked while the program runs and by `vowc test`. Nothing is proven: `docs/guarantees.html` lists exactly what is checked and the escape hatches (`Proc`, `Ffi`, `main`, desktop effects, `--unchecked`).

## 0. Goals, in priority order

1. **Buildable:** a mid-tier model can build the whole compiler from this document, one milestone at a time, without any design decisions of its own.
2. **Fast:** on the benchmark suite in §15, compiled Vow aims to run on par with equivalent optimised Rust on an Apple Silicon Mac. The latest measured numbers, and the one command that reproduces them, are in `bench/README.md`.
3. **Reviewable:** you can judge a function by reading its header.

If two goals conflict, the lower number wins.

## 1. Non-negotiables

- The compiler is written in **Python 3.11+, standard library only**, as a package `vowc/`.
- The backend emits **C11 plus clang extensions** and runs `clang`. No LLVM API and no other dependencies.
- Target: **macOS 14+, arm64**.
- No garbage collector, reference counting, exceptions or unwinding. The runtime is one header, `runtime/vow_rt.h`, under 400 lines.
- **Whole-program compilation:** all source files become one C translation unit with every function `static`. This gives clang the same view that fat LTO gives Rust.
- **Deterministic:** the same input always produces byte-identical C.
- **No features beyond this document.** If something isn't specified, it isn't in the language.

## 2. Pipeline

Each stage is a pure function of the previous stage's output. Every stage adds to one list of diagnostics, and the compiler stops after any stage that reports an error.

| # | Module | Input → output |
|---|--------|----------------|
| 1 | `lexer.py` | source text → tokens (kind, text, file, line, col) |
| 2 | `parser.py` | tokens → AST (dataclasses in `ast.py`), recursive descent |
| 3 | `resolve.py` | AST → every name bound to a declaration |
| 4 | `typecheck.py` | annotates every expression with its type; checks mutability |
| 5 | `effects.py` | checks `uses` clauses (§8) |
| 6 | `alias.py` | checks the aliasing rule (§7), escape rule (§6.4) and par rules (§8.2) |
| 7 | `facts.py` | works out length facts for removing bounds checks (§9.3) |
| 8 | `cgen.py` | typed AST → C text (§11) |
| 9 | `driver.py` | CLI; writes the `.c` file, runs clang, runs tests |

## 3. Lexical structure

- Source files are UTF-8. Newlines carry no meaning. Simple statements end with `;`.
- Comments: `//` to the end of the line. There are no block comments.
- Identifiers: `[A-Za-z_][A-Za-z0-9_]*`.
- Keywords: `fn struct union const let var mut if else while for in par arena match return break continue uses requires ensures example and or not true false as`. `result` is an ordinary name everywhere except inside `ensures`, where it means the return value
- Integer literals: `42`, `1_000_000`, `0xFF`, `0b1010`, with an optional suffix `i32 i64 u8 u32 u64` (e.g. `255u8`).
- Float literals: `1.0`, `1e-9`, `2.5e3`, with an optional suffix `f32` or `f64`. A float literal must contain `.` or `e`.
- Strings: `"..."`, with escapes `\n \t \r \\ \" \' \0 \xNN` and `\uNNNN` (a Unicode character as UTF-8; a surrogate pair `\uD83D\uDE00` is one character). Character literals: `'a'`, typed `u8`, same escapes.
- f-strings: `f"... {expr} ..."`. Text literals inside the braces are written with bare quotes, `f"{join(xs, ", ")}"`, or escaped all through, `f"{join(xs, \", \")}"`: when the braces hold no bare quote, one level of `\"` and `\\` escaping comes off.
- Operators and punctuation: `+ - * / % & | ^ ~ << >> == != < <= > >= = += -= *= /= -> => .. . , : ; ( ) [ ] { } _`

**Literal typing:** an unsuffixed literal takes the expected type if that type is the same kind (integer or float). The expected type comes from a declared variable type, a parameter type, a return type, or the other operand of a binary operator. Otherwise integers default to `i64` and floats to `f64`.

## 4. Grammar (EBNF)

```ebnf
program     = { item } ;
item        = fn_decl | struct_decl | union_decl | const_decl ;
const_decl  = "const" IDENT ":" type "=" expr ";" ;            (* scalar types only *)
struct_decl = "struct" IDENT "{" { IDENT ":" type "," } "}" ;
union_decl  = "union" IDENT "{" { IDENT [ "(" type { "," type } ")" ] [ NOTE ] "," } "}" ;
(* NOTE: text in single quotes, a variant's description: Restyle 'they want it shown another way' *)
fn_decl     = "fn" IDENT "(" [ param { "," param } ] ")" [ "->" type ] { clause } block ;
param       = [ "mut" ] IDENT ":" type ;
clause      = "uses" IDENT { "," IDENT }
            | "requires" expr | "ensures" expr | "example" expr ;
type        = IDENT | "[" "]" type | "[" INT "]" type ;

block       = "{" { stmt } "}" ;
stmt        = ( "let" | "var" ) IDENT [ ":" type ] "=" expr ";"
            | place ( "=" | "+=" | "-=" | "*=" | "/=" ) expr ";"
            | "if" expr_ns block [ "else" ( if_stmt | block ) ]
            | "while" expr_ns block
            | "for" IDENT "in" ( expr_ns ".." expr_ns | expr_ns ) block
            | "par" "for" IDENT "in" expr_ns ".." expr_ns block
            | "arena" block
            | "match" expr_ns "{" { pattern "=>" block } "}"
            | "return" [ expr ] ";" | "break" ";" | "continue" ";"
            | call ";" | block ;
place       = IDENT { "." IDENT | "[" expr "]" } ;
pattern     = IDENT [ "(" IDENT { "," IDENT } ")" ] | "_" ;
```

`expr_ns` is an expression in which a struct literal may not appear at the top level. This avoids the `if x {` ambiguity: the parser carries a `no_struct` flag, as Rust does.

**Expression precedence, lowest first.** All binary operators are left-associative, except comparisons, which don't chain (`a < b < c` is error E0102).

| Level | Operators |
|---|---|
| 1 | `or` |
| 2 | `and` |
| 3 | `not` (prefix) |
| 4 | `== != < <= > >=` |
| 5 | `\|` |
| 6 | `^` |
| 7 | `&` |
| 8 | `<< >>` |
| 9 | `+ -` |
| 10 | `* / %` |
| 11 | unary `-` `~` |
| 12 | `as T` (so `-x as f64` means `(-x) as f64`) |
| 13 | postfix: call `f(a)`, index `a[i]`, slice `a[i..j]`, field `a.b` |

**Primary expressions:** literals, `true`, `false`, identifiers (in `ensures`, `result` is the return value), `( expr )`, struct literals `Point { x: 1.0, y: 2.0, }`, array literals `[1, 2, 3]` and `[0.0; 16]`, and union constructors `Shape.Circle(2.0)`.

**Method syntax:** `a.f(b)`, where `f` is not a field of `a`, means `f(a, b)`. This is the only form of method.

**`make(T, n)`:** when the callee is the built-in `make`, the parser reads the first argument as a type.

## 5. Types

| Vow | C | Notes |
|---|---|---|
| `bool` | `bool` | `true`, `false` |
| `i32` `i64` | `int32_t` `int64_t` | |
| `u8` `u32` `u64` | `uint8_t` `uint32_t` `uint64_t` | |
| `f32` `f64` | `float` `double` | IEEE 754 |
| `[N]T` | `typedef struct { T e[N]; } VA_N_T;` | fixed-size value type, copied on assignment; one passed to a slice parameter, stored or as a literal, becomes `a[0..N]` |
| `[]T` | `typedef struct { T *ptr; int64_t len; } VS_T;` | a view: pointer and length |
| `str` | same as `[]u8` | the only type alias |
| `type N = T;` | same as `T` | a named type (§5.1) |
| `struct S` | `typedef struct {...} S_S;` | value type |
| `union U` | tagged struct (§11.3) | value type |
| (no return type) | `void` | |

### 5.1 Named types

`type UserId = i64;` declares a new type with the values and operations of its base, which must be a number type, `bool` or `str`. It is distinct: a `UserId` is not an `i64` and not another named type over `i64`, so passing, assigning, returning, comparing or combining them is E0202, with a hint to convert. A literal takes the named type where one is expected (`let u: UserId = 7;`, `u + 1`). `x as N` and `n as i64` convert between a named type and its base, or two named types over one base, and generate no code. Arithmetic on two values of one named type gives that type. Library functions take plain types: write `e as str` to call text functions on an `Email`. Named types work as struct fields, list elements and map keys, may be `pub`, and compile to the base's C type.

- **No implicit conversions.** `as` converts between numeric types, or to and from a named type (C cast semantics; float→int truncates). Both sides of a binary operator, and both sides of an assignment, must have the same type.
- `%` works on integers only. `& | ^ ~ << >>` work on integers only. `and or not` work on `bool` only.
- **Integer overflow:** debug builds trap (exit 101). Release builds wrap; the generated C is compiled with `-fwrapv`. Shift counts are masked to the type's width (`x << (n & 63)` for 64-bit types).
- **Integer division and `%`:** a zero divisor always traps. Dividing the minimum value by `-1` gives the minimum value in release builds and traps in debug builds.
- **Floats:** strict IEEE unless `--fast-math` is passed. The C is always compiled with `-fno-math-errno`, so `sqrt` becomes one instruction, as in Rust.
- `xs.len` is `i64`. The fields of a slice are read-only.
- A struct can't contain itself, directly or indirectly (E0230), because there are no pointers. Build trees and graphs with indices into a slice.

**Mutability.** `let` bindings can't be reassigned. Struct and array values bound by `let` are fully immutable. `var` bindings can be reassigned and changed.

For slices, writing an element depends on whether the *binding* is writable, not on the type. A slice binding is writable if it came from:
- `make(...)`
- a `mut` parameter
- a sub-slice `a[i..j]` of a writable slice
- a function that returns a slice

String literals are never writable. Writing through a binding that isn't writable is error E0310.

## 6. Memory model

### 6.1 Where values live
Scalars, structs, arrays, unions and slice headers live on the stack. Slice contents live in static memory (string literals) or in the arena. Nothing is ever freed one item at a time. There are no destructors.

### 6.2 The arena
`Alloc` is worked out by the compiler, never written: a function that makes a slice, list, map or new text, or calls one that does, uses it. Such a function gets a hidden first C parameter, `VowArena *arena`, and passes it on to every callee that `uses Alloc`. `main` creates the arena. `make(T, n)` takes `n * sizeof(T)` bytes from the arena, aligned to 16 bytes and zeroed. Its type is `[]T`. If `n < 0`, it traps.

The arena is a linked list of chunks. The first chunk is 1 MiB, and each new chunk is twice the size of the last (or big enough for the request, if that's larger). Allocation means rounding up the bump pointer and comparing it with the end of the chunk.

### 6.3 `arena { ... }` blocks
An `arena` block records the arena position on entry (`vow_arena_mark`) and restores it on exit (`vow_arena_reset`). That includes every early exit: the code generator emits the reset before any `return`, `break` or `continue` that leaves the block. Nested arena blocks reset in reverse order.

### 6.4 Escape rule (E0420)
A value "carries a slice" if it is a slice, or a struct, array or union that contains one at any depth. Inside an `arena` block:
- you can't assign a value that carries a slice to a place whose root variable was declared outside the block;
- you can't `return` a value that carries a slice.

This check is syntactic and conservative. It is what makes resetting the arena safe.

## 7. Aliasing rule (what makes `restrict` sound)

Every slice parameter becomes two C parameters, `T *restrict x_ptr, int64_t x_len`. A non-`mut` slice uses `const T *restrict`. Every `mut` struct, array or union parameter becomes `T *restrict`.

To make those `restrict` qualifiers sound, the **root** of every argument at a call site is checked:
- The root of a place `a.b[i].c` or a sub-slice `a[i..j]` is `a`.
- A slice local created by `let`/`var` from a place or sub-slice gets that place's root as its **origin**. A slice local created from `make` or from a function call is its own origin.
- A `mut` parameter's origin is itself.

**Rule (E0701):** at a call, if any argument is passed `mut`, its origin must differ from the origin of every other slice-, struct-, array- or union-typed argument in that call. Passing the same read-only data to two non-`mut` parameters is fine.

The check is **flow-insensitive**. A `var` slice's origin set is the union of the origins of every value assigned to it anywhere in the function. Two arguments conflict if their origin sets overlap.

## 8. Effects

### 8.1 The effect check
The built-in effects are:
- `Io`: stdout, stderr, arguments
- `Alloc`: the arena
- `Clock`: time
- `Rand`: random numbers
- `Par`: parallel loops

The library adds more, listed with each function by `vowc doc`; among them `Fs`, `Net`, `Db`, `Model`, and for the desktop `Clipboard(read)`, `Clipboard(write)`, `Notify` (system notifications) and `Open` (links, documents and apps), and for personal data `Calendar`, `Reminders` and `Contacts`, each with `(read)` or `(write)`, `Schedule` with `(read)` or `(write)` for running the program itself later, `Overlay` for drawing on top of the screen, `Pick` for the system's file dialogs (with `Fs(read, picked)` reaching only what was picked), `Speech` for speaking and transcribing on the device, `Microphone` for recording (a function with both `Model` and `Microphone` may send what it hears to a model, as `realtime_listen` does, and its review card says so), `Location` and `Photos` for where the device is and the person's photos (read only), `Presence` for asking the person to prove they are there (the system's fingerprint, face or password check), and `Screen` and `Control` for seeing the screen and driving the mouse and keyboard, each optionally scoped to named apps (`Control("Notes")`).

`Net` can be limited to hosts (`Net("api.x.com")`, `Net("api.x.com/v1")`) and to reading: `Net(read)` and `Net(read, "api.x.com")` allow GET and HEAD only. `Net(write, ...)` may send too, the same as plain `Net` or `Net("host")`, so a `Net(read)` function can be called from a `Net` one but not the other way round. Sending from a `Net(read)` function is E0596: `http_post`, sockets, servers, `http_request` with a literal method other than GET or HEAD, or a call to a function that declares `Net(write)`. A method computed at run time is checked then, and refused (exit 101) the same way as a host outside the list.

An app's page (`vowc --app`) is not a function, so what it may reach is declared once, at the top level of the entry file: `page uses Net("api.openai.com"), Microphone;`. `Net` names exactly one host (optionally with a path), reached over https and wss only; it becomes the page's Content Security Policy `connect-src` and every other host stays blocked. `Microphone`, `Camera` and `Screen` let the page's `getUserMedia` and `getDisplayMedia` have those, for the app's own page only. `WebRTC` lets the page make calls to any address; it is not an effect a function can have (E0201), it does not combine with a sealed frame, which then answers 403, and the review card says the media can go anywhere. A page that does not declare `WebRTC` has none, with a host or without: a call's media goes to whatever addresses its offer and answer name, which no Content Security Policy covers, so `connect-src` could not hold it to the host. Each shell turns WebRTC off in the engine for every frame of the page (WebKit's PeerConnectionEnabled on macOS and iOS, where the app refuses to open if the switch is missing; WebKitGTK's enable-webrtc on Linux). WebView2's Chromium cannot remove `RTCPeerConnection`. On Windows the page's script replaces it in every frame (WebView2 runs it in each, empty iframes included), and underneath a call is left no address to reach: UDP off for WebRTC and every TCP connection through a proxy at 127.0.0.1:1 that answers nothing, the declared host alone going direct. The tests reach no frame without the script, so that second layer is a backstop they do not exercise. The page's own `RTCPeerConnection` throws `NotSupportedError` saying to use a WebSocket to the host. The CSP adds `frame-src 'none'` and `child-src 'none'`, and other realms (an empty, `srcdoc`, sandboxed or `javascript:` iframe, a worker) inherit it. Plain `Net`, a second host, wildcards, addresses, `localhost`, ports, `Net(read, ...)`, other effects and a second `page` line are E0598; a `page` line must fit `vow.policy` (E0560) and is E0550 in a `--web` build. Review cards show it as a `page` line. A second page, `page "call.html" uses Microphone, Camera, Screen, WebRTC calls offer;` (`calls` and `uses` are both optional, `uses` first), names a file in `ui/` that the app's own page opens unseen with `vowPage("call.html")` and exchanges text with; the second page's end is `vowMain`. It runs in a web view of its own with its own policy, devices, storage and functions: it may call only the `pub fn`s listed after `calls`, and what it is given does not reach the app's own page, whose sealed frame stays and which has no WebRTC unless its own line says so. It may not use `Secret`. `vow.policy` may allow an effect to it alone with `in "ui/call.html"`. It ends when either page closes it or the page that opened it reloads or goes. macOS only for now; elsewhere it closes at once with 1006 and the reason. `ws_to_page(ws)` (`uses Net, Ui`) gives the page a WebSocket the program opened, used there as `vowSocket(number)`: the connection is held to the function's `Net` host, any `secret()` in its headers stays in the program, and a sealed frame cannot reach it.

A function's `uses` set must include every effect of every function it calls, built-ins included (§10). A function with no `uses` clause is **pure**: it has no effects, and the same inputs always give the same output. `main` has every effect implicitly. If an effect is missing, the compiler reports E0501 with the fix `add "uses X" to fn f`. Declaring an effect the function never uses is warning W0502. There is no effect polymorphism.

### 8.2 `par for`
`par for i in a..b { body }` runs the iterations in any order across all CPU cores. It needs `uses Par`. Inside the body:
- **No calls with effects except Par-free pure code (E0520).** Calling a function that uses `Io`, `Alloc`, `Clock`, `Rand` or `Par` is an error. Nested `par for` is not allowed.
- **Outer scalars and structs are read-only (E0521).** The body gets copies of them.
- **Outer slices may only be written in two forms (E0522):**
  - `xs[i] = ...` or `xs[i] op= ...`, where `i` is exactly the loop variable;
  - through a local view declared in the body as exactly `let row = xs[i * K .. i * K + K];`, where `K` is an integer literal, or a `let` binding or parameter declared outside the loop. `row` is then writable.
- `break`, `continue` and `return` can't leave the body (E0523). `continue` inside an inner loop is fine.

Reductions are written by hand: each iteration writes its partial result to `partial[i]`, and the program sums `partial` afterwards.

## 9. Contracts and examples

### 9.1 `requires` and `ensures`
Both take a `bool` expression over the parameters. `ensures` can also use `result`, the return value; elsewhere `result` is an ordinary name, so `var result = 0;` is fine. `ensures` can also use `old(x)`: the value of `x`, an expression over the parameters, when the call began. It must be a number, bool or text (use `old(xs.len)` for a list); it is saved on entry. `old` anywhere else is E0201. Contract expressions may only call pure functions (E0530).

A contract is a contract in every build, debug and release alike. Each `requires` is checked on entry, in order. Each `ensures` is checked at every `return`, against the value being returned. A failure prints `contract violated: requires #2 of fn mul_av (spectral.vow:12)` to stderr and exits with code 101.

`--release --unchecked` is the one way out: there each `requires` becomes an **optimiser assumption** (`VOW_ASSUME(e)`) and `ensures` clauses and invariants are removed, so breaking a `requires` is undefined behaviour. Use it only for code whose tests reach every contract.

**`ensures at least e`** marks a clause that only bounds the result, on purpose (`ensures at least result >= 0` on a function whose exact answer no formula states). A function that returns a value is *weak* when none of its ensures pins the result down, that is, no clause has an `==` with `result` on one side only and none says `at least`: a wrong body (always the lower bound, say) would keep it. `vowc test` fails on a weak function.

**Every contract must be reached.** `vowc test` counts, for each `requires` and `ensures`, how often it held under examples, scenarios and generated inputs (§9.2), and fails on any clause no test reached. A function using an effect beyond `Alloc`, `Fs`, `Db` and `Io` (what scenarios may use: so `Net`, `Proc`, `Model`, `Clock`, `Rand`, ...) is exempt, since no test is sure to reach it; its review card says `untestable: uses Net`. The counts go to `NAME.tested.json` beside the entry file, with a hash of each source file, and `vowc review` reads them.

### 9.1a Struct invariants
`invariant e` clauses follow a struct's closing `}`. Each is a `bool` over the struct's fields, read by bare name (E0202 if not a bool); like contracts they may call only pure functions (E0530). Every build checks every invariant of a struct value when a struct literal is built, when a function receives one as a parameter, and when a function ends: on its returned value and on every `mut` parameter of that struct type. Inside a function the rule may be broken for a moment. A failure stops the program: `contract violated: invariant #1 of struct Range (file:line), checked at file:line`. Release builds check them too (not under `--release --unchecked`). Values inside lists or maps are checked only when they pass through one of those points. Generic structs cannot have invariants yet.

### 9.2 `example`
`example f(1, 2) == 3` is a test. `vowc test` compiles every example into a test runner, in debug mode with contracts checked. It prints one line per example (`PASS file:line` or `FAIL file:line`) and exits with 1 if any example fails. An example's expression must be a `bool`. It may call functions that use `Alloc`, `Model` and `Rand`; nothing else is allowed (E0540). `vowc test` seeds the randomness (VOW_RANDOM_SEED, 1 unless set), so an example that makes a token or seals text gives the same answer every run; only debug builds read the seed, so a released program always gets the system's randomness. `vowc test` replays model answers from `NAME.cassette` beside the program (VOW_MODEL_CASSETTE, when set, wins), so examples never reach a model; `VOW_MODEL_MODE=record` records them. A failing `left == right` on a union whose variants carry nothing prints the variant that came back: `(got Follow.NewAsk)`. Inside examples `==` and `!=` also compare structs, arrays, lists and slices made of numbers, bools and text: sequences by length and elements, structs field by field, text by content. A struct literal may end an example (`example f() == P { x: 1, }`): a `{` followed by `name :` is never a block. A failing `left == right` example on numbers, bools or text prints what `left` was: `(got 2)`.

**Scenarios.** A top-level `example "title" { ... }` is a test with steps: an ordinary block, run by `vowc test` in its own process like an example, which may also use `check e;` statements. `check` needs a bool (E0202) and works only inside a scenario (E0101 elsewhere; a function named `check` is still fine). A failing check stops the scenario and prints `FAIL file:line  "title": check e`, with `(got ...)` for a `left == right` on numbers, bools or text. Each side of a check is evaluated once. Inside a scenario `==` compares structs and sequences as it does in examples. A scenario may use `Alloc`, `Fs`, `Db`, `Io` and `Rand` (seeded, as for examples), and nothing else (E0540): each runs in a fresh empty folder, removed afterwards, where a path that is absolute or contains `..` stops it; stdin is empty; and what it prints is kept rather than shown, readable with `printed()` (only in scenarios, E0540 elsewhere). Scenarios have no name, cannot be called, and are left out of normal builds and review cards.

### 9.3 Removing bounds checks (`facts.py`)
Every index `xs[i]` and sub-slice `xs[i..j]` is bounds-checked: `(uint64_t)i >= (uint64_t)len` traps, with `__builtin_expect` marking the trap as unlikely. The check is left out when it can be proven unnecessary.

**Length facts.** For each function, put the following into a union-find of equal terms (a term is an immutable name, or `len(xs)` where `xs` is a `let` binding or a non-reassigned parameter):
- `let n = xs.len` gives `n == len(xs)`
- `let xs = make(T, n)`, where `n` is an immutable name, gives `len(xs) == n`
- `requires xs.len == n` or `requires n == xs.len` gives `len(xs) == n`
- `requires xs.len == ys.len` gives `len(xs) == len(ys)`

Also record upper-bound facts: `requires n <= xs.len` or `requires xs.len >= n` gives `n ≤ len(xs)`.

**Elision rule.** Leave out the check on `xs[i]` when all of these hold:
- `xs` is a `let` binding or a non-reassigned parameter;
- `i` is the variable of an enclosing `for i in 0..B` or `par for i in 0..B` (loop variables are immutable);
- `B` is `ys.len` or an immutable name;
- the term for `B` is in the same class as `len(xs)`, or has an upper-bound fact against a term in that class.

`for x in xs` never needs a check. With `--unchecked`, every bounds check is removed. That option is for benchmarking only.

## 10. Built-in functions

| Function | Effect | Meaning |
|---|---|---|
| `make(T, n: i64) -> []T` | Alloc | zeroed arena slice |
| `copy(mut dst: []T, src: []T)` | — | `memmove` of `min(len)` elements |
| `fill(mut dst: []T, v: T)` | — | sets every element |
| `print(x)` | Io | `x`: `str`, `bool` or any integer type; no newline |
| `println(x)` | Io | `print` followed by `\n`; `println()` prints just a newline |
| `print_f64(x: f64, digits: i64)` | Io | like `printf("%.*f")` |
| `eprintln(s: str)` | Io | to stderr, unbuffered |
| `write_bytes(s: []u8)` | Io | raw bytes to stdout |
| `arg_count() -> i64`, `arg_i64(k: i64) -> i64` | Io | command-line arguments; `arg_i64` traps if the argument is missing or invalid |
| `now_ns() -> i64` | Clock | monotonic nanoseconds |
| `rand_u64() -> u64`, `rand_seed(s: u64)` | Rand | xoshiro256**, fixed default seed |
| `sqrt sin cos exp log floor ceil fabs` on `f64` | — | `__builtin_*` |
| `min(a, b)`, `max(a, b)`, `abs(a)` | — | any numeric type, both arguments the same type |
| `fma(a, b, c: f64) -> f64` | — | fused multiply-add |
| `panic(s: str)` | — | prints the message and exits with 101; allowed anywhere |

Built-ins are the only overloaded functions. stdout goes through a 64 KiB buffer in the runtime. It is flushed when the buffer fills, at exit, and on `panic`.

## 11. C code generation

### 11.1 File layout (in this order)
1. `#include "vow_rt.h"` (the driver passes `-I runtime/`)
2. Typedefs: slice and array types for every element type used, then structs and unions, in dependency order (topological sort by value containment)
3. Prototypes of every function
4. Constants, as `#define v_NAME ((T)(expr))`, so that constants can refer to other constants
5. Function definitions, in source order
6. `int main(int argc, char **argv)`: sets up the runtime and the arena, calls `v_main`, flushes stdout, returns 0

### 11.2 Naming
- User functions, globals and locals: `v_<name>`.
- Struct types: `S_<name>`. Union types: `U_<name>`.
- Slice types: `VS_<m>`. Array types: `VA_<N>_<m>`. Here `<m>` is the mangled element type: `f64`, `u8`, `S_Point`, `VS_f64`, …
- Temporaries: `t_<k>`, numbered per function.
- A slice parameter `xs` becomes the C parameters `v_xs_ptr` and `v_xs_len`. In the body, refer to it as `(VS_T){v_xs_ptr, v_xs_len}` when it is used as a whole value, and as `v_xs_ptr[...]` / `v_xs_len` when it is indexed or its length is read.

### 11.3 Unions
```c
typedef struct { uint32_t tag; union { struct { double f0; } Circle; struct { double f0, f1; } Rect; } u; } U_Shape;
```
Tags count from 0 in declaration order. `match` becomes a `switch (x.tag)`, where each arm binds its payload with `const T v_name = x.u.Variant.fK;`. A match must cover every variant or contain `_` (E0601).

A variant may have a note, text in single quotes after it (`Sad 'down or upset'`), which `classify` gives the
model. Single quotes around one byte are still a `u8` literal; around more, outside a union, E0005.

**Classification.** `classify(U, text, d)` and `classify_p(U, text, d)` take a union `U` with at least two
variants that carry nothing (E0202), the text, and a variant of `U` given when the call fails (E0203 for the
wrong number of arguments). `classify` gives `U`; `classify_p` gives the library struct `Classified[U]`
`{ label: U, p: f64 }`. Both use `Model`. The examples of a function that calls `classify` directly, uses
nothing but `Alloc` and `Model`, and whose examples read `f(...) == U.Variant` become worked examples: once per
run, each example's call is made with classification switched to noting the text it would send; that text and
the variant go with every request except the one for that same text.

### 11.4 Statements
- `for i in a..b`: `for (T v_i = a, t_k = b; v_i < t_k; v_i++)`. The end is evaluated once. Both bounds must be the same integer type.
- `for x in xs`: an index loop with `const T v_x = base.ptr[t_k];`.
- Compound assignment on integers in a debug build: `VOW_ADD_T(a, b)` etc. These macros use `__builtin_*_overflow`.
- `arena { }`: `{ VowMark t_k = vow_arena_mark(arena); ... vow_arena_reset(arena, t_k); }`, plus a reset before any early exit (§6.3).

### 11.5 `par for` lowering
Lift the body into a static function. Pass the captured state in a context struct.
```c
typedef struct { int64_t lo, hi, nchunks; /* one field per captured outer local: slices as _ptr/_len */ } P_f_k;
static void p_f_k(void *vc, size_t chunk) {
  P_f_k *c = (P_f_k *)vc; int64_t a, b; vow_split(c->lo, c->hi, c->nchunks, (int64_t)chunk, &a, &b);
  /* re-declare captures as locals with the same C names and restrict where they were restrict */
  for (int64_t v_i = a; v_i < b; v_i++) { /* body */ }
}
/* at the loop site: */
{ P_f_k t_c = { lo, hi, vow_nchunks(lo, hi), /* captures */ }; vow_par_run(&t_c, (size_t)t_c.nchunks, p_f_k); }
```
- `vow_nchunks` returns `min(hi - lo, 4 * cpu_count)`, with a minimum of 1.
- On macOS, `vow_par_run` calls `dispatch_apply_f` on the `QOS_CLASS_USER_INITIATED` global queue. On other systems it uses a pthread pool.

### 11.6 Compiler flags (in `driver.py`)
- Compiler: `$VOW_CC`, otherwise `clang`, otherwise `cc`.
- Always: `-std=gnu11 -fwrapv -fno-math-errno -Wno-unused -I runtime`, plus `-ffp-contract=off` unless `--fast-math` is given. Without that flag, clang and gcc fuse `a*b + c` into FMA instructions, and the results stop matching strict IEEE or Rust.
- Debug: `-O1 -g -DVOW_DEBUG=1`.
- Release (`--release`): `-O3 -mcpu=native -DNDEBUG`.
- `--fast-math` adds `-ffast-math`. `--unchecked` adds `-DVOW_UNCHECKED=1`.
- Link with `-lm`. Add `-lpthread` on systems other than macOS.

### 11.7 Runtime (`runtime/vow_rt.h`)
A header-only runtime with every function `static`. It provides:
- `VowArena`, `vow_arena_new`, `vow_arena_alloc`, `vow_arena_mark`, `vow_arena_reset`
- the stdout buffer: `vow_out_bytes`, `vow_out_i64`, `vow_out_u64`, `vow_out_f64`, `vow_flush`
- `vow_panic(msg, file, line)`, `vow_bounds_fail`, `vow_contract_fail`
- the overflow macros
- `VOW_ASSUME(e)`: `__builtin_assume` on clang, otherwise `if (!(e)) __builtin_unreachable()`
- `VOW_CHECK_BOUNDS(i, len, line)`, which does nothing when `VOW_UNCHECKED` is set
- `vow_now_ns`: `clock_gettime_nsec_np(CLOCK_UPTIME_RAW)` on macOS, `clock_gettime(CLOCK_MONOTONIC)` elsewhere
- xoshiro256**
- `vow_split`, `vow_nchunks`, `vow_par_run`, `vow_cpu_count`

## 12. Diagnostics

`vowc` writes diagnostics to stderr as **JSON lines**. Agents read them directly.
```json
{"severity":"error","code":"E0501","file":"refund.vow","line":7,"col":5,"msg":"fn refund calls print, which uses Io, but refund does not declare Io","fix":{"kind":"add_clause","fn":"refund","text":"uses Io"}}
```
`--pretty` prints `file:line:col: error[E0501]: msg` instead.

The `fix` field is present whenever there is a mechanical fix. Fix kinds:
- `add_clause`
- `insert_text` (with `line`, `col`, `text`)
- `rename`
- `change_binding` (`let`→`var`)

| Code | Meaning |
|---|---|
| E0001–E0099 | Lexical (bad character, unterminated string, bad literal) |
| E0100–E0199 | Syntax: E0101 unexpected token, E0102 chained comparison |
| E0200–E0299 | Names and types: E0201 unknown name, E0202 type mismatch, E0203 wrong argument count, E0204 not callable, E0205 unknown field, E0206 duplicate definition, E0207 missing return, E0230 recursive struct |
| E0300–E0399 | Mutability: E0301 assign to `let`, E0310 write through read-only slice |
| E0400–E0499 | Memory: E0420 slice escapes arena block |
| E0500–E0599 | Effects, par and contracts: E0501, W0502, E0520–E0523, E0530, E0540, E0596 |
| E0600–E0699 | Match: E0601 non-exhaustive, E0602 unknown variant, E0603 wrong payload count |
| E0700–E0799 | Aliasing: E0701 |

## 13. Command line

```
vowc check  FILES... [--pretty]                      # diagnostics only, no C
vowc build  FILES... -o OUT [--release] [--unchecked] [--fast-math] [--emit-c PATH]
vowc run    FILES... [--release] -- ARGS...          # build to a temp file and run
vowc test   FILES...                                 # run every example clause
vowc manifest FILES...                               # JSON header of every function
```

`vowc manifest` prints, for each function: its name, parameters with types and `mut`, return type, `uses`, `requires`, `ensures` and `example` source text, whether it is pure, and file and line. This is the **review surface**: an orchestrating agent or a person can grant or refuse a generated module by reading the manifest alone.

Exit codes: 0 means success, 1 means a compile error or a failed test, and 101 means a runtime trap.

## 14. Milestones

Do these in order. A milestone is done only when its tests pass, and the tests of every earlier milestone still pass.

| M | Scope | Acceptance |
|---|---|---|
| 1 | Lexer, parser, AST pretty-printer | `tests/parse/*.vow` round-trip: parse → print → parse gives an equal AST |
| 2 | Names, types, scalars, functions, `if`/`while`/`for`, printing | `tests/ok/fib.vow` and `tests/ok/primes.vow` produce their `.out` files |
| 3 | Structs, arrays, slices, `make`, bounds checks, `Alloc` | `bench/nbody.vow` output matches the reference |
| 4 | Unions, `match`, `arena` blocks, escape rule | `bench/binary_trees.vow` output matches |
| 5 | Effects, contracts, examples, `vowc test`, `vowc manifest` | every `tests/err/*.vow` reports the code on its first line (`// expect E0501`) |
| 6 | Aliasing rule, `restrict`, length facts and bounds-check removal | `--emit-c` of `bench/spectral.vow` contains no `VOW_CHECK_BOUNDS` inside `mul_av` |
| 7 | `par for` | `bench/spectral.vow` and `bench/mandelbrot.vow` match, and run faster than with one thread |
| 8 | Benchmark harness | `bench/run.sh` prints the table in §15 |

Test layout:
- `tests/ok/NAME.vow` with expected output `NAME.out`
- `tests/err/NAME.vow`, whose first line is `// expect CODE`
- `tests/run.py` runs everything and prints a pass/fail summary

## 15. Benchmarks against Rust

| Program | Argument | What it stresses |
|---|---|---|
| `nbody` | 50,000,000 | float maths, structs in arrays |
| `spectral` | 5,500 | nested loops, `par for`, bounds-check removal |
| `mandelbrot` | 16,000 | `par for`, bit manipulation, output |
| `fannkuch` | 12 | small arrays, integer work |
| `binary_trees` | 21 | allocation: arena and indices against `Box` |
| `collections` | 0 | lists, maps and sort against Rust's standard library |

**Rust baselines** live in `bench/rust/`. They use the same algorithm and idiomatic safe Rust, with `Box` for trees and `std::thread` for parallel loops (single files, no crates). Build them with `opt-level=3`, `lto="fat"`, `codegen-units=1`, `panic="abort"` and `RUSTFLAGS="-C target-cpu=native"`.

**Measuring:** `sh bench/run.sh` builds both, checks the outputs match byte for byte, and prints the best of three wall-clock runs with the machine, compiler versions and flags. Vow is built with `--release` only, never `--unchecked`.

**Pass criteria (M8):**
- every program is within 1.05× of Rust;
- the geometric mean is no more than 1.00×;
- `binary_trees` is no more than 0.70×.

## 16. Where the speed comes from

Clang and rustc share the LLVM optimiser, so on plain numeric loops you should expect parity, not a win. Where Vow is faster, it is because of what it leaves out and what it can prove:

1. **Arena allocation.** Allocation is a bump of a pointer. Resetting an `arena` block frees millions of nodes with one store. There is no `malloc`, `free` or `Drop` code.
2. **The whole program is one translation unit.** Clang sees every call and can inline across "modules" without needing LTO.
3. **Contracts can be assumptions.** Under `--release --unchecked`, a `requires` that tests have reached becomes an optimiser fact, which removes checks and enables vectorisation. Plain release builds check contracts instead.
4. **Provable bounds checks are removed** (§9.3). The remaining checks are a single unsigned compare.
5. **`restrict` everywhere** (§7), as with Rust's `noalias`, plus `restrict` on read-only slices.
6. **Cheap I/O.** One buffered writer, with no locking and no formatting machinery.
7. **Native parallelism.** `libdispatch` on macOS uses the system's own thread pool and quality-of-service scheduling, with no runtime to start.

## 17. Worked example: spectral norm

```vow
fn eval_a(i: i64, j: i64) -> f64 {
    let ij = i + j;
    return 1.0 / ((ij * (ij + 1) / 2 + i + 1) as f64);
}

fn mul_av(v: []f64, mut out: []f64)
  uses Par
  requires v.len == out.len
{
    let n = v.len;
    par for i in 0..n {
        var sum = 0.0;
        for j in 0..n { sum += eval_a(i, j) * v[j]; }
        out[i] = sum;
    }
}
```

Expected shape of the C for `mul_av` in a release build:
- the facts are `n == len(v)` and `len(v) == len(out)`, so `v[j]` and `out[i]` need no checks;
- `VOW_ASSUME(v_v_len == v_out_len);`
- the body is lifted into `p_mul_av_0`;
- the parameters are `(const double *restrict v_v_ptr, int64_t v_v_len, double *restrict v_out_ptr, int64_t v_out_len)`.

## 18. Rules for the implementer

1. Build the milestones in order. Don't start the next one until the current tests pass.
2. Keep the stage boundaries in §2. No stage reaches back into an earlier one.
3. Where this document is ambiguous, pick the simpler reading and record it in `DECISIONS.md`.
4. Don't add features, syntax or built-ins. Don't optimise the compiler itself; optimise the C it emits.
5. Emit readable, indented C, and use `--emit-c` to debug.
6. Every error needs an error-test file. Every feature needs an ok-test file.
7. Never ignore a clang warning in generated C. Fix the generator instead.

## 19. Out of scope for v0.1

These are left out of v0.1:
- generics, closures, traits and interfaces (generics arrived later; function values in §21, closures stay out)
- modules and imports (the files on the command line share one namespace)
- Unicode-aware strings
- pointers and a heap beyond the arena
- SIMD types (clang's auto-vectoriser plus `restrict` covers the benchmarks)
- A budget for `uses Model` calls, and examples graded against a held-out set


---

## 20. v0.2 additions: C libraries, text, lists, maps

Everything in this section is implemented and covered by `tests/`. The v0.1 rules above still apply unchanged.

### 20.1 Calling C

```
link "sqlite3";                 // passed to the C compiler as -lsqlite3
link framework "Cocoa";         // macOS only: -framework Cocoa
import "util.vow";              // path relative to the importing file; each file is read once

extern fn strlen(s: ptr) -> u64;          // declaration only, no body, no contracts
fn main() uses Io, Ffi { ... }
```

- `extern fn` declares a C function with that exact C name. Parameter and return types must be primitives, `ptr` or `str`. A `str` argument is passed as a pointer to its bytes. Use `cstr(s)` when C needs a NUL-terminated string.
- Calling an `extern fn` needs the `Ffi` effect.
- `ptr` is an opaque C pointer. Use `null_ptr()` and `is_null(p)`. Convert C strings with `from_cstr(p) -> str`, which copies the string into the arena and so needs `Alloc`.

### 20.2 Text

- `str` values can be compared with `==` and `!=` anywhere.
- An f-string such as `f"total {n}, mean {m:.2}"` interpolates any primitive or `str`, and `{x:.N}` gives N decimal places. Expressions inside the braces may contain quoted strings: `f"{join(xs, ",")}"`. It needs `Alloc`.
- Text functions, all usable in method form (`s.trim()`): `concat contains find starts_with ends_with trim to_upper to_lower replace repeat compare parse_i64 parse_f64 is_i64 byte_str is_digit is_alpha is_space split lines words join`.
- `parse_i64` and `parse_f64` stop the program on bad input. Check with `is_i64` first.

### 20.3 Lists: `List[T]`

- Create a list with `list(T)` or `list_of(slice)`.
- Methods: `push pop last insert remove_at clear extend sort to_slice`, plus `xs.len`, `xs[i]`, `xs[i] = v` and `for x in xs`.
- The list's handle lives in the arena, and its storage is a separate heap block that grows by doubling and is freed when the arena is reset.
- Changing a list requires it to be a `var` or a `mut` parameter (E0310). Lists may not be changed inside `par for` (E0521). A list made inside an `arena { }` block may not escape it (E0420).
- `to_slice` returns a view that is valid only until the next push. Prefer indexing the list directly.
- `sort` works on numbers and `str`. Large integer lists (2,048 or more items) use a radix sort; everything else uses a typed introsort.

### 20.4 Maps: `Map[K, V]`

- Create a map with `map(K, V)`. `K` is `i64` or `str` (or a named type over one); `V` is any type.
- Methods: `set get get_or has remove clear keys values`, plus `m.len` and `for k in m`, which visits keys in insertion order.
- `get` on a missing key stops the program and tells the reader to use `has` or `get_or`.
- The map uses open addressing over an insertion-ordered entry array, and remembers the last key it found. `m.set(k, m.get_or(k, 0) + 1)` therefore costs one hash lookup, not two.
- Mutability, `par for` and arena rules are the same as for lists.

### 20.5 Wrap-around arithmetic

Overflow on `+ - *` stops the program in debug builds. Use `wrap_add`, `wrap_sub` and `wrap_mul` when wrap-around is intended, for example in hashes or random number generators. In debug builds, the overflow message names these functions.

### 20.6 New effects

`Fs Net Proc Ffi Ui` are reserved alongside `Io Alloc Clock Rand Par`. Only `Ffi` is in use so far. The others arrive with the system library in step 2.

### 20.7 Version control

The `vow/` folder is a git repository. Save work with `sh tools/checkpoint.sh "message"`. It runs every test and commits only if all of them pass.

## 21. Function values (v0.21)

A named function can be passed, stored and called later. There are no anonymous functions and no closures: every function value is a function with a name, a header and a review card.

```
type Check = fn(str) -> bool;                     // a function type, named
struct Route { path: str, handle: fn(str) -> str uses Db(read), }

fn apply(f: fn(i64) -> i64, x: i64) -> i64 { return f(x); }
apply(double, 3);                                 // double is any fn(i64) -> i64 that does no more than the type allows
items.sort_by(cheaper);                           // cheaper: fn(Item, Item) -> bool
```

**Type.** `fn(T1, T2) -> R uses E1, E2` lists parameter types (no names, no `mut`), the result (none for no result) and the effects. In a function's own result type, `uses` belongs to that function, so return a function type that has effects through a named type (`type Handler = fn(str) -> str uses Db;`). `type N = fn(...)` names a function type; unlike other named types it is not distinct, only a short name.

**Values.** A function's name without `()` is a value of its type. `main`, generic functions, `extern` functions, functions with `mut` parameters and library functions cannot be values (E0204); write a plain `fn` that calls them.

**Effects are part of the type.** A function fits a function type when its parameters and result are the same and every effect it declares is allowed by the type (`Fs(read)` fits a type that says `Fs`; a pure function fits any). A mismatch is E0202 and names the extra effect. Calling a value needs the caller to declare the type's effects (E0501), as a direct call would, so a header still says everything the body can do. There is no effect polymorphism: a function that takes `f: fn(...) uses Net` must itself declare `Net`.

**Allocation.** `Alloc` is not part of function types: any function value may allocate, so calling one allocates. Contracts (E0530) and `par for` bodies (E0520) therefore cannot call function values; call the named function there.

**No null.** Function values come only from functions, so one is never missing. They have no zero value, so `make` cannot create a slice of anything that holds one (E0202); build a list with `push`. They are not comparable with `==`, cannot be shown in f-strings, have no JSON form, and cannot be map keys or MCP tool parameters.

**Memory.** A function value holds no data, so it may be stored anywhere, including in collections that outlive an `arena` block.

**Library.** On a `List[T]`: `xs.sort_by(less)` sorts in place, stable, where `less: fn(T, T) -> bool` says whether the first comes first; `xs.filter(keep) -> List[T]`; `xs.map(f) -> List[R]` for `f: fn(T) -> R`; `xs.any(test) -> bool` and `xs.all(test) -> bool` (false and true on an empty list). Each call has the effects of the function passed in.

**C.** Every function value has one calling shape: `R (*)(VowArena *, T1, T2)`, slices passed whole. Each function used as a value gets a small adapter `vt_NAME` that calls the real function, so direct calls stay as fast as before.
