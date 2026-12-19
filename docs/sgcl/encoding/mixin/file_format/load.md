[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [file_format](README.md)

# sgcl::encoding::mixin::file_format\<D\>::load, async_load

```cpp
static expected<D, error> load(string_view path);                           // (1)
static async::task<expected<D, error>> async_load(string path) noexcept;    // (2)
```

The value of a file in one line: the file opened, its text read by the class's parse of a
stream as it comes, and the file closed after — `toml::load("app.toml")`, `yaml::load("app.yaml")`,
`dotenv::load(".env")`.

1. Read now. The mixin's for [json](../../json/load.md), [toml](../../toml/README.md),
   [yaml](../../yaml/README.md), [xml](../../xml/load.md), [ini](../../ini/README.md),
   [dotenv](../../dotenv/README.md), [icalendar](../../icalendar/README.md) and [vcard](../../vcard/README.md): the
   value parse gives with its default options — one document of a YAML file (a file of several is read by
   [parse_all](../../yaml/parse_all.md) of its text), the root element of an XML one, the sections of an INI file,
   the entries of a .env, a calendar, a card. [email](../../email/load.md) and [plist](../../plist/load.md) declare
   their own load, which hides this one: a message read whole under its limits, a property list of either form.
   The path is given as a [string_view](../../../core/aliases.md), which every text converts to: a string or a piece
   of one, a `std::string`, a literal, a `char*` or a `const char*` up to its NUL; the file's handle keeps its path,
   so a string of it is made beside the open, one copy, from a string too.
2. (1) for a task, every member's: the class's load — this one or its own — on a thread of the
   [blocking pool](../../../async/spawn_blocking.md), the worker given back meanwhile. The path is taken by value: a
   task runs after the call that made it.

## How it works

(1) is an inline template: a string of the path is made for the file's handle, the file is opened, its text parsed by
the class's parse of a stream as it is read, in the blocks of the stream, and the file closed, with no copy of the
whole text kept beside the value. (2) copies the path into the task's frame and hands the read to the blocking pool,
one switch of thread there and back; the event loop's worker is free in between. A task never awaited reads nothing.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path of the file |

## Return value

The value, or the [error](../../error/README.md): parse's, with its line and column, for the text;
`limit_exceeded` without a place, in icalendar and vcard, for a file past their `max_size` (64 MiB), no more than
`max_size` + 1 bytes of it read; `errc::io` without a place, `io_error()` saying why, for a file that does not open
or read (its message is `input/output error: ` and the stream's message).

## Complexity

Linear in the length of the file.

## Exceptions

- (1) What the class's parse of a stream throws.
- (2) None from the call; awaiting the task throws what (1) throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> in_a_task() {
    auto env = co_await encoding::dotenv::async_load(".env");
    println(env->get("HOST", "?"));
}

int main() {
    io::write_file("app.toml", "name = 'app'\n[server]\nport = 8080\n");
    encoding::toml config = encoding::toml::load("app.toml").value();
    println("{} {}", config["name"].as_string(), config["server"]["port"].as_int(80));

    io::write_file("app.ini", "[server]\nhost = example.com\n");
    println(encoding::ini::load("app.ini")->get("server", "host", "?"));

    io::write_file(".env", "HOST=db.example.com\n");
    in_a_task().wait();
    println(encoding::yaml::load("missing.yaml").error().message());
}
```

Output:

```text
app 8080
example.com
db.example.com
input/output error: open missing.yaml: No such file or directory
```

## See also

- [save, async_save](save.md): a value into a file
- [json::load](../../json/load.md), [xml::load](../../xml/load.md): the typed forms, a program's value of a file
- [sgcl::encoding::mixin::file_format\<D\>](README.md)
