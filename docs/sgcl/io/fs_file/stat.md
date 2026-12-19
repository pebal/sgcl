[sgcl](../../README.md) › [io](../README.md) › [fs_file](README.md)

# sgcl::io::fs_file::stat

```cpp
expected<file_info, error> stat() const;
```

Returns the open file's [file_info](../file_info/README.md) (`fstat`): its size and times now, whatever name it has
meanwhile — renamed or removed, the open file is the same.

## Parameters

None.

## Return value

The information, or the [error](../error/README.md): `EBADF` for a closed handle.

## Complexity

Constant: one `fstat` on the disk, a look at the node in memory.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("a.txt", "four").value();
    io::fs_file f = tree.open_file("a.txt").value();
    tree.rename("a.txt", "b.txt").value();
    io::file_info info = f.stat().value();
    println("{} {}", info.size, info.is_regular());
}
```

Output:

```text
4 true
```

## See also

- [set_info](set_info.md)
- [fs::stat](../fs/stat.md): by name
- [sgcl::io::fs_file](README.md)
