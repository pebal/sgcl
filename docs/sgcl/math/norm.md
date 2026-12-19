[sgcl](../README.md) › [math](README.md)

# sgcl::math::norm

```cpp
double norm(span<const double> x) noexcept;                                                   // (1)
double norm(const mdslice<const double, 2>& a, matrix_norm kind = matrix_norm::frobenius);    // (2)
```

The size of a vector or a matrix. The header is `sgcl/math/linalg.h`.

1. The Euclidean norm of a vector, √(Σ xᵢ²), scaled so that nothing overflows or underflows on the way: the norm of
   (3e200, 4e200) is 5e200 and of (3e-200, 4e-200) 5e-200, to the last bit or two, where the plain sum of squares
   gives infinity and 0.
2. A norm of a matrix, by [matrix_norm](matrix_norm.md): Frobenius (the default, the Euclidean norm of the elements),
   one (the largest column sum of magnitudes), infinity (the largest row sum) or spectral (the largest singular
   value, ‖A‖₂, by an [svd](svd/README.md)).

- (1–2) NaN when an element is NaN, else infinity when one is infinite (for every kind of (2)). An empty vector or
  matrix has norm 0.

## How it works

(1) and the Frobenius norm take two passes: the largest magnitude, then the sum of squares scaled by a power of two
near it (subnormal values scaled in two steps), so the scaling itself rounds nothing; a strided view is summed row by
row and the rows' norms combined. The one and infinity norms are one pass. None of these allocates. The spectral
norm is a whole SVD: O(mn·min(m, n)) work and a copy of the matrix, the price of the 2-norm; the others bound it,
‖A‖₂ ≤ ‖A‖_F and ‖A‖₂ ≤ √(‖A‖₁ ‖A‖∞).

## Parameters

| Parameter | Description |
|---|---|
| `x` | the vector |
| `a` | the matrix, any 2-D view |
| `kind` | which norm; Frobenius by default |

## Return value

The norm.

## Complexity

- (1) Linear in the length.
- (2) Linear in the elements, but O(mn·min(m, n)) for the spectral norm.

## Exceptions

- (1) None.
- (2) `invalid_argument` for a `kind` outside the enumeration.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    vector<double> v = {3e200, 4e200};
    println("{:.6e}", math::norm(v));
    math::matrix a = {{1, -2}, {3, 4}};
    println("{:.6f} {} {} {:.6f}", math::norm(a), math::norm(a, math::matrix_norm::one),
            math::norm(a, math::matrix_norm::infinity), math::norm(a, math::matrix_norm::spectral));
}
```

Output:

```text
5.000000e+200
5.477226 6 7 5.116673
```

## See also

- [matrix_norm](matrix_norm.md)
- [dot](dot.md)
- [README: math](README.md)
