[sgcl](../../README.md) › [io](../README.md) › [fs_file](README.md)

# sgcl::io::fs_file::close

```cpp
expected<void, error> close() const;
```

Closes the open file for every copy of the handle: every call after it fails with `EBADF`; a second close does nothing.
Without it the file is closed when the last copy goes. A file of the disk is closed by `close(2)`, whose error is
returned; a file in memory removed while it was open gives its bytes back to the tree's limits now.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md) of `close(2)`.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("a.txt", "x").value();
    io::fs_file f = tree.open_file("a.txt").value();
    io::fs_file copy = f;
    f.close().value();
    println("{}", copy.stat().error().message());
    println("{}", bool(f.close()));
}
```

Output:

```text
stat a.txt: Bad file descriptor
true
```

## See also

- [sync](sync.md)
- [sgcl::io::fs_file](README.md)
