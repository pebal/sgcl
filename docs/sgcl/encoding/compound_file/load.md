[sgcl](../../README.md) › [encoding](../README.md) › [compound_file](README.md)

# sgcl::encoding::compound_file::load

```cpp
static expected<compound_file, error> load(string_view path, const limits& l = {});
```

A compound file by its path: the file read into memory whole, then as [read](read.md). The bytes are the compound
file's own, and the file is closed when the call returns.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `l` | the bounds of the reading ([compound_file_limits](../compound_file_limits.md)) |

## Return value

The compound file, or the [error](../error/README.md): `errc::io` for a file that does not open or read, the others
as of [read](read.md).

## Complexity

Linear in the file's bytes, and n log n in its n entries.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_stream("Notes/Monday", vector<byte>(from_range, string("call the bank").as_span()));
    io::write_file("notes.cfb", w.to_bytes().value());

    auto file = encoding::compound_file::load("notes.cfb").value();
    println(string(file.stream("Notes/Monday").value()));
    println(encoding::compound_file::load("none.cfb").error().message());
}
```

Output:

```text
call the bank
offset 0: input/output error: open none.cfb: No such file or directory
```

## See also

- [read](read.md): a file in memory
- [open](open.md): a file read when a stream is read
- [sgcl::encoding::compound_file](README.md)
