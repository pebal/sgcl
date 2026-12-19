[sgcl](../../README.md) › [io](../README.md) › [fs_file](README.md)

# sgcl::io::operator==, operator!= (sgcl::io::fs_file)

```cpp
friend bool operator==(const fs_file& a, const fs_file& b) noexcept;
```

Checks whether `a` and `b` are handles of the same open file, made by one call of
[fs::open_file](../fs/open_file.md). Two opens of one name are not the same. A hidden friend; `a != b` is rewritten to
it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when `a` and `b` refer to the same open file, or both hold none.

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
    io::fs_file a = tree.open_file("a.txt").value();
    io::fs_file copy = a;
    io::fs_file b = tree.open_file("a.txt").value();
    println("{} {}", a == copy, a != b);
}
```

Output:

```text
true true
```

## See also

- [sgcl::io::fs_file](README.md)
