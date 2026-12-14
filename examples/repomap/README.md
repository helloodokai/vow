# repomap

Drop a TypeScript project folder on the page and see its whole architecture: every file is a dot,
folders are clusters, bigger files are bigger dots, import cycles glow red. Click a file to see
what it imports and what imports it; click a cycle to fly to it.

```
vowc run examples/repomap/main.vow --web
```

![repomap on a 7,000 file frontend](screenshot.png)

The analysis is the [madge](../madge) code (scanner, resolver, cycle search), unchanged, compiled
to WebAssembly. It runs in the page: files are read by the browser and never leave the machine.

On a 6,937 file React frontend (20,140 imports, 4 cycles) the analysis takes 0.3 s in the browser.

## It can only read files and print

The page shows the analyser's review card, as the compiler checked it. The same card on the
command line:

```
$ vowc review examples/repomap/main.vow | grep -v pure
code_files(dir, out) | reads files | examples/repomap/main.vow:44
repo_graph(base, root) -> str | reads files | examples/repomap/main.vow:86
main() | reads files; terminal input and output | examples/repomap/main.vow:100
...
```

76 functions: 54 pure, 22 read files, none write files, use the network, run programs or touch a
database. The page's security policy blocks every other host as well.

## Without a browser

The same program runs natively and prints the graph as JSON:

```
vowc run examples/repomap/main.vow -- path/to/project
```

`{"files":[{"path","lines","imports":[...]}],"cycles":[[...]]}`, imports and cycles as indexes
into `files`.
