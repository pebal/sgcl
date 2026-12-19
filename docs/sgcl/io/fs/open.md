[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::open

```cpp
expected<io::reader, error> open(string_view name) const;
```

Returns a file as a [reader](../reader/README.md), to read as it is needed: a file of the disk read from the disk, an
embedded one from the program's image, a file in memory from the bytes it had when it was opened (a later write gives
the file new bytes, the reader keeps the old). A file system of the program's without `open` is read whole by its
`read_file` and handed out as a [buffer](../buffer/README.md). The size, when it is wanted first, is [stat](stat.md)'s.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the file |

## Return value

The reader, or the [error](../error/README.md): [errc::invalid_path](../errc.md) for a name that is no valid one (Go's
`fs.ValidPath`), `ENAMETOOLONG` for one longer than a name may be, `ENOENT`, `EISDIR`.

## Complexity

The file system's: an `open` of the disk, constant in memory.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    files.write_file("log.txt", "one\ntwo\n").value();
    io::reader r = files.open("log.txt").value();
    print("{}", io::read_all_text(r).value());
}
```

Output:

```text
one
two
```

## See also

- [read_file](read_file.md)
- [sgcl::io::fs](README.md)
