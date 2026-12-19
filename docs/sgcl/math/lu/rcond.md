[sgcl](../../README.md) › [math](../README.md) › [lu](README.md)

# sgcl::math::lu::rcond

```cpp
double rcond() const;
```

An estimate of the reciprocal condition number in the 1-norm, 1 / (‖A‖₁ ‖A⁻¹‖₁): near 1 for a well-conditioned
matrix, near the machine epsilon (2.2e-16) or below for one singular to working precision. A solution of A x = b has
lost about log₁₀(1 / rcond) of its sixteen digits.

## How it works

‖A‖₁ is taken from A when it is factored; ‖A⁻¹‖₁ is estimated by Hager's method in Higham's form (LAPACK's `dgecon`
likewise): at most five pairs of solves with A and Aᵀ from the factors, and one more with a vector of alternating
signs, O(n²) in all and three vectors of n, nothing of n². The estimate of ‖A⁻¹‖₁ is never above the truth, so rcond
is never below the true reciprocal: in the tests it is within a factor of 3 of it.

## Parameters

None.

## Return value

The estimate; 0 for a singular factorization or a zero matrix, NaN when A held a NaN or an infinity (and no pivot
was zero), infinity for 0 × 0.

## Complexity

O(n²).

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // the Hilbert matrices, 1 / (i + j + 1): famously ill-conditioned
    for (int n : {3, 6, 9, 12}) {
        math::matrix h(n, n);
        for (int i : range(n)) {
            for (int j : range(n)) {
                h(i, j) = 1.0 / (i + j + 1);
            }
        }
        println("{} {:.1e}", n, math::lu(h).rcond());
    }
}
```

Output:

```text
3 1.3e-03
6 3.4e-08
9 9.1e-13
12 2.6e-17
```

## See also

- [singular](singular.md)
- [svd](../svd/README.md): the exact condition number in the 2-norm, σ₁ / σₙ
- [lu](README.md)
