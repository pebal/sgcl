[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [writer](README.md)

# sgcl::compress::sevenzip::writer::add_directory

```cpp
expected<void, error> add_directory(string_view name) noexcept;                            // (1)
expected<void, error> add_directory(string_view name, const entry_info& info) noexcept;    // (2)
```

Writes a directory entry, with no data and in no folder; a trailing `/` of the name is dropped. The result is the
writer's kept error, of this call or of one before it, as [add](add.md)'s. There is no `async_add_directory`: a
directory is a record of the header written at [close](close.md), so the call writes nothing to the output and does
not wait.

1. Modified now, mode 0755.
2. With the times, the mode and the attributes of `info`.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the directory's name, UTF-8, `/` between the parts, inside the directory it is extracted to (no leading `/`, no `..` above the start, no `\`, not through a symbolic link of the archive: [the rule](README.md#rules)) |
| `info` | its times, mode, attributes ([entry_info](../sevenzip-entry_info.md)) |

## Return value

Nothing, or the writer's [error](../error/README.md), kept as its first: a name refused (an empty one, one with a NUL
or not UTF-8, one [extract](../sevenzip-extract.md) would refuse: `errc::invalid_argument`), a directory after the
close (`errc::io` with the io error `io::errc::closed`), or the error kept from before.

## Complexity

Constant, and the end of the entry before.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::sevenzip::writer w(archive);
    println("{}", w.add_directory("logs/").has_value());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto e = compress::sevenzip::archive::from(archive.data())->entries()[0];
    println("{} {} {:o}", e.name, e.is_directory, (e.attributes >> 16) & 0777);
}
```

Output:

```text
true
logs true 755
```

## See also

- [add](add.md)
- [sgcl::compress::sevenzip::writer](README.md)
