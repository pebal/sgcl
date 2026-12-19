[sgcl](../../README.md) › [math](../README.md) › [svd](README.md)

# sgcl::math::svd::solve

```cpp
expected<vector<double>, error> solve(span<const double> b, double tol = -1) const;
```

The minimum-norm least-squares solution of A x ≈ b: of all x minimizing ‖A x − b‖₂, the shortest, x = V Σ⁺ Uᵀ b with
the singular values at or below the tolerance dropped. For any shape and any rank; for a matrix of full rank with
m ≥ n it is the solution [qr::solve](../qr/solve.md) gives.

## Parameters

| Parameter | Description |
|---|---|
| `b` | the m values of the right-hand side |
| `tol` | the singular values at or below it dropped; negative for [rank](rank.md)'s default |

## Return value

x of n values, or, when not [ok](ok.md), a [math::error](../error/README.md), its code and its message:

- `not_finite`, `"svd::solve: a NaN or an infinity in the matrix"`, for a NaN or an infinity in A;
- `no_convergence`, `"svd::solve: the SVD did not converge"`, for finite values the iteration did not settle within
  30·k sweeps.

## Complexity

O(mr + nr), r the rank.

## Exceptions

- `invalid_argument` when `b` is not of m values.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // one equation, x + y = 2: the shortest solution is (1, 1)
    math::svd s(math::matrix{{1, 1}});
    vector<double> b = {2};
    println("{}", s.solve(b).value());
}
```

Output:

```text
[0.9999999999999996, 0.9999999999999998]
```

## See also

- [least_squares](../least_squares.md): the one-line form
- [pinv](pinv.md)
- [svd](README.md)
