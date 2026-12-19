[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::rows

```cpp
size_t rows() const noexcept;
```

The number of rows.

## Parameters

None.

## Return value

The rows; 0 for a 0 × 0 matrix.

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
    math::matrix a(3, 2);
    println("{} {}", a.rows(), a.columns());
}
```

Output:

```text
3 2
```

## See also

- [columns](columns.md)
- [size](size.md)
- [matrix](README.md)
