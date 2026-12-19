[sgcl](../../README.md) › [encoding](../README.md) › [compound_file_writer](README.md)

# sgcl::encoding::compound_file_writer::add_storage

```cpp
expected<void, error> add_storage(string_view path);
```

A storage, empty until something is added under its path; the storages its path names are made as needed. The path
is checked whole before anything is made: each name 1 to 31 UTF-16 units of UTF-8, without NUL, `\`, `:` or `!`; a
storage of the path that is a stream, or an entry of the path's last name already in its storage (names compared
without case), refuses it. A storage that a path added before has made is already there and is refused too.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the storage's path, its names joined by `/` |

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
    println(w.add_storage("Objects/Pool").has_value());
    println(w.add_storage("objects").error().message());
    println(w.add_storage("Bad:Name").error().message());
    println(w.add_storage("A/").error().message());
}
```

Output:

```text
true
offset 0: compound file writer: a name given twice in a storage: "objects"
offset 0: compound file writer: a name with NUL, '\', ':' or '!': "Bad:Name"
offset 0: compound file writer: an empty name: "A/"
```

## See also

- [add_stream](add_stream.md)
- [sgcl::encoding::compound_file_writer](README.md)
