[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::space

```cpp
expected<disk_space, error> space(string_view name) const;
```

Returns the space of the file system the name is on ([disk_space](../disk_space.md)), SFTP's `statvfs@openssh.com`: on
a [dir_fs](../dir_fs.md) the disk's (`fstatfs` on macOS, `fstatvfs` elsewhere), on a [memory_fs](../memory_fs.md) its
`max_bytes` as the total and the bytes of its files and links' targets as used
([memory_fs_options](../memory_fs_options.md)). A dir_fs resolves the name as its other methods do: a symbolic link at
its end is followed once, within the tree, and a link that leads out of the root is
[errc::insecure_path](../errc.md), never the space of what lies outside.

## Parameters

| Parameter | Description |
|---|---|
| `name` | a name on the file system |

## Return value

The space, or the [error](../error/README.md): `ENOENT`, [errc::invalid_path](../errc.md), `ENAMETOOLONG`,
[errc::insecure_path](../errc.md) for a link out of a dir_fs's root, `ENOTSUP`
for a file system that has no space to tell (an [embedded_fs](../embedded_fs.md), one of the program's without
`space`).

## Complexity

Constant: one system call on the disk.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs({.max_bytes = 1000});
    tree.write_file("a.txt", "0123456789").value();
    io::disk_space s = tree.space(".").value();
    println("{} {} {}", s.total, s.used, s.available);
}
```

Output:

```text
1000 10 990
```

## See also

- [disk_space](../disk_space.md): the disk's by a path
- [sgcl::io::fs](README.md)
