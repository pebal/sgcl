[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::link

```cpp
expected<void, error> link(string_view existing, string_view name) const;
```

Makes a second name of a file, a hard link: both names are the same file, its bytes kept until the last name goes. A
directory or a symbolic link has none.

## Parameters

| Parameter | Description |
|---|---|
| `existing` | the file's name now |
| `name` | the new name |

## Return value

Nothing, or the [error](../error/README.md): `EPERM` for a directory or a link, `EEXIST`, `ENOENT`,
[errc::invalid_path](../errc.md), `ENAMETOOLONG`, `ENOSPC` past a memory tree's `max_nodes`, `EROFS` for a file system
without links.

## Complexity

The file system's: one `linkat` on the disk, two lookups in memory.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("a.txt", "shared").value();
    tree.link("a.txt", "b.txt").value();
    tree.remove("a.txt").value();
    println("{} {}", tree.read_text("b.txt").value(), tree.stat("b.txt").value().links);
}
```

Output:

```text
shared 1
```

## See also

- [symlink](symlink.md)
- [sgcl::io::fs](README.md)
