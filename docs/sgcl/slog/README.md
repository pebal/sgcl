[sgcl](../README.md) › slog

# sgcl::slog

```cpp
#include <sgcl/slog.h>   // namespace sgcl::slog
```

Structured logging: what Go has in `log/slog`. A record is a level, a message and attributes, pairs of a key and a
value that the compiler checks; it is written as a line of text or of JSON, byte for byte as slog writes it, or
handed to a handler of the program. The module depends on [core](../core/README.md), [async](../async/README.md)
(the workers a buffered logger batches per), [io](../io/README.md) (the writer a line goes to, `io::stderr` by
default), [txt](../txt/README.md) (what Unicode says is printable, for the quoting), [time](../time/README.md) (the
time of a record, in the local zone; the cron of a rotation), [encoding](../encoding/README.md) (a type described by
its fields) and [compress](../compress/README.md) (the gzip of a rotated file); the
index of the whole interface is [the modules](../README.md).

[debug, info, warn and error](debug.md) write through the [default logger](default_logger.md): text on
`io::stderr`, from `info` up. A [logger](logger/README.md) of one's own is a handle of one word, made by its constructor
from [options](options.md) — the output, text or JSON, the level, `source`, `utc`, `buffered`, sampling — or from a
writer and a level for text lines, or from a [handler](handler/README.md) of the program; its verbs write.
[with](logger/with.md) gives a logger that writes its attributes in every record, rendered once when it is made,
and [group](logger/group.md) puts what comes after it in a group. Copies, and the loggers made from one by `with`
and `group`, share its output.

The attributes are pairs, a key and a value: the key a literal (or a `const char*`), the value one of the kinds
below, or a [group](group/README.md) standing where a key would. An odd count, a key that is not a string, a value of a
kind the module does not take, a character given as a value (a string is given, or an integer for its code): each is
an error of the build, where Go writes `!BADKEY` or `%v` at run time.

## The rules

- **One record, one write.** The line is made whole in plain memory of the thread and written by one `write` to the
  writer, from the thread that logs, with no lock of the module's: the writer takes writes from many threads at
  once, as a file opened for appending, `io::stderr` and a connection do. A `buffered_writer` does not: set
  [options](options.md)`::buffered` instead.
- **Nothing managed per record.** A record allocates nothing on the managed heap: the line is in the thread's plain
  memory, grown to the largest record and given back after a record past 64 KB (a thread that logged a value of
  megabytes once does not keep them); the attributes of `with` were rendered when the logger was made; a
  described type is read through its fields where it lies. A getter's value that is not a number, a truth, an
  enumerator or a string is read where it lies when the getter made it; when the getter returns a reference to a place
  the program keeps, the getter is called once more and its value copied, by its type's copy constructor, into one
  managed object the walk holds while it writes the value (a reference to a container copies the container and each
  of its elements, a reference to a record copies the record and what its members copy). The copy is left to the
  collector: its sweep destroys it later, on the collector's thread, so the destructor of the program's type runs
  there, under the rules of a destructor the collector runs ([the rules of core](../core/README.md#the-rules), rule
  5: its `tracked_ptr` members read only through `if_alive()`, nothing thrown). A value whose type makes its text as a `string`
  (`to_text`, `to_string`, the `message()` of an error of the library's other than `io::error`) costs that string;
  a list, a set or a map of the library's whose values run the program's code is written from its nodes, held while
  it is written: an element's place and its node's word, a map's entry with its key's text too, 16 bytes an element
  of a list, and of a hashed map with keys of up to five characters 53 at the peak and 63 allocated
  (`tests/slog/held_walks.cpp` measures it, n against 4n; a sorted map's JSON stages no key's text), the
  first sixteen words on the call's frame and the rest in one managed array left to the collector, the places freed
  when the container is written;
  an attribute a `replace_attr` hook makes is a managed object of its own; a document (`encoding::json`) with a
  member's name on the redaction list is copied with the mark, the members on the way to it managed copies. A
  handler of the program is given the record as it is, or, when the redaction or the hook
  changed it or the logging thread's stack ended their look short ([handler](handler/README.md#how-it-works)), a copy
  made on the frame of the call: none for a record of five attributes, managed blocks sized to a
  larger one (with a hook, a record holding a value whose reading runs the program's code is copied so first, the hook
  given the copy: [options](options.md)); in a task, the attributes of [with_context](with_context.md) are given where they lie, not copied.
  Every copy the module makes — a [clone](record/clone.md), a `with`'s attributes, an attribute a hook makes — is
  managed memory or the call's own frame, never plain memory. `tests/slog/heap.cpp` and `tests/slog/copy_memory.cpp`
  count it.
- **Below the level, nothing.** A record below the logger's level is one comparison: no line, no text of any value.
  The arguments themselves are computed by the caller, as for any call: an argument that costs to compute goes under
  `if (log.enabled(slog::level::debug))` ([enabled](logger/enabled.md)).
- **A write that fails** is not returned to the caller, as `print`'s is not: [dropped](logger/dropped.md) counts the
  records lost, and the first failure of an output says so in one line on `io::stderr`.
- **Buffered.** `options::buffered` gathers the lines of each worker of the scheduler in a batch of 32 KB of its own,
  written by one write when it is full, at a record of `warn` and up, when the worker goes to sleep, at
  [flush](logger/flush.md) and at exit (`atexit`, `at_quick_exit`). The order across workers holds only within each
  worker; every line has its time. A thread that is no worker shares one batch with the others, written when it is
  full, at a `warn`, at `flush()` and at exit.
- **Handlers of the program.** `slog::logger(h)` (or `options::handler`) gives the records to a handler of the
  program ([handler](handler/README.md)): any class that declares [slog::family::handler](family/handler.md) in its
  `families` line and has `handle(const record&)`, or a lambda `void(const record&)`, called from every thread that
  logs. A handler of the program's is made with `make_tracked` and passed as a `tracked_ptr`, or given as a
  temporary; an lvalue of it does not bind. The [record](record/README.md) is valid for the call only, as Go's
  `Record` is: a view of the call's stack, or the copy made on its frame; a handler that keeps a record keeps its
  [clone](record/clone.md), a copy that owns all it holds.
  [memory](memory/README.md) keeps clones, for tests.
- **Rotation.** A [rotating_file](rotating_file/README.md) is a writer that rotates itself, by size or at the times of
  a [cron](../time/cron/README.md), keeps a number of the rotated files and gzips them; it is given as
  [options](options.md)`::out`, and keeps the rule of one record, one write.
- **Sending logs elsewhere.** [syslog](syslog/README.md) sends the records to the machine's syslog or, over a
  connection of the program's, to a collector (RFC 5424, RFC 3164); [journald](journald/README.md) writes them to
  systemd's journal with the attributes as its fields.
- **Secrets redacted.** By default the values of the secrets' keys — `password`, `token`, `authorization`, `cookie`
  and the rest of [default_redact](default_redact.md) — are written as `[REDACTED]`, compared without case at any
  depth, a group under such a key whole; [options](options.md)`::redact` gives another list, or none. At any depth
  means a group's attributes, a described type's fields, a view's entries, those of `with` and `with_context`, and
  inside a container, a variant or a document a map's keys, a described type's fields and a document's member names,
  by the text and JSON writers and wherever a handler reads a value (its own `text()`, `json()`, `as_string()`,
  `as_group()`, a `clone()`, [memory](memory/README.md), [syslog](syslog/README.md), [journald](journald/README.md),
  [os_log_handler](os_log_handler/README.md)). Keys inside a value's own text (a string, a type's `to_text` or
  `to_string`) are not looked into ([options](options.md#how-it-works)). `crypto::secret_text`,
  `crypto::secret_bytes` and `crypto::secret<N>` are `[REDACTED]` whatever their key. One look an attribute, within
  2 % of a record's cost; one a key read inside a container or a document, about 3 ns, nothing without a list.
- **A hook on every attribute.** [options](options.md)`::replace_attr`, Go's `ReplaceAttr`, decides for each
  attribute after the redaction (and for `time`, `level`, `msg`, `source`): keep it, drop it, or write another in its
  place ([decision](../core/decision/README.md)); it sees `[REDACTED]`, never a secret, and a container or a document
  in the attribute it is given reads with the list's look.
- **Tamper-evident logs.** An [audit_file](audit_file/README.md) (`sgcl/slog/audit.h`, a header apart: it names
  crypto's keys) is a writer whose JSON lines are chained by SHA-256 and signed at checkpoints by Ed25519;
  [verify_audit](verify_audit.md) finds a line changed, inserted or removed.
- **What throws.** A record whose write fails throws nothing, nor one whose value the program's code changed while it
  was written: the line is written, that value's whole text
  `!ERROR:slog: the program's code changed the value while it was written`, as a NaN in JSON, a valueless variant and
  a cycle are written as slog's error strings ([the kinds of values](#the-kinds-of-values)). What a verb may throw is
  the program's own: what a value's `to_text` or `to_string` throws, what a handler of the program throws, what a
  writer of the program throws. [value](value/README.md)'s `as_` accessors throw `logic_error` for a value of another
  kind.

### The kinds of values

| Value | Text | JSON |
|---|---|---|
| `bool`, an integer, `float`, `double` | `true`, `-5`, `1.5`, `1e+06` (Go's `%v`); NaN as `NaN` | `true`, `-5`, `1.5`, `1000000` (json.Marshal's); NaN and ±Inf as slog's error string |
| a literal, `const char*`, `string`, `std::string`, `string_view` (`std::string_view`), a text slice | as it is, or in quotes when it has to be | a string |
| `duration`, a `std::chrono` duration | `1.5s` | nanoseconds, `1500000000` |
| `time::datetime` | `2026-09-28T14:05:01.123+02:00` (milliseconds) | RFC 3339 with the nanoseconds |
| `io::error`, `std::error_code` | its message | a string |
| `std::exception_ptr` | `std::runtime_error: what it said` (null: `<nil>`) | a string (null: `null`) |
| `optional<T>`, `nullptr` | the value, or `<nil>` | the value, or `null` |
| a type with `write_text(char*)` and `MaxText` (`net::ip_address`, `net::endpoint`, `net::ip_network`) or a `format_value` | its text, written into the line | a string |
| an `encoding::json` given as the value | its compact text (`to_string()`), made when the record is written or a handler reads it, in quotes as a text is | a string of that text |
| a type with `to_text()` or `to_string()` | its text (the string it makes is its cost) | a string |
| a type with `describe` ([field_list](../core/field_list/README.md)) | a group of its fields: `req.id=5 req.path=/a` | an object: `"req":{"id":5,"path":"/a"}` |
| an error of the library's other than `io::error` ([family::error](../core/family/error.md): `codec::error`, `txt::regex_error`, …), or of the program's that declares the family | its `message()`, as an uncaught `bad_expected_access` shows it | a string of the same text |
| [group](group/README.md)`("req", "id", id, ...)` | `req.id=5` | `"req":{"id":5}` |

The first kind that matches is taken, in the order of the table. An `encoding::json` given as an attribute's own
value is written as its text, a string in JSON, and its member names are looked at by the redaction, as a document's
in a container are: the text is made from the document when the record is written or read, not at the call. A handler
sees it as a value of kind `string`. A field of a described type that is a container, a
map, a variant or a `json` is written as Go writes a value of `KindAny`: in text as `%+v` does (`[a b]`,
`map[k:v]`, `{id:5 path:/a}`), in JSON as `json.Marshal` does; a variant valueless by an exception has no
alternative to write: `<valueless>` in text, and in JSON the error string slog writes for a value json.Marshal refuses
(`"!ERROR:json: unsupported value: valueless variant"`), as cbor's [encode](../encoding/cbor/encode.md) refuses it. A
group of no attributes is left out, as slog leaves it. Groups nest as deep as the program writes them. A pointer back,
or a getter's reference back, to a value already on the way down to it (a node's `prev` and `next`, a tree node's
`parent`) is a cycle: written as `...` in text and as json.Marshal's cycle error in
JSON (`"!ERROR:json: unsupported value: encountered a cycle"`), by both formats, by `with` and by
[clone](record/clone.md) alike, so that the work is linear in what is written; a value reached by two ways that do
not loop is written twice, as json.Marshal writes it. A described type is followed 64 levels of described types deep
in any case: the level past them is left out, as an empty group is. A container is followed 64 levels deep too: `...`
past them in text, json.Marshal's cycle error in JSON. Each level that goes deeper looks first at the stack the thread
has left: where it is under the library's reserve (32 KB in an optimized build, 64 KB in one with assertions, 256 KB
under a sanitizer), the value ends there as it ends past the 64 levels, in both formats, in `with`'s copy, in a
[clone](record/clone.md) and in a handler's reads alike, so a value as deep as a document from outside made it never
runs the thread off the end of its stack. How deep a small stack holds depends on the build: a level of records in
vectors takes about 400 to 500 bytes of the stack optimized (the text form and JSON) and about 1.4 to 1.7 KB without
optimisation, so on a thread of 128 KB an optimized build writes the 64 levels and one without optimisation ends such
a value 30 to 40 levels deep; the main thread (8 MB) and macOS's other threads (512 KB) hold the 64 levels in every
build without a sanitizer.

A value of the program is written by running the program's code — a view's getter or value form, a type's `to_text`,
a `describe`, the `empty()` that `omit_empty` asks, the text of a map's key of a type of the program's, the destructor
of what a getter returned, the `replace_attr` hook given a leaf of the value — and that code may change the value while
it is written. A getter's value that is not a number, a truth, an enumerator or a string is written where it lies
when the getter made it, nothing of the program reaching it; when the getter returns a reference, the place it gave is
looked at first (a place already on the way down is the cycle above, nothing copied) and the value written from a copy
the walk holds, made by a second call of the getter, so a getter returning a reference into the record's own vector or
optional never has the walk read a place the program's code moved. A
vector, a deque or a fixed array of values that run such code is written by index, its count read again at each
element, so an element added or erased between two elements is written or passed over. A list, a set or a map of the
library's, sorted or hashed, is written from its elements' nodes, which the walk gathers first and holds while it
writes them (but a map whose key has a JSON form of its own, `to_json` beside `to_text`, below), a map's keys' texts
made before any value where the map is written in their order (every map in text, a hashed one in JSON) or a key's
text is the program's code, else each where its entry is written: an element the program's code erases before it is written is passed over, one it adds is not given, and an insert that rehashes a hashed one changes nothing written; an immutable
container is written from the version it held when the walk came to it. A change of what holds the element being
written, or of a holder above it (a vector or a deque grown or shifted, an optional emptied, a variant given another
alternative, the element of a list, a set or a map erased), or of the count of a hashed map or set of std's, of the
program's own or of the library's under a key with a JSON form of its own while it is written (an insert may rehash it), ends the value there, reading nothing of the element again: the attribute's whole value, from where it begins, is
`!ERROR:slog: the program's code changed the value while it was written`, a string in JSON, what was written of it
taken back. A container changed two levels down puts the text in place of the whole container the attribute holds; a
described type reached through an optional that its own code empties puts it in place of that type's group
(`req.one="!ERROR:slog: …"`). The attributes before and after it are written as they are, and nothing is thrown;
`with` and [clone](record/clone.md) copy the text, and a handler's [text](value/text.md), [json](value/json.md) and
`as_group` read it (a group changed at its top gives `as_group` one attribute, `!ERROR`). An inline group (one of an
empty key) changed while it is written has no key of its own to carry the text: its attribute in the line, and in what
`with` and [clone](record/clone.md) copy, is keyed `!ERROR` (`!ERROR="!ERROR:slog: …"`, `"!ERROR":"!ERROR:slog: …"`),
as slog's `!BADKEY` marks an attribute without a key. What no walk sees, because
the container's own iteration decides it: an entry of a list, a set or a map of std's or of the program's own, of
a flat map, or of a map of the library's whose key has a JSON form of its own (`to_json` beside `to_text`), erased by
its own code while it is written (the iteration steps on from the place the erase freed, and the program may end
there), an erase followed by an insert that leaves a vector's count and first
element where they were, and the program's own sequence type whose `begin()`, `size()` or iterator changes what holds
it (the walk cannot tell its operations from the library's), and a getter returning a reference to an object that
cannot be copied, below a holder the walk does not note (an element of the record's own vector, the value of its
optional): that object is read across the program's code, and a getter or hook that moves it has the walk read the
place it left. The value given to the call is the program's to keep alive and unchanged by the code the call runs (a
getter, a hook): a text argument (`string_view`, `std::string`, a literal) is read where it lies, never copied,
while the call runs.

### The formats

Text is slog's `TextHandler` byte for byte: `time=… level=INFO msg="server started" port=8080`, a text in quotes
when it is empty or holds a space, `=`, `"`, a control, invalid UTF-8 or a code point Unicode does not call
printable, escaped inside as Go's `strconv.Quote` escapes (`\n`, `\x1b`, `\u00a0`, `\xff` for a byte of invalid
UTF-8); a group's name before its keys with a dot. JSON is slog's `JSONHandler` byte for byte: the keys `time`,
`level`, `source`, `msg`, a group an object. The time is the local zone's (`+02:00`), or UTC with
[options](options.md)`::utc` (`Z`): three places of the second in text, the nanoseconds in JSON (trailing zeros
dropped, as Go's `RFC3339Nano`). A level between the named ones is written as Go writes it, from the nearest named
level at or below it: `INFO+2`, `DEBUG-1` ([level](level.md)). `tools/slog_oracle.go` writes the lines Go writes
for the same records, and `tests/slog/oracle.cpp` compares them.

A line carries no frame but its line feed: an output that fails after part of a record, and then takes writes again,
holds the cut part followed by the next record. In text the two can read as one line of pairs, so after a failure
counted in [dropped](logger/dropped.md) a reader must not take the next line for one record; in JSON a merged line is
no valid object and never reads as a record.

`options::source` adds where the call is: `source=src/main.cpp:42` in text,
`"source":{"function":"int main()","file":"src/main.cpp","line":42}` in JSON — the function as the compiler names
it, the file as it was given to the compiler.

### The collector's log

[collector_log](collector_log.md) makes the collector's own lines (`SGCL_LOG_PRINT_LEVEL`,
[config](../core/config.md#sgcl_log_print_level)) records of a logger, instead of lines on `std::cout`: every one at
`info`, `msg=collector`, the macro's level as `verbosity`, the line of a cycle as its numbers. A line comes from the
collector's thread or from a thread's registration, where nothing managed may be touched: it is copied into a queue
of plain memory there, and written by a thread that may log — a worker on its way to sleep, the next record of any
logger, `flush()`, the exit. Until the call the lines stay on `std::cout`, byte for byte as before.

### From code written for Go

| Go | SGCL |
|---|---|
| `slog.Info("msg", "k", v)` | `slog::info("msg", "k", v)`: the pairs checked by the compiler, no `!BADKEY` |
| `slog.New(slog.NewJSONHandler(w, &slog.HandlerOptions{Level: slog.LevelDebug, AddSource: true}))` | `slog::logger(slog::options{.out = w, .level = slog::level::debug, .json = true, .source = true})`: the options a struct |
| `logger.With("k", v)`, `WithGroup("g")` | `log.with("k", v)`, `log.group("g")` |
| `slog.Group("g", ...)` | `slog::group("g", ...)` |
| `slog.LevelVar` | `slog::level_var` |
| `slog.SetDefault`, `slog.Default` | `slog::set_default`, `slog::default_logger`: atomic |
| a struct as `slog.Any` | a type with `describe`: a group; `%+v` and `json.Marshal` for its containers |
| `HandlerOptions.ReplaceAttr` | `options::replace_attr`: a `decision<slog::attr>` (allow, deny, replace), after the redaction; the groups as an `attr_path` |
| `slog.Handler` (an interface) | `slog::handler` (a value over any class that declares `slog::family::handler`, or a lambda): `with`'s attributes arrive inside the record, as a tree; the record valid for the call, as Go's |
| `Record.Clone` | `record::clone()`: a deep copy, in managed memory, to keep a record past the call |
| none | `options::buffered`, `options::sample_first`/`sample_then`/`sample_per`, `dropped()`: a batch per worker; zap's sampling |
| none | `options::redact`, on by default: the secrets' keys written as `[REDACTED]` |
| none | `slog::audit_file`, `slog::verify_audit`: a hash chain with signed checkpoints |

## Functions

| Function | Header | Description |
|---|---|---|
| [collector_log](collector_log.md) | `collector_log.h` | the collector's lines as records of a logger |
| [debug, info, warn, error](debug.md) | `logger.h` | a record written through the default logger |
| [default_logger](default_logger.md) | `logger.h` | the logger the free functions write through |
| [default_redact](default_redact.md) | `logger.h` | the keys a logger redacts by default: the secrets of OWASP's Logging Cheat Sheet |
| [fanout](fanout.md) | `logger.h` | one logger over several, each by its own level and output |
| [set_default](set_default.md) | `logger.h` | replaces the default logger, for every thread |
| [verify_audit](verify_audit.md) | `audit.h` | the chain of an audit file checked: hashes, sequences, signatures, across files |
| [with_context](with_context.md) | `logger.h` | attributes of a task, in every record it and its children log |

## Classes

| Class | Header | Description |
|---|---|---|
| [attr](attr/README.md) | `record.h` | an attribute of a record as a handler reads it: its key and value, slog's `Attr` |
| [attr_path](attr_path/README.md) | `record.h` | the groups an attribute stands in, as options::replace_attr sees it |
| [attrs](attrs/README.md) | `record.h` | the attributes of a group in order, a range of `attr`: what `value::as_group` returns |
| [audit_file](audit_file/README.md) | `audit.h` | a tamper-evident log: JSON lines chained by SHA-256, signed checkpoints, a writer for `options::out` |
| [audit_options](audit_options.md) | `audit.h` | an audit file's checkpoints, rotation and syncs |
| [audit_report](audit_report.md) | `audit.h` | what verify_audit found: the records, how far they are signed, where the chain broke |
| [audit_report::break_point](audit_report-break_point.md) | `audit.h` | where the chain of an audit file broke, and why |
| [group\<A...\>](group/README.md) | `group.h` | attributes in a group of their own, slog's `Group` |
| [handler](handler/README.md) | `handler.h` | any handler of the program held as a value, slog's `Handler` |
| [journald](journald/README.md) | `syslog.h` | a handler that writes the records to systemd's journal in its native protocol, the attributes as fields; Linux |
| [level_var](level_var/README.md) | `level.h` | a level changed while the program runs, shared by loggers, slog's `LevelVar` |
| [logger](logger/README.md) | `logger.h` | what a record is written as, from which level, with which attributes, slog's `Logger` |
| [memory](memory/README.md) | `memory.h` | a handler that keeps the records, for tests |
| [message](message/README.md) | `record.h` | the text of a record and where the call is |
| [options](options.md) | `logger.h` | what a logger is made with, slog's `HandlerOptions` and the choice of handler |
| [os_log_handler](os_log_handler/README.md) | `os_log.h` | a handler that writes the records into macOS's unified logging, a subsystem and a category |
| [record](record/README.md) | `record.h` | a record as a handler reads it, slog's `Record` |
| [rotating_file](rotating_file/README.md) | `rotating_file.h` | a log file that rotates itself by size or at a cron's times, keeps some, gzips them: a writer for `options::out` |
| [rotation](rotation.md) | `rotating_file.h` | when and how a rotating_file rotates |
| [syslog](syslog/README.md) | `syslog.h` | a handler that sends the records as syslog messages, RFC 5424 or RFC 3164, to the local daemon or over a connection |
| [syslog::options](syslog-options.md) | `syslog.h` | the facility, the names, the format and the framing of a syslog handler |
| [value](value/README.md) | `record.h` | the value of an attribute as a handler reads it, slog's `Value` |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [level](level.md) | `level.h` | the importance of a record, with Go's numbers: `debug`, `info`, `warn`, `error` |
| [syslog::facility](syslog-facility.md) | `syslog.h` | the facility of a syslog message, RFC 5424's numbers |
| [syslog::format](syslog-format.md) | `syslog.h` | RFC 5424, RFC 3164, or the one the transport wants |
| [value::kind](value-kind.md) | `record.h` | the kind of a value: `null`, `boolean`, `int64`, `string`, `group`... |

## Constants

| Constant | Header | Description |
|---|---|---|
| `level_key` | `logger.h` | `"level"`: the key of a record's level, as options::replace_attr sees it (Go's `slog.LevelKey`) |
| `message_key` | `logger.h` | `"msg"`: the key of its message (`slog.MessageKey`) |
| `source_key` | `logger.h` | `"source"`: the key of where the call is (`slog.SourceKey`) |
| `time_key` | `logger.h` | `"time"`: the key of its time (`slog.TimeKey`) |

## Families

What a handler declares in its `families` line and what a logger asks of it
([the families of slog](family/README.md), `namespace sgcl::slog::family`); a test checks a member with
`req::declares<T, slog::family::handler>`.

| Family | Header | Description |
|---|---|---|
| [handler](family/handler.md) | `family.h` | what takes records: `handle(const record&)`, and `enabled(level)` if it has one; a lambda `void(const record&)`; the value `handler` |

## See also

- [Benchmarks](benchmarks.md): a record, a handler of the program, a clone and a logger per request against Go
- [net::http::server](../net/http/server/README.md): the access log, records of the default logger
- [io::writer](../io/writer/README.md): where the lines go
- `tests/slog/logger.cpp`, `tests/slog/oracle.cpp`, `tests/slog/heap.cpp`, `tests/slog/threads.cpp`: the behaviour of
  the module, checked against Go; `tests/slog/boundary.cpp`: its boundaries
- [The modules](../README.md)
