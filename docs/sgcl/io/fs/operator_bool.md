[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the handle holds a file system.

## Parameters

None.

## Return value

`false` for a handle of the default constructor.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{} {}", bool(io::fs()), bool(io::memory_fs()));
}
```

Output:

```text
false true
```

## See also

- [(constructor)](fs.md)
- [sgcl::io::fs](README.md)
