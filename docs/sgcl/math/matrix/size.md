[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::size

```cpp
size_t size() const noexcept;
```

The number of elements, rows × columns.

## Parameters

None.

## Return value

rows × columns.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a(4, 5);
    println("{}", a.size());
}
```

Output:

```text
20
```

## See also

- [empty](empty.md)
- [rows](rows.md), [columns](columns.md)
- [matrix](README.md)
