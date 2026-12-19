[sgcl](../../README.md) › [math](../README.md) › [lu](README.md)

# sgcl::math::lu::lu

```cpp
explicit lu(const mdslice<const double, 2>& a);
```

Factors the square matrix A as PA = LU with partial pivoting: at each column the row with the largest entry of
magnitude at or below the diagonal is swapped onto it. A pivot exactly zero leaves the column as it is and marks the
factorization [singular](singular.md); the rest of the matrix is still factored. A is not kept: the factorization
holds its own copy.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the square matrix, a [matrix](../matrix/README.md) or any view of one |

## Complexity

2n³/3 floating-point operations ([README](README.md#how-it-works)).

## Exceptions

- `invalid_argument` when `a` is not square.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2}, {2, 4}};
    math::lu f(a);
    math::lu g(a.view().transposed());
    println("{} {} {}", f.size(), f.singular(), g.singular());
}
```

Output:

```text
2 true true
```

## See also

- [solve](solve.md)
- [lu](README.md)
