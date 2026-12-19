# The io module's tables for tools/move_bodies.py (DESIGN 570/571)
#
# The conversion of io was made in three steps (2026-10-12, package cm-a):
# by hand before the tool (the stream tables of a hidden state made by the
# library: stream.h make_reader_table, file.h and pty.h declare the
# specializations; FileAccess::with_fd through a call into the library;
# FileAccess::from_descriptor for the library's other modules;
# SGCL_INLINE_HOT taken off the handles' members that reach a hidden state
# through _get(), which the tool does not see), the tool with these tables,
# and by hand after it (MappedRegion, whose header moves no other body, to
# src/io/detail/mapped_region_state.h; the tables' specializations in
# src/io/file.cpp and src/io/pty.cpp; io::stdin, stdout and stderr defined
# once, in src/io/os.cpp).
_FILE_METHODS = ("read", "async_read", "write", "async_write", "seek", "close", "is_closed", "read_at", "async_read_at",
                 "write_at", "async_write_at", "sync", "async_sync", "sync_data", "async_sync_data", "barrier", "async_barrier",
                 "allocate", "async_allocate", "truncate", "async_truncate", "stat", "chmod", "async_chmod", "chown",
                 "async_chown", "fd", "path", "is_nonblocking", "_get")
FORCE_MOVE = {
    # the module's singletons: defined once, in the library (one per
    # process, also with a shared library), whatever their size or callers
    "sgcl/io/error.h": ("category",),                 # the error category: compared by its address
    "sgcl/io/detail/fork_lock.h": ("fork_lock",),     # the lock of the descriptors against a fork
    "sgcl/io/os.h": ("sysdir_answer",                 # the system's directories, asked once each
                     # the standard streams' files (FileState, hidden)
                     "read", "async_read", "write", "async_write", "file", "dup_for_child", "_get", "_held"),
    # the handles' calls into a hidden state through _get() or another
    # handle (f._state->, self._state), which the tool does not see
    "sgcl/io/file.h": _FILE_METHODS + ("dup_for_child", "released", "with_fd_call", "from_descriptor"),
    "sgcl/io/pty.h": ("read", "async_read", "write", "async_write", "close", "is_closed", "start", "resize", "size",
                      "name", "terminal", "fd", "_get"),
    "sgcl/io/exec.h": ("pid", "signal", "kill", "wait", "async_wait", "release", "_get"),
    "sgcl/io/library.h": ("address", "close", "is_closed", "path", "_get"),
    "sgcl/io/line_editor.h": ("_co_read", "_finish"),
    "sgcl/io/mapping.h": ("data", "writable_data", "size", "flush", "close", "is_closed", "_get", "map_handle", "map_fd", "map"),
    "sgcl/io/shared_memory.h": ("data", "size", "close", "is_closed", "_get", "create", "open"),
}
# the library's private headers a source includes after its header: the
# hidden states its moved bodies read
EXTRA_INCLUDES = {
    "sgcl/io/os.h": ("src/io/file_state.h",),
    "sgcl/io/mapping.h": ("src/io/detail/mapped_region_state.h",),
    "sgcl/io/shared_memory.h": ("src/io/detail/mapped_region_state.h",),
}
# hidden states (DESIGN 571 point 2): the state struct, the handle's member
# (MappedRegion, of io::mapping and io::shared_memory, hidden by hand: above)
HIDDEN = {
    "sgcl/io/file.h": (("FileState", "_state"),),
    "sgcl/io/pty.h": (("PtyState", "_state"),),
    "sgcl/io/exec.h": (("ProcessState", "_state"),),
    "sgcl/io/library.h": (("LibraryState", "_state"),),
    "sgcl/io/line_editor.h": (("LineEditorState", "_state"),),
    "sgcl/io/progress.h": (("ProgressState", "_state"),),
}
# Exceptions to HIDDEN, their layout frozen instead (DESIGN 571 point 3), the
# asserts written by tools/layout_asserts.py from LAYOUT_STATES: (header, the
# type as the layout dump names it, its name in the header)
#   BufferedReaderState, BufferedWriterState: the buffered reads and writes
#     of a byte, a line, a few bytes, inline (per element)
#   BufferState: io::buffer's write and read, an append or a copy of a few
#     bytes, inline (the in-memory stream written piece by piece)
#   GlobState: glob_pattern::match, called per path (a walk, a filter), and
#     the compiled form the tests read (tests/io/deep_walks.cpp)
# The handles and plain structs of io whose sizes the programs see
# (tools/layout_asserts.py: sizeof and alignof at the end of the header)
LAYOUT_HANDLES = [
    ("sgcl/io/simulated_disk.h", "io::simulated_disk"),
    ("sgcl/io/simulated_disk.h", "io::simulated_disk::options"),
    ("sgcl/io/simulated_disk.h", "io::simulated_disk::statistics"),
    ("sgcl/io/fs_file.h", "io::open_mode"),
    ("sgcl/io/fs_file.h", "io::info_change"),
    ("sgcl/io/fs_file.h", "io::fs_file"),
    ("sgcl/io/virtual_fs.h", "io::memory_fs_options"),
    ("sgcl/io/follow.h", "io::follow_options"),
    ("sgcl/io/follow.h", "io::follower"),
]

LAYOUT_STATES = [
    ("sgcl/io/buffered.h", "sgcl::io::detail::BufferedReaderState", "BufferedReaderState"),
    ("sgcl/io/buffered.h", "sgcl::io::detail::BufferedWriterState", "BufferedWriterState"),
    ("sgcl/io/stream.h", "sgcl::io::detail::BufferState", "BufferState"),
    ("sgcl/io/glob.h", "sgcl::io::detail::GlobState", "GlobState"),
]

# The include diet (DESIGN 572, 2026-10-13): the bodies over 3 lines that stayed
# for being called from a path kept inline, or under an SGCL_INLINE_HOT that no
# per-element path asks for (a system call, a file system operation, the
# environment, a process started, an option parsed, a pattern compiled: the
# marker taken off), and the coroutines (DESIGN 572: no non-template coroutine
# body in a public header). Kept inline (KEEP, below): buffered_reader::read,
# buffered_writer::write and buffer::read, the per-element reads and writes their
# frozen states are for (LAYOUT_STATES)
_DIET = {
    "sgcl/io/buffered.h": ("_async_fill", "_async_fill_tail", "_block_flush", "_block_read_until", "_block_skip_token", "_co_flush", "_co_read_until", "_co_skip_token", "_failed", "_find", "_rest", "_skip_to", "async_close", "async_lines", "async_read", "async_write", "close", "discard", "lines", "peek"),
    "sgcl/io/desktop.h": ("has_scheme", "not_an_option"),
    "sgcl/io/detail/beneath.h": ("discard", "operator=", "reset", "safe_mode"),
    "sgcl/io/detail/bytes.h": ("_room",),
    "sgcl/io/detail/descriptor.h": ("_arm", "_begin", "_expire", "_result", "close", "wait", "wait_failure"),
    "sgcl/io/detail/go_text.h": ("go_is_print", "go_parse_bool", "go_quote"),
    "sgcl/io/detail/path.h": ("is_local_path", "link_stays_inside"),
    "sgcl/io/detail/posix_serial.h": ("speed_code",),
    "sgcl/io/error.h": ("error",),
    "sgcl/io/exec.h": ("Spawn", "_addchdir", "_await_copies", "_block_combined_output", "_block_output", "_block_run", "_block_wait", "_capture_combined", "_capture_output", "_captured", "_child_end", "_co_combined_output", "_co_output", "_co_run", "_co_wait", "_copy_in", "_copy_out", "_dup", "_finish", "_input", "_null", "_output", "_signal_name", "_spawn_forked", "_valid", "_watch_stop", "arrange", "close_child_ends", "command", "look_path", "operator=", "process_state", "spawn", "start", "to_string", "~Spawn"),
    "sgcl/io/file.h": ("_block_append_file", "_block_read_file", "_block_read_lines", "_block_read_open_file", "_block_read_text", "_block_write_file", "_co_append_file", "_co_write_file", "barrier_sync", "data_sync", "full_sync", "full_sync_retry", "is_nonblocking_fd", "make_temp_dir", "no_sigpipe", "pipe", "preallocate", "set_nonblocking_fd", "temp_file", "temp_name", "temp_root"),
    "sgcl/io/flags.h": ("_check_name", "_find", "_link", "_positional", "_usage", "add_command", "flags", "parse_flags", "usage"),
    "sgcl/io/fs.h": ("_block_read_dir", "_close_level", "_copy_regular", "_enter", "_not_directory", "_read_dir_into", "_remove_all", "_type_at", "chmod", "chown", "clear", "copies_into_itself", "copy_bytes_of", "copy_dir", "copy_file", "disk_usage", "entry", "exists", "info_of", "is_directory", "is_regular", "lchown", "link", "lstat", "mkdir", "mkdir_all", "read_link", "remove", "remove_all", "rename", "scan_tree", "small_file", "stat", "stat_times", "symlink", "type_of"),
    "sgcl/io/glob.h": ("_descendants", "_is_dir", "_is_real_dir", "_join", "_one_step", "_refused", "_step", "_yield", "glob", "glob_add", "glob_class_end", "glob_compile", "glob_component", "glob_expand", "glob_generate", "glob_match", "glob_match_plain", "glob_mul", "glob_visible", "glob_walk", "run"),
    "sgcl/io/library.h": ("library_file_name",),
    "sgcl/io/limits.h": ("resource_number",),
    "sgcl/io/line_editor.h": ("LineEditing", "_move", "start"),
    "sgcl/io/lock.h": ("co_lock_file", "co_lock_path", "file_lock", "lock_once", "operator=", "unlock", "unlock_once"),
    "sgcl/io/mapping.h": ("map_range",),
    "sgcl/io/os.h": ("_held", "args", "chdir", "clean_below", "data_dir", "desktop_dir", "documents_dir", "downloads_dir", "env", "executable", "exit", "getenv", "home_dir", "hostname", "pictures_dir", "setenv", "state_dir", "unsetenv", "working_dir"),
    "sgcl/io/path.h": ("abs", "base", "clean", "dir", "glob", "glob_in", "glob_walk", "is_clean", "match_element", "split", "there_by_elements", "under", "valid_pattern"),
    "sgcl/io/serial.h": ("async_drain", "async_read", "async_write", "close", "read", "write"),
    "sgcl/io/shared_memory.h": ("remove", "shared_name", "valid_shared_name"),
    "sgcl/io/shell.h": ("shell_quote", "shell_safe"),
    "sgcl/io/stream.h": ("_consume", "_write_at", "async_read", "async_write", "seek", "write", "write_on_pool"),
    "sgcl/io/style.h": ("append_color", "append_number", "env_value", "nearest_basic", "nearest_palette", "palette_rgb", "sgr_of", "styled"),
    "sgcl/io/terminal.h": ("get_terminal_size", "ioctl_retry", "offer_size", "operator=", "restore", "set_terminal_size", "tcsetattr_retry", "terminal_mode", "winsize_of"),
    "sgcl/io/user.h": ("egid", "euid", "gid", "uid", "umask"),   # the lookups' helpers in src/io/detail/user.h (DESIGN 1585)
    "sgcl/io/virtual_fs.h": ("find", "fs_join", "info_of", "parent", "path_of", "remove", "stat", "valid_fs_name"),
    "sgcl/io/watch.h": ("_wake", "drain", "lost", "push", "wait_fd"),
}
for _h, _names in _DIET.items():
    FORCE_MOVE[_h] = tuple(FORCE_MOVE.get(_h, ())) + _names
KEEP = {
    # the generated layout asserts (tools/layout_asserts.py): the program's own check
    "sgcl/io/glob.h": ("_abi_layout",),
    "sgcl/io/buffered.h": ("_abi_layout", "read", "write"),
    "sgcl/io/stream.h": ("_abi_layout", "read"),
}
# the short coroutines (DESIGN 572: no non-template coroutine body in a public
# header, whatever its size)
for _h, _names in {
    "sgcl/io/buffered.h": ("_co_read_line",),
    "sgcl/io/file.h": ("_co_read_file", "_co_read_text", "_co_read_lines"),
    "sgcl/io/fs.h": ("_co_read_dir", "_co_walk_listing"),
    "sgcl/io/serial.h": ("_none",),
    "sgcl/io/stream.h": ("closed_now", "read_on_pool", "close_on_pool"),
}.items():
    FORCE_MOVE[_h] = tuple(FORCE_MOVE.get(_h, ())) + _names
