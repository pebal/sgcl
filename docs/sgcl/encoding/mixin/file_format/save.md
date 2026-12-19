[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [file_format](README.md)

# sgcl::encoding::mixin::file_format\<D\>::save, async_save

```cpp
expected<void, error> save(string_view path) const;                           // (1)
async::task<expected<void, error>> async_save(string path) const noexcept;    // (2)
```

The value into a file in one line, the file made or written over: `config.save("app.toml")`.

1. Written now. The mixin's for [toml](../../toml/README.md), [yaml](../../yaml/README.md),
   [ini](../../ini/README.md), [dotenv](../../dotenv/README.md), [icalendar](../../icalendar/README.md) and
   [vcard](../../vcard/README.md): the class's [to_string](../../toml/to_string.md) as it is, whose lines end in a
   new line already. [json](../../json/save.md) and [xml](../../xml/save.md) declare their own save, which ends the
   text with a new line; [email](../../email/save.md) its own, which writes as its write options say, and
   [plist](../../plist/load.md) its own, which writes the form asked (the XML one by default). The path is given as
   a [string_view](../../../core/aliases.md), which every text converts to: a string or a piece of one, a
   `std::string`, a literal, a `char*` or a `const char*` up to its NUL.
2. (1) for a task, every member's: the value copied into the task and the class's `save(path)` — this one or its
   own — run on a thread of the [blocking pool](../../../async/spawn_blocking.md), the worker given back meanwhile.
   A property list is written in the XML form, as `save(path)` writes it.

## How it works

(1) is an inline template: the class's `to_string` makes the text once, and the text is written whole into the
file, made or written over. (2) copies the value into the task's frame — a handle, the value shared, never its text — and the
path, so the task outlives the object it was made from; the write runs on the blocking pool, one switch of thread
there and back. A task never awaited writes nothing.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path of the file |

## Return value

Nothing, or the [error](../../error/README.md) `errc::io`, without a place, `io_error()` saying why, for a file that
does not open or write (its message is `input/output error: ` and the stream's message); a property list's XML form
`unsupported_value` for a string XML cannot hold, nothing written.

## Complexity

Linear in the size of the value as written.

## Exceptions

- (1) What the class's `to_string` throws (in toml `invalid_argument` for a value that is no table) and what a write
  of the file throws.
- (2) None from the call; awaiting the task throws what (1) throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> in_a_task(encoding::yaml config) {
    auto saved = co_await config.async_save("app.yaml");
    println(saved.has_value());
}

int main() {
    encoding::toml config = encoding::toml::table({{"name", "app"}, {"server", encoding::toml::table({{"port", 8080}})}});
    config.save("app.toml");
    print("{}", io::read_text("app.toml").value_or(string("?")));

    in_a_task(encoding::yaml::mapping({{"name", "app"}, {"ports", encoding::yaml::sequence({80, 443})}})).wait();
    print("{}", io::read_text("app.yaml").value_or(string("?")));
    println(config.save("no/such/dir/app.toml").error().message());
}
```

Output:

```text
name = "app"

[server]
port = 8080
true
name: app
ports:
  - 80
  - 443
input/output error: open no/such/dir/app.toml: No such file or directory
```

## See also

- [load, async_load](load.md): a value from a file
- [json::save](../../json/save.md), [xml::save](../../xml/save.md): the typed forms, a program's value into a file
- [sgcl::encoding::mixin::file_format\<D\>](README.md)
