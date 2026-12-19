[sgcl](../../README.md) › [encoding](../README.md) › [json](README.md)

# sgcl::encoding::json::save, async_save

```cpp
template<class T> static expected<void, error> save(string_view path, const T& value);              // (1)
template<class T>
static async::task<expected<void, error>> async_save(string path, T value)                          // (2)
    noexcept(/* see below */);
template<size_t N>
static async::task<expected<void, error>> async_save(string path, const char (&value)[N])           // (3)
    noexcept;
expected<void, error> save(string_view path) const;                                                 // (4)
template<class V, class T>
static expected<void, error> save(string_view path, const V& value, const mapper_view<T>& view);    // (5)
template<class V, class T>
static async::task<expected<void, error>> async_save(string path, V value, mapper_view<T> view)     // (6)
    noexcept(/* see below */);
```

A value into a file in one call: the file made or written over, the text compact and a new line after it.

1. The text of a program's value, [stringify](stringify.md)`(value)`: `json::save("config.json", cfg)`.
2. (1) in a task, on the [blocking pool](../../async/spawn_blocking.md); the task holds its own `value` and `path`,
   made its own at the call, before the task exists, so the caller's objects may be gone as soon as the call returns.
3. (2) for a literal or another array of `char`, taken by reference: its characters up to its first NUL or its end,
   whichever comes first, copied at the call into a [string](../../core/string/README.md) the task holds, so an array
   without a NUL is never read past its end.
4. The text of this value, [to_string](to_string.md)`()`: `doc.save("config.json")`. Its form for a task,
   `doc.async_save("config.json")`, is [mixin::file_format's](../mixin/file_format/save.md), the value copied into
   the task and this save run on the blocking pool.
5. The text of a value through a [view](../../core/mapper_view/README.md) of `T`,
   [stringify](stringify.md)`(value, view)`.
6. (5) in a task, on the blocking pool; the task holds its own `value`, `path` and `view`, made its own as in (2).

For another style, [stringify](stringify.md)`(value, json::pretty)` or [to_string](to_string.md) with
[io::write_file](../../io/file/README.md).

## How it works

(2), (3) and (6) are plain calls that make the value owned, then the task; the writing is (1) or (5) on the blocking
pool. A value that owns its data is moved into the task, and a [slice](../../core/slice/README.md), which holds its
owner, is kept with it: no copy, and the slice shares its elements with the owner, so a change made to them before
the task writes them is written. A value that views text it does not own is copied at the call: a `string_view` (the standard's
view) and a `char` pointer into a [string](../../core/string/README.md), a literal and another array of `char` (3)
into a string of its characters up to its first NUL or its end. That copy is the one cost beyond the writing: linear
in the value's length, made once, and its memory held until the task ends. A `std::span` and a view of `std::views`
are refused as (1) and (5) refuse them.

Both forms write a literal or another array of `char` (up to its first NUL or its end, whichever comes first) and a
`char*` or a `const char*` (up to its NUL; a null pointer is the empty text) as a string, as they write a `string`
of the same characters.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path of the file |
| `value` | the value to write |
| `view` | (5–6) the view the `T`s are written through |

## Return value

Nothing, or an [error](../error/README.md): a file that cannot be made or written is `errc::io`, the
[io error](../../io/error/README.md) inside saying why (`io_error()`), with no place (its message is
`input/output error: ` and the stream's message); (1–2), (5–6) a value with no text is the error of
[stringify](stringify.md), and nothing is written.

## Complexity

Linear in the size of the text.

## Exceptions

- (1), (5) `length_error` when the text would pass the 4 GiB a [string](../../core/string/README.md) holds, what the
  program's code that the writing calls throws (`describe`, a field's `to_text` or `to_json`), and what a write of
  the file throws.
- (2), (6) At the call, what making the value owned throws: the move of the value. None — the call is noexcept —
  when the value moves without throwing, for a `string_view`, a `char` pointer and a slice. Awaiting the task throws
  what (1) or (5) throws.
- (3) None at the call, which is noexcept. Awaiting the task throws what (1) throws.
- (4) `length_error` when the text would pass 4 GiB, and what a write of the file throws.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct server {
    string host = "localhost";
    int64_t port = 8080;
    bool tls = false;

    void describe(field_list& f) {
        f.add("host", host);
        f.add("port", port);
        f.add("tls", tls);
    }
};

int main() {
    encoding::json::save("server.json", server{"example.com", 443, true});
    server s = encoding::json::load<server>("server.json");
    println("{}:{} tls {}", s.host, s.port, s.tls);
    print("{}", io::read_text("server.json").value_or(string("?")));

    encoding::json doc = encoding::json::load("server.json");
    doc.set("port", 8443).save("server.json");
    print("{}", io::read_text("server.json").value_or(string("?")));

    println(encoding::json::save("no/such/dir/server.json", s).error().message());
}
```

Output:

```text
example.com:443 tls true
{"host":"example.com","port":443,"tls":true}
{"host":"example.com","port":8443,"tls":true}
input/output error: open no/such/dir/server.json: No such file or directory
```

## See also

- [load](load.md): a value from a file
- [mixin::file_format::save](../mixin/file_format/save.md): the form of (4) for a task
- [stringify](stringify.md), [to_string](to_string.md): the text, for a file of another style
- [sgcl::encoding::json](README.md)
