[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::set_info

```cpp
expected<void, error> set_info(string_view name, const info_change& c, bool follow_last = true) const;
```

Changes the attributes [info_change](../info_change.md) gives, and no other, of the name's target, or of the name
itself when `follow_last` is false (a link's own times and owner): its size, its mode, its owner and group, its times —
SFTP's `SETSTAT`. The changes are made one after another; an error stops at the first that fails.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name in the tree |
| `c` | the fields to change |
| `follow_last` | whether a link at the end is followed |

## Return value

Nothing, or the [error](../error/README.md): `ENOENT`, `EPERM` for an owner the process may not give,
[errc::invalid_path](../errc.md), `ENAMETOOLONG`, on a [memory_fs](../memory_fs.md) `EFBIG` and `ENOSPC` for a size
past its limits, `EROFS` for a read-only tree.

## Complexity

One system call a field on the disk; constant in memory, but a size extended, linear in the bytes added.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("run.sh", "echo hi").value();
    tree.set_info("run.sh", {.mode = io::permissions(0755)}).value();
    println("{:o}", unsigned(tree.stat("run.sh").value().mode));
}
```

Output:

```text
755
```

## See also

- [fs_file::set_info](../fs_file/set_info.md): on an open file
- [sgcl::io::fs](README.md)
