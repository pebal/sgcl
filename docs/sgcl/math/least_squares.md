[sgcl](../README.md) › [math](README.md)

# sgcl::math::least_squares

```cpp
expected<vector<double>, error> least_squares(const mdslice<const double, 2>& a,
                                              span<const double> b);
```

The least-squares solution of A x ≈ b for an A of any shape and rank, numpy's `linalg.lstsq`: the x minimizing
‖A x − b‖₂, and of those the shortest. For m ≥ n a [qr](qr/README.md) with pivoting solves it when its rank is n; when
it is less, or when A has fewer rows than columns, an [svd](svd/README.md) gives the minimum-norm solution. The
header is `sgcl/math/linalg.h`.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the m × n matrix |
| `b` | the m values of the right-hand side |

## Return value

x of n values, or a [math::error](error/README.md) of [svd::solve](svd/solve.md)'s:

- `not_finite`, `"svd::solve: a NaN or an infinity in the matrix"`, for a NaN or an infinity in A (square, tall or
  wide);
- `no_convergence`, `"svd::solve: the SVD did not converge"`, for finite values the iteration did not settle.

## Complexity

2mn² − 2n³/3 floating-point operations for a matrix of full rank with m ≥ n; O(mn·min(m, n)) through the SVD.

## Exceptions

- `invalid_argument` when `b` is not of m values.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // y ≈ c0 + c1 t + c2 t² through five points
    math::matrix a = {{1, 0, 0}, {1, 1, 1}, {1, 2, 4}, {1, 3, 9}, {1, 4, 16}};
    vector<double> y = {1, 2.1, 4.9, 10.2, 16.8};
    auto c = math::least_squares(a, y);
    println("{:.4f} {:.4f} {:.4f}", (*c)[0], (*c)[1], (*c)[2]);
    // two unknowns, one equation: the shortest of the solutions
    vector<double> two = {2};
    println("{}", math::least_squares(math::matrix{{1, 1}}, two).value());
}
```

Output:

```text
0.9886 0.1129 0.9643
[0.9999999999999996, 0.9999999999999998]
```

## See also

- [qr](qr/README.md), [svd](svd/README.md)
- [solve](solve.md): a square system
- [levenberg_marquardt](levenberg_marquardt.md): nonlinear least squares
- [README: math](README.md)
