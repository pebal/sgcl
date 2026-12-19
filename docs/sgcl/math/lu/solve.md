[sgcl](../../README.md) › [math](../README.md) › [lu](README.md)

# sgcl::math::lu::solve

```cpp
expected<vector<double>, error> solve(span<const double> b) const;         // (1)
expected<matrix, error> solve(const mdslice<const double, 2>& b) const;    // (2)
```

Solves A x = b with the factors: the rows of b permuted, then L y = Pb forward and U x = y backward.

1. One right-hand side of `size()` values.
2. Many: every column of B a right-hand side, X of A X = B (B of `size()` rows, any number of columns, any view).

## Parameters

| Parameter | Description |
|---|---|
| `b` | the right-hand side, or the matrix of them |

## Return value

x (or X), or a [math::error](../error/README.md) of the code `singular`, its message
`"lu::solve: the matrix is singular"`, when a pivot is zero.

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
    math::lu f(math::matrix{{3, 1}, {1, 2}});
    vector<double> b = {9, 8};
    println("{}", f.solve(b).value());
    math::matrix bs = {{9, 3}, {8, 1}};
    println("{}", f.solve(bs)->to_string());
    math::lu g(math::matrix{{1, 1}, {1, 1}});
    println("{}", g.solve(b).error().message());
}
```

Output:

```text
[2, 3]
[[2, 1], [3, 3.3306690738754695e-17]]
lu::solve: the matrix is singular
```

## See also

- [solve](../solve.md): the one-line form
- [inverse](inverse.md)
- [lu](README.md)
