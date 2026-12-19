[sgcl](../../README.md) › [math](../README.md) › [eigen](README.md)

# sgcl::math::eigen::eigen

```cpp
explicit eigen(const mdslice<const double, 2>& a, bool vectors = true);
```

Decomposes the square matrix A. With `vectors` false only the values are computed and [vectors](vectors.md) is
empty.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the square matrix |
| `vectors` | whether the eigenvectors are computed; true by default |

## Complexity

O(n³) ([README](README.md#complexity)).

## Exceptions

- `invalid_argument` when `a` is not square.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // the companion matrix of x³ - 6x² + 11x - 6 = (x - 1)(x - 2)(x - 3)
    math::matrix c = {{6, -11, 6}, {1, 0, 0}, {0, 1, 0}};
    math::eigen e(c, false);
    for (auto v : e.values()) {
        println("{:.9f} {:.1f}", v.real(), v.imag());
    }
}
```

Output:

```text
3.000000000 0.0
2.000000000 0.0
1.000000000 0.0
```

## See also

- [values](values.md)
- [eigen](README.md)
