[sgcl](../README.md) › io

# sgcl::io

```cpp
#include <sgcl/io.h>   // namespace sgcl::io
```

What Go has in `os`, `io`, `bufio`, `path/filepath` and `os/exec`: files and the file system, streams over them and
over anything else that reads or writes, buffering, paths as strings, files mapped into memory and memory shared
between processes, the process and its environment, the command line, a child process with its streams, and the
terminal (`golang.org/x/term`) with pseudo-terminals for a child that has to see one. The
module depends on [core](../core/README.md) and [async](../async/README.md), whose blocking pool and reactor carry
its asynchronous side; `net`, `compress`, `codec` and `encoding` are built on its streams.

The idea it rests on is that a stream is whatever has the primitive. A reader is a `read(span<byte>)` that returns
the bytes read, 0 at the end; a writer a `write(span<const byte>)` that writes all of it or fails; both work on the
caller's memory and keep nothing of it. Where a stream can wait without holding a thread, `async_read(slice<byte>)`
and `async_write(slice<const byte>)` return a task, which holds the slice, and its owner with it, until it ends. No
base class and nothing virtual: a stream declares its families in one line ([the families of io](family/README.md):
`using families = sgcl::families<io::family::reader, io::family::closer>;`), checked with its contract where a stream
is passed, a lambda of the same shape is a stream too, the functions of the module ([copy](copy.md),
[read_full](read_full.md), [read_all](read_all.md), [write](write.md)) take any of them, the classes of the library
have the same as methods from the [mixins](mixin/README.md), and the values — [reader](reader/README.md),
[writer](writer/README.md), [stream](stream/README.md), [random_source](random_source/README.md), [fs](fs/README.md)
— hold any member as Go's interface value, where one has to be kept. Every operation that waits has two names:
`read()` takes the thread until the data comes, `co_await async_read()` gives the worker back meanwhile.

Errors are values. An operation that can fail returns [expected\<T, io::error\>](error/README.md): the value, or an `error`
that carries the code (`errno` in the system category, or one of the module's own, [errc](errc.md)), the operation
and the path, so that `e.message()` reads `open log.txt: No such file or directory`, and that answers the questions
a caller asks (`is_not_found()`, `is_exists()`, `is_permission()`, `is_closed()`, `is_eof()`, `is_timeout()`). A
missing file, a reset connection, a full disk are outcomes handled where they occur, which a return value states and
an exception hides; and in a server a `throw` per dropped connection would be the most expensive path of the
program. The end of a stream is not an error: a `read` returns 0. `io::open(p).value()` throws
`bad_expected_access` with the error inside for the code that wants an exception. `io::error` declares
[family::error](../core/family/error.md), the family of the library's errors: a function over any of them takes
`const req::declares<family::error> auto&`.

## The rules

1. The names of the module are qualified, `io::open`, `io::remove`: `io` has a namespace of its own, as every module
   but `core` has, and its names (`open`, `remove`, `rename`, `stat`, `chdir`, `getenv`, `pipe`, `exit`, `symlink`)
   are the names of the C library, so that in a program with `using namespace sgcl;` a bare `remove("x")` would be
   resolved to libc's `::remove(const char*)`, an exact match over a conversion to `string_view`, and compile to
   something else. `io::remove("x")` cannot, and reads as Go's `os.Remove`. The four printing functions
   ([print](print.md), [println](println.md), [eprint](eprint.md), [eprintln](eprintln.md)) are also names of
   `sgcl` itself.
2. The objects of the module — [file](file/README.md), [buffer](buffer/README.md),
   [buffered_reader](buffered_reader/README.md), [buffered_writer](buffered_writer/README.md),
   [process](process/README.md), [mapping](mapping/README.md), [shared_memory](shared_memory/README.md),
   [follower](follower/README.md), [fs_file](fs_file/README.md), [line_editor](line_editor/README.md),
   [progress](progress/README.md) — are handles of one word, a `tracked_ptr` to the object inside, as a
   [string](../core/string/README.md) is: made as values (`io::file f = io::open(p);`, `io::buffer out;`), copied and
   passed by value, the copies sharing one object. A handle lives on a stack, in a task, in a managed object; in a
   global or a `std` container it is held by a [box](../core/box/README.md) (`box<io::file> log(io::open(p));`, then
   `log->write(...)`), a copy of the handle, the same object; in a managed object or a task's frame it lies as itself.
   The values of the module — [reader](reader/README.md), [writer](writer/README.md), [stream](stream/README.md),
   [random_source](random_source/README.md), [fs](fs/README.md) — are three words whose owner holds the object: made of
   a handle's state (never the handle object, which may go first), a `tracked_ptr`, a temporary or a callable (copied
   into a managed object of its own); never of an lvalue of a plain object, which does not compile — a stream of the
   program's is made with `make_tracked` and passed as a `tracked_ptr`. `io::stdin`, `io::stdout`, `io::stderr` and
   `io::discard`, the streams the library keeps for the life of the process, bind as the process's streams, with no
   owner. Every member of the module declares its families in one line ([the families of io](family/README.md)).
3. The destructor of a stream runs on the collector's thread, after the sweep that finds the object dead, which may
   be long after the last use: a descriptor is held until then. A stream that is done is `close()`d, which releases
   what it holds now and reports the error a deferred close cannot; so is a [follower](follower/README.md), a
   file system that holds a descriptor ([fs::close](fs/close.md) of a [dir_fs](dir_fs.md)), and the watch
   [watch_text_files](watch_text_files.md) returns, whose close ends its work and lets go of the system's watch and the
   directory.
4. A function that waits on a thread and its `async_` form for a task do the same: a regular file's asynchronous
   operation runs the call on the [blocking pool](../async/spawn_blocking.md), since a disk has no readiness to wait
   for, and so does that of a descriptor left blocking (a terminal; on macOS a FIFO, whose readiness the system does not
   report in full: [open](open.md)), and on macOS that of a FIFO or pipe given non-blocking to [from_fd](from_fd.md),
   or a standard stream over one; a non-blocking descriptor's (a [pipe](pipe.md), a socket) waits for readiness on
   the [reactor](../async/readable.md). The function on the thread reads or writes the caller's memory, a span, and
   keeps nothing of it once it returns; the `async_` form is given a slice, which the task holds until it ends. The
   slice holds its owner (a `string`, a `vector`, a `buffer`), so an operation that runs on the pool uses the memory
   where it lies, with no copy, and the pool's thread never touches memory that died with the frame of a task let go of.
   The function on the thread is not for a task on a worker, which awaits the `async_` form: where it waits for a
   non-blocking descriptor's readiness, a build with assertions says so at that wait (`a blocking call on a descriptor
   blocks the worker: co_await its async_ form from a task`). A call that finds the descriptor ready waits for nothing
   and is not asserted, nor is one that waits in the kernel (a regular file, a descriptor left blocking) or, on macOS,
   by `select(2)` (a FIFO or pipe given non-blocking to [from_fd](from_fd.md)), a worker held all the same.
5. One thread or task at a time on one stream; two readers of one file use [read_at](file/read_at.md) with positions
   of their own.
6. One read or write system call is given at most `INT_MAX` bytes (0x7ffff000 on Linux): macOS refuses a larger
   count with `EINVAL`, Linux moves no more. A read ([file::read](file/read.md), [read_at](file/read_at.md)) of a
   file the system reads returns at most that many, as a read that returns fewer than asked (a file on a
   [simulated disk](simulated_disk/README.md) has no such cap); an operation on the whole length
   ([file::write](file/write.md), [write_at](file/write_at.md), [write_file](write_file.md),
   [append_file](append_file.md), [read_full](read_full.md)) makes as many calls as it needs, one comparison a call.
   A datagram of a [udp socket](../net/udp-socket/README.md) is never split: one larger is `EMSGSIZE` before the
   call.

### Buffers

The module owns two kinds of buffer. A block the library keeps in front of a stream and hands slices of (a
[buffered_reader](buffered_reader/README.md)'s) is a managed `array<byte, N>` behind a `tracked_ptr`, with `N` a divisor of
the page (`config::io_buffer_size`, 8 KB: eight to a page), one object with no header and no pointer map. A block
nothing hands a slice of, and that no operation on the blocking pool is given, is unmanaged: the block of
[copy](copy.md) (`config::io_copy_buffer_size`, 32 KB) lies on the stack of the call, a
[buffered_writer](buffered_writer/README.md)'s is its own until its first async operation, and [read_all](read_all.md)
gathers in plain memory before it makes its result (over a class with `async_read` alone it runs `async_read_all`
and waits for it instead). A block an async read or write is handed is managed (that of `async_copy`, the reads of
`async_read_all`, the one block of `read_full` over a class with `async_read` alone), since the operation may run
on the pool and outlive the frame of a task
let go of.

Data whose size is the data's (what `read_all` returns, a directory listing, a path) is a `vector<byte>` or a
[string](../core/string/README.md); a `string` is one word, so handing one back costs nothing beyond making it; the
text parameters are in [paths and text](#paths-and-text). A range of bytes handed
to a synchronous `read`, `read_full`, `read_at`, `write`, `write_at`, or to [write_file](write_file.md) and
[append_file](append_file.md), is a `span<byte>` or `span<const byte>`: the caller's memory, read or written during
the call and kept by nothing once it returns, so an array on the stack, a `std::vector`, a `vector<byte>`, a slice or
a `crypto::secret_bytes` is passed as it lies, with no copy. A range handed to an asynchronous form, or handed back
by `peek` and `buffer::data()`, is a [slice](../core/slice/README.md): `slice<byte>`, `slice<const byte>`, the
elements and the managed object they lie in, held — so a task reading into a vector's buffer keeps the vector alive
for as long as the read runs.

### Paths and text

Paths are strings, in the platform's form (`/` on POSIX); [path](path/README.md) is the lexical operations on them, a
text in and a `string` or a piece of the text out, no path type. Text is UTF-8 in `char`: a `string` is bytes, `size()` counts them,
and [path::match](path/match.md) compares code points (`?` is one character, `[α-ω]` a range of them). Invalid bytes
are rejected nowhere; on POSIX a path is bytes the system does not interpret.

A function that only reads a text (a path, a name, a pattern) takes it as a [string_view](../core/aliases.md), which
every text converts to: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up
to its NUL. A function that keeps the text (a [file](file/README.md) its path, an [error](error/README.md) its path,
the task of an `async_` form what it is given) or may hand it back as it is ([path::clean](path/clean.md)) takes a
`const string&`: a string given is kept as the same object, any other text but a view is made a string once at the
call, and a `string_view` comes as the copy the call spells, `string(view)`. A function whose result is a piece of
the text ([path::base](path/base.md), [path::ext](path/ext.md), [path::stem](path/stem.md), the two of
[path::split](path/split.md)) is the pair `f(const string&)` and `f(const string_slice&)`: the piece is a
[string_slice](../core/slice/README.md) of the argument's owner, no copy, and any other text but a view is made a
string once at the call, which the piece holds; a text-family object with an `as_slice()` of its own converts to both
and spells `f(x.as_slice())`. The operations of
[fs](fs/README.md) read a name as a `string_view` too, the form their family's contract names, and take the three texts
a tree may keep as given (`sub`'s directory, `symlink`'s target, `open_file`'s name) as a `const string&`. A text built
per call, a document's node, gives its `.as_string()` at the call.

A call of the system that takes the text with a NUL after it (a path to `stat`, `mkdir` or `rename`, the directory
[read_dir](read_dir.md) opens, a variable's name to `getenv`) gets a copy for the call: on the stack up to 255 bytes,
past them in a plain string of the call, freed when it returns, one allocation a path that long did not cost when
given as a string; [remove](remove.md), [copy_file](copy_file.md) and [read_link](read_link.md) make a plain string of
the path for the call, which allocates past a short path. A function whose callee keeps the text makes a string of
it, a copy when a string is given: [read_file](read_file.md), [read_text](read_text.md), [read_lines](read_lines.md),
[write_file](write_file.md) and [append_file](append_file.md) open a [file](file/README.md), which keeps its path;
[glob](glob.md) and [read_text_files](read_text_files.md) compile the pattern, which keeps its text;
[copy_dir](copy_dir.md) and [walk_dir](walk_dir.md) keep the root, to which every entry's name is joined;
[launch](launch.md), [reveal](reveal.md) and [move_to_trash](move_to_trash.md) hand the path to a command or keep it
for the error.

A path with a NUL byte inside (a `string` or a `std::string` holds one where a literal ends) is refused before any
system call, with [errc::invalid_path](errc.md): the system would end the path at the NUL and act on another file,
`"victim"` for `"victim\0.tmp"`. Every function of the module that hands a path to the system does so — those of
files, directories and links, [dir_fs](dir_fs.md)'s root, [follow](follow.md), [watch](watch.md), [glob](glob.md),
[chdir](chdir.md), [look_path](look_path.md), a command's program, `dir` and `argv0`
([command::start](command/start.md)), a library, a mapping, a serial port, the desktop's, the real directory a
[simulated disk](simulated_disk/import.md) imports — and what is built on them inherits it; an [fs](fs/README.md)
refuses such a name as it refuses every name that is no valid one. A function that only works on a path's text and
hands it to no system call ([path::abs](path/abs.md), [clean](path/clean.md), [join](path/join.md) and the other
lexical operations of [path](path/README.md), all but its glob) keeps its bytes as given, a NUL among them. The check
is one search of the path's bytes.

A name the module hands to the system is held to the same rule: one with a NUL byte inside names nothing, since the
system would look up the name cut at the NUL. A variable's name that is empty or holds `=` or a NUL names no variable
(the system would split `"A=B"` at the `=`): [getenv](getenv.md) answers `nullopt`, [env](env.md) its fallback, a
flag's `env` ([flag_options](flag_options.md)) reads nothing, [setenv](setenv.md) and [unsetenv](unsetenv.md) answer
`std::errc::invalid_argument`, as `setenv` does for a value with a NUL, and so does a command's environment
([command::start](command/start.md)). A user's or a group's name with a NUL is
[errc::unknown_user](errc.md) or `errc::unknown_group` ([lookup_user](lookup_user.md),
[lookup_group](lookup_group.md)), a symbol's name `errc::library` ([library::address](library/address.md)), the
answers of a name the database or the library does not have; a [user](user.md) whose `name` holds one has its
primary group alone ([group_ids](group_ids.md)), as a user the database does not know. Each is answered before the
system is asked. A text an object keeps and hands to the system later is held to the rule where it is handed on: a
[glob_pattern](glob_pattern/README.md) with a NUL is refused by [glob](glob.md) as the text is.

### Mapped memory

[map](map.md) maps a file into memory and [shared_memory](shared_memory/README.md) is a named region shared between
processes; both hand out the bytes as a slice whose owner is the region (one managed object under both handles,
unmapped when nothing holds it any more), so a slice kept after the handle still reads them. The region is outside
the managed heap: only trivial data goes into it, never a `tracked_ptr` or a handle of the library.

## Functions

| Function | Header | Description |
|---|---|---|
| [append_file, async_append_file](append_file.md) | `file.h` | bytes added at the end of a file, the file created when missing |
| [args](args.md) | `os.h` | the command line, `argv[0]` first, with no `main` needed |
| [cache_dir](cache_dir.md) | `os.h` | the directory the platform names for cached data |
| [category](category.md) | `error.h` | the error category of `errc` |
| [chdir](chdir.md) | `os.h` | changes the working directory |
| [chmod, async_chmod](chmod.md) | `fs.h` | sets the permissions of a file |
| [chown, async_chown](chown.md) | `fs.h` | sets the owner and the group of a file |
| [config_dir](config_dir.md) | `os.h` | the directory the platform names for configuration |
| [copy, async_copy](copy.md) | `functions.h` | a reader to its end into a writer |
| [copy_dir, async_copy_dir](copy_dir.md) | `fs.h` | a directory and everything under it copied, links, modes and times kept |
| [copy_file, async_copy_file](copy_file.md) | `fs.h` | the bytes and the permissions of a file copied |
| [create, async_create](create.md) | `file.h` | a file opened for writing, created or emptied |
| [current_user](current_user.md) | `user.h` | the account the process runs as |
| [data_dir](data_dir.md) | `os.h` | the directory the platform names for a program's data |
| [desktop_dir](desktop_dir.md) | `os.h` | the user's desktop |
| [dir_fs](dir_fs.md) | `virtual_fs.h` | the disk under a directory as a file system, confined to it |
| [disable_echo](disable_echo.md) | `terminal.h` | a terminal's echo off, by lines still: what a password is read under |
| [disk_usage, async_disk_usage](disk_usage.md) | `fs.h` | the total, used and available bytes of a file system |
| [documents_dir](documents_dir.md) | `os.h` | the user's documents |
| [downloads_dir](downloads_dir.md) | `os.h` | the user's downloads |
| [egid](egid.md) | `user.h` | the effective group id of the process |
| [embedded_fs](embedded_fs.md) | `virtual_fs.h` | the files compiled into the program as a file system |
| [env](env.md) | `os.h` | a variable as a value of the fallback's type, the fallback when unset |
| [environ](environ.md) | `os.h` | every variable of the environment |
| [eprint](eprint.md) | `print.h` | formatted text on the standard error |
| [eprintln](eprintln.md) | `print.h` | formatted text and a new line on the standard error |
| [euid](euid.md) | `user.h` | the effective user id of the process |
| [executable](executable.md) | `os.h` | the path of the running program |
| [exists](exists.md) | `fs.h` | checks whether something is at a path |
| [exit](exit.md) | `os.h` | ends the process now, no destructor run |
| [expand_env](expand_env.md) | `os.h` | `$NAME` and `${NAME}` in a text replaced by the variables |
| [follow](follow.md) | `follow.h` | a file read as it grows, through its rotations: `tail -F` as a reader |
| [from_fd](from_fd.md) | `file.h` | a file over a descriptor opened elsewhere |
| [get_limit](get_limit.md) | `limits.h` | the soft and hard limits of a resource of the process |
| [get_terminal_size](get_terminal_size.md) | `terminal.h` | the size of the terminal on a descriptor |
| [getenv](getenv.md) | `os.h` | a variable, `nullopt` when it is not set |
| [gid](gid.md) | `user.h` | the group id of the process |
| [glob, async_glob](glob.md) | `glob.h` | the paths that match a pattern with `**` and braces, as Python's glob finds them |
| [group_ids](group_ids.md) | `user.h` | the groups of a user, or of the process |
| [home_dir](home_dir.md) | `os.h` | the home directory of the user |
| [hostname](hostname.md) | `os.h` | the name of the host |
| [is_directory](is_directory.md) | `fs.h` | checks whether a path names a directory |
| [is_regular](is_regular.md) | `fs.h` | checks whether a path names a regular file |
| [is_terminal](is_terminal.md) | `os.h` | checks whether a descriptor is a terminal |
| [last_error](last_error.md) | `error.h` | the error of `errno` with an operation and a path |
| [launch](launch.md) | `desktop.h` | a file or a URL opened with the desktop's application for it |
| [lchown](lchown.md) | `fs.h` | sets the owner and the group of a symbolic link itself |
| [library_file_name](library_file_name.md) | `library.h` | the platform's file name of a library: `libz.dylib`, `libz.so`, `z.dll` |
| [link, async_link](link.md) | `fs.h` | a hard link: a second name of a file |
| [load_average](load_average.md) | `system.h` | the load average of the system |
| [lock_file, async_lock_file](lock_file.md) | `lock.h` | a file, or a range of its bytes, locked between processes |
| [logical_cores](logical_cores.md) | `system.h` | the processors the process may run on |
| [look_path](look_path.md) | `exec.h` | the executable a name stands for, as `PATH` finds it |
| [lookup_group](lookup_group.md) | `user.h` | a group by name or id |
| [lookup_user](lookup_user.md) | `user.h` | an account by login name or id |
| [lstat, async_lstat](lstat.md) | `fs.h` | what the file system says of a path, a symbolic link not followed |
| [make_error_code](make_error_code.md) | `error.h` | an `errc` as a `std::error_code` |
| [make_raw](make_raw.md) | `terminal.h` | a terminal in raw mode, the keys as they come |
| [make_temp_dir, async_make_temp_dir](make_temp_dir.md) | `file.h` | a new directory of a random name |
| [map](map.md) | `mapping.h` | a file mapped into memory |
| [mapped_fs](mapped_fs.md) | `virtual_fs.h` | a file system seen through a hook that maps and authorizes each name, per user |
| [memory](memory.md) | `system.h` | the memory of the machine, all and available |
| [memory_fs](memory_fs.md) | `virtual_fs.h` | a tree in memory as a file system |
| [mkdir, async_mkdir](mkdir.md) | `fs.h` | makes one directory |
| [mkdir_all, async_mkdir_all](mkdir_all.md) | `fs.h` | makes a directory and its missing parents |
| [move_to_trash](move_to_trash.md) | `desktop.h` | a file moved to the user's trash |
| [open, async_open](open.md) | `file.h` | opens a file with flags and permissions |
| [open_library](open_library.md) | `library.h` | a dynamic library loaded at run time |
| [open_pty](open_pty.md) | `pty.h` | a new pseudo-terminal |
| [open_serial](open_serial.md) | `serial.h` | a serial port opened at its speed and frame |
| [operating_system](operating_system.md) | `system.h` | the system's name and version, the kernel, the architecture |
| [overlay](overlay.md) | `virtual_fs.h` | one file system over another |
| [parse_flags](parse_flags.md) | `flags.h` | the program's command line read into the flags given, in one call |
| [physical_cores](physical_cores.md) | `system.h` | the physical cores of the machine |
| [pictures_dir](pictures_dir.md) | `os.h` | the user's pictures |
| [pid](pid.md) | `os.h` | the id of the process |
| [pipe](pipe.md) | `file.h` | an anonymous pipe, both ends on the reactor |
| [print](print.md) | `print.h` | formatted text on the standard output or a writer |
| [println](println.md) | `print.h` | formatted text and a new line on the standard output or a writer |
| [read_all, async_read_all](read_all.md) | `functions.h` | a reader to its end, as bytes |
| [read_all_text, async_read_all_text](read_all_text.md) | `functions.h` | a reader to its end, as text |
| [read_dir, async_read_dir](read_dir.md) | `fs.h` | the entries of a directory, sorted by name |
| [read_file, async_read_file](read_file.md) | `file.h` | a whole file as bytes |
| [read_full, async_read_full](read_full.md) | `functions.h` | a buffer filled whole from a reader |
| [read_lines, async_read_lines](read_lines.md) | `file.h` | the lines of a text file, without their ends |
| [read_link](read_link.md) | `fs.h` | the target of a symbolic link |
| [read_text, async_read_text](read_text.md) | `file.h` | a whole file as a string |
| [read_text_files](read_text_files.md) | `text_files.h` | the text files of a tree whose names match a glob, by name: templates, catalogues, assets |
| [remove, async_remove](remove.md) | `fs.h` | removes a file, a link or an empty directory |
| [remove_all, async_remove_all](remove_all.md) | `fs.h` | removes a path and everything under it |
| [rename, async_rename](rename.md) | `fs.h` | moves a file, replacing what is at the new path |
| [reveal](reveal.md) | `desktop.h` | a file shown in the file manager |
| [runtime_dir](runtime_dir.md) | `os.h` | the user's own directory for sockets and other files of a running program |
| [serial_ports](serial_ports.md) | `serial.h` | the serial ports of the system |
| [set_limit](set_limit.md) | `limits.h` | sets the limits of a resource of the process |
| [set_modified](set_modified.md) | `fs.h` | sets the time of the last modification |
| [set_terminal_size](set_terminal_size.md) | `terminal.h` | sets the size of the terminal on a descriptor |
| [setenv](setenv.md) | `os.h` | sets a variable |
| [shell_quote](shell_quote.md) | `shell.h` | arguments quoted for a POSIX shell, Python's shlex.quote and join |
| [shell_split](shell_split.md) | `shell.h` | a command line split into arguments as sh splits it |
| [size_changes](size_changes.md) | `terminal.h` | the size of a terminal after every change of it |
| [stat, async_stat](stat.md) | `fs.h` | what the file system says of a path |
| [state_dir](state_dir.md) | `os.h` | the directory the platform names for a program's state between runs |
| [styled](styled.md) | `style.h` | a text in a colour and a style, as the terminal can show it |
| [symlink, async_symlink](symlink.md) | `fs.h` | makes a symbolic link |
| [temp_dir](temp_dir.md) | `os.h` | the directory of temporary files |
| [temp_file, async_temp_file](temp_file.md) | `file.h` | a new file of a random name |
| [terminal_colors](terminal_colors.md) | `style.h` | how many colours a stream shows: NO_COLOR, FORCE_COLOR, TERM |
| [uid](uid.md) | `user.h` | the user id of the process |
| [umask](umask.md) | `user.h` | sets the mask of the permissions of new files |
| [unsetenv](unsetenv.md) | `os.h` | removes a variable |
| [uptime](uptime.md) | `system.h` | the time since the system started |
| [walk_dir, async_walk_dir](walk_dir.md) | `fs.h` | every entry under a directory, in lexical order |
| [watch](watch.md) | `watch.h` | the changes of a file or a directory's tree, as a channel |
| [watch_text_files](watch_text_files.md) | `text_files.h` | the same files kept current after each change, as an async::watch, for a program being written |
| [working_dir](working_dir.md) | `os.h` | the working directory |
| [write, async_write](write.md) | `functions.h` | bytes, text or a byte written to a writer |
| [write_file, async_write_file](write_file.md) | `file.h` | a whole file written in one call |

## Classes

| Class | Header | Description |
|---|---|---|
| [buffer](buffer/README.md) | `stream.h` | bytes in memory, read from the front and written at the back: Go's `bytes.Buffer` |
| [buffered_reader](buffered_reader/README.md) | `buffered.h` | lines, tokens and prefixes of any reader as slices of a block: Go's `bufio.Reader` and `Scanner` |
| [buffered_writer](buffered_writer/README.md) | `buffered.h` | a block in front of any writer, written out by `flush`: Go's `bufio.Writer` |
| [color](color/README.md) | `style.h` | a colour of a terminal: its own, of the palette, RGB |
| [command](command/README.md) | `exec.h` | a program to run, its arguments and streams: Go's `exec.Cmd` |
| [copy_dir_options](copy_dir_options.md) | `fs.h` | how a tree is copied: a file in the way, a link |
| [directory_entry](directory_entry/README.md) | `fs.h` | an entry of a directory listing: the name, the path, the type |
| [discard_writer](discard_writer/README.md) | `stream.h` | the writer that drops everything, the class of `io::discard` |
| [disk_space](disk_space.md) | `fs.h` | the total, used and available bytes of a file system |
| [embedded_file](embedded_file.md) | `virtual_fs.h` | a file compiled into the program: its name and bytes |
| [error](error/README.md) | `error.h` | the error of an operation: a code, the operation, the path |
| [file](file/README.md) | `file.h` | one class for every descriptor: a stream with a position, a handle of one word |
| [file_info](file_info/README.md) | `fs.h` | what a stat says: the name, the size, the type, the permissions, the times, the identity |
| [file_lock](file_lock/README.md) | `lock.h` | a lock held on a file, and the guard that gives it back |
| [flag](flag.md) | `flags.h` | one flag as a value: a name, a variable, its help and its options |
| [flag_options](flag_options.md) | `flags.h` | a flag's second name, its variable of the environment, required |
| [flags](flags/README.md) | `flags.h` | the command line as Go's `flag` package reads it, with subcommands and lists |
| [follow_options](follow_options.md) | `follow.h` | where a followed file starts, whether it is waited for, its poll and its window |
| [follower](follower/README.md) | `follow.h` | a growing file as a reader: at the end it waits for more |
| [fs](fs/README.md) | `virtual_fs.h` | a file system as a value: Go's `io/fs.FS`, writable |
| [fs_file](fs_file/README.md) | `fs_file.h` | a file of a file system opened by handle: read and written at positions, its attributes set |
| [glob_options](glob_options.md) | `glob.h` | how a glob pattern matches: hidden names |
| [glob_pattern](glob_pattern/README.md) | `glob.h` | a glob pattern compiled, its match apart from a walk |
| [group](group.md) | `user.h` | a group of the system: its id and name |
| [info_change](info_change.md) | `fs_file.h` | the attributes a set_info changes: size, mode, owner, times |
| [library](library/README.md) | `library.h` | a dynamic library: its functions typed by name, its variables |
| [library_options](library_options.md) | `library.h` | how a library is loaded: lazy, global |
| [limit_reader](limit_reader/README.md) | `stream.h` | the first `n` bytes of a reader |
| [line_editor](line_editor/README.md) | `line_editor.h` | a line read from a terminal with editing, history and completion |
| [line_editor_options](line_editor_options.md) | `line_editor.h` | completion, the columns of a character, the history's size |
| [load_info](load_info.md) | `system.h` | the load average over 1, 5 and 15 minutes |
| [lock_options](lock_options.md) | `lock.h` | how a file is locked: shared or exclusive, a range, a timeout |
| [map_options](map_options.md) | `mapping.h` | how a file is mapped: writable, shared, a range |
| [mapping](mapping/README.md) | `mapping.h` | a file mapped into memory, its bytes a slice that keeps the mapping |
| [memory_fs_options](memory_fs_options.md) | `virtual_fs.h` | the limits of a tree in memory: its bytes, a file's, its entries |
| [memory_info](memory_info.md) | `system.h` | the memory of the machine in bytes |
| [modem_lines](modem_lines.md) | `serial.h` | the modem lines of a serial port |
| [multi_reader](multi_reader/README.md) | `stream.h` | readers one after another |
| [multi_writer](multi_writer/README.md) | `stream.h` | every write to each of several writers |
| [open_mode](open_mode.md) | `fs_file.h` | how a file of a file system is opened by handle |
| [os_info](os_info.md) | `system.h` | the operating system: name, version, kernel, architecture |
| [pipe_ends](pipe_ends.md) | `file.h` | the two ends of a pipe |
| [process](process/README.md) | `exec.h` | a running child: its id, a signal, the wait |
| [process_state](process_state/README.md) | `exec.h` | how a process ended: the exit code, the signal, the times |
| [progress](progress/README.md) | `progress.h` | a progress bar on a terminal: percent, speed, time left |
| [progress_options](progress_options.md) | `progress.h` | the label, the units, the terminal of a progress bar |
| [pty](pty/README.md) | `pty.h` | a pseudo-terminal: a child on its terminal end, the program's end a stream |
| [random_source](random_source/README.md) | `stream.h` | a source read at positions that knows its size, as a value: what an archive is opened from |
| [reader](reader/README.md) | `reader.h` | any reader held as a value: Go's `io.Reader` |
| [resource_limit](resource_limit.md) | `limits.h` | a soft and a hard limit of a resource |
| [serial_options](serial_options.md) | `serial.h` | the speed, the frame and the flow control of a serial port |
| [serial_port](serial_port/README.md) | `serial.h` | a serial device as a stream, its modem lines, a break |
| [shared_memory](shared_memory/README.md) | `shared_memory.h` | a named region of memory shared between processes |
| [simulated_disk](simulated_disk/README.md) | `simulated_disk.h` | a disk in memory for tests: io's files and paths go to it while it is installed; durable and volatile state, crashes, faults |
| [simulated_disk::options](simulated_disk-options.md) | `simulated_disk.h` | the seed, the capacity, the sector, the latency, the fault rates and the crash model of a simulated disk |
| [simulated_disk::statistics](simulated_disk-statistics.md) | `simulated_disk.h` | the counts of what happened on a simulated disk |
| [standard_stream](standard_stream/README.md) | `os.h` | the class of `io::stdin`, `io::stdout`, `io::stderr` |
| [stream](stream/README.md) | `stream.h` | a stream read, written and closed, as one value: Go's `io.ReadWriteCloser` |
| [style](style.md) | `style.h` | the colours and attributes of a text on a terminal |
| [tee_reader](tee_reader/README.md) | `stream.h` | a reader whose bytes are written to a writer as well |
| [terminal_mode](terminal_mode/README.md) | `terminal.h` | a terminal's modes changed, and the guard that gives them back |
| [terminal_size](terminal_size.md) | `terminal.h` | the rows and columns of a terminal, and its pixels |
| [text_files_options](text_files_options.md) | `text_files.h` | the most files and bytes read_text_files reads |
| [transform_reader\<F\>](transform_reader/README.md) | `stream.h` | a reader whose bytes a function changes as they are read |
| [user](user.md) | `user.h` | an account of the system: ids, login, name, home, shell |
| [watch_event](watch_event.md) | `watch.h` | one change: the path, what happened, whether a directory |
| [watch_options](watch_options.md) | `watch.h` | how a path is watched: recursive, the coalescing interval |
| [watched_files_options](watched_files_options.md) | `text_files.h` | the limits, the coalescing interval and the error callback of watch_text_files |
| [write_options](write_options.md) | `file.h` | how a whole file is written: its mode, an atomic replacement |
| [writer](writer/README.md) | `writer.h` | any writer held as a value: Go's `io.Writer` |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [color::kind](color-kind.md) | `style.h` | what a colour is: the terminal's own, the palette, RGB |
| [color_support](color_support.md) | `style.h` | how many colours a stream shows |
| [completion_shell](completion_shell.md) | `flags.h` | the shells a completion script is written for |
| [crash_kind](crash_kind.md) | `crash_kind.h` | what a simulated crash takes down: the process, or the power |
| [errc](errc.md) | `error.h` | the module's own error codes |
| [file_type](file_type.md) | `fs.h` | the type of a file: regular, directory, symbolic link... |
| [flow_control](flow_control.md) | `serial.h` | how the ends of a serial line hold each other back |
| [fs_op](fs_op.md) | `fs_file.h` | the operation a name is taken for, as a mapping hook sees it |
| [lock_mode](lock_mode.md) | `lock.h` | how a lock holds a file: shared or exclusive |
| [open_flags](open_flags.md) | `file.h` | how a file is opened: read, write, create, truncate, append... |
| [parity](parity.md) | `serial.h` | the parity bit of a serial character |
| [permissions](permissions.md) | `fs.h` | the mode bits of a file |
| [resource](resource.md) | `limits.h` | a resource the system limits: open files, the stack, the processor's time... |
| [seek_from](seek_from.md) | `family.h` | where a seek counts from |
| [walk_action](walk_action.md) | `fs.h` | what the function of a walk returns: next, skip the directory, stop |
| [watch_op](watch_op.md) | `watch.h` | what happened to a watched path: created, modified, removed, renamed... |

## Objects and types

| Name | Header | Description |
|---|---|---|
| `discard` | `stream.h` | `inline discard_writer discard;`: the writer that drops everything, Go's `io.Discard` ([discard_writer](discard_writer/README.md)) |
| `file_time` | `fs.h` | `std::chrono::time_point<std::chrono::system_clock, std::chrono::nanoseconds>`: the time of a file ([file_info](file_info/README.md)) |
| `stderr` | `os.h` | `inline standard_stream stderr;`: the standard error, descriptor 2 ([standard_stream](standard_stream/README.md)) |
| `stdin` | `os.h` | `inline standard_stream stdin;`: the standard input, descriptor 0 |
| `stdout` | `os.h` | `inline standard_stream stdout;`: the standard output, descriptor 1 |

## Namespaces

| Namespace | Header | Description |
|---|---|---|
| [path](path/README.md) | `path.h` | the lexical operations on paths: `clean`, `join`, `base`, `dir`, `ext`, `rel`, `match`, `glob`... |

## Mixins

The providers of the shared code of a family, which a class of the library or the program derives for the members
by name ([the mixins](mixin/README.md), `namespace sgcl::io::mixin`).

| Mixin | Header | Description |
|---|---|---|
| [file_status](mixin/file_status/README.md) | `mixin/file_status.h` | `is_regular`, `is_directory`, `is_symlink` over the field `type`: `file_info`, `net::sftp::file_info` |
| [reader](mixin/reader/README.md) | `mixin/reader.h` | `read_full`, `read_all`, `read_all_text`, `copy_to` by name, each a forward to the body over a value of the class |
| [seeker](mixin/seeker/README.md) | `mixin/seeker.h` | `tell`, `stream_size`, `rewind` over the class's `seek` |
| [writer](mixin/writer/README.md) | `mixin/writer.h` | the `write` of text and of a byte, `copy_from`, by name |

## Families

What a class of the module declares in its `families` line and what a function asks of a stream
([the families of io](family/README.md), `namespace sgcl::io::family`); a test checks a member with
`req::declares<T, io::family::x>`.

| Family | Header | Description |
|---|---|---|
| [closer](family/closer.md) | `family.h` | a stream with `close()`, and `async_close()` for a task where it has one; closed through `reader`, `writer` and `stream` |
| [file_status](family/file_status.md) | `family.h` | what a stat says, a struct with the field `type`: `file_info`, `net::sftp::file_info` |
| [file_system](family/file_system.md) | `family.h` | what `fs` holds: `stat`, `read_dir`, `read_file` of a valid name, and what a file server uses when it is there |
| [reader](family/reader.md) | `family.h` | a stream read with `read(span<byte>)`, or `async_read(slice<byte>)` for a task, at least one; a callable of that shape; the value `reader` |
| [reader_at](family/reader_at.md) | `family.h` | a file read with `read_at(span<byte>, uint64_t)`, its position untouched, that knows its `stream_size()`; with `seeker` the value `random_source` |
| [seeker](family/seeker.md) | `family.h` | a stream with `seek(int64_t, seek_from)` and `stream_size()` |
| [writer](family/writer.md) | `family.h` | a stream written with `write(span<const byte>)`, or `async_write(slice<const byte>)` for a task, at least one; a callable of that shape; the value `writer` |
| [writer_at](family/writer_at.md) | `family.h` | a file written with `write_at(span<const byte>, uint64_t)`, its position untouched |

## See also

- [Benchmarks](benchmarks.md): the streams, the files and the child processes against Go and `std`
- [async](../async/README.md): the blocking pool and the reactor under the async forms
- [net](../net/README.md): connections, streams of the module
- [The modules](../README.md)
