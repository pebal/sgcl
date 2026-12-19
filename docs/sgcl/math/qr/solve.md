[sgcl](../../README.md) › [math](../README.md) › [qr](README.md)

# sgcl::math::qr::solve

```cpp
expected<vector<double>, error> solve(span<const double> b) const;
```

The least-squares solution of A x ≈ b: the x minimizing ‖A x − b‖₂, for `rows() ≥ columns()`. The reflections are
applied to a copy of b (Qᵀb), and R x = Qᵀb is solved backward; for a square A of full rank it is the solution of
A x = b. A rank-deficient A ([rank](rank.md) below n): without pivoting an error, with pivoting the basic solution —
the unknowns past the rank, in the pivoted order, set to zero — which fits as well as any but is not the shortest;
[svd::solve](../svd/solve.md) gives the shortest.

## Parameters

| Parameter | Description |
|---|---|
| `b` | the m values of the right-hand side |

## Return value

x of n values, or a [math::error](../error/README.md) of the code `rank_deficient`, its message
`"qr::solve: the matrix is rank-deficient (qr with pivoting, or svd, solve it)"`.

## Complexity

About 4mn floating-point operations.

## Exceptions

- `invalid_argument` when the matrix has fewer rows than columns, or `b` not `rows()` values.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 1}, {1, 1}, {1, 1}};
    vector<double> b = {1, 2, 3};
    println("{}", math::qr(a).solve(b).error().message());
    println("{}", math::qr(a, true).solve(b).value());
}
```

Output:

```text
qr::solve: the matrix is rank-deficient (qr with pivoting, or svd, solve it)
[1.9999999999999998, 0]
```

## See also

- [least_squares](../least_squares.md): the one-line form
- [svd::solve](../svd/solve.md): the minimum-norm solution
- [qr](README.md)
