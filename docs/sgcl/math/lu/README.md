[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::lu

```cpp
#include <sgcl/math/linalg.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class lu {
    public:
        using families = sgcl::families<family::factorization>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::lu` is the LU factorization of a square matrix with partial pivoting, PA = LU: L lower triangular with
a unit diagonal, U upper triangular, P the order of the rows that puts the largest remaining entry of each column on
the diagonal. Made once, it solves A x = b for any number of right-hand sides at the cost of two triangular solves
each, and gives the determinant, the inverse and an estimate of the condition number: what numpy's
`linalg.solve` does inside each call (LAPACK's `dgesv`), scipy's `lu_factor` and `lu_solve`, and gonum's `mat.LU`.
For a system solved once, [solve](../solve.md) is the one-line form.

## Rules

- **Square.** Any other shape is `invalid_argument`; 0 × 0 factors (its determinant is 1).
- **A singular matrix factors.** `singular()` says whether a pivot came out exactly zero; then
  [solve](solve.md) and [inverse](inverse.md) answer with an error and [determinant](determinant.md) is 0. A matrix
  that is singular only to working precision factors as any other and solves to a result as large as its
  condition: [rcond](rcond.md) says how far to trust it.
- **NaN and infinity** in A go through to the factors and the results; nothing loops on them.
- **A copy is a handle.** The factorization is one word on the managed heap that nothing changes after the
  constructor: a copy shares it. It takes part in the atomics by its word
  ([atomic](../../core/atomic-handle/README.md)), `atomic<math::lu>` and `atomic_ref<math::lu>`, compared by
  identity.

## How it works

The constructor copies A (8 bytes an element) and keeps the n row swaps and the permutation (8 bytes each a row), and
takes ‖A‖₁ from the view for the condition's estimate. The elimination is blocked: panels of 64 columns are factored
with the pivot search down each column, and the rest of the matrix is updated by the matrix product
([operator\*](../matrix/operator_arith.md), split over the scheduler's workers from 2^21 multiply-adds), so most of
the 2n³/3 floating-point operations run in the product's kernel. Nothing else is allocated. A solve copies the
right-hand side and runs a forward and a backward substitution (2n² operations a column), the matrix form blocked by
64 rows with products; the inverse solves P I in place, 2n³ in all; the estimate of the condition is Hager's method in
Higham's form: at most five pairs of solves with A and Aᵀ and one more, O(n²), with three vectors of n.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](lu.md) | factors a square matrix |
| `(destructor)` | drops the handle; the factors are left to the collector |
| [size](size.md) | n, the rows and the columns |
| [singular](singular.md) | whether a pivot is exactly zero |
| [solve](solve.md) | x of A x = b, or X of A X = B |
| [determinant](determinant.md) | the product of the pivots with the permutation's sign |
| [inverse](inverse.md) | A⁻¹ |
| [rcond](rcond.md) | an estimate of 1 / (‖A‖₁ ‖A⁻¹‖₁) |
| [factors](factors.md) | L and U in one matrix |
| [pivots](pivots.md) | the rows of PA as rows of A |

## Complexity

The factorization 2n³/3 floating-point operations; a solve 2n² a right-hand side; the inverse 2n³; the estimate of
the condition O(n²); the determinant O(n).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{2, 1, 1}, {4, -6, 0}, {-2, 7, 2}};
    math::lu f(a);
    vector<double> b1 = {5, -2, 9};
    vector<double> b2 = {1, 0, 0};
    println("{}", f.solve(b1).value());
    println("{}", f.solve(b2).value());
    println("det {} rcond {:.3f}", f.determinant(), f.rcond());
}
```

Output:

```text
[1, 1, 2]
[0.75, 0.5, -1]
det -16 rcond 0.032
```

## See also

- [solve](../solve.md), [inverse](../inverse.md), [determinant](../determinant.md): the one-line forms
- [cholesky](../cholesky/README.md): half the work for a symmetric positive definite matrix
- [qr](../qr/README.md): least squares, and a system too ill-conditioned for LU
- [matrix](../matrix/README.md)
- [family::factorization](../family/factorization.md): the family of the factorizations, and a function over any of them
- [README: math](../README.md)
