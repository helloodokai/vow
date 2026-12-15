# Airlock

Give your agent your keys without giving it your keys.

Airlock is an MCP server, written in Vow, that sits between an agent (Claude Code, Cursor, anything that
speaks MCP) and the things you'd rather it didn't hold: API tokens, your files, your accounts. The agent
sees a short list of tools. Airlock holds the secrets, does exactly what each tool says and nothing else,
and writes down every call.

What makes it different from any other MCP server is that you don't have to trust the code to know what
it can do:

- Each tool is one Vow function, and its header is the whole truth about what it may touch. `vowc review`
  turns the headers into cards in plain English, and the page shows them:

  ```
  note_read(name) -> Answer | reads files only under "notes"
  github_issues(repo) -> Answer | reads environment variables; network only to api.github.com/repos; gives up after 15s; retries reads 2 times
  ```

- `vow.policy` says what the whole program may do. The compiler refuses code that goes past it, and the
  binary locks itself into a macOS sandbox built from it at startup. Only `tools.vow` may read the
  environment or reach GitHub.
- Every call goes to `log/calls.jsonl` and onto the page, refused ones in red.

## Use it

```
./build.sh                                  # tests, builds, writes the review cards
claude mcp add airlock -- "$PWD/run.sh"     # or any MCP client: the command is run.sh
./run.sh ui                                 # the page: http://127.0.0.1:7878
```

Put the token where Airlock runs, not where the agent runs: `GITHUB_TOKEN=... claude mcp add ...` with
`-e GITHUB_TOKEN=...`, or your client's env setting for the server.

## The tools

`notes_list`, `note_read`, `note_write` keep plain notes in `notes/`. Names are checked so nothing can
climb out (`../vow.policy` is refused, and the sandbox would stop it anyway). `github_issues` lists a
repository's open issues using your token; the token goes into one request header and nowhere else.

## Adding a tool

Write a function in `tools.vow`, add it to `catalogue()` and `run_tool()`, widen `vow.policy` if it needs
something new, and run `./build.sh`. The diff a reviewer reads is the header and the policy line:
`vowc review --base main` shows exactly what the new tool may do that the old ones couldn't.

## Files

- `mcp.vow`: the protocol (JSON-RPC over stdin and stdout). Pure, with examples.
- `tools.vow`: the tools. The only file that may touch keys or the network to GitHub.
- `main.vow`: the loop, the log and the page.
- `vow.policy`: everything Airlock may do.
