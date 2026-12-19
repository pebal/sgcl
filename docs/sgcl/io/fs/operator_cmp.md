[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::operator== (sgcl::io::fs)

```cpp
friend bool operator==(const fs& a, const fs& b) noexcept;
```

Checks whether `a` and `b` hold the same file system: the same object. Two copies of one value are equal; two values
of two trees in memory are not, whatever they hold. Two empty values are equal. `!=` is the negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the values to compare |

## Return value

`true` when both hold the same file system, or both are empty.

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
    io::fs same = tree;
    io::fs other = io::memory_fs();
    println("{} {} {}", tree == same, tree == other, io::fs() == io::fs());
}
```

Output:

```text
true false true
```

## See also

- [sgcl::io::fs](README.md)
