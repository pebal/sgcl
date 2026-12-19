[sgcl](../../README.md) › [math](../README.md) › [eigen_symmetric](README.md)

# sgcl::math::eigen_symmetric::eigen_symmetric

```cpp
explicit eigen_symmetric(const mdslice<const double, 2>& a, bool vectors = true);
```

Decomposes the symmetric matrix of A's lower triangle. With `vectors` false only the values are computed, at about a
third of the work, and [vectors](vectors.md) is 0 × 0.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the square matrix, its lower triangle read |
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
    math::matrix a = {{4, 0}, {1, 3}};  // read as [[4, 1], [1, 3]]
    math::eigen_symmetric values_only(a, false);
    println("{:.6f} {:.6f}", values_only.values()[0], values_only.values()[1]);
    println("{}", values_only.vectors().empty());
}
```

Output:

```text
2.381966 4.618034
true
```

## See also

- [values](values.md)
- [eigen_symmetric](README.md)
