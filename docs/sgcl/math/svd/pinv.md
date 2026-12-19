[sgcl](../../README.md) › [math](../README.md) › [svd](README.md)

# sgcl::math::svd::pinv

```cpp
expected<matrix, error> pinv(double tol = -1) const;
```

The Moore–Penrose pseudo-inverse A⁺ = V Σ⁺ Uᵀ, n × m: Σ⁺ inverts the singular values above the rank's tolerance and
sets the others to zero, so a rank-deficient or a non-square matrix has one. A⁺b is the minimum-norm least-squares
solution of A x ≈ b, which [solve](solve.md) gives without forming A⁺. The tolerance is [rank](rank.md)'s.

## Parameters

| Parameter | Description |
|---|---|
| `tol` | the singular values at or below it treated as zero; negative for the default |

## Return value

A⁺, or, when not [ok](ok.md), a [math::error](../error/README.md), its code and its message:

- `not_finite`, `"svd::pinv: a NaN or an infinity in the matrix"`, for a NaN or an infinity in A;
- `no_convergence`, `"svd::pinv: the SVD did not converge"`, for finite values the iteration did not settle within
  30·k sweeps.

## Complexity

O(mn·r), r the rank: one product.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2}, {2, 4}, {3, 6}};  // rank 1
    auto p = math::svd(a).pinv();
    math::matrix apa = a * *p * a;
    println("{} x {}", p->rows(), p->columns());
    println("{:.12f}", std::fabs(apa(2, 1) - a(2, 1)));
}
```

Output:

```text
2 x 3
0.000000000000
```

## See also

- [solve](solve.md)
- [inverse](../inverse.md): a square matrix of full rank
- [svd](README.md)
