# viewer

Browse a folder of Vow code in the browser: every `.vow` file highlighted, with line numbers,
and each function's review card beside it. A card says what the function may do, what it
requires and ensures, and how many examples prove it. Click a card to jump to its code.

```
vowc build main.vow -o viewer --release
./viewer ../madge          # then open http://127.0.0.1:8095
./viewer . 9000            # any folder, any port
```

The front page lists the files, each with a one-line summary such as
`8 functions, 3 pure; together they may do: reads files; terminal input and output`.

The cards are read from the function headers, so the viewer needs no compiler. On every
example in this repo they match `vowc review` exactly (181 functions), apart from `main`:
review shows what an undeclared `main` actually does, which only the compiler knows.

## It can only read files and serve this machine

```
$ vowc review main.vow page.vow cards.vow highlight.vow | grep -v pure
vow_files(dir) -> List[str] | reads files | main.vow:13
respond(dir, files, path) -> Reply | reads files | main.vow:39
main() | reads files; terminal input and output; network only to 127.0.0.1 | main.vow:54
```

Everything else, the highlighter, the card parser and the HTML, is pure. `main` declares
`uses Net("127.0.0.1")`, and the runtime holds `tcp_listen` to that, so the port is bound to
127.0.0.1 and nobody else on the network can reach it. It only reads files it found itself:
`/f/../anything` is a 404, because a path is served only if it's in the folder listing.

## Files

- `highlight.vow`: Vow source to HTML spans. `tools/highlight.vow` uses it too.
- `cards.vow`: review cards from source text.
- `page.vow`: the two pages.
- `main.vow`: the folder walk, routing and the server loop.
