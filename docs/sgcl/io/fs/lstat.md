[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::lstat

```cpp
expected<file_info, error> lstat(string_view name) const;
```

Returns what the tree says of the name itself ([file_info](../file_info/README.md)): a link's own, not its target's, as
[stat](stat.md) gives. A file system without links answers as `stat` does.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name in the tree |

## Return value

The information, or the [error](../error/README.md): [errc::invalid_path](../errc.md) for a name that is no valid one,
`ENAMETOOLONG` for one longer than a name may be, `ENOENT`, the file system's own.

## Complexity

The file system's: one `fstatat` on the disk, a lookup in memory.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("a.txt", "four").value();
    tree.symlink("a.txt", "link").value();
    println("{}", tree.lstat("link").value().is_symlink());
    println("{}", tree.stat("link").value().size);
}
```

Output:

```text
true
4
```

## See also

- [stat](stat.md), [read_link](read_link.md)
- [sgcl::io::fs](README.md)
