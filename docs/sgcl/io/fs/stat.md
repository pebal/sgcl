[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::stat

```cpp
expected<file_info, error> stat(string_view name) const;
```

Returns what the file system says of a name ([file_info](../file_info/README.md)): its last element's name ("." for the
root), its type, its size, its mode and its time, as the file system keeps them.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name in the tree |

## Return value

The information, or the [error](../error/README.md): [errc::invalid_path](../errc.md) for a name that is no valid one
(Go's `fs.ValidPath`), `ENAMETOOLONG` for one longer than a name may be, `ENOENT`, the file system's own.

## Complexity

The file system's: a `stat` of the disk, a lookup in memory.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs files = io::memory_fs();
    files.write_file("a.txt", "four").value();
    io::file_info info = files.stat("a.txt").value();
    println("{} {} {}", info.name, info.size, info.is_regular());
    println("{}", files.stat(".").value().is_directory());
}
```

Output:

```text
a.txt 4 true
true
```

## See also

- [exists](exists.md)
- [sgcl::io::fs](README.md)
