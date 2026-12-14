# madge

Finds circular imports in a TypeScript project. A rewrite of `madge --circular` that gives the
same answers, 16 to 24 times faster.

```
vowc build main.vow -o madge --release
./madge --circular src/main.tsx                     # cycles, one per line; exit 1 if any
./madge --circular -x 'dist|generated' src/main.tsx # leave out paths containing either
./madge --json src/main.tsx                         # the whole import graph, as madge prints it
./madge --warning --circular src/main.tsx           # also list imports that lead nowhere
```

Output is madge's, line for line (less the timing madge puts in the first line):

```
Processed 4934 files (5 warnings)

1) ../../../packages/shared/dist/index.d.ts > ../../../packages/shared/dist/agents-v2.d.ts
2) router/pageLoaders.ts > components/automations/AutomationsPage.tsx > ...
```

## It can only read files and print

`vowc review` prints what each function may do, checked by the compiler:

```
$ vowc review main.vow deps.vow scan.vow resolve.vow graph.vow paths.vow | grep -v pure
build(entry, root) -> Graph | reads files | deps.vow:44
report(o, root) -> i64 | reads files; terminal input and output | main.vow:55
main() | reads files; terminal input and output | main.vow:86
resolve_ts(spec, file, root) -> str | reads files | resolve.vow:331
...
```

madge pulls in about 130 npm packages to do this; any of them could write files or call the
network. Here nothing can: the import scanner (`scan.vow`), the cycle search (`graph.vow`) and
the path helpers (`paths.vow`) are pure, and only the resolver and `deps.vow` read the file system.

## Like for like

madge hands each import to TypeScript's own resolver with no tsconfig, which means TypeScript
5.9's "node10" rules: `.ts`, `.tsx`, `.d.ts`, folders with `package.json` `types` or `main`,
`index` files, then the same for `.js`; bare names through `node_modules` (symlinks followed)
and `@types`, `typesVersions` included; and when all of that fails, the first path it tried
ending in `.d.ts` whose file without the `.d.ts` exists, which is how `import "./a.css"` and
`import data from "./x.json"` end up in the graph. Imports are counted the way
detective-typescript counts them: `import type` and `import("x")` yes, `require()` no. CSS
`@import`s are followed too. `resolve.vow` follows the same steps in the same order.

Checked on Odokai's monorepo, the two targets in `scripts/check-circular-deps.ts`, with madge 8.0:

| Target | Files | Imports | `--json` graph | `--circular --warning` output | Exit code |
|---|---|---|---|---|---|
| frontend (`-x 'router/pageLoaders\|packages/shared/dist'`) | 4,775 | 16,264 | byte-identical | identical | same |
| backend (`-x packages/shared/dist`) | 5,869 | 20,372 | byte-identical | identical | same |
| frontend, no `-x` | 4,934 | | | identical, 5 cycles in the same order | same |
| backend, no `-x` | 6,027 | | | identical, 4 cycles in the same order | same |

The scenarios in `main.vow` build small projects (folders, index files, package.json, @types,
CSS, JSON, JSX) and check the graph and cycles. `vowc test main.vow` runs all 99 examples.

## Speed

Same targets, an M3 Max with 14 cores, files cached, best of several runs:

| | Wall time | CPU time |
|---|---|---|
| madge 8.0 (Node 22), frontend | 5.16 s | 8.87 s |
| **madge in Vow** (1 core), frontend | **0.32 s** | **0.31 s** |
| madge 8.0 (Node 22), backend | 7.78 s | 12.15 s |
| **madge in Vow** (1 core), backend | **0.33 s** | **0.32 s** |

madge parses every file into a syntax tree and asks TypeScript to resolve each import from
scratch. This scans the text once for the few places an import can be, and remembers how a
name resolved from a folder, since every file in that folder gets the same answer.

## Using it in Odokai

`scripts/check-circular-deps.ts` runs `bunx madge --circular --extensions ts,tsx -x ... ENTRY`
for each target and reads the numbered lines. This takes the same arguments and prints the
same lines, so swapping the command for the built binary is the whole change, and the check
in CI goes from about 14 s to under a second.

## What it doesn't do

It covers what Odokai's check uses. Not covered: a folder as the entry (madge walks it), a
`--ts-config` or webpack config, following `.js`, `.vue` or Sass files, `#imports`, and
`typesVersions` ranges other than `*` and `>=`. `-x` is read as plain-text alternatives
(`a|b`), not a full regular expression. `node_modules` folders above the starting folder are
not searched.
