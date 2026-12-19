[sgcl](../../README.md) › [encoding](../README.md) › [compound_file_writer](README.md)

# sgcl::encoding::compound_file_writer::add_stream

```cpp
expected<void, error> add_stream(string_view path, vector<byte>&& data);
```

A stream of the bytes given; the storages its path names are made as needed. The vector is taken over, its bytes
never copied, and kept by the writer until it dies; a refused stream leaves it with the caller. The path is checked
whole before anything is made, as [add_storage](add_storage.md) checks it: each name 1 to 31 UTF-16 units of UTF-8,
without NUL, `\`, `:` or `!`, no storage of the path a stream, the last name not in its storage yet (names compared
without case). A stream under 4096 bytes goes into the file's mini stream when it is written, a larger one into
sectors of its own.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the stream's path, its names joined by `/` |
| `data` | its bytes, moved from |

## Return value

Nothing, or the [error](../error/README.md) `errc::invalid_value` with the reason and the path; the writer is left as
it was.

## Complexity

Logarithmic in the entries, linear in the path.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    vector<byte> body(from_range, string("Dear Ann,").as_span());
    println(w.add_stream("Message/Body", std::move(body)).has_value());
    println(w.add_stream("message/BODY", vector<byte>(1)).error().message());
    println(w.add_stream("Message/Body/Part", vector<byte>(1)).error().message());
    println(w.add_stream("A name longer than thirty-one units", vector<byte>(1)).error().message());
}
```

Output:

```text
true
offset 0: compound file writer: a name given twice in a storage: "message/BODY"
offset 0: compound file writer: a stream used as a storage: "Message/Body/Part"
offset 0: compound file writer: a name past 31 UTF-16 units: "A name longer than thirty-one units"
```

## See also

- [add_storage](add_storage.md)
- [write](write.md), [to_bytes](to_bytes.md)
- [sgcl::encoding::compound_file_writer](README.md)
