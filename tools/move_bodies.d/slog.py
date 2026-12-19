# The slog module's tables for tools/move_bodies.py (DESIGN 570/571)
# the module's singletons: defined once, in the library (one per process,
# also with a shared library), whatever their size or callers
FORCE_MOVE = {
    "sgcl/slog/logger.h": ("default_word",),                               # the default logger's word
    "sgcl/slog/collector_log.h": ("collector_queue", "collector_target"),  # the collector's lines and their logger
    "sgcl/slog/detail/output.h": ("waiting", "install_batch_hooks"),       # the per-worker batches, the hooks set once
    # the tests' doors into a hidden state, read through another handle (f._s->)
    "sgcl/slog/rotating_file.h": ("current",),
    "sgcl/slog/syslog.h": ("descriptor",),
}
# hidden states (DESIGN 571 point 2): the state struct, the handle's member
HIDDEN = {
    "sgcl/slog/memory.h": (("MemoryState", "_s"),),
    "sgcl/slog/os_log.h": (("OsLogState", "_s"),),
    "sgcl/slog/rotating_file.h": (("RotatingState", "_s"),),
    "sgcl/slog/syslog.h": (("SyslogState", "_s"), ("JournalState", "_s")),
}
# Exceptions to HIDDEN, their layout frozen instead (DESIGN 571 point 3), the
# asserts written by tools/layout_asserts.py from these tables: (header, the
# type as the layout dump names it, its name in the header)
#   LoggerState: the logger's variadic templates (info, with, log, ...) read
#     it inline, the level test of every record before its arguments are packed
#   LevelVarState: level_var::get and set, a relaxed atomic each, read by the
#     level test of every record of a logger made with it
LAYOUT_STATES = [
    ("sgcl/slog/logger.h", "sgcl::slog::detail::LoggerState", "LoggerState"),
    ("sgcl/slog/level.h", "sgcl::slog::detail::LevelVarState", "LevelVarState"),
]

# LAYOUT_HANDLES: (header, the type spelled in namespace sgcl) — the audit
# file's handle and its option and report structs (DESIGN 625)
LAYOUT_HANDLES = [
    ("sgcl/slog/audit.h", "slog::audit_options"),
    ("sgcl/slog/audit.h", "slog::audit_file"),
    ("sgcl/slog/audit.h", "slog::audit_report"),
]

# The include diet (DESIGN 572, 2026-10-13): the bodies over 3 lines that stayed
# for being called from a path kept inline: the rendering of a record (the text
# and JSON forms, escapes, numbers, times; a call per attribute now), the copies
# of a record's attributes, the logger's context, the output's batches and
# waits, the collector's log lines
_DIET = {
    "sgcl/slog/collector_log.h": ("collector_log", "cycle_line", "drain_collector", "log_collector_line", "trimmed",),
    "sgcl/slog/detail/output.h": ("_contended", "batch", "drain_quietly", "flush", "write_all_waiting", "write_waiting",),
    "sgcl/slog/detail/owned.h": ("_block", "attrs", "copy_list", "copy_value", "cut_text",),
    "sgcl/slog/detail/render.h": ("chars_of", "formatted", "go_text", "group_empty", "holds", "json_any", "json_error", "json_value",),
    "sgcl/slog/detail/text.h": ("civil_of", "duration_text", "float_json", "float_text", "json_escaped", "put_decimal", "put_digits", "put_exponent_form", "put_fixed_form", "put_offset", "put_uint", "put_wall", "shortest_digits", "text_escaped", "text_needs_quoting", "time_json", "time_text",),
    "sgcl/slog/detail/value.h": ("io_error_text",),
    "sgcl/slog/logger.h": ("build_context", "context_group", "context_with", "copy_levels", "fan_enabled", "logger", "scratch_gone",),
    "sgcl/slog/record.h": ("_group", "size", "type",),
    "sgcl/slog/syslog.h": ("local",),
}
for _h, _names in _DIET.items():
    FORCE_MOVE[_h] = tuple(FORCE_MOVE.get(_h, ())) + _names
# never moved: the generated layout asserts (tools/layout_asserts.py), the program's own check
KEEP = {"sgcl/slog/level.h": ("_abi_layout",), "sgcl/slog/logger.h": ("_abi_layout",)}
