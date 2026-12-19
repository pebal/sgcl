[sgcl](../README.md) › [math](README.md)

# sgcl::math::determinant

```cpp
double determinant(const mdslice<const double, 2>& a);
```

det A in one line, by [lu](lu/README.md) and its [determinant](lu/determinant.md), numpy's `linalg.det`: 0 when a
pivot is exactly zero, 1 for 0 × 0; the product of the pivots, so it overflows or underflows as a product of n
numbers does. The header is `sgcl/math/linalg.h`.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the square matrix |

## Return value

The determinant.

## Complexity

2n³/3 floating-point operations.

## Exceptions

- `invalid_argument` when `a` is not square.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{}", math::determinant(math::matrix{{1, 2}, {3, 4}}));
    println("{}", math::determinant(math::matrix{{2, 0, 0}, {0, 3, 0}, {0, 0, 4}}));
}
```

Output:

```text
-2
24
```

## See also

- [lu::determinant](lu/determinant.md)
- [README: math](README.md)
