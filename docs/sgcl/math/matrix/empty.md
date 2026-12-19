[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::empty

```cpp
bool empty() const noexcept;
```

Whether the matrix has no elements: 0 × 0, or a shape with no rows or no columns (3 × 0).

## Parameters

None.

## Return value

`size() == 0`.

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
    math::matrix none;
    math::matrix no_columns(3, 0);
    math::matrix one(1, 1);
    println("{} {} {}", none.empty(), no_columns.empty(), one.empty());
}
```

Output:

```text
true true false
```

## See also

- [size](size.md)
- [matrix](README.md)
