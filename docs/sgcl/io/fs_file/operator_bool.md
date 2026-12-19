[sgcl](../../README.md) › [io](../README.md) › [fs_file](README.md)

# sgcl::io::fs_file::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the handle holds a file: `false` for a handle made by the default constructor. A closed file is still
held: [close](close.md) does not empty the handle.

## Parameters

None.

## Return value

`true` when the handle holds a file, open or closed.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("a.txt", "x").value();
    io::fs_file none;
    io::fs_file f = tree.open_file("a.txt").value();
    println("{} {}", bool(none), bool(f));
}
```

Output:

```text
false true
```

## See also

- [(constructor)](fs_file.md)
- [sgcl::io::fs_file](README.md)
