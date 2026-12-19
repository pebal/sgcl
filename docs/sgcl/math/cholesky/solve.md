[sgcl](../../README.md) › [math](../README.md) › [cholesky](README.md)

# sgcl::math::cholesky::solve

```cpp
expected<vector<double>, error> solve(span<const double> b) const;         // (1)
expected<matrix, error> solve(const mdslice<const double, 2>& b) const;    // (2)
```

Solves A x = b with the factor: L y = b forward, Lᵀ x = y backward.

1. One right-hand side of `size()` values.
2. Every column of B a right-hand side: X of A X = B.

## Parameters

| Parameter | Description |
|---|---|
| `b` | the right-hand side, or the matrix of them |

## Return value

x (or X), or a [math::error](../error/README.md) of the code `not_positive_definite`, its message
`"cholesky::solve: the matrix is not positive definite"`, when not [ok](ok.md).

## Complexity

2n² floating-point operations a right-hand side.

## Exceptions

- `invalid_argument` when `b` has not `size()` rows.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::cholesky f(math::matrix{{4, 2}, {2, 3}});
    vector<double> b = {6, 5};
    println("{}", f.solve(b).value());
    println("{}", f.solve(math::matrix::identity(2))->to_string());
}
```

Output:

```text
[1, 0.9999999999999999]
[[0.375, -0.24999999999999994], [-0.24999999999999994, 0.4999999999999999]]
```

## See also

- [lu::solve](../lu/solve.md)
- [cholesky](README.md)
