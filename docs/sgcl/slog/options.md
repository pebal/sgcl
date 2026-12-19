[sgcl](../README.md) › [slog](README.md)

# sgcl::slog::options

```cpp
#include <sgcl/slog/logger.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    struct options {
        io::writer out = io::writer(io::stderr);
        slog::handler handler;
        slog::level level = slog::level::info;
        optional<slog::level_var> level_var;
        bool json = false;
        bool source = false;
        bool utc = false;
        bool color = false;
        bool buffered = false;
        uint32_t sample_first = 0;
        uint32_t sample_then = 0;
        sgcl::duration sample_per = {};
        vector<string> redact = default_redact();
        function<decision<slog::attr>(const slog::attr_path& groups, const slog::attr& a)> replace_attr;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::slog::options` is what a [logger](logger/README.md) is made with: Go's `HandlerOptions` with the choice of handler.
By default text lines on `io::stderr` from `info` up, in the local time, the values of the secrets' keys written as
`[REDACTED]`. A plain struct, filled by designated initializers in the order of its fields, naming what differs from
the defaults: `slog::logger log(slog::options{.out = file, .level = slog::level::debug, .json = true});`.

## How it works

`redact` is compiled once, when the logger is made (the default list once for the process, shared by every logger of
it): a key longer than the longest on the list is none of them at once; otherwise one word of a table of 64, chosen by
the key's length, holds a bit for each pair of first and last letters on the list, and only a hit is compared, without
case, with the keys of that length. The look is made at every attribute written — at any depth: a group's attributes,
a described type's fields, a view's entries, those of [with](logger/with.md) and of
[with_context](with_context.md) — and at every group, described type and view under a key: one on the list is written
whole as `key=[REDACTED]`, its fields never read. The attributes of `with` are looked at once, when it is made. The
cost is a comparison of lengths, a load, a shift and a test an attribute, about 16 instructions: within 2 % of a
record of three attributes, measured against no list. A logger's own [group](logger/group.md)`(name)` is a prefix of
the keys after it, not a value: its name is not looked at.

The look goes on inside a value written as Go writes `KindAny` — a container, a variant or a document held by a
described type's field, by a view's entry or by another container — and inside an `encoding::json` given as an
attribute's own value: a map's keys, the fields of a described type held there and a document's member names
(`encoding::json`, a type with `to_json`) are looked at, and the value under a key on the list is written as
`[REDACTED]`. It is done by the text and the JSON writers, in the copies of `with` (written once, with the logger's
list; those of [with_context](with_context.md) with the default list), and wherever a handler reads a value: a
[handler](handler/README.md) of the program reading [text](value/text.md), [json](value/json.md),
[as_string](value/as_string.md) or [as_group](value/as_group.md), a [clone](record/clone.md) and so
[memory](memory/README.md), [syslog](syslog/README.md)'s text and structured data, [journald](journald/README.md)'s
fields, [os_log_handler](os_log_handler/README.md)'s text, and the attribute the `replace_attr` hook is given. It costs
nothing for a record nobody reads and nothing without a list: one look per key read, about 3 ns, when a value is
written or read. A document is walked once to look, in O(n) of its size whatever its shape; one with a name on the
list is made again with the mark, the members on the way to each hit copied and the rest shared, also O(n): 16
members with one on the list take about 0.9 µs, against 0.4 µs for the text alone.

Not covered: keys inside a value's own text — a string, or the text of a type with `to_text` or `to_string` other
than `encoding::json` — which the redaction never parses; such a value is redacted only by the key of its attribute.
A container the `replace_attr` hook builds from data of its own, not the record's, is the program's value: written as
the hook made it, redacted again by key alone. This holds while such texts are not structured data a reader would
take apart: a JSON body logged as a string is given as an `encoding::json` instead, to be looked into. Lifting it would
take a parser of each text format in the redaction, run on every text written. A [crypto::secret_text](../crypto/secret_text/README.md)
attribute is written as `[REDACTED]` under any key, the list not consulted, as
[crypto::secret_bytes](../crypto/secret_bytes/README.md) and `crypto::secret<N>` are: it is their text form, everywhere
a text is made of them.

`replace_attr` is called after the redaction, on the thread that logs, for every attribute of every record that passes
the level (a group's attributes one by one, never the group itself), and on a text or JSON writer also for `time`,
`level`, `msg` and `source` under their keys ([time_key, level_key, message_key, source_key](README.md#constants)), as
Go's `ReplaceAttr`. The hook sees `[REDACTED]` as the value of an attribute whose key is on the list, never the secret.
Its [decision](../core/decision/README.md): `allow()` writes the attribute as it is, `deny()` leaves it out (a group
left empty is not written), `replace(a)` writes the hook's [attr](attr/README.md) instead — a new key, a new value, a
group in its place — redacted again by its key and never given to the hook again. An exception from the hook keeps the
attribute as it is and adds the exception's text under `!replace_attr`: a log call never throws because of a hook.
`groups` ([attr_path](attr_path/README.md)) names the groups the attribute stands in, a view of the writing's own stack
kept by nothing past the call. A container or a document in the attribute the hook is given reads with the list's
look. An attribute the hook makes with [slog::attr](attr/attr.md)`(key, value)` is a managed object of its own; made
of the record's values — a key renamed over `a.value()`, a [group](group/README.md) of them — it is copied with the
logger's list, so the containers and documents in them stay redacted. A hook may answer `replace(a)` with the very
attribute it was given: the library copies it at once, while it lives, as `slog::attr(key, value)` copies, with the
list. A [handler](handler/README.md) of the program gets the record as it is when nothing in it is
redacted or touched by the hook, else a copy with both done, made on the call's frame: no allocation for a record of
five attributes, managed blocks sized to a larger one; the hook's answers other than `allow()` wait for the copy on
the same frame (two of them; a managed list past that). With a hook, a record holding a value whose reading runs the
program's code (a getter, a value form, a type's `to_text`, a `describe` object by object, an `empty()` or an
`==` with its default that `omit_empty` asks, anywhere in a described type or a container) is copied first, the same way, and the hook and the
handler are both given the copy, whatever the hook answers: what the hook decided is what the handler reads, however
the program's code answers a second reading. A described type of numbers, strings and enums read by their places
runs none and is scanned where it lies (an enum's emptiness is its underlying value: an `operator==` the program
declares for it is never called), and so is a fixed array, a
vector, a list, a set or a map of the library's or of std's holding such values under keys that are strings,
integers or truths: core marks which types and containers run nothing of the program's, and the hook asks those marks,
once an attribute, from the type's tables and no value. A program's own range (its `begin()`, `size()` and iterator), a map whose key makes its text by the
program's code (`to_text`) and a type described object by object are the program's code, and a record holding one is
copied. The copy costs what a [clone](record/clone.md) of the record costs, a container's two texts included, several
times the scan: a record of an order of ten described items, scanned where it lies, takes about 0.12 µs through a hook
that allows every attribute. The copy is valid for
the call, as the record is: a handler that keeps it keeps its [clone](record/clone.md). Either way the record carries the logger's list, for the call:
a container or a document in a value is looked into when the handler reads it, not before. Its record's own fields (time, level, message) are its to treat. The cost is the hook's call an attribute: a record of five
attributes through a hook that allows every one takes about 1.5 times as long. The hook returns quickly and never
blocks.

## Member objects

| Member | Description |
|---|---|
| `out` | the [writer](../io/writer/README.md) the text or JSON lines go to; `io::stderr` by default. Without `buffered`, every record is one `write` to it from the thread that logs, so it takes writes from many threads at once (a file opened for appending, `io::stderr`, a connection). An empty writer is no output: every record is lost, counted by [dropped](logger/dropped.md) and said once on `io::stderr` |
| `handler` | when set, the records go to this [handler](handler/README.md) of the program instead of `out`, and `json` is not read; empty by default |
| `level` | the least level written; `info` by default |
| `level_var` | when set, the least level is read from this [level_var](level_var/README.md) at every record, in place of `level`; empty by default |
| `json` | JSON lines, slog's `JSONHandler`; text lines, slog's `TextHandler`, otherwise; `false` by default |
| `source` | where the call is, written as `source` (slog's `AddSource`): `source=src/main.cpp:42` in text, `"source":{"function":"int main()","file":"src/main.cpp","line":42}` in JSON; `false` by default |
| `utc` | the time in UTC (`Z`), not the local zone (`+02:00`); `false` by default |
| `color` | text lines in colour, as tint and zerolog's console writer make them: the time and each key dim, the level in its colour (`DEBUG` bright black, `INFO` green, `WARN` yellow, `ERROR` and up bold red), the values as they are. Only when `out` is a terminal that shows colour and the environment allows it, asked when the logger is made ([io::terminal_colors](../io/terminal_colors.md): `NO_COLOR`, `FORCE_COLOR`, `TERM`); plain text into a file or a pipe, and never in JSON or for a `handler`; `false` by default |
| `buffered` | the lines gathered per worker of the scheduler, a batch of 32 KB each, written by one write when it is full, at a record of `warn` and up (itself included), when the worker goes to sleep, at [flush](logger/flush.md) and at exit (`atexit`, `at_quick_exit`). The order across workers holds only within each worker; every line has its time. A thread that is no worker shares one batch with the others. For a writer that must not take writes from many threads (a `buffered_writer`), and where many lines a second go to a file. Each batch has one lock that only a `flush()` or the exit meets from another thread; a line longer than a batch is written alone. A logger with a `handler` is not batched: the handler is given each record as it comes. `false` by default |
| `sample_first` | sampling, as zap's sampler: of the records of one level and one message in each span of `sample_per`, the first `sample_first` are written; `0` by default |
| `sample_then` | and after them every `sample_then`-th; `0`, the default, is none more |
| `sample_per` | the span the records are counted in; zero, the default, is no sampling. The spans are counted from the epoch, per worker, without a lock between workers (a hash of the level and the message into 256 counters each). The records left out are said once, in a line of their own before the first record after their span: `level=WARN msg="records sampled out" count=6` |
| `redact` | the keys whose values are written as `[REDACTED]`, compared without case, at any depth; a group, a described type or a view under such a key written whole as `[REDACTED]`; inside a container or a document, a map's keys, a described type's fields and a document's member names, by the writers and wherever a handler reads the value (section "How it works"). Any number of keys, of any length; empty keys left out. [default_redact](default_redact.md)`()` by default, the secrets of OWASP's Logging Cheat Sheet; empty: nothing redacted by key. The attributes of [with_context](with_context.md) are written with the default list whatever a logger's (a logger of another list writes them again for each record) |
| `replace_attr` | when set, called for each attribute after the redaction: `allow()` keeps it, `deny()` drops it, `replace(a)` writes `a` in its place (section "How it works"); empty by default |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::logger log(slog::options{
        .out = io::stdout, .level = slog::level::debug, .json = true, .utc = true});
    log.debug("json from debug");

    slog::logger sampled(slog::options{
        .out = io::stdout, .sample_first = 2, .sample_then = 3, .sample_per = 1 * hour});
    for (int i : range(10)) {
        sampled.info("tick", "i", i);
    }
}
```

Output:

```text
{"time":"2026-09-28T12:05:01.123456Z","level":"DEBUG","msg":"json from debug"}
time=2026-09-28T14:05:01.123+02:00 level=INFO msg=tick i=0
time=2026-09-28T14:05:01.123+02:00 level=INFO msg=tick i=1
time=2026-09-28T14:05:01.123+02:00 level=INFO msg=tick i=4
time=2026-09-28T14:05:01.123+02:00 level=INFO msg=tick i=7
```

The redaction, by default and with a list of the program's, and a hook that drops the time and hides a user's name:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::logger log(slog::options{.out = io::stdout});
    log.info("login", "user", "ann", "Password", "hunter2", slog::group("db", "token", "t0k", "host", "db1"));

    slog::logger own(slog::options{.out = io::stdout, .redact = {"card"}});
    own.info("paid", "card", "4111 1111 1111 1111", "password", "listed no more");

    auto hide = [](const slog::attr_path&, const slog::attr& a) {
        string key(a.key());
        if (key == slog::time_key) {
            return decision<slog::attr>::deny("");
        }
        if (key == "user") {
            return decision<slog::attr>::replace(slog::attr("user", string("<hidden>")));
        }
        return decision<slog::attr>::allow();
    };
    slog::logger hooked(slog::options{.out = io::stdout, .replace_attr = hide});
    hooked.info("login", "user", "ann", "token", "t0k");
}
```

Output:

```text
time=2026-09-28T14:05:01.123+02:00 level=INFO msg=login user=ann Password=[REDACTED] db.token=[REDACTED] db.host=db1
time=2026-09-28T14:05:01.123+02:00 level=INFO msg=paid card=[REDACTED] password="listed no more"
level=INFO msg=login user=<hidden> token=[REDACTED]
```

The look inside a map held by a described type and inside a document, in the text writer and in a handler of the
program that reads the values:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

struct request {
    sorted_map<string, string> headers;
    string path;

    void describe(field_list& f) {
        f.add("headers", headers);
        f.add("path", path);
    }
};

int main() {
    request r;
    r.headers["Accept"] = "*/*";
    r.headers["Authorization"] = "Bearer abc";
    r.path = "/a";
    auto body = encoding::json::parse(R"({"user":"ann","token":"t0k"})").value();

    slog::logger log(slog::options{.out = io::stdout});
    log.info("in", "req", r, "body", body);

    slog::logger reader([](const slog::record& rec) {
        for (slog::attr a : rec) {
            println("{}: {}", a.key(), a.value().text());
        }
    });
    reader.info("in", "req", r, "body", body);
}
```

Output:

```text
time=2026-09-28T14:05:01.123+02:00 level=INFO msg=in req.headers="map[Accept:*/* Authorization:[REDACTED]]" req.path=/a body="{\"user\":\"ann\",\"token\":\"[REDACTED]\"}"
req: [headers=map[Accept:*/* Authorization:[REDACTED]] path=/a]
body: {"user":"ann","token":"[REDACTED]"}
```

## See also

- [logger](logger/README.md): what is made of the options
- [level_var](level_var/README.md), [handler](handler/README.md): what the options may name
- [default_redact](default_redact.md), [attr_path](attr_path/README.md), [attr](attr/README.md): the redaction and the hook
- [sgcl::slog](README.md)
