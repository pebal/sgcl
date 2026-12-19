[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::symlink

```cpp
expected<void, error> symlink(const string& target, string_view name) const;
```

Makes a symbolic link at `name` whose target is `target`, stored as given. The tree follows it only within itself:
[resolve](resolve.md) takes an absolute target from the tree's root and stops a `..` at it, and the calls of a file
server's view refuse it on a name's way ([dir_fs](../dir_fs.md)). On a [memory_fs](../memory_fs.md) the target counts
against `max_bytes` and the link against `max_nodes` ([memory_fs_options](../memory_fs_options.md)).

## Parameters

| Parameter | Description |
|---|---|
| `target` | what the link points to: a path in the tree, absolute from its root or relative to the link's directory |
| `name` | the link's name |

## Return value

Nothing, or the [error](../error/README.md): `EEXIST`, `ENOENT` for a directory that is not there,
[errc::invalid_path](../errc.md) for a name that is no valid one, `ENAMETOOLONG` for a name or a target longer than a
name may be, `ENOSPC` past a memory tree's limits, `EROFS` for a file system without links.

## Complexity

The file system's: one `symlinkat` on the disk; in memory a lookup and the target copied.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("v2.txt", "two").value();
    tree.symlink("v2.txt", "current.txt").value();
    println("{}", tree.read_text("current.txt").value());
    println("{}", tree.symlink("x", "current.txt").error().is_exists());
}
```

Output:

```text
two
true
```

## See also

- [read_link](read_link.md), [lstat](lstat.md), [link](link.md)
- [sgcl::io::fs](README.md)
