# keyscan

Finds leaked API keys, tokens and private keys in a folder before you push it.

```
vowc build main.vow -o keyscan --release
./keyscan                    # scan the current folder
./keyscan src config         # or some folders
./keyscan --json .           # one JSON object per finding, for CI
```

It prints one line per finding and exits 1 if there were any:

```
app/config/deploy.yml:2:8  github-token  ghp_01… (40 chars)
settings.py:2:16  generic-secret  q8Fz2L… (16 chars)
keyscan: 2 finding(s) in 2 of 312 file(s)
```

Secrets are never printed whole. Add `keyscan:allow` to a line to accept it.

## It cannot send your secrets anywhere

You point a secret scanner at your most sensitive files, so you should be able to check
what it does with them. In Vow every function says what it may touch, and the compiler
holds it to that. `vowc review` prints those headers in plain English:

```
$ vowc review main.vow rules.vow | grep -v "| pure"
walk(path, files) | reads files | main.vow:23
scan(roots, json) -> i64 | reads files; terminal input and output | main.vow:99
main() | reads files; terminal input and output | main.vow:148
...
```

No function uses the network or runs another program. That is checked, not promised.

## What it finds

AWS access keys, GitHub tokens, Stripe live keys, Slack tokens, Anthropic and OpenAI keys,
Google API keys, private key files, and any variable named like a secret (`password`,
`token`, `api_key`, `client_secret`...) that is assigned a long, random-looking quoted string.
Placeholders such as `${API_KEY}` or `your-key-here` are ignored. It skips `.git`,
`node_modules` and binary files.

Every detector is a pure function in `rules.vow`, with worked examples, and `main.vow` has
scenarios that build folders of files and check what is reported. `vowc test main.vow` runs
all 35.

## Speed and accuracy

76,093 files, 2.7 GB (copies of the macOS SDK and Python's standard library), an M3 Max with 14
cores, files cached (keyscan and gitleaks best of several runs, detect-secrets one run):

| | Wall time | CPU time | Findings | Real secrets |
|---|---|---|---|---|
| **keyscan** (Vow, 1 core) | **16.5 s** | **7 s** | 17 | 17 |
| gitleaks 8.30 (Go, 14 cores) | 224 s | 2,460 s | 40 | 16 |
| detect-secrets 1.5 (Python, 14 cores) | 1,061 s | 12,270 s | 568 | 15 files |

keyscan is 13 times faster than gitleaks and 64 times faster than detect-secrets, on one core
against their fourteen. The real secrets are the private keys Python ships as test certificates:
all three find them (keyscan also reports a test file's key header followed by "Bad Key", where
gitleaks checks the body; detect-secrets reports one per file). Everything else the other two
report is noise: C headers, man pages, hex constants and test data.

gitleaks and detect-secrets check more formats and do entropy analysis, so this is not the same
work; keyscan trades breadth for precision. Its speed comes from one pass over each file, looking
closer only where two bytes could start a known token, instead of running every pattern over
every file.
