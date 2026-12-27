"""The library reference: one source for `vowc doc` and docs/stdlib.html.

Each group is (title, intro, entries). An entry is either
  ("name(param, names)", note, example)                 for a function in stdlib.STD:
      types and effects come from STD, so the docs cannot drift from the compiler;
  B("signature", "effects", note, example)              for a built-in the checker handles itself.
An example is a Vow boolean expression. Examples of pure functions are run by the test suite.
Every library function must have an entry: tests/run.py checks it.
"""
from .stdlib import STD


def B(sig, eff, note="", example=""):
    return ("builtin", sig, eff, note, example)


GROUPS = [
    ("Memory and slices", "Slices are made in the arena with make(T, n). list and map build the growable collections.", [
        B("make(T, n: i64) -> []T", "Alloc", "zeroed slice in the arena", "make(i64, 3).len == 3"),
        B("x.len", "", "length of a slice, str, list or map"),
        B("copy(mut dst: []T, src: []T) / fill(mut dst: []T, v: T)", "", "dst must be a var"),
        ("keep(text)", "the same text in memory that outlives every arena block, so it may be stored in a list, map "
         "or var from outside the block; each distinct text is kept once", 'keep("ada") == "ada"'),
    ]),
    ("Lists", "Methods, called on a list value: xs.push(3). The list must be a var to change it.", [
        B("list(T) -> List[T]", "Alloc", "empty growable list"),
        B("list_of([a, b, c]) -> List[T]", "Alloc", "a list from an array literal", "list_of([1, 2, 3]).len == 3"),
        B("xs.push(v) / xs.pop() -> T / xs.last() -> T", "", "end operations"),
        B("xs.insert(i, v) / xs.remove_at(i) -> T / xs.clear()", "", "edits"),
        B("xs.contains(v) -> bool / xs.find(v) -> i64 / xs.reverse()", "",
          "find is the first index, -1 if absent, as for text; contains and find work on numbers, bools and str"),
        B("xs.extend(ys) / xs.sort() / xs.to_slice() -> []T", "", "sort works on numbers and str"),
        B("xs.sort_by(less)", "", "stable sort in place (xs must be a var); less: fn(T, T) -> bool is true when "
          "the first comes first; the call has the effects of less"),
        B("xs.filter(keep) -> List[T] / xs.map(f) -> List[R]", "Alloc", "keep: fn(T) -> bool; f: fn(T) -> R; "
          "the call has the effects of the function passed in"),
        B("xs.any(test) -> bool / xs.all(test) -> bool", "", "test: fn(T) -> bool; false and true on an empty list; "
          "the call has the effects of test"),
    ]),
    ("Maps", "Methods, called on a map value: m.set(k, v). Keys are integers or str; iteration keeps insertion order.", [
        B("map(K, V) -> Map[K, V]", "Alloc", "empty map"),
        B("m.set(k, v) / m.get(k) -> V / m.get_or(k, d) -> V", "", "get stops the program on a missing key; get_or does not"),
        B("m.has(k) -> bool / m.remove(k) -> bool / m.clear()", ""),
        B("m.keys() -> List[K] / m.values() -> List[V]", "Alloc", "insertion order"),
    ]),
    ("Text", "str is UTF-8 and read-only; positions are byte offsets. Any function here can be called as a method "
             "on its first argument: s.trim() is trim(s).", [
        ("concat(a, b)", "a followed by b; f-strings are usually clearer", 'concat("ab", "c") == "abc"'),
        ("contains(s, part)", "", 'contains("vow", "o")'),
        ("find(s, part)", "byte offset of the first match, or -1", 'find("hello", "l") == 2'),
        ("starts_with(s, prefix)", "", 'starts_with("vowc", "vow")'),
        ("ends_with(s, suffix)", "", 'ends_with("main.vow", ".vow")'),
        ("trim(s)", "without leading and trailing spaces, tabs and line breaks", 'trim("  hi \\n") == "hi"'),
        ("to_upper(s)", "ASCII letters only", 'to_upper("Vow") == "VOW"'),
        ("to_lower(s)", "ASCII letters only", 'to_lower("Vow") == "vow"'),
        ("replace(s, old, new)", "every match", 'replace("a-b-c", "-", "+") == "a+b+c"'),
        ("repeat(s, n)", "", 'repeat("ab", 3) == "ababab"'),
        ("compare(a, b)", "-1, 0 or 1, byte order", 'compare("a", "b") == -1'),
        ("byte_str(b)", "one byte as text", 'byte_str(65u8) == "A"'),
        ("is_digit(b)", "", 'is_digit("7"[0])'),
        ("is_alpha(b)", "ASCII letters", 'is_alpha("x"[0])'),
        ("is_space(b)", "space, tab or line break", 'is_space(" "[0])'),
        ("split(s, sep)", "", 'split("a,b,c", ",").len == 3'),
        ("lines(s)", "without the line breaks; a final empty line is dropped", 'lines("a\\nb\\n").len == 2'),
        ("words(s)", "split on any run of spaces", 'words(" a  b ").len == 2'),
        ("join(parts, sep)", "", 'join(list_of(["a", "b"]), "-") == "a-b"'),
    ]),
    ("Numbers and maths", "Mixed-type arithmetic is an error: cast with x as f64.", [
        B("sqrt sin cos exp log floor ceil fabs (f64) -> f64", "", "", "sqrt(9.0) == 3.0"),
        B("min(a, b) / max(a, b) / abs(a) / fma(a, b, c)", "", "both arguments the same numeric type", "max(2, 7) == 7"),
        B("wrap_add / wrap_sub / wrap_mul (a, b)", "", "arithmetic that wraps instead of stopping, for hashes"),
        ("pow_f64(x, y)", "x to the power y", "pow_f64(2.0, 10.0) == 1024.0"),
        ("is_i64(s)", "true if s is a whole number that fits in i64", 'is_i64("-42")'),
        ("parse_i64(s, default)", "the default if s is not a number", 'parse_i64("x", 0) == 0'),
        ("parse_f64(s, default)", "", 'parse_f64("2.5", 0.0) == 2.5'),
    ]),
    ("Input and output", "", [
        B("print(x) / println(x) / println()", "Io", "x is str, bool or an integer; use f-strings for anything else"),
        B("print_f64(x: f64, digits: i64)", "Io"),
        B("write_bytes(s: []u8)", "Io", "raw bytes to stdout"),
        ("eprintln(s)", "to stderr", ""),
        ("log_info(text)", "one structured line on stderr. Words like key=value become fields, the rest is the message: "
         "log_info(f\"order placed id={id} total={t}\"). Piped, each line is JSON ({\"time\", \"level\", \"msg\", fields}, numbers "
         "and true/false typed); on a terminal it is readable text. In an f-string each text value stays one field value, "
         "whatever it holds, so outside text cannot add fields or lines", ""),
        ("log_debug(text)", "written only when VOW_LOG_LEVEL=debug", ""),
        ("log_warn(text)", "", ""),
        ("log_error(text)", "VOW_LOG_LEVEL=warn or error hides the levels below; VOW_LOG_FORMAT=json or text picks the format", ""),
        B("arg_count() -> i64", "Io",
          "counts arg(0), the program itself: the first user argument arg(1) exists when arg_count() > 1"),
        B("arg_i64(k) -> i64", "Io", "argument k read as a number"),
        ("arg(i)", "argument i as text; arg(0) is the program", ""),
        ("read_stdin()", "all of standard input", ""),
        ("stdin_line()", "one line without its line break; \"\" at the end of input", ""),
        ("stdin_eof()", "true once stdin_line has reached the end", ""),
        ("read_line()", "one line without its line break; same as stdin_line", ""),
        ("exit(code)", "ends the program with that status", ""),
        ("printed()", "scenarios only: everything the scenario has printed so far", ""),
    ]),
    ("Files", "read_file stops with a clear message if the file is missing; try_read_file returns the default instead. "
              "Fs(read) and Fs(write) can be scoped to a folder: uses Fs(write, \"out\").", [
        ("read_file(path)", "", ""),
        ("try_read_file(path, default)", "", ""),
        ("write_file(path, text)", "replaces the file", ""),
        ("append_file(path, text)", "", ""),
        ("file_exists(path)", "", ""),
        ("is_dir(path)", "", ""),
        ("file_size(path)", "bytes, or -1", ""),
        ("remove_file(path)", "false if it could not", ""),
        ("remove_dir(path)", "empty folders only", ""),
        ("make_dir(path)", "parents too", ""),
        ("list_dir(path)", "names, sorted", ""),
        ("real_path(path)", "absolute, symlinks followed; \"\" if missing", ""),
        ("path_join(dir, name)", "dir/name; name if it is absolute. Pure text, the same on every system: '/' and '\\' "
         "both separate, and a join writes '/', which Windows accepts too", 'path_join("logs", "a.txt") == "logs/a.txt"'),
        ("path_name(path)", "the last part; trailing separators do not count", 'path_name("/tmp/a.txt") == "a.txt"'),
        ("path_dir(path)", "everything before the last part; \"\" if there is none, the root for a file at the root",
         'path_dir("/tmp/a.txt") == "/tmp"'),
        ("path_ext(path)", "the last part's extension with its dot; \"\" for none and for a name starting with a dot",
         'path_ext("a.tar.gz") == ".gz"'),
    ]),
    ("Processes and environment", "", [
        ("run(command)", "runs through the shell and returns stdout; last_status() gives the exit code", ""),
        ("run_status(command)", "runs and returns only the exit code", ""),
        ("last_status()", "exit code of the last run", ""),
        ("shell_quote(s)", "quotes text for one shell argument; always use it for values in run()", ""),
        ("env(name, default)", "an environment variable", ""),
        ("local_addresses()", "this machine's IPv4 addresses on its networks, like [\"192.168.1.20\"]; no loopback, "
         "no commands, so it works on iOS too", ""),
    ]),
    ("HTTP client", "Requests run in-process over TLS with certificates checked, connections reused and gzip decoded. "
                    "Net(\"host\") limits a function to named hosts: the runtime refuses any other, on every redirect too, "
                    "and Net(read) or Net(read, \"host\") to reading (GET and HEAD; anything else is E0596, or refused at "
                    "run time when the method is computed), "
                    "and a redirect to another host never carries your headers. A failure is a value, not a crash: "
                    "check r.ok, or r.error for why there was no response.", [
        B("struct HttpResponse { status: i64, ok: bool, body: str, headers: str, error: str, ms: i64, }", "",
          "status is 0 and error says why when no response came; ok means a 2xx status; ms is how long the request took, "
          "redirects and retries included; read a header with http_header(r.headers, name)"),
        ("http_request(method, url, headers, body)", "any method; headers are \"Name: value\" texts; body \"\" for none. "
         "GET and HEAD are retried when the function says retries N", ""),
        B("fn f() -> T uses Net(\"host\") timeout N retries N { ... }", "",
          "header clauses: every request in the function gives up after N seconds (default 30) and GET/HEAD are "
          "retried N times after a timeout, refused connection, 408, 429 or 5xx"),
        ("http_get(url)", "just the body, whatever the status; a failure is reported on stderr", ""),
        ("http_post(url, content_type, body)", "just the body; never retried", ""),
        ("http_send(method, url, headers, body)", "just the body; http_request also gives the status", ""),
        ("http_get_all(urls)", "fetches every URL at once (up to 16 side by side) and returns the responses in the same "
         "order. Every URL is checked against Net(...) before any is sent, so one refused host stops the program with "
         "nothing sent. The function's timeout and retries apply to each request", ""),
        B("struct HttpRequest { method: str, url: str, headers: List[str], body: str, }", "",
          "one request for http_all: HttpRequest { method: \"GET\", url: u, headers: list(str), body: \"\", }"),
        ("http_all(requests)", "like http_get_all for any method, headers and body; secrets in each go only to their own host", ""),
    ]),
    ("Sockets", "Raw TCP. Sockets are i64 handles; -1 means failure.", [
        ("tcp_listen(port)", "a listening socket, or -1. When the port is taken, a debug build (vowc run, test, build "
         "without --release) listens on the next free one and says so on stderr; a release build returns -1", ""),
        ("listen_port(sock)", "the port a listening socket (tcp_listen or http_listen) is on: where a debug build moved "
         "to, or the one the system chose for port 0", ""),
        ("tcp_accept(sock)", "the next connection", ""),
        ("tcp_connect(host, port)", "a socket, or -1", ""),
        ("sock_read(sock)", "what has arrived; \"\" when closed", ""),
        ("sock_write(sock, data)", "", ""),
        ("sock_close(sock)", "", ""),
    ]),
    ("HTTP server", "One loop answers everything. http_next waits for the next HttpEvent while the runtime handles every "
     "connection side by side: keep-alive, pipelining, chunked bodies, 100-continue, timeouts for slow clients and size "
     "limits (VOW_HTTP_MAX_BODY, default 10 MiB; VOW_HTTP_MAX_CONNS, default 4096). Any method token works, QUERY "
     "included. Smuggling tricks (Content-Length with Transfer-Encoding, folded headers, a missing Host) get 400. "
     "SIGTERM or Ctrl-C finishes what is in flight, then http_next returns kind \"shutdown\". Put TLS in front "
     "(a load balancer or reverse proxy).", [
        ("http_listen(port)", "the server, or -1 if the port is taken; one per program. Net(\"127.0.0.1\") listens on "
         "that address only", ""),
        B("struct HttpEvent { kind: str, id: i64, method: str, path: str, query: str, headers: str, body: str, remote: str, }", "",
          "kind is \"request\", \"ws_message\", \"ws_close\", \"shutdown\" or, from ws_next, \"timeout\". "
          "path has no query; query is the text after ?; read a header with http_header(ev.headers, name); "
          "remote is the client's IP address. For WebSocket events path is the path it connected to"),
        ("http_next(server)", "the next event (request, ws_message, ws_close, model, model_end, shutdown); call it inside arena { } in the loop", ""),
        ("http_respond(id, status, headers, body)", "answers a request: headers are \"Name: value\" texts "
         "(Content-Length and Connection are set for you; a header with a line break is dropped). "
         "false if the client has gone. A redirect: http_respond(ev.id, 302, list_of([\"Location: /new\"]), \"\")", ""),
        ("http_stream_start(id, status, headers)", "starts a response sent in pieces (chunked)", ""),
        ("http_stream_send(id, text)", "sends one piece now; false if the client has gone", ""),
        ("http_stream_end(id)", "finishes the response", ""),
        ("sse_event(data)", "one server-sent event; send it with http_stream_send under Content-Type: text/event-stream",
         'sse_event("a\nb") == "data: a\ndata: b\n\n"'),
        ("path_match(pattern, path)", "whether a path fits a route like /bookmarks/:id; a trailing slash does "
         "not matter; /static/* matches the rest", 'path_match("/bookmarks/:id", "/bookmarks/7")'),
        ("path_param(pattern, path, name)", "one :part of a matching path, \"\" if it does not match",
         'path_param("/users/:id/posts", "/users/42/posts", "id") == "42"'),
        ("query_value(query, name, default)", "one value from a query string or form body, decoded",
         'query_value("q=red+shoes&page=2", "q", "") == "red shoes"'),
        ("ws_accept(id)", "turns a request into a WebSocket; its messages then arrive from http_next as kind "
         "\"ws_message\" with the same id. false (and a 400 sent) if it was not a WebSocket request", ""),
        ("ws_send(id, text)", "sends a text message on a WebSocket, accepted or connected; false if it has gone", ""),
        ("ws_close(id)", "closes a WebSocket", ""),
        ("ws_connect(url)", "a WebSocket to ws:// or wss:// (checked against Net(...)), or -1", ""),
        ("ws_connect_with(url, headers)", "ws_connect with \"Name: value\" headers, for a service that wants a key: "
         "ws_connect_with(url, list_of([f\"Authorization: Bearer {secret(\"OPENAI_API_KEY\", \"api.openai.com\")}\"])). "
         "The key goes to its own host only, and a redirect is not followed", ""),
        ("ws_next(ws, ms)", "the next event on a WebSocket you connected to: kind \"ws_message\", \"ws_close\", or "
         "\"timeout\" after ms", ""),
        ("ws_to_page(ws)", "hands a WebSocket you connected to over to the app's page and returns its number (-1 if it has "
         "gone, or there is no page). In the page, vowSocket(number) is used like the browser's WebSocket: onmessage, "
         "send(text), close(), onclose. Messages pass straight between the page and the service, never waiting behind the "
         "page's function calls, and the page never sees the key. ws_send and ws_close still work here; ws_next does not", ""),

        ("http_read(sock)", "", ""),
        ("http_method(request)", "", 'http_method("GET / HTTP/1.1\\r\\n\\r\\n") == "GET"'),
        ("http_path(request)", "", 'http_path("GET /a?b=1 HTTP/1.1\\r\\n\\r\\n") == "/a?b=1"'),
        ("http_header(request, name)", "\"\" if absent; the name ignores case",
         'http_header("GET / HTTP/1.1\\r\\nX-Id: 7\\r\\n\\r\\n", "x-id") == "7"'),
        ("http_body(request)", "", ""),
        ("http_reply(sock, status, text)", "text/plain", ""),
        ("http_reply_json(sock, status, json)", "application/json", ""),
        ("http_reply_html(sock, status, html)", "text/html", ""),
    ]),
    ("JSON", "Paths like user.name and items.0.id reach nested values; missing values give the default.", [
        ("json_str(doc, path, default)", "a number or true/false comes back as its text, and an object or a list as its JSON text; the default only when the path is missing or null. A dot inside a key is written \\\\. (\"dependencies.chart\\\\.js\")", 'json_str("{\\"a\\": {\\"b\\": \\"x\\"}}", "a.b", "") == "x"'),
        ("json_i64(doc, path, default)", "also reads a number written as text, as csv_parse gives: \"42\"", 'json_i64("[5, \\"6\\"]", "1", 0) == 6'),
        ("json_f64(doc, path, default)", "", 'json_f64("{\\"p\\": 1.5}", "p", 0.0) == 1.5'),
        ("json_bool(doc, path, default)", "", 'json_bool("{\\"ok\\": true}", "ok", false)'),
        ("json_has(doc, path)", "", 'json_has("{\\"a\\": 1}", "a")'),
        ("json_len(doc, path)", "items in an array or keys in an object; 0 when the path is missing or not a list or object (json_has tells missing from empty); path \"\" is the whole document", 'json_len("[1, 2]", "") == 2'),
        ("json_keys(doc, path)", "", 'json_keys("{\\"a\\": 1, \\"b\\": 2}", "").len == 2'),
        ("json_raw(doc, path)", "the JSON text at path", 'json_raw("{\\"a\\": [1]}", "a") == "[1]"'),
        ("json_quote(s)", "s as a JSON string, quotes included; bytes that are not UTF-8 become U+FFFD", 'json_quote("a\\"b") == "\\"a\\\\\\"b\\""'),
        ("json_valid(s)", "", 'not json_valid("{")'),
        B("to_json(v) -> str", "Alloc", "numbers, bool, str, structs, and lists or slices of those, nested; a Json value (text that is JSON already) goes in as it is, \"\" as null", 'to_json(list_of([1, 2])) == "[1,2]"'),
        B("from_json(s: str, default: T) -> T", "Alloc", "the default's type; anything missing keeps the default's value",
          'from_json("7", 0) == 7'),
    ]),
    ("Regular expressions", "Text first, pattern second. Matching takes time linear in the text for every pattern "
                            "(no backtracking), so untrusted text or patterns cannot hang the program. Syntax: . [a-z] [^...] "
                            "\\d \\w \\s \\b ( ) (?: ) | * + ? {n,m}, lazy *? +?, ^ $ for the start and end of the text, (?i) "
                            "at the start to ignore case. In a Vow string write \\d as \"\\\\d\". A bad pattern stops the program "
                            "with what is wrong, so an example finds it at once.", [
        ("re_test(text, pattern)", "true if the pattern matches anywhere", 're_test("order #123", "#\\\\d+")'),
        ("re_valid(pattern)", "true if the pattern compiles; check a pattern that comes from a user first",
         'not re_valid("(a")'),
        ("re_find(text, pattern)", "the first match; \"\" if none", 're_find("a1b22", "\\\\d+") == "1"'),
        ("re_find_all(text, pattern)", "every match, left to right", 're_find_all("a1b22", "\\\\d+").len == 2'),
        ("re_groups(text, pattern)", "the first match then each ( ) group; empty if no match", 
         're_groups("2026-12-15", "(\\\\d+)-(\\\\d+)")[2] == "12"'),
        ("re_split(text, pattern)", "the pieces between matches", 're_split("a, b,c", ",\\\\s*").len == 3'),
        ("re_replace(text, pattern, with)", "every match replaced; $0 is the match, $1..$9 its groups, $$ a dollar",
         're_replace("Ada Lovelace", "(\\\\w+) (\\\\w+)", "$2, $1") == "Lovelace, Ada"'),
    ]),
    ("CSV", "RFC 4180: quoted fields, \"\" inside quotes, commas and line breaks in quotes, CRLF or LF; blank lines are skipped. csv_parse gives the "
            "same JSON db_query does, so json_len, json_str and json_i64 read a spreadsheet export and a table alike.", [
        ("csv_parse(text)", "a JSON array of objects named by the header row; every value is text (json_i64 still reads numbers)",
         'json_str(csv_parse("name,qty\\nPen,3\\n"), "0.name", "") == "Pen"'),
        ("csv_rows(text)", "a JSON array of arrays, the header row included", 'json_len(csv_rows("a,b\\n1,2\\n"), "") == 2'),
        ("csv_line(fields)", "one CSV line (no line break), quoting only what needs it",
         'csv_line(list_of(["a", "b,c"])) == "a,\\"b,c\\""'),
    ]),
    ("Compression", "gzip and ZIP with no library, in a page too. Unpacking stops at 512 MB and checks every checksum; "
                    "damaged or hostile data gives \"\" instead of stopping.", [
        ("gzip(text)", "gzip bytes; the same text always gives the same bytes", 'gunzip(gzip("hello")) == "hello"'),
        ("gunzip(data)", "read_file keeps bytes exactly, so gunzip(read_file(\"x.gz\")) works; \"\" if it is not gzip, is damaged or is too large", 'gunzip("not gzip") == ""'),
        ("zip_write(names, contents)", "a ZIP file; names are relative paths without .. or backslashes",
         'zip_read(zip_write(list_of(["a.txt"]), list_of(["hi"])), "a.txt") == "hi"'),
        ("zip_names(data)", "the entries' names, leaving out any that could escape a folder (/x, ../x, C:x)",
         'zip_names(zip_write(list_of(["a.txt"]), list_of(["hi"]))).len == 1'),
        ("zip_read(data, name)", "one entry's contents; \"\" if missing, encrypted or damaged",
         'zip_read(zip_write(list_of(["a"]), list_of(["x"])), "b") == ""'),
    ]),
    ("Database", "SQLite for a file, Postgres for a postgres:// URL; the same functions for both. Values are always "
                 "bound with ?, never built into the SQL with f-strings. db_query returns a JSON array of row objects. "
                 "Db(read) alone makes the database refuse writes. Postgres: libpq is loaded at run time, a remote "
                 "host gets TLS with certificate checks unless the URL sets sslmode, and Db tables are SQLite only.", [
        ("db_open(path)", "a file, \":memory:\", or postgres://user:pass@host:5432/name; -1 if it fails", ""),
        ("db_exec(db, sql, params)", "false on error; db_error says why. With no params, several statements may run", ""),
        ("db_query(db, sql, params)", "rows as JSON: json_str(rows, \"0.title\", \"\"); numbers, booleans and json columns as JSON values. \"\" on error (check rows == \"\", then db_error); [] when no rows match", ""),
        ("db_error(db)", "why the last call failed; db_error(-1) says why db_open failed", ""),
        ("db_last_id(db)", "the id the last INSERT made (Postgres: lastval(); or use RETURNING id)", ""),
        ("db_changes(db)", "rows changed by the last db_exec", ""),
        ("db_close(db)", "", ""),
    ]),
    ("Dates and time", "Dates are UTC text like 2026-12-14; the calendar maths is pure. now_local, local_time and "
                "utc_time use this machine's time zone and its rules for that date, daylight saving included.", [
        B("now_ns() -> i64", "Clock", "monotonic nanoseconds, for timing"),
        ("today_utc()", "2026-12-14", ""),
        ("now_utc()", "2026-12-14 09:05:31", ""),
        ("now_local()", "the same, on this machine's clock: 2026-12-14 09:05:31", ""),
        ("local_time(utc)", "a UTC time on this machine's clock: \"2026-07-01 08:00\" is \"2026-07-01 09:00\" in London. "
         "Seconds optional, same shape back; a date alone comes back unchanged", ""),
        ("utc_time(local)", "the reverse. A local time a clock change skips or repeats gets the system's usual answer "
         "(mktime with tm_isdst -1; Windows' own conversion)", ""),
        ("sleep_ms(ms)", "pauses this many milliseconds (at most a day); for polling and backing off. A page cannot pause", ""),
        ("date_valid(date)", "true if date is YYYY-MM-DD with a day that month has; check text from a person or a request "
         "first, as the other date functions stop the program on a bad date", 'not date_valid("2026-02-30")'),
        ("date_days(date)", "days since 1970-01-01", 'date_days("1970-01-02") == 1'),
        ("date_from_days(days)", "", 'date_from_days(0) == "1970-01-01"'),
        ("date_add_days(date, days)", "", 'date_add_days("2026-12-31", 1) == "2027-01-01"'),
        ("date_weekday(date)", "0 is Sunday", 'date_weekday("2026-12-13") == 0'),
    ]),
    ("Hashing, signing and encoding", "Text in, text out: hashes and signatures come back as lower-case hex, the way "
                                      "webhooks print them. Compare a signature you were sent with secure_equal, never ==.", [
        ("sha256(text)", "hex digest", 'sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"'),
        ("hmac_sha256(key, message)", "hex HMAC; checks webhook signatures (Stripe, GitHub, Slack). "
         "For a JWT signature: base64url_encode(hex_decode(hmac_sha256(key, msg)))",
         'hmac_sha256("key", "hi") == "1c9dc82e5f8e5ed5a0180aad33b8204dea12fde2fb62ffb5e963035bf324a7a4"'),
        ("webhook_ok(secret, id, timestamp, signature, body)", "a webhook signed the Standard Webhooks way (OpenAI, Resend, "
         "Svix) is genuine and at most 5 minutes old. secret is the whsec_... text, or secret(\"OPENAI_WEBHOOK_SECRET\", \"\"); "
         "the rest are the webhook-id, webhook-timestamp and webhook-signature headers and the body as it arrived. Each id "
         "arrives at least once, so remember the ids you have handled", ""),
        ("secure_equal(a, b)", "same text, in time that does not depend on where they differ; for secrets and signatures",
         'secure_equal("abc", "abc")'),
        ("hex_encode(text)", "", 'hex_encode("hi") == "6869"'),
        ("hex_decode(hex)", "raw bytes; \"\" if it is not hex", 'hex_decode("6869") == "hi"'),
        ("base64_encode(text)", "standard alphabet, padded", 'base64_encode("hello?>") == "aGVsbG8/Pg=="'),
        ("base64url_encode(text)", "URL-safe alphabet, no padding (JWT)", 'base64url_encode("hello?>") == "aGVsbG8_Pg"'),
        ("base64_decode(text)", "either alphabet, padding optional; \"\" if it is not base64",
         'base64_decode("aGVsbG8/Pg==") == "hello?>"'),
        ("url_encode(text)", "for one query value or path part: all but A-Z a-z 0-9 - _ . ~ escaped",
         'url_encode("a b&c") == "a%20b%26c"'),
        ("url_decode(text)", "%XX and + as a space (query strings and form bodies)", 'url_decode("a+b%26c") == "a b&c"'),
    ]),
    ("Secrets", "secret(name, host) reads an environment variable once and returns a stand-in like "
                "[secret STRIPE_KEY 3f9a0c1d], never the value. Build headers, URLs and bodies with it like any text: "
                "the HTTP and database layers put the value in at the moment of sending, and only for that host. "
                "Printing, logging, files, other programs and model calls only ever see the stand-in, and a raw value "
                "that turns up in a prompt (an API echoing a key back) goes to the model as its stand-in. "
                "\"Authorization: Basic user:{pw}\" is base64-encoded after the value goes in.", [
        ("secret(name, host)", "the stand-in; write name and host in the code so a reviewer sees where it goes "
         "(computed ones are a warning, W0570, for a program that learns its services as it runs: still bound to the "
         "first host it is used with). "
         "host \"\" means it is only for hmac_sha256 and secure_equal. Stops if the variable is not set; "
         "it is then taken out of the environment, so env() and child programs no longer see it", ""),
        ("has_secret(name)", "true if the variable is set (or already read with secret), or the system keychain holds it", ""),
        ("keychain_set(name, value)", "keep a secret in the system keychain (macOS Keychain, Linux Secret Service via "
         "secret-tool, Windows Credential Manager) under service \"vow\"; secret(name, host) and the model calls then find it "
         "with no environment variable. For a key a person types into an app once. False if it could not", ""),
        ("keychain_delete(name)", "take the secret out of the keychain, and out of this run", ""),
        ("ask_secret(name, prompt)", "ask the person for a key at the terminal with typing hidden and keep it in the "
         "keychain, so the value never passes through the program; then secret(name, host) finds it. False with no "
         "terminal (an app, a service, input from a pipe), on empty input, or if the keychain refused it. In an app, "
         "use page uses Secret(\"NAME\") and vowSecret.save in the page instead", ""),
    ]),
    ("Randomness", "random_token and uuid come from the operating system and are safe for session IDs, API keys and "
                   "reset links. rand_u64 is a fast seeded generator for simulations and games: never for secrets.", [
        ("random_token(bytes)", "2*bytes hex characters; 16 bytes for an ID, 32 for a key", ""),
        ("uuid()", "a random version 4 UUID", ""),
        ("seal(key, text)", "text encrypted and signed under key (ChaCha20-Poly1305, a fresh random nonce each time), as "
         "\"sealed1:\" and hex: safe to keep in a file or database. Pass a key from the keychain as "
         "secret(\"NAME\", \"\") and it never enters the program; make one with keychain_set(\"NAME\", random_token(32))", ""),
        ("unseal(key, sealed, fallback)", "the text seal was given, or fallback if sealed was changed, damaged or sealed "
         "under another key", 'unseal("k", "not sealed", "?") == "?"'),
        B("rand_u64() -> u64 / rand_seed(s: u64)", "Rand", "seeded, repeatable; not for secrets"),
    ]),
    ("AI models", "One API for Claude, OpenAI, Google and local models (Ollama: small and vision models). The Model effect "
                  "shows every call in a header. VOW_MODEL picks the model: claude-opus-5-5, openai:NAME, google:NAME "
                  "(Gemini, GEMINI_API_KEY), subq:NAME (SUBQ_API_KEY) or ollama:NAME (local, no key). A conversation is JSON text: store it, log it, test it. VOW_MODEL_CASSETTE replays "
                  "recorded answers with no network.", [
        ("ask(prompt)", "stops the program if the call fails", ""),
        ("ask_system(system, prompt)", "", ""),
        ("try_ask_system(system, prompt, default)", "the default if the call fails; use it in servers and loops", ""),
        ("ask_json(system, prompt, shape)", "a JSON object in the shape, e.g. \"name: str, age: i64, lang: str 'two-letter code'\" "
         "(a quoted note after a type tells the model what goes there); asks again once if the reply is not JSON, then stops", ""),
        ("try_ask_json(system, prompt, shape, default)", "like ask_json, but the default if the call fails; use it in servers and loops", ""),
        ("try_ask_json_image(system, prompt, shape, image, default)", "like try_ask_json, with an image's bytes beside the prompt (\"\" for none): a photo a person dropped on a page, no file needed; the default if the call fails or the bytes are not a PNG, JPEG, GIF or WebP of at most 5 MB", ""),
        ("builtin", "classify(Union, text: str, default: Union) -> Union", "Model", "a variant of a union whose variants carry nothing, picked by a model; each "
         "variant's note ('they say it was wrong') tells it what the variant means and the function's examples are worked "
         "examples; the default if the call fails. VOW_DECIDE_MODEL picks a decision model (subq-snap-1.3, jev-1.14, "
         "typesafe/jev) or a chat model; unset, it is VOW_MODEL", ""),
        ("builtin", "classify_p(Union, text: str, default: Union) -> Classified[Union]", "Model", "like classify, as a Classified[Union]: .label and .p, how likely it is "
         "(0 when the call failed)", ""),
        ("decide(question, text)", "the probability, 0 to 1, that the answer to a yes-or-no question about the text is "
         "yes; -1 if the call failed", ""),
        B("struct Decide { question: str, text: str, }", "",
          "one question for decide_all: Decide { question: \"Is it urgent?\", text: t, }"),
        ("decide_all(asks)", "decide for every Decide at once (up to 8 side by side), so it takes about as long as the "
         "slowest: the probabilities in the same order, -1 for one that failed. Recordings are kept per question, as "
         "for decide, so a recording made with decide replays here and the other way round", ""),
        ("choose(text, options)", "the index of the option (a List[str] known at run time) that fits the text; -1 if "
         "the call failed", ""),
        ("ask_image(prompt, path)", "about a PNG, JPEG, GIF or WebP file (under 5 MB) with the VOW_MODEL model, which must "
         "see images; for another model in one call use chat_model, chat_add_image and chat_turn", ""),
        ("chat_new(system)", "a new conversation", 'json_len(chat_new("Be brief."), "messages") == 0'),
        ("chat_add(chat, role, text)", "role is \"user\" or \"assistant\"",
         'json_str(chat_add(chat_new(""), "user", "hi"), "messages.0.content.0.text", "") == "hi"'),
        ("chat_add_image(chat, path, text)", "the image and a question as the user's next message", ""),
        ("chat_model(chat, model)", "this conversation's model, e.g. \"ollama:llama3.2\" for a small local one, or "
         "\"NAME@http://HOST:PORT\" for any OpenAI-compatible server (Ollama, LM Studio, vLLM), which is sent no key",
         'json_str(chat_model(chat_new(""), "ollama:llama3.2"), "model", "") == "ollama:llama3.2"'),
        ("chat_turn(chat, tools)", "the model's next turn: t.text, t.calls (ToolCall: id, name, input JSON), t.stop "
         "(end_turn, tool_use, max_tokens, refusal or error; on error t.text says why), t.chat (the conversation with "
         "the reply added), t.tokens_in, t.tokens_out, t.ms. Pass list(str) for no tools", ""),
        ("chat_tool_result(chat, id, result)", "answer a ToolCall; answer every call of a turn before the next chat_turn",
         'json_str(chat_tool_result(chat_new(""), "c1", "ok"), "messages.0.content.0.tool_use_id", "") == "c1"'),
        ("tool(name, description, shape)", "a tool the model may call; its input has the shape",
         'json_str(tool("weather", "Current weather", "city: str"), "input_schema.properties.city.type", "") == "string"'),
        ("json_schema(shape)", "the JSON Schema for a shape: str, i64, f64, bool, [T], {fields}, a|b|c (one of these words); "
         "a ? after a type allows null; a note in single quotes after it becomes the field's description", 'json_str(json_schema("mood: happy|sad"), "properties.mood.enum.1", "") == "sad"'),
        ("chat_stream(chat)", "start the reply as a stream; read it with chat_stream_next, or in a server let http_next "
         "deliver it as events \"model\" (ev.id the stream, ev.body the text) then \"model_end\" (ev.body any error)", ""),
        ("chat_stream_next(stream)", "the next piece of text, waiting for it; \"\" when the reply is complete", ""),
        ("chat_stream_poll(stream)", "what has arrived, without waiting (for an app page or a loop that must not stop): "
         "p.text, p.done once complete (the stream is then closed, and asking again only says done), p.error if it failed, p.thinking while a "
         "reasoning model thinks before writing", ""),
        ("chat_stream_stop(stream)", "let a stream go before it is complete", ""),
        ("chat_search(chat, on)", "let the model search the web as it answers: Claude's web search tool, or OpenAI's "
         "Responses API; other servers refuse it", 'json_str(chat_search(chat_new(""), true), "search", "") == "true"'),
        ("chat_think(chat, on)", "false asks a reasoning model to answer without thinking first: quicker, above all on "
         "a local model (OpenAI's gpt-5 models and OpenAI-style servers such as Ollama; Claude only thinks when asked)",
         'json_str(chat_think(chat_new(""), false), "think", "") == "false"'),
        ("model_set(setting, value)", "set a model setting from the program, over the environment's, so an app keeps them in "
         "its own settings: model, url, extra, timeout, embed_model, embed_url, ollama_host, ollama_cloud_url, decide_model, "
         "decide_timeout (seconds for classify, decide, choose and embed alone) "
         "(VOW_MODEL, VOW_MODEL_URL... when unset). Calls after it use it; keys stay in the keychain under their own names. "
         "false for a setting it does not know", 'not model_set("colour", "blue")'),
        ("model_setting(setting)", "the value of a model setting calls use now: the one model_set gave, else the environment's; "
         "\"\" for none", 'model_setting("colour") == ""'),
        ("embed(text)", "a vector for similarity search (VOW_EMBED_MODEL, e.g. ollama:nomic-embed-text); stops the program if the call fails", ""),
        ("try_embed(text)", "like embed, but an empty vector (.len == 0) if the call fails; use it in servers", ""),
        ("cosine(a, b)", "similarity of two vectors, -1 to 1", "cosine(json_vec(\"[1, 0]\", \"\"), json_vec(\"[2, 0]\", \"\")) == 1.0"),
        ("vec_json(v)", "a vector as JSON text, to store in a database", 'vec_json(json_vec("[1, 2.5]", "")) == "[1,2.5]"'),
        ("json_vec(json, path)", "a JSON list of numbers as a vector", 'json_vec("{\\"v\\": [1, 2]}", "v").len == 2'),
        ("model_usage()", "calls, tokens_in and tokens_out so far in this program", ""),
    ]),
    ("MCP tools", "Model Context Protocol, both ways. Serve: vowc build tools.vow --mcp -o tools makes every pub fn of "
                  "that file a tool (its // comment is the description, its types the schema, its effects the read-only "
                  "hint; requires lines are checked on every call and a panic is that call's error). Call: start or "
                  "connect to another server and give its tools to chat_turn. The Mcp effect marks every function that "
                  "calls tools on a server; what those tools can do is up to the server.", [
        ("mcp_start(command)", "start an MCP server on stdio and open it; the command runs through the shell (/bin/sh, cmd.exe on Windows), so quote a path with spaces with shell_quote; "
         "a number for the other calls; stops the program if it cannot start or does not answer", ""),
        ("mcp_connect(url)", "open an MCP server over HTTP (Streamable HTTP); the host must be in the function's "
         "uses Net(...); stops the program if the server does not answer", ""),
        ("mcp_tools(server)", "the server's tools in the form chat_turn takes: each one JSON text with name, description and input_schema (names a model API refuses, with . or /, "
         "have them made into _); stops the program if the server fails", ""),
        ("mcp_call(server, name, args)", "call a tool with a JSON object of arguments (a ToolCall's input); never stops "
         "the program. McpResult: r.ok (bool) is false when the tool or the server failed, r.text is the text (or why), r.data the "
         "structured result as JSON (\"\" if none)", ""),
        ("mcp_close(server)", "stop a server mcp_start began (it gets 2 seconds to finish), or forget an HTTP one", ""),
    ]),
    ("Apps and devices", "vowc build main.vow --app makes a desktop app for macOS, Windows or Linux: a native window around the "
                         "page in ui/ next to the program. The page calls every pub fn of main.vow as an async function, "
                         "vow.name(args) in JavaScript, with the arguments checked against the types and requires lines; "
                         "a panic rejects that one call and the app goes on. The page itself reaches nothing: no network, "
                         "no files, no devices. Devices are effects, so a reviewer sees which functions touch them.", [
        ("camera_start(width, height)", "opens the camera at about this size (it picks the nearest it has); true once it is "
         "on. The first time, macOS asks the person and frames start when they say yes; Windows follows its camera privacy "
         "setting; on Linux the person must be in the video group. false if access is off, there is no camera, or this is not an app. The page draws the frames with vowCamera.preview(canvas)", ""),
        ("camera_stop()", "closes the camera; the light goes off", ""),
    ]),
    ("Drawing on the screen and picking files", "Overlay draws on top of every app: boxes with a label and notes, in a "
                "see-through window that every click passes through, so it can point at things but never take input. It "
                "goes when the program ends. Coordinates are the screen's own, as with Screen and Control. Pick shows the "
                "system's own open, folder and save dialogs. What the person picks is remembered, and Fs(read, picked) or "
                "Fs(write, picked) reaches only that (and what is inside a picked folder), so a program needs no wider file "
                "access to work on a file someone chose. Linux needs an X11 session for the overlay and zenity or kdialog "
                "for the dialogs. iOS apps cannot use Overlay (E0595).", [
        ("overlay_box(x, y, width, height, label)", "draws a red box on top of the screen with label above it (\"\" for "
         "none); false, with why on stderr, if there is no display to draw on", ""),
        ("overlay_text(x, y, text)", "shows text on a dark plate at x, y; at most 200 bytes", ""),
        ("overlay_clear()", "takes everything drawn away", ""),
        ("pick_file(title)", "the file the person chooses, \"\" if they cancel", ""),
        ("pick_folder(title)", "the folder the person chooses, \"\" if they cancel; Fs(read, picked) reaches what is inside", ""),
        ("pick_save(title, name)", "where the person chooses to save, starting from name; \"\" if they cancel. The system "
         "asks before replacing a file", ""),
    ]),
    ("Speech and the microphone", "Speech speaks and listens on this device: nothing is sent anywhere, and macOS is asked "
                "for on-device recognition only. Microphone records. Every WAV these give is 16 kHz, mono and 16-bit; "
                "transcribe takes any PCM WAV. macOS uses its own voice and recognizer and iOS the same; Windows uses "
                "System.Speech; Linux needs espeak-ng to speak and pocketsphinx to listen (or whisper.cpp, with "
                "VOW_WHISPER_MODEL naming its model file) and arecord to record. The system asks the person before the "
                "first recording or recognition, and VOW_CONFIRM asks before each time it speaks or records. To talk with a "
                "model, speak each sentence of a chat_stream reply as it completes (examples/voice_chat).", [
        ("speak(text)", "says text aloud and waits until it is said; false, with why on stderr, if there is no voice. "
         "At most 10000 bytes", ""),
        ("speech_wav(text)", "the spoken text as a WAV, \"\" (and why on stderr) if there is no voice", ""),
        ("transcribe(wav)", "the words in a WAV, \"\" if none or if it can't listen (why on stderr). Stops the program "
         "if wav is not a PCM WAV of at most 64 MiB", ""),
        ("record_audio(seconds)", "seconds (1 to 600) from the microphone as a WAV, \"\" (and why on stderr) if it can't record", ""),
    ]),
    ("Realtime voice conversations", "Talk with a realtime model, speech to speech: the microphone streams to the model "
     "and its spoken reply plays as it arrives, with no turn-taking code. Unlike Speech, the sound leaves the machine, "
     "so the review card says so. It goes to an OpenAI-compatible realtime endpoint over a WebSocket: "
     "VOW_REALTIME_URL (ws:// or wss://), else OpenAI's with OPENAI_API_KEY and the model VOW_REALTIME_MODEL names "
     "(default gpt-realtime). A gpt-live model, such as gpt-live-1.2, and any URL with /live/ in its path, uses OpenAI's Live "
     "protocol, which listens and speaks at once. VOW_REALTIME_EXTRA is a JSON object of more session fields (a voice, "
     "a delegation backend). A server on this machine needs no key. Audio is 24 kHz mono 16-bit: AudioQueue on macOS, "
     "waveIn and waveOut on Windows, arecord and aplay on Linux. While the reply plays the microphone is not sent, "
     "so the model does not hear itself; VOW_REALTIME_HEADPHONES=1 sends it all the time. Replay works like every model call: VOW_MODEL_CASSETTE with "
     "VOW_MODEL_MODE=record keeps the conversation's words (not its sound) under its instructions; with the cassette "
     "alone it replays with no network, microphone or speakers, and ends with \"closed\". VOW_CONFIRM asks before a "
     "conversation starts and before the microphone streams. Not on iOS yet (E0597). See examples/realtime.", [
        ("realtime_open(instructions)", "starts a conversation with the model, which follows instructions (at most "
         "100000 bytes); its replies are spoken aloud. A handle for the others, even when it could not connect: the "
         "first realtime_next then says \"closed\" and why", ""),
        ("realtime_listen(talk)", "streams the microphone to the model, which answers when you stop talking; false "
         "(why on stderr) if there is no microphone", ""),
        ("realtime_say(talk, text)", "sends typed text as if spoken and asks for a reply; false if the conversation "
         "has ended, or with a gpt-live model, which takes speech only", ""),
        ("realtime_next(talk, ms)", "the next RealtimeEvent, waiting up to ms: kind \"heard\" (text: what the person "
         "said), \"reply\" (text: the next words of the spoken reply), \"done\" (a reply is finished), \"timeout\", "
         "or \"closed\" (text: why, \"\" if it simply ended)", ""),
        ("realtime_close(talk)", "ends the conversation, the microphone and the sound", ""),
    ]),
    ("Location and photos", "Location knows where this device is; Photos reads the person's photos. Both only read. "
                "macOS and iOS use CoreLocation and the Photos library, and ask the person first. Windows uses its "
                "location service and the Pictures folder; Linux uses GeoClue (geoclue-2-demo) and the Pictures folder "
                "(XDG_PICTURES_DIR, ~/.config/user-dirs.dirs or ~/Pictures). VOW_LOCATION=\"lat,lon[,meters]\" fixes "
                "where location() says the device is, for tests and machines with no location service.", [
        ("location()", "a Place: ok, lat, lon and meters (how far off it may be); ok is false, with why on stderr, "
         "if it can't tell", ""),
        ("photos(limit)", "the newest limit (1 to 10000) photos, newest first, as JSON: [{\"id\", \"name\", "
         "\"taken\"}]; [] (and why on stderr) if the photos can't be read", ""),
        ("photo_data(id)", "one photo's bytes (a JPEG on macOS and iOS), \"\" and why on stderr if it can't; only an "
         "id that photos() gives is read", ""),
    ]),
    ("Checking it's you", "Presence asks the person to prove they are there, with the system's own check: Touch ID on "
                "a Mac (or the login password instead), Face ID or Touch ID on iOS (or the passcode), Windows Hello on "
                "Windows (face, fingerprint or PIN), and fprintd on Linux (an enrolled fingerprint; no password fallback, "
                "since polkit only has admin checks). The program never sees the fingerprint, face or password. This is "
                "a local check that the person is at the device, not a passkey: nothing is signed or sent anywhere. "
                "VOW_PRESENCE=yes or no answers without asking, for tests, in debug builds only.", [
        ("verify_user(reason)", "shows the system's fingerprint, face or password prompt with reason (1 to 500 bytes) "
         "as the explanation; true only if the person passes, false (and why on stderr) if they cancel, fail or no "
         "check is available. Never stops the program", ""),
    ]),
    ("Running later", "A program can schedule itself to run while it is closed: at a time, every day or week, every "
                "few minutes, or at login. It only ever schedules itself (its own file, with the arguments it gives), never "
                "another command. Schedule(write) adds and removes, Schedule(read) lists. Each run starts the program with "
                "those arguments, and scheduled_as() says which schedule started it. macOS uses a launchd agent (output in "
                "~/Library/Logs/vow), Linux a systemd user timer, Windows a Task Scheduler task in its Vow folder. "
                "VOW_AUDIT logs each change and VOW_CONFIRM=1 asks first. Build the program with vowc build first: a vowc run "
                "build is deleted when it ends, so it is refused. Each run starts in the folder schedule_add was called from "
                "(its real path), so relative paths mean the same as when it was added. iOS apps cannot (E0594).", [
        ("schedule_add(name, when, args)", "runs this program with args at when: \"2026-12-24 09:00\" (once, local time), "
         "\"daily 09:00\", \"weekly mon 09:00\", \"every 15m\", \"every 2h\" or \"login\"; name is a-z, 0-9 and -, and "
         "adding the same name again replaces it. False, with why on stderr, if the system would not take it", ""),
        ("schedule_remove(name)", "removes this program's schedule called name; false if there was none", ""),
        ("schedules()", "this program's schedules as JSON: [{name, when, args, dir}]; dir is the folder each run "
         "starts in", ""),
        ("scheduled_as()", "the name of the schedule that started this run, \"\" when started by hand. A label, not proof: "
         "anyone can start the program the same way", ""),
    ]),
    ("Seeing the screen and controlling the computer", "Two effects a reviewer sees, each able to name the apps it may "
                "touch: Screen(\"Notes\") sees only Notes' windows and buttons, Control(\"Notes\") types and clicks only while "
                "Notes is in front; plain Screen and Control mean any app. The named apps are enforced on every call, not "
                "just checked by the compiler. Built in: while the person uses the mouse or keyboard every action waits until "
                "they stop for 1.5 s, and pressing Escape stops the program (exit 130), or, after stop_events, whatever it is "
                "doing. VOW_AUDIT logs every action (typed "
                "text never, only its length); VOW_CONFIRM=1 asks before each. Coordinates are the screen's own (points on "
                "macOS), and screen_shot with max_width 0 is that size, so a pixel in it is a place to click. macOS asks "
                "the person once for Screen Recording and for Accessibility; Linux needs an X11 session (Wayland lets no "
                "program control others); iOS refuses both (E0593).", [
        ("screen_size()", "the main screen as JSON: {width, height}. Other screens' windows have coordinates beyond it "
         "(or below 0), and mouse_click takes them as they are", ""),
        ("screen_shot(app, max_width)", "a PNG of the whole screen (app \"\") or of app's front window, at most max_width wide "
         "(0: the screen's own size); \"\" and why on stderr if it cannot. Pass it to try_ask_json_image to ask a model about it", ""),
        ("windows()", "the windows on screen, front first: [{app, title, x, y, width, height, focused}]; with Screen(\"app\"), "
         "only that app's", ""),
        ("ui_find(app, text)", "the buttons, fields and other parts of app's front window whose name has text in it, any "
         "case (\"\" for all named ones): [{role, name, x, y, width, height}]. macOS Accessibility, Windows UI Automation, "
         "AT-SPI on Linux (GTK and Qt apps)", ""),
        ("front_app()", "the app the person is using: the front window of another program, so while this program's own "
         "window or menu bar popover is in front, it is the app they came from. \"\" if there is none, or with "
         "Screen(\"app\") if it is another app", ""),
        ("ui_text(app)", "the readable text of app's front window, without bringing it forward: static text, headings, links "
         "and the values of fields and text areas, one line each, in reading order, each line once, at most 60 KB. "
         "Includes what is scrolled out of view where the app exposes it (a whole web page or email thread). Never a "
         "password field. Chrome and Electron apps are asked to expose their web content (the first read can take a "
         "second). \"\" and why on stderr if it cannot. macOS Accessibility, Windows UI Automation, AT-SPI on Linux", ""),
        ("screen_room(app)", "the usable part of the screen app's front window is mostly on, clear of the menu bar, Dock or "
         "taskbar, as JSON in the same coordinates as windows(): {x, y, width, height}. This program's own window counts "
         "too, by its app name. \"\" and why on stderr if the app has no window", ""),
        ("window_focus(app)", "brings app's front window forward; false if it has none or the system would not", ""),
        ("window_place(app, x, y, width, height)", "moves and sizes app's front ordinary window (never a panel or popover) in "
         "the coordinates windows() gives, on any screen, without bringing the app forward. A minimised, maximised or full "
         "screen window comes out of that first. True when it is where you asked, at that size or as near as its own size "
         "limits allow: read windows() for where it is. False if the app has no window or the system would not move it. "
         "This program's own window works too, by its app name. On Linux the window manager's title bar is outside these "
         "coordinates, as in windows()", ""),
        ("stop_events()", "from now on Escape does not end the program: next_event gives a \"stop\" event, and from the "
         "moment it is pressed every action does nothing and gives false, even one half done, until control_resume. Call "
         "it once, before the loop, in a program that should live on; it must then stop the work it has going", ""),
        ("control_resume()", "actions work again after Escape. Call it only when the person asks for something new", ""),
        ("mouse_click(x, y)", "moves the mouse there and clicks; with Control(\"app\"), only inside that app's window while "
         "it is in front", ""),
        ("type_text(text)", "types text into the app in front, as if on the keyboard (any language; \\n presses Enter)", ""),
        ("press_keys(keys)", "presses a key or combination: \"enter\", \"tab\", \"escape\", \"mod+s\" (mod is cmd on "
         "macOS, ctrl elsewhere), \"ctrl+shift+t\", \"f5\", \"left\". A key that does not exist stops the program", ""),
        ("ui_press(app, name)", "presses the part of app's front window called name (any case), like a person clicking "
         "it; false if there is none that can be pressed", ""),
        ("ui_scroll(app, pages)", "scrolls the main scroll area of app's front window by pages (negative: up, -100 to 100), "
         "without moving the pointer or bringing the app forward; waits for the person like every Control call, and is "
         "audited. False if nothing there scrolls. macOS: the scroll bar, else a scroll sent to that app alone; Windows: "
         "ScrollPattern; Linux: an AT-SPI scroll bar (GTK and Qt)", ""),
    ]),
    ("Calendar, reminders and contacts", "Effects a reviewer sees: Calendar, Reminders and Contacts, each with (read) or "
                "(write). On macOS and iOS they are the system's own, and the system asks the person the first time; a program "
                "that only adds events asks for add-only access and never sees the calendar. Everywhere, VOW_CALENDAR_DIR, "
                "VOW_REMINDERS_DIR (default: the calendar folder) and VOW_CONTACTS_DIR name folders of standard .ics and .vcf "
                "files instead (what vdirsyncer, khal and khard keep, and what calendar exports give); each subfolder is a "
                "calendar. Times are UTC like now_utc(), \"YYYY-MM-DD HH:MM\", or a date alone for all-day. Reads give a JSON "
                "array (at most 2000 items; [] and why on stderr when nothing can be read). Every change goes through "
                "VOW_CONFIRM and VOW_AUDIT, which never logs an email address, phone number or notes.", [
        ("calendar_events(from, to)", "events that overlap from..to, soonest first: [{id, title, start, end, all_day, "
         "location, notes, calendar, repeats}]. An all-day event's start and end are dates (end is its last day); a "
         "repeating event is listed by its first time", ""),
        ("calendar_add(title, start, end, notes)", "adds an event; both times, or both dates for all day (end is the last "
         "day). The new id, or \"\" if declined or it could not", ""),
        ("reminders(done)", "reminders, soonest due first: [{id, title, due, done, notes, list}]; done false leaves out "
         "the ones already done. due is \"\", a date or a time", ""),
        ("reminder_add(title, due, notes)", "adds a reminder; due \"\" for none, a date or a time. The new id, or \"\"", ""),
        ("reminder_done(id)", "marks it done (in a file, its other lines are kept); false if declined or there is none "
         "with that id", ""),
        ("contacts_find(query)", "contacts whose name, email address, phone number or company has query in it, any case; "
         "\"\" for all: [{id, name, emails, phones, org}]", ""),
        ("contact_add(name, email, phone)", "adds a contact (the last word of name is the family name); email and phone "
         "may be \"\". The new id, or \"\"", ""),
    ]),
    ("Desktop", "The clipboard, notifications, and opening links, files and apps, on macOS, Windows, Linux and iOS. Each is an "
                "effect a reviewer sees: Clipboard(read), Clipboard(write), Notify, Open. VOW_AUDIT=FILE logs every action as a "
                "JSON line (clipboard text never, only its size); VOW_CONFIRM=1 asks on the terminal before each one that "
                "changes something, and with no terminal the answer is no. Linux uses wl-clipboard or xclip, notify-send, "
                "xdg-open and gtk-launch.", [
        ("clipboard_read()", "the text on the clipboard; \"\" when it holds none or cannot be read", ""),
        ("clipboard_write(text)", "puts text on the clipboard; false if declined or it could not", ""),
        ("clipboard_watch()", "from now on, next_event gives kind \"clipboard\" with the new text whenever it changes", ""),
        ("notify(title, body)", "shows a system notification; false if declined, notifications are off, or there is no "
         "desktop. iOS asks the person the first time. On macOS, a program inside an .app bundle (an --app build, or "
         "a binary in Something.app/Contents/MacOS, even when launchd starts it) posts as that app, with its name and "
         "icon, and clicking it opens the app; the first time macOS asks the person and notify waits up to a minute for "
         "the answer. Other programs show through osascript", ""),
        ("open_url(url)", "opens an http, https or mailto link in the person's browser or mail app. Anything else, and "
         "mailto links that attach files, are refused (false, with why on stderr)", ""),
        ("open_file(path)", "opens a document or folder with its usual app. Never a program, script or installer: those "
         "are refused (false). Not on iOS", ""),
        ("open_app(name)", "starts an app by plain name: \"Calculator\" on macOS, a desktop file id like \"firefox\" on "
         "Linux, an installed app like \"notepad\" on Windows. Never a path. Not on iOS", ""),
    ]),
    ("Event queue", "One loop, one event at a time, while timers, the clipboard, model calls, web calls and page calls "
                    "run alongside. Call next_event inside arena { } in the loop; keep(text) keeps text that must outlast "
                    "one event. A server gets the same timers and results from http_next.", [
        ("next_event()", "waits for the next LoopEvent: .kind is \"timer\", \"clipboard\", \"answer\", \"http\", "
         "\"redirect\", \"call\", \"model\", \"model_end\", \"stop\" (Escape, after stop_events) or \"shutdown\" (Ctrl-C or SIGTERM: leave the loop); .id is "
         "the timer, job, call or stream; .text the clipboard text, the result or the call's arguments as JSON; .name the "
         "pub fn a page called; .ok whether a job worked (.text then says why not); .code a web call's HTTP status. "
         "In an app, only fn main's loop takes events", ""),
        ("timer_every(ms)", "a timer that is due every ms milliseconds; its id comes back in each \"timer\" event", ""),
        ("timer_after(ms)", "a timer that is due once, after ms milliseconds", ""),
        ("timer_at(when)", "a timer that is due once at when, UTC as now_utc writes it (\"2026-12-24 09:00\", seconds "
         "optional); a time already past is due at once", ""),
        ("timer_stop(id)", "stops a timer", ""),
    ]),
    ("Start now, answer later", "Each starts slow work and returns its id at once; the result arrives later as one "
                                "event with that id, from next_event (or http_next). Anything the waiting form would "
                                "refuse (a host outside the function's Net, a bad header) is refused when it starts.", [
        ("ask_start(system, prompt)", "ask_system's question; the answer is an \"answer\" event (.ok false: .text says "
         "why)", ""),
        ("ask_json_start(system, prompt, shape)", "ask_json's question; its JSON comes back in an \"answer\" event", ""),
        ("decide_start(question, text)", "decide's question; the \"answer\" event's text is the probability of yes, "
         "e.g. \"0.9000\" (parse_f64)", ""),
        ("builtin", "classify_start(Union, text: str) -> i64", "Model", "classify's question, asked exactly as classify asks "
         "it (the same worked examples and recordings); the \"answer\" event's text is the label and its probability, "
         "e.g. \"Happy 0.9000\"", ""),
        ("embed_start(text)", "embed's text; the \"answer\" event's text is the vector as a JSON array", ""),
        ("decide_take(id)", "waits for decide_start's answer and gives it as decide would: the probability, or -1 if the "
         "call failed (it prints why). Start several kinds at once, then take each: they wait side by side. Each result "
         "is taken once, by its take or by next_event, not both; a take of anything else stops the program", ""),
        ("builtin", "classify_take(Union, id: i64, default: Union) -> Union", "Model", "waits for classify_start's answer and "
         "gives it as classify would; the default if the call failed", ""),
        ("builtin", "classify_p_take(Union, id: i64, default: Union) -> Classified[Union]", "Model", "like classify_take, "
         "as classify_p gives it", ""),
        ("embed_take(id)", "waits for embed_start's vector; empty (.len == 0) if the call failed, as try_embed", ""),
        ("http_start(method, url, headers, body)", "http_request's request; an \"http\" event with .code (the status) "
         "and the body as .text", ""),
        ("redirect_wait(port, page)", "listens on 127.0.0.1:port (this computer only) for one browser request, such as "
         "a sign-in's redirect back; answers it with page (HTML); the \"redirect\" event's text is its path and query. "
         "Gives up after 10 minutes (.ok false)", ""),
    ]),
    ("The page's reach (apps)", "An app's page reaches only its own files unless the program says otherwise, once, at "
                                "the top: page uses Net(\"host\"), Microphone, Camera, Screen, WebRTC;. The one host becomes the page's Content "
                                "Security Policy connect-src (https and wss only; every other host stays blocked, and on "
                                "Windows every other request is answered in the process). Microphone, Camera and Screen let the page's "
                                "getUserMedia and getDisplayMedia have those, granted for the app's own page alone; the system still "
                                "asks the person. WebRTC lets it make calls, to any address (the review card says so, vow.policy "
                                "must allow WebRTC, and the app has no sealed frame). Without WebRTC a page has "
                                "none, host or not: a call's media goes wherever its offer and answer say, which no CSP "
                                "covers, so the shell turns it off in the engine, in every frame (WebKit on macOS, iOS and "
                                "Linux); WebView2's Chromium cannot remove it, so there the page's script replaces it in every "
                                "frame, and underneath it reaches no address (no UDP, every TCP connection through a "
                                "proxy that answers nothing). Stream to the host over a WebSocket "
                                "instead. The review card says so: \"its page talks only to api.openai.com (https and wss, "
                                "no WebRTC); its page listens through the microphone\". Plain Net, a second host, a wildcard, an address, localhost, a port, "
                                "Net(read, ...) or any other effect is E0598; with --web it is E0550. Secret(\"NAME\", ...) lists the keys "
                                "the page may keep in the keychain itself (see below).", [
        B("page uses Net(\"api.openai.com\"), Microphone;", "",
          "live voice with OpenAI Realtime from the page: it streams the microphone over a WebSocket to "
          "wss://api.openai.com/v1/realtime with a short-lived key a pub fn mints (POST /v1/realtime/client_secrets with "
          "secret(\"OPENAI_API_KEY\", \"api.openai.com\")), so the real key never reaches the page. macOS and iOS "
          "(WKWebView), Windows (WebView2), Linux (WebKitGTK). An undeclared microphone is refused with NotAllowedError "
          "saying what to declare; RTCPeerConnection throws NotSupportedError pointing at the WebSocket; a web view "
          "without media capture (some Linux builds of WebKitGTK) answers NotSupportedError saying what to do instead"),
        B("page uses Microphone, Camera, Screen, WebRTC;", "",
          "a voice and video call from the page, such as GPT-Live: the page makes the offer (addTrack for the microphone, "
          "addTransceiver(\"video\", {direction: \"sendonly\"}), createDataChannel), passes it to a pub fn that posts it with "
          "secret(\"OPENAI_API_KEY\", \"api.openai.com\") and returns the answer, so the key stays in the program; "
          "replaceTrack(track or null) turns the camera or screen on and off. The whole app is examples/live_video. macOS, iOS "
          "(no screen sharing there) and Windows; most Linux builds of WebKitGTK have no WebRTC and the page is told so"),
        B("page \"call.html\" uses Microphone, Camera, Screen, WebRTC calls offer;", "",
          "a call in a second page, ui/call.html, so the app's own page keeps its sealed frame and has no WebRTC. The app's "
          "page (or its menu bar page) opens it with const c = vowPage(\"call.html\") and uses c.onmessage, c.send(text), "
          "c.close() and c.onclose; the second page has vowMain, the same. Nobody sees it; it captures, plays sound and keeps "
          "time with every window hidden. It may call only the pub fns after calls, and ends when either page closes it or "
          "the page that opened it reloads. vow.policy can allow it alone: allow WebRTC in \"ui/call.html\";. macOS for now; "
          "elsewhere c.onclose gives 1006 and says so"),
        B("page uses Secret(\"OPENAI_API_KEY\", \"STRIPE_KEY\");", "",
          "the page keeps these keys in the system keychain itself: await vowSecret.save(name, value) is true once it is "
          "kept, and vowSecret.forget(name) takes it out. The value goes from the page to the keychain without passing "
          "through any pub fn, main's loop or the log; the program then reads it with secret(name, host), which sends it "
          "only to that host. A name not listed here is refused. Use it for the settings field where a person pastes a key"),
    ]),
    ("Page calls (apps with fn main)", "In an app (vowc build --app) with fn main, main is the app's one loop: each "
                                      "vow.NAME(...) the page makes is a \"call\" event, answered now or later. "
                                      "Without fn main, page calls run their pub fn at once, as before. Under --mcp, "
                                      "a fn main that calls next_event is the server's loop the same way: each "
                                      "tools/call is a \"call\" event (an unknown tool or bad arguments are refused "
                                      "before main sees them), and when stdin closes next_event gives \"shutdown\" "
                                      "once every call is answered.", [
        ("run_call(id)", "runs the call's pub fn the usual way (arguments checked, contracts kept) and answers the page "
         "with its result or why it failed; may do whatever the app's pub fns may. false if the call was answered "
         "already", ""),
        ("reply(id, text)", "answers the call with text, as its pub fn would return it (JSON for a struct or list)", ""),
        ("reply_error(id, why)", "answers the call with an error: the page's promise rejects with why", ""),
        ("page_send(text)", "sends text to the page unasked; it arrives at each vow.on(text => ...) handler. Under "
         "--mcp it is an MCP log message on stdout: {\"jsonrpc\":\"2.0\",\"method\":\"notifications/message\","
         "\"params\":{\"level\":\"info\",\"logger\":\"page_send\",\"data\":TEXT}}", ""),
        ("menubar_icon(name)", "shows another picture in ui/ as the app's menu bar item, at once (vow-menubar made the "
         "item; it keeps that item's template setting); \"\" goes back to vow-menubar's own icon. Every screen's copy of "
         "the item changes, with the window open or closed, and nothing takes focus. false when there is no such item or picture (under --mcp, "
         "outside an app; for now, off macOS). Names stay inside ui/", "menubar_icon(\"busy.png\")"),
        ("page_picture(width)", "the app's own page as it looks now, a JPEG that many pixels wide (16 to 8192): no "
         "screen recording permission, and nothing of any other app's. \"\" when there is none (under --mcp; for now, "
         "off macOS)", ""),
    ]),
    ("Pointers and C", "For extern fn interop.", [
        B("panic(msg: str)", "", "stop with exit code 101"),
        ("cstr(s)", "NUL-terminated copy", ""),
        ("from_cstr(p)", "", ""),
        ("null_ptr()", "", ""),
        ("is_null(p)", "", ""),
    ]),
]


def _shown(effs):
    """Effects as a reader writes them: Alloc is left out, because the compiler works it out."""
    return ", ".join(sorted(e.rstrip("*") for e in effs if e.rstrip("*") != "Alloc"))


def entries():
    """Every documented entry as (group, signature, effects, note, example, is_std_name_or_None)."""
    out = []
    for title, _intro, items in GROUPS:
        for it in items:
            if it[0] == "builtin":
                _, sig, eff, note, ex = it
                out.append((title, sig, _shown(eff.split(", ") if eff else []), note, ex, None))
                continue
            head, note, ex = it
            name, args = head.split("(", 1)
            names = [a.strip() for a in args.rstrip(")").split(",") if a.strip()]
            params, ret, effs, _c = STD[name]
            assert len(names) == len(params), f"{name}: {len(names)} names for {len(params)} parameters"
            sig = f"{name}({', '.join(f'{n}: {t}' for n, t in zip(names, params))})" + (f" -> {ret}" if ret is not None else "")
            out.append((title, sig, _shown(effs), note, ex, name))
    return out


def example_program():
    """A Vow program that checks every pure example; it prints one line per failure."""
    lines = ["fn main() uses Io, Alloc {", "    var bad = 0;"]
    for _g, sig, eff, _note, ex, _name in entries():
        if ex and eff in ("", "Alloc"):
            lines.append(f"    if not ({ex}) {{ println({json_str(ex)}); bad += 1; }}")
    lines += ["    if bad > 0 { exit(1); }", '    println("ok");', "}"]
    return "\n".join(lines) + "\n"


def json_str(s):
    import json
    return json.dumps(s)


def missing():
    """Library functions with no entry here."""
    done = {e[5] for e in entries() if e[5]}
    return sorted(set(STD) - done)
