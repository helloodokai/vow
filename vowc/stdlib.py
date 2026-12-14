"""Table-driven standard library (spec section 16).

Each entry: name -> (param types, return type or None, effects, C function).
The C function is called as  cfn([arena,] args..., file, line)  where slices are
passed as their struct value (VS_u8 for str). Functions that use Alloc get the arena.
Adding a library function = one line here + one C function in runtime/vow_std.h.
"""
from .types import STR, PTR, BOOL, I64, U8, F64, SliceT, ListT

A = {"Alloc"}
STD = {
    # ---- C interop
    "cstr":       ([STR], PTR, A, "vow_cstr"),
    "from_cstr":  ([PTR], STR, A, "vow_from_cstr"),
    "null_ptr":   ([], PTR, set(), "vow_null_ptr"),
    "is_null":    ([PTR], BOOL, set(), "vow_is_null"),

    # ---- files (Fs). Paths are text. Failures stop the program with a clear message
    # unless the function is a try_/exists form that reports failure as a value.
    "read_file":    ([STR], STR, A | {"Fs"}, "vow_read_file"),
    "try_read_file":([STR, STR], STR, A | {"Fs"}, "vow_try_read_file"),
    "write_file":   ([STR, STR], None, {"Fs"}, "vow_write_file"),
    "append_file":  ([STR, STR], None, {"Fs"}, "vow_append_file"),
    "file_exists":  ([STR], BOOL, {"Fs"}, "vow_file_exists"),
    "is_dir":       ([STR], BOOL, {"Fs"}, "vow_is_dir"),
    "file_size":    ([STR], I64, {"Fs"}, "vow_file_size"),
    "remove_file":  ([STR], BOOL, {"Fs"}, "vow_remove_file"),
    "make_dir":     ([STR], BOOL, {"Fs"}, "vow_make_dir"),
    "list_dir":     ([STR], ListT(STR), A | {"Fs"}, "vow_list_dir"),
    "read_stdin":   ([], STR, A | {"Io"}, "vow_read_stdin"),
    "read_line":    ([], STR, A | {"Io"}, "vow_read_line"),
    "eprintln":     ([STR], None, {"Io"}, "vow_eprintln"),

    # ---- processes and environment (Proc)
    "run":          ([STR], STR, A | {"Proc"}, "vow_run"),
    "run_status":   ([STR], I64, {"Proc"}, "vow_run_status"),
    "last_status":  ([], I64, {"Proc"}, "vow_last_status"),
    "env":          ([STR, STR], STR, A | {"Proc"}, "vow_env"),
    "arg":          ([I64], STR, A, "vow_arg_str"),
    "exit":         ([I64], None, {"Proc"}, "vow_exit"),
    "shell_quote":  ([STR], STR, A, "vow_shell_quote"),

    # ---- networking (Net). Sockets are i64 handles; -1 means failure.
    "tcp_listen":   ([I64], I64, {"Net"}, "vow_tcp_listen"),
    "tcp_accept":   ([I64], I64, {"Net"}, "vow_tcp_accept"),
    "tcp_connect":  ([STR, I64], I64, {"Net"}, "vow_tcp_connect"),
    "sock_read":    ([I64], STR, A | {"Net"}, "vow_sock_read"),
    "sock_write":   ([I64, STR], BOOL, {"Net"}, "vow_sock_write"),
    "sock_close":   ([I64], None, {"Net"}, "vow_sock_close"),
    "http_get":     ([STR], STR, A | {"Net"}, "vow_http_get"),
    "http_post":    ([STR, STR, STR], STR, A | {"Net"}, "vow_http_post"),

    # ---- JSON. Paths look like "user.tags.0". Missing values give the default.
    "json_raw":     ([STR, STR], STR, set(), "vow_json_raw"),
    "ask":          ([STR], STR, {"Model", "Alloc"}, "vow_ask"),
    "ask_system":   ([STR, STR], STR, {"Model", "Alloc"}, "vow_ask_system"),
    "json_str":     ([STR, STR, STR], STR, A, "vow_json_str"),
    "json_i64":     ([STR, STR, I64], I64, set(), "vow_json_i64"),
    "json_f64":     ([STR, STR, F64], F64, set(), "vow_json_f64"),
    "json_bool":    ([STR, STR, BOOL], BOOL, set(), "vow_json_bool"),
    "json_has":     ([STR, STR], BOOL, set(), "vow_json_has"),
    "json_len":     ([STR, STR], I64, set(), "vow_json_len"),
    "json_keys":    ([STR, STR], ListT(STR), A, "vow_json_keys"),
    "json_quote":   ([STR], STR, A, "vow_json_quote"),
    "json_valid":   ([STR], BOOL, set(), "vow_json_valid"),

    # ---- text (str is []u8 holding UTF-8; positions are byte offsets)
    "concat":      ([STR, STR], STR, A, "vow_concat"),
    "contains":    ([STR, STR], BOOL, set(), "vow_contains"),
    "find":        ([STR, STR], I64, set(), "vow_find"),
    "starts_with": ([STR, STR], BOOL, set(), "vow_starts_with"),
    "ends_with":   ([STR, STR], BOOL, set(), "vow_ends_with"),
    "trim":        ([STR], STR, set(), "vow_trim"),
    "to_upper":    ([STR], STR, A, "vow_to_upper"),
    "to_lower":    ([STR], STR, A, "vow_to_lower"),
    "replace":     ([STR, STR, STR], STR, A, "vow_replace"),
    "repeat":      ([STR, I64], STR, A, "vow_repeat"),
    "compare":     ([STR, STR], I64, set(), "vow_compare"),
    "parse_i64":   ([STR, I64], I64, set(), "vow_parse_i64"),
    "parse_f64":   ([STR, F64], F64, set(), "vow_parse_f64"),
    "is_i64":      ([STR], BOOL, set(), "vow_is_i64"),
    "byte_str":    ([U8], STR, A, "vow_byte_str"),
    "is_digit":    ([U8], BOOL, set(), "vow_is_digit"),
    "is_alpha":    ([U8], BOOL, set(), "vow_is_alpha"),
    "is_space":    ([U8], BOOL, set(), "vow_is_space"),
    "split":       ([STR, STR], ListT(STR), A, "vow_str_split"),
    "lines":       ([STR], ListT(STR), A, "vow_lines"),
    "words":       ([STR], ListT(STR), A, "vow_words"),
    "join":        ([ListT(STR), STR], STR, A, "vow_join"),
    # database (SQLite). Params bind to ? placeholders: never build SQL from user text.
    "db_open":     ([STR], I64, {"Db"}, "vow_db_open"),
    "db_close":    ([I64], None, {"Db"}, "vow_db_close"),
    "db_exec":     ([I64, STR, ListT(STR)], BOOL, {"Db"}, "vow_db_exec"),
    "db_query":    ([I64, STR, ListT(STR)], STR, A | {"Db"}, "vow_db_query"),
    "db_error":    ([I64], STR, A | {"Db"}, "vow_db_error"),
    "db_last_id":  ([I64], I64, {"Db"}, "vow_db_last_id"),
    "db_changes":  ([I64], I64, {"Db"}, "vow_db_changes"),
}
