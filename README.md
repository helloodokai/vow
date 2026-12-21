# Vow

A small, fast language for AI agents to write and people to review.

Every function says, in its header, what it may touch, what it promises and how it behaves.
The agent writes the body. You read the header.

```
fn total(prices: []i64) -> i64
  requires prices.len > 0
  ensures at least result >= 0
  example total([3, 4]) == 7
{
    var t = 0;
    for p in prices { t += p; }
    return t;
}
```

Vow compiles to a native program through C. It runs on Macs, Windows and Linux servers, and the same
program runs in a browser as WebAssembly.

## Install

Download `vow.zip` from the latest release (one zip for every platform). On a Mac: unzip it, open Terminal in the `vow` folder and run `./install.sh`.

On Linux: install a C compiler, Python 3 and SQLite headers
(`sudo apt install build-essential python3 libsqlite3-dev`), then run `sh install.sh`.

On Windows: install Python 3 and MSYS2 (msys2.org), then in the MSYS2 UCRT64 shell run
`pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-sqlite3`. In PowerShell, in the `vow`
folder, run `powershell -ExecutionPolicy Bypass -File install.ps1`. Programs build to standalone
`.exe` files.

## Your first program

```
vowc new hello
cd hello
vowc run main.vow -- you
```

In the browser:

```
vowc new hello --web
cd hello
vowc run main.vow --web
```

The page opens; drop a folder on it and the program counts its lines, without the files leaving
your machine. The first time, `--web` needs the WebAssembly linker: `brew install lld` on a Mac,
`sudo apt install lld` on Linux.

As an app (macOS, Windows, Linux, and iPhone with `--target ios`):

```
vowc new hello --app
cd hello
vowc run main.vow --app
```

A native window opens around the page in `ui/`, which calls the program's `pub` functions directly.
`vowc run main.vow --app --target ios` opens the same app in the iOS Simulator.
`examples/camera_app` shows a live camera preview, and `examples/prism` a page of ideas that a local model grows, combines and rereads through a lens you drag.

## Use it with an agent

`vowc new` puts an `AGENTS.md` in the folder with everything a coding agent needs.
Open the folder in your agent and ask for what you want: "a command-line tool that ..."
or "a small web app on localhost that ...".

## The four commands

```
vowc check main.vow    find mistakes (most come with a fix)
vowc fix main.vow      apply those fixes
vowc test main.vow     run every example and test
vowc run main.vow      build and run
```

`vowc build main.vow -o app --release` makes a fast binary. `vowc doc WORD` looks up any
library function. `vowc review main.vow` gives one plain-English line per function.

## What it guarantees

Effects are checked when compiling, and their folder, host and table limits again while running.
Contracts are checked while running, in every build except `--release --unchecked`, and `vowc test`
fails on any no test reached and warns on each small change to a body that no test notices. Nothing is
proven. Other programs (`Proc`) and C code (`Ffi`) can do anything you can unless a `vow.policy`
sandbox holds them, and the review card says which. The full list, escape hatches included:
[What Vow guarantees, and what it doesn't](https://helloodokai.github.io/vow/guarantees.html).

## Learn more

- [Website](https://helloodokai.github.io/vow/): a guided tour
- [AGENTS.md](AGENTS.md): the whole language on one page
- [What Vow guarantees](docs/guarantees.html), and what it doesn't
- [examples/](examples): working programs to copy
- [The spec](vow-language-spec.md) and the [changelog](CHANGELOG.md)
- [kin](https://github.com/helloodokai/kin): an open-source Mac assistant built on Vow, which writes its own skills in it
- [bench/](bench): speed against Rust, reproduced by `sh bench/run.sh`: on par on numeric code, about 8 times faster on allocation, 1.5 times slower on collections

Run the tests with `python3 tests/run.py`.

## Support Vow

Vow is free and open source. If it's useful to you, you can [sponsor it on GitHub](https://github.com/sponsors/helloodokai) or [tip on Ko-fi](https://ko-fi.com/helloodokai).
