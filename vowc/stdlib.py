"""Table-driven standard library (spec section 16).

Each entry: name -> (param types, return type or None, effects, C function).
The C function is called as  cfn([arena,] args..., file, line)  where slices are
passed as their struct value (VS_u8 for str). Functions that use Alloc get the arena.
Adding a library function = one line here, one C function in runtime/vow_std.h, and an entry
in vowc/stdlib_docs.py (the test suite fails until it has one; examples there are run).
"""
from .types import STR, PTR, BOOL, I64, U8, F64, SliceT, ListT, StructT, TypeVar

# Library structs: declared for every program, so library functions can return them.
# The C runtime uses them by these names (S_HttpResponse), so fields here are its contract.
STRUCTS = {
    "HttpResponse": [("status", I64), ("ok", BOOL), ("body", STR), ("headers", STR), ("error", STR), ("ms", I64)],
    "HttpRequest": [("method", STR), ("url", STR), ("headers", ListT(STR)), ("body", STR)],
    "HttpEvent": [("kind", STR), ("id", I64), ("method", STR), ("path", STR), ("query", STR), ("headers", STR),
                  ("body", STR), ("remote", STR), ("ok", BOOL), ("code", I64)],
}
HTTP_RESPONSE = StructT("HttpResponse")
HTTP_REQUEST = StructT("HttpRequest")
HTTP_EVENT = StructT("HttpEvent")
STRUCTS["ToolCall"] = [("id", STR), ("name", STR), ("input", STR)]
STRUCTS["ModelTurn"] = [("text", STR), ("calls", ListT(StructT("ToolCall"))), ("stop", STR), ("chat", STR),
                        ("tokens_in", I64), ("tokens_out", I64), ("ms", I64)]
STRUCTS["Decide"] = [("question", STR), ("text", STR)]   # one question for decide_all
STRUCTS["McpResult"] = [("ok", BOOL), ("text", STR), ("data", STR)]
STRUCTS["ModelUsage"] = [("calls", I64), ("tokens_in", I64), ("tokens_out", I64)]
GENERIC_STRUCTS = {"Classified": (["T"], [("label", TypeVar("T")), ("p", F64)])}   # classify_p: the label and how sure
# next_event: what happened, which one, its text; for a page call the pub fn's name (text: its arguments as JSON);
# for a result whether it worked (ok) and the HTTP status (code)
STRUCTS["LoopEvent"] = [("kind", STR), ("id", I64), ("name", STR), ("text", STR), ("ok", BOOL), ("code", I64)]
STRUCTS["Place"] = [("ok", BOOL), ("lat", F64), ("lon", F64), ("meters", F64)]
# realtime_next: "heard" (what the person said), "reply" (words of the spoken reply), "done", "timeout" or "closed" (text: why)
STRUCTS["RealtimeEvent"] = [("kind", STR), ("text", STR)]
STRUCTS["StreamPiece"] = [("text", STR), ("done", BOOL), ("error", STR), ("thinking", BOOL)]

A = {"Alloc"}
STD = {
    # ---- C interop
    "cstr":       ([STR], PTR, A, "vow_cstr"),
    "from_cstr":  ([PTR], STR, A, "vow_from_cstr"),
    "null_ptr":   ([], PTR, set(), "vow_null_ptr"),
    "is_null":    ([PTR], BOOL, set(), "vow_is_null"),

    # ---- files (Fs). Paths are text. Failures stop the program with a clear message
    # unless the function is a try_/exists form that reports failure as a value.
    "read_file":    ([STR], STR, A | {"Fs(read)"}, "vow_read_file"),
    "try_read_file":([STR, STR], STR, A | {"Fs(read)"}, "vow_try_read_file"),
    "write_file":   ([STR, STR], None, {"Fs(write)"}, "vow_write_file"),
    "append_file":  ([STR, STR], None, {"Fs(write)"}, "vow_append_file"),
    "file_exists":  ([STR], BOOL, {"Fs(read)"}, "vow_file_exists"),
    "is_dir":       ([STR], BOOL, {"Fs(read)"}, "vow_is_dir"),
    "file_size":    ([STR], I64, {"Fs(read)"}, "vow_file_size"),
    "remove_file":  ([STR], BOOL, {"Fs(write)"}, "vow_remove_file"),
    "remove_dir":   ([STR], BOOL, {"Fs(write)"}, "vow_remove_dir"),
    "make_dir":     ([STR], BOOL, {"Fs(write)"}, "vow_make_dir"),
    "list_dir":     ([STR], ListT(STR), A | {"Fs(read)"}, "vow_list_dir"),
    "real_path":    ([STR], STR, A | {"Fs(read)"}, "vow_real_path"),
    "path_join":    ([STR, STR], STR, A, "vow_path_join"),          # pure: text only, no file is touched
    "path_name":    ([STR], STR, set(), "vow_path_name"),
    "path_dir":     ([STR], STR, set(), "vow_path_dir"),
    "path_ext":     ([STR], STR, set(), "vow_path_ext"),   # symlinks followed, absolute; "" if missing
    "read_stdin":   ([], STR, A | {"Io"}, "vow_read_stdin"),
    "stdin_line":   ([], STR, A | {"Io"}, "vow_stdin_line"),
    "stdin_eof":    ([], BOOL, {"Io"}, "vow_stdin_eof"),
    "printed":      ([], STR, A, "vow_printed"),       # scenarios only: what they have printed so far
    "pow_f64":      ([F64, F64], F64, set(), "pow"),
    # time and dates (pure calendar maths; today_utc reads the clock)
    "today_utc":    ([], STR, A | {"Clock"}, "vow_today_utc"),
    "now_utc":      ([], STR, A | {"Clock"}, "vow_now_utc"),
    "now_local":    ([], STR, A | {"Clock"}, "vow_now_local"),
    "local_time":   ([STR], STR, A | {"Clock"}, "vow_local_time"),   # the machine's zone rules: what a reviewer should see
    "utc_time":     ([STR], STR, A | {"Clock"}, "vow_utc_time"),
    "sleep_ms":     ([I64], None, {"Clock"}, "vow_sleep_ms"),
    # devices: only an app (vowc build --app) has a camera; its frames go straight to the page as vow://app/_vow/camera
    "camera_start": ([I64, I64], BOOL, {"Camera"}, "vow_camera_start"),
    "camera_stop":  ([], None, {"Camera"}, "vow_camera_stop"),
    # ---- the desktop: clipboard, notifications, opening links, files and apps (VOW_AUDIT logs them, VOW_CONFIRM asks first)
    "clipboard_read":  ([], STR, A | {"Clipboard(read)"}, "vow_clipboard_read"),
    "clipboard_write": ([STR], BOOL, {"Clipboard(write)"}, "vow_clipboard_write"),
    "clipboard_watch": ([], None, {"Clipboard(read)"}, "vow_clipboard_watch"),
    "notify":       ([STR, STR], BOOL, {"Notify"}, "vow_notify"),
    "open_url":     ([STR], BOOL, {"Open"}, "vow_open_url"),
    "open_file":    ([STR], BOOL, {"Open"}, "vow_open_file"),
    "open_app":     ([STR], BOOL, {"Open"}, "vow_open_app"),
    # ---- calendar, reminders and contacts: the system's own on macOS and iOS, or folders of .ics and .vcf files
    "calendar_events": ([STR, STR], STR, A | {"Calendar(read)"}, "vow_calendar_events"),
    "calendar_add":    ([STR, STR, STR, STR], STR, A | {"Calendar(write)"}, "vow_calendar_add"),
    "reminders":       ([BOOL], STR, A | {"Reminders(read)"}, "vow_reminders"),
    "reminder_add":    ([STR, STR, STR], STR, A | {"Reminders(write)"}, "vow_reminder_add"),
    "reminder_done":   ([STR], BOOL, {"Reminders(write)"}, "vow_reminder_done"),
    "contacts_find":   ([STR], STR, A | {"Contacts(read)"}, "vow_contacts_find"),
    "contact_add":     ([STR, STR, STR], STR, A | {"Contacts(write)"}, "vow_contact_add"),
    # ---- drawing on top of the screen (a see-through window that clicks pass through)
    "overlay_box":   ([I64, I64, I64, I64, STR], BOOL, {"Overlay"}, "vow_ov_box"),
    "overlay_text":  ([I64, I64, STR], BOOL, {"Overlay"}, "vow_ov_text"),
    "overlay_clear": ([], BOOL, {"Overlay"}, "vow_ov_clear"),
    # ---- the person picks files; Fs(read, picked) and Fs(write, picked) reach only those
    "pick_file":     ([STR], STR, A | {"Pick"}, "vow_pick_file"),
    "pick_folder":   ([STR], STR, A | {"Pick"}, "vow_pick_folder"),
    "pick_save":     ([STR, STR], STR, A | {"Pick"}, "vow_pick_save"),
    # ---- speech on this device, and the microphone (WAVs are 16 kHz mono 16-bit)
    "speak":         ([STR], BOOL, {"Speech"}, "vow_sp_speak"),
    "speech_wav":    ([STR], STR, A | {"Speech"}, "vow_sp_wav"),
    "transcribe":    ([STR], STR, A | {"Speech"}, "vow_sp_transcribe"),
    "record_audio":  ([I64], STR, A | {"Microphone"}, "vow_sp_record"),
    # ---- where this device is, and the person's photos (read only)
    "location":      ([], StructT("Place"), {"Location"}, "vow_loc_here"),
    "photos":        ([I64], STR, A | {"Photos"}, "vow_photos_list"),
    "photo_data":    ([STR], STR, A | {"Photos"}, "vow_photo_data"),
    # ---- is the person really there: the system's own fingerprint, face or password check
    "verify_user":   ([STR], BOOL, {"Presence"}, "vow_verify_user"),
    # ---- running later, while the program is closed (launchd, systemd timers, Task Scheduler); only ever itself
    "schedule_add":    ([STR, STR, ListT(STR)], BOOL, {"Schedule(write)"}, "vow_sch_add"),
    "schedule_remove": ([STR], BOOL, {"Schedule(write)"}, "vow_sch_remove"),
    "schedules":       ([], STR, A | {"Schedule(read)"}, "vow_sch_list"),
    "scheduled_as":    ([], STR, A, "vow_sch_as"),
    # ---- seeing the screen and controlling the computer (Screen("App") and Control("App") name the apps it may touch)
    "screen_size":   ([], STR, A | {"Screen*"}, "vow_ctl_screen_size"),
    "screen_shot":   ([STR, I64], STR, A | {"Screen*"}, "vow_ctl_screen_shot"),
    "windows":       ([], STR, A | {"Screen*"}, "vow_ctl_windows"),
    "ui_find":       ([STR, STR], STR, A | {"Screen*"}, "vow_ctl_ui_find"),
    "ui_text":       ([STR], STR, A | {"Screen*"}, "vow_ctl_ui_text"),
    "front_app":     ([], STR, A | {"Screen*"}, "vow_ctl_front_app"),
    "screen_room":   ([STR], STR, A | {"Screen*"}, "vow_ctl_screen_room"),
    "window_focus":  ([STR], BOOL, {"Control*"}, "vow_ctl_window_focus"),
    "window_place":  ([STR, I64, I64, I64, I64], BOOL, {"Control*"}, "vow_ctl_window_place"),
    "stop_events":    ([], None, {"Control*"}, "vow_ctl_stop_events"),
    "control_resume": ([], None, {"Control*"}, "vow_ctl_control_resume"),
    "mouse_click":   ([I64, I64], BOOL, {"Control*"}, "vow_ctl_mouse_click"),
    "type_text":     ([STR], BOOL, {"Control*"}, "vow_ctl_type_text"),
    "press_keys":    ([STR], BOOL, {"Control*"}, "vow_ctl_press_keys"),
    "ui_press":      ([STR, STR], BOOL, {"Control*"}, "vow_ctl_ui_press"),
    "ui_scroll":     ([STR, I64], BOOL, {"Control*"}, "vow_ctl_ui_scroll"),
    # ---- the event queue: one loop, one event at a time, while timers, the clipboard and models run alongside
    "timer_every":  ([I64], I64, {"Clock"}, "vow_timer_every"),
    "timer_after":  ([I64], I64, {"Clock"}, "vow_timer_after"),
    "timer_stop":   ([I64], None, {"Clock"}, "vow_timer_stop"),
    "timer_at":     ([STR], I64, {"Clock"}, "vow_timer_at"),
    "next_event":   ([], StructT("LoopEvent"), A, "vow_next_event"),
    # start now, answer later: each returns an id; the result is one event with that id (next_event, http_next)
    "ask_start":      ([STR, STR], I64, {"Model"}, "vow_ask_start"),
    "ask_json_start": ([STR, STR, STR], I64, {"Model"}, "vow_ask_json_start"),
    "decide_start":   ([STR, STR], I64, {"Model"}, "vow_decide_start"),
    "decide_take":    ([I64], F64, {"Model"}, "vow_decide_take"),
    "embed_start":    ([STR], I64, {"Model"}, "vow_embed_start"),
    "embed_take":     ([I64], SliceT(F64), {"Model", "Alloc"}, "vow_embed_take"),
    "http_start":     ([STR, STR, ListT(STR), STR], I64, {"Net*"}, "vow_http_start"),
    "redirect_wait":  ([I64, STR], I64, {"Net*"}, "vow_redirect_wait"),
    # an app with fn main: page calls are "call" events; answer each, now or later
    "reply":          ([I64, STR], BOOL, {"Ui"}, "vow_reply"),
    "reply_error":    ([I64, STR], BOOL, {"Ui"}, "vow_reply_error"),
    "run_call":       ([I64], BOOL, {"Ui"}, "vow_run_call"),
    "page_send":      ([STR], BOOL, {"Ui"}, "vow_page_send"),
    "menubar_icon":   ([STR], BOOL, {"Ui"}, "vow_menubar_icon"),
    "page_picture":   ([I64], STR, A | {"Ui"}, "vow_page_picture"),
    "date_days":    ([STR], I64, set(), "vow_date_days"),
    "date_valid":   ([STR], BOOL, set(), "vow_date_valid"),
    "date_from_days": ([I64], STR, A | set(), "vow_date_from_days"),
    "date_add_days": ([STR, I64], STR, A | set(), "vow_date_add_days"),
    "date_weekday": ([STR], I64, set(), "vow_date_weekday"),
    "read_line":    ([], STR, A | {"Io"}, "vow_read_line"),
    "eprintln":     ([STR], None, {"Io"}, "vow_eprintln"),
    "log_debug":    ([STR], None, {"Io"}, "vow_log_debug"),
    "log_info":     ([STR], None, {"Io"}, "vow_log_info"),
    "log_warn":     ([STR], None, {"Io"}, "vow_log_warn"),
    "log_error":    ([STR], None, {"Io"}, "vow_log_error"),

    # ---- processes and environment (Proc)
    "run":          ([STR], STR, A | {"Proc"}, "vow_run"),
    "run_status":   ([STR], I64, {"Proc"}, "vow_run_status"),
    "last_status":  ([], I64, {"Proc"}, "vow_last_status"),
    "env":          ([STR, STR], STR, A | {"Env"}, "vow_env"),
    "local_addresses": ([], ListT(STR), A | {"Env"}, "vow_local_addresses"),
    "secret":       ([STR, STR], STR, A | {"Secret"}, "vow_secret"),
    "has_secret":   ([STR], BOOL, {"Secret"}, "vow_has_secret"),
    "keychain_set": ([STR, STR], BOOL, {"Secret"}, "vow_keychain_set"),
    "keychain_delete": ([STR], BOOL, {"Secret"}, "vow_keychain_delete"),
    "ask_secret":   ([STR, STR], BOOL, {"Secret", "Io"}, "vow_ask_secret"),
    "arg":          ([I64], STR, A, "vow_arg_str"),
    "exit":         ([I64], None, {"Io"}, "vow_exit"),       # ends this program with a status: talking to the caller, like printing
    "shell_quote":  ([STR], STR, A, "vow_shell_quote"),

    # ---- networking (Net). Sockets are i64 handles; -1 means failure.
    "tcp_listen":   ([I64], I64, {"Net*(write)"}, "vow_tcp_listen"),
    "listen_port":  ([I64], I64, {"Net*(write)"}, "vow_listen_port"),
    # the HTTP server: one loop, every connection handled side by side by the runtime
    "http_listen":       ([I64], I64, {"Net*(write)"}, "vow_http_listen"),
    "http_next":         ([I64], HTTP_EVENT, A | {"Net*(write)"}, "vow_http_next"),
    "http_respond":      ([I64, I64, ListT(STR), STR], BOOL, {"Net*(write)"}, "vow_http_respond"),
    "http_stream_start": ([I64, I64, ListT(STR)], BOOL, {"Net*(write)"}, "vow_http_stream_start"),
    "http_stream_send":  ([I64, STR], BOOL, {"Net*(write)"}, "vow_http_stream_send"),
    "http_stream_end":   ([I64], BOOL, {"Net*(write)"}, "vow_http_stream_end"),
    "sse_event":         ([STR], STR, A, "vow_sse_event"),
    "query_value":       ([STR, STR, STR], STR, A, "vow_query_value"),
    "path_match":        ([STR, STR], BOOL, set(), "vow_path_match"),
    "path_param":        ([STR, STR, STR], STR, A, "vow_path_param"),
    "keep":              ([STR], STR, set(), "vow_keep"),
    "ws_accept":         ([I64], BOOL, {"Net*(write)"}, "vow_ws_accept"),
    "ws_connect":        ([STR], I64, {"Net*(write)"}, "vow_ws_connect"),
    "ws_connect_with":   ([STR, ListT(STR)], I64, {"Net*(write)"}, "vow_ws_connect_with"),
    "ws_to_page":        ([I64], I64, {"Net*(write)", "Ui"}, "vow_ws_to_page"),
    "ws_next":           ([I64, I64], HTTP_EVENT, A | {"Net*(write)"}, "vow_ws_next"),
    "ws_send":           ([I64, STR], BOOL, {"Net*(write)"}, "vow_ws_send"),
    "ws_close":          ([I64], None, {"Net*(write)"}, "vow_ws_close"),
    "tcp_accept":   ([I64], I64, {"Net*(write)"}, "vow_tcp_accept"),
    "tcp_connect":  ([STR, I64], I64, {"Net*(write)"}, "vow_tcp_connect"),
    "sock_read":    ([I64], STR, A | {"Net*(write)"}, "vow_sock_read"),
    "sock_write":   ([I64, STR], BOOL, {"Net*(write)"}, "vow_sock_write"),
    "sock_close":   ([I64], None, {"Net*(write)"}, "vow_sock_close"),
    "http_request": ([STR, STR, ListT(STR), STR], HTTP_RESPONSE, A | {"Net*"}, "vow_http_request"),
    "http_get":     ([STR], STR, A | {"Net*"}, "vow_http_get"),
    "http_all":     ([ListT(HTTP_REQUEST)], ListT(HTTP_RESPONSE), A | {"Net*"}, "vow_http_all"),
    "http_get_all": ([ListT(STR)], ListT(HTTP_RESPONSE), A | {"Net*"}, "vow_http_get_all"),
    "http_post":    ([STR, STR, STR], STR, A | {"Net*(write)"}, "vow_http_post"),
    "http_send":    ([STR, STR, ListT(STR), STR], STR, A | {"Net*"}, "vow_http_send"),
    "http_read":    ([I64], STR, A | {"Net*(write)"}, "vow_http_read"),
    "http_method":  ([STR], STR, A, "vow_http_method"),
    "http_path":    ([STR], STR, A, "vow_http_path"),
    "http_header":  ([STR, STR], STR, A, "vow_http_header"),
    "http_body":     ([STR], STR, A, "vow_http_body"),
    "http_reply":   ([I64, I64, STR], None, {"Net*(write)"}, "vow_http_reply"),
    "http_reply_json": ([I64, I64, STR], None, {"Net*(write)"}, "vow_http_reply_json"),
    "http_reply_html": ([I64, I64, STR], None, {"Net*(write)"}, "vow_http_reply_html"),

    # ---- JSON. Paths look like "user.tags.0". Missing values give the default.
    "json_raw":     ([STR, STR], STR, set(), "vow_json_raw"),
    "ask":          ([STR], STR, {"Model", "Alloc"}, "vow_ask"),
    "ask_system":   ([STR, STR], STR, {"Model", "Alloc"}, "vow_ask_system"),
    "try_ask_system": ([STR, STR, STR], STR, {"Model", "Alloc"}, "vow_try_ask_system"),
    "decide":       ([STR, STR], F64, {"Model"}, "vow_decide"),
    "decide_all":   ([ListT(StructT("Decide"))], ListT(F64), A | {"Model"}, "vow_decide_all"),
    "choose":       ([STR, ListT(STR)], I64, {"Model"}, "vow_choose"),
    "ask_json":     ([STR, STR, STR], STR, {"Model", "Alloc"}, "vow_ask_json"),
    "try_ask_json": ([STR, STR, STR, STR], STR, {"Model", "Alloc"}, "vow_try_ask_json"),
    "try_ask_json_image": ([STR, STR, STR, STR, STR], STR, {"Model", "Alloc"}, "vow_try_ask_json_image"),
    "ask_image":    ([STR, STR], STR, {"Model", "Alloc", "Fs(read)"}, "vow_ask_image"),
    "chat_new":     ([STR], STR, A, "vow_chat_new"),
    "chat_add":     ([STR, STR, STR], STR, A, "vow_chat_add"),
    "chat_add_image": ([STR, STR, STR], STR, A | {"Fs(read)"}, "vow_chat_add_image"),
    "chat_model":   ([STR, STR], STR, A, "vow_chat_model"),
    "chat_tool_result": ([STR, STR, STR], STR, A, "vow_chat_tool_result"),
    "chat_turn":    ([STR, ListT(STR)], StructT("ModelTurn"), {"Model", "Alloc"}, "vow_chat_turn"),
    "chat_stream":  ([STR], I64, {"Model", "Alloc"}, "vow_chat_stream"),
    "chat_stream_next": ([I64], STR, {"Model", "Alloc"}, "vow_chat_stream_next"),
    "chat_stream_poll": ([I64], StructT("StreamPiece"), {"Model", "Alloc"}, "vow_chat_stream_poll"),
    "chat_stream_stop": ([I64], None, {"Model"}, "vow_chat_stream_stop"),
    "realtime_open":  ([STR], I64, {"Model", "Speech"}, "vow_live_open"),
    "realtime_listen": ([I64], BOOL, {"Model", "Microphone"}, "vow_live_listen"),
    "realtime_say":   ([I64, STR], BOOL, {"Model"}, "vow_live_say"),
    "realtime_next":  ([I64, I64], StructT("RealtimeEvent"), {"Model", "Alloc"}, "vow_live_next"),
    "realtime_close": ([I64], None, {"Model"}, "vow_live_close"),
    "chat_search":  ([STR, BOOL], STR, A, "vow_chat_search"),
    "chat_think":   ([STR, BOOL], STR, A, "vow_chat_think"),
    "model_set":    ([STR, STR], BOOL, {"Model"}, "vow_model_set"),
    "model_setting": ([STR], STR, {"Model", "Alloc"}, "vow_model_setting"),
    "tool":         ([STR, STR, STR], STR, A, "vow_tool"),
    "mcp_start":    ([STR], I64, {"Proc"}, "vow_mcp_start"),
    "mcp_connect":  ([STR], I64, {"Net*(write)"}, "vow_mcp_connect"),
    "mcp_tools":    ([I64], ListT(STR), {"Mcp", "Alloc"}, "vow_mcp_tools"),
    "mcp_call":     ([I64, STR, STR], StructT("McpResult"), {"Mcp", "Alloc"}, "vow_mcp_call"),
    "mcp_close":    ([I64], None, {"Mcp"}, "vow_mcp_close"),
    "json_schema":  ([STR], STR, A, "vow_json_schema"),
    "embed":        ([STR], SliceT(F64), {"Model", "Alloc"}, "vow_embed"),
    "try_embed":    ([STR], SliceT(F64), {"Model", "Alloc"}, "vow_try_embed"),
    "cosine":       ([SliceT(F64), SliceT(F64)], F64, set(), "vow_cosine"),
    "vec_json":     ([SliceT(F64)], STR, A, "vow_vec_json"),
    "json_vec":     ([STR, STR], SliceT(F64), A, "vow_json_vec"),
    "model_usage":  ([], StructT("ModelUsage"), {"Model"}, "vow_model_usage"),
    "json_str":     ([STR, STR, STR], STR, A, "vow_json_str"),
    "json_i64":     ([STR, STR, I64], I64, set(), "vow_json_i64"),
    "json_f64":     ([STR, STR, F64], F64, set(), "vow_json_f64"),
    "json_bool":    ([STR, STR, BOOL], BOOL, set(), "vow_json_bool"),
    "json_has":     ([STR, STR], BOOL, set(), "vow_json_has"),
    "json_len":     ([STR, STR], I64, set(), "vow_json_len"),
    "json_keys":    ([STR, STR], ListT(STR), A, "vow_json_keys"),
    "json_quote":   ([STR], STR, A, "vow_json_quote"),
    "json_valid":   ([STR], BOOL, set(), "vow_json_valid"),

    # ---- hashing, signing, encoding (pure) and secure randomness (Rand, from the operating system)
    "sha256":           ([STR], STR, A, "vow_sha256"),
    "hmac_sha256":      ([STR, STR], STR, A, "vow_hmac_sha256"),
    "secure_equal":     ([STR, STR], BOOL, set(), "vow_secure_equal"),
    "webhook_ok":       ([STR, STR, STR, STR, STR], BOOL, {"Clock"}, "vow_webhook_ok"),
    "hex_encode":       ([STR], STR, A, "vow_hex_encode"),
    "hex_decode":       ([STR], STR, A, "vow_hex_decode"),
    "base64_encode":    ([STR], STR, A, "vow_base64_encode"),
    "base64url_encode": ([STR], STR, A, "vow_base64url_encode"),
    "base64_decode":    ([STR], STR, A, "vow_base64_decode"),
    "url_encode":       ([STR], STR, A, "vow_url_encode"),
    "url_decode":       ([STR], STR, A, "vow_url_decode"),
    "random_token":     ([I64], STR, A | {"Rand"}, "vow_random_token"),
    "uuid":             ([], STR, A | {"Rand"}, "vow_uuid"),
    "seal":             ([STR, STR], STR, A | {"Rand"}, "vow_seal"),
    "unseal":           ([STR, STR, STR], STR, A, "vow_unseal"),

    # ---- regular expressions (linear time, no backtracking); text first so line.re_test(p) reads well
    "re_test":     ([STR, STR], BOOL, set(), "vow_re_test"),
    "re_valid":    ([STR], BOOL, set(), "vow_re_valid"),
    "re_find":     ([STR, STR], STR, set(), "vow_re_find"),
    "re_find_all": ([STR, STR], ListT(STR), A, "vow_re_find_all"),
    "re_groups":   ([STR, STR], ListT(STR), A, "vow_re_groups"),
    "re_split":    ([STR, STR], ListT(STR), A, "vow_re_split"),
    "re_replace":  ([STR, STR, STR], STR, A, "vow_re_replace"),

    # ---- CSV: rows as the same JSON db_query returns
    "csv_parse":   ([STR], STR, A, "vow_csv_parse"),
    "csv_rows":    ([STR], STR, A, "vow_csv_rows"),
    "csv_line":    ([ListT(STR)], STR, A, "vow_csv_line"),

    # ---- gzip and ZIP (no library; works in a page too)
    "gzip":        ([STR], STR, A, "vow_gzip"),
    "gunzip":      ([STR], STR, A, "vow_gunzip"),
    "zip_names":   ([STR], ListT(STR), A, "vow_zip_names"),
    "zip_read":    ([STR, STR], STR, A, "vow_zip_read"),
    "zip_write":   ([ListT(STR), ListT(STR)], STR, A, "vow_zip_write"),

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
    "db_open":     ([STR], I64, {"Db*"}, "vow_db_open"),
    "db_close":    ([I64], None, {"Db*"}, "vow_db_close"),
    "db_exec":     ([I64, STR, ListT(STR)], BOOL, {"Db(write)"}, "vow_db_exec"),
    "db_query":    ([I64, STR, ListT(STR)], STR, A | {"Db(read)"}, "vow_db_query"),
    "db_error":    ([I64], STR, A | {"Db*"}, "vow_db_error"),
    "db_last_id":  ([I64], I64, {"Db*"}, "vow_db_last_id"),
    "db_changes":  ([I64], I64, {"Db*"}, "vow_db_changes"),
}
