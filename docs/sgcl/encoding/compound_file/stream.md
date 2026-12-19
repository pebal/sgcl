[sgcl](../../README.md) › [encoding](../README.md) › [compound_file](README.md)

# sgcl::encoding::compound_file::stream

```cpp
expected<vector<byte>, error> stream(string_view path) const;                              // (1)
expected<vector<byte>, error> stream(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
```

The bytes of the stream of a path, whole, in a vector of their own: the stream's sectors (or mini sectors) read in
the order of its chain and copied, as many bytes as its size says. A stream larger than
[limits](../compound_file_limits.md)`::max_stream` given when the file was opened is refused before anything is
allocated; [open_stream](open_stream.md) reads a stream of any size a piece at a time.

2. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the stream's path, compared without case |

## Return value

The bytes, or the [error](../error/README.md): `errc::missing_field` when no stream has that path (none, or a
storage); `errc::limit_exceeded` for a stream past `max_stream`; `errc::io` when the file read fails or the file
ends before the stream's bytes (it shrank since it was opened).

## Complexity

Linear in the stream's bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_stream("Small", vector<byte>(from_range, string("in the mini stream").as_span()));
    w.add_stream("Large", vector<byte>(5000));
    vector<byte> bytes = w.to_bytes().value();

    auto file = encoding::compound_file::read(bytes).value();
    println(string(file.stream("Small").value()));
    println(file.stream("Large")->size());
    println(file.stream("Other").error().message());
    auto bounded = encoding::compound_file::read(bytes, {.max_stream = 4096}).value();
    println(bounded.stream("Large").error().message());
}
```

Output:

```text
in the mini stream
5000
offset 0: compound file: no stream "Other"
offset 0: compound file: a stream past limits::max_stream
```

## See also

- [open_stream](open_stream.md): a stream read a piece at a time
- [find](find.md): a stream's size
- [sgcl::encoding::compound_file](README.md)
