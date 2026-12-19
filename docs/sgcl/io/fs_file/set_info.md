[sgcl](../../README.md) › [io](../README.md) › [fs_file](README.md)

# sgcl::io::fs_file::set_info

```cpp
expected<void, error> set_info(const info_change& c) const;
```

Changes the attributes of the open file that `c` gives, and no other ([info_change](../info_change.md)): its size
(truncated or extended with zeros), its mode, its owner and group, its access and modification times — SFTP's
`FSETSTAT`. The changes are made one after another: an error stops at the first that fails, the earlier ones made.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the fields to change; the empty ones are left as they are |

## Return value

Nothing, or the [error](../error/README.md): `EBADF` for a closed handle, `EROFS` for a read-only tree, `EPERM`
for an owner the process may not give, on a [memory_fs](../memory_fs.md) `EFBIG` and `ENOSPC` for a size past its
limits, the system's error.

## Complexity

One system call a field on the disk (`ftruncate`, `fchmod`, `fchown`, `futimens`); constant in memory, but a size
extended, linear in the bytes added.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("a.txt", "abcdef").value();
    io::fs_file f = tree.open_file("a.txt", {.write = true}).value();
    f.set_info({.size = 3, .mode = io::permissions(0600)}).value();
    io::file_info info = f.stat().value();
    println("{} {:o}", info.size, unsigned(info.mode));
}
```

Output:

```text
3 600
```

## See also

- [fs::set_info](../fs/set_info.md): by name
- [stat](stat.md)
- [sgcl::io::fs_file](README.md)
