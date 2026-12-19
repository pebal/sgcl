[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::qr

```cpp
#include <sgcl/math/linalg.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class qr {
    public:
        using families = sgcl::families<family::factorization>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::qr` is the QR factorization A P = Q R of an m × n matrix by Householder reflections: Q with orthonormal
columns, R upper triangular, P the identity or, with pivoting, the order of the columns that brings the largest
remaining column forward at each step (Businger and Golub). It solves least-squares problems, A x ≈ b with more
equations than unknowns, without squaring the condition as the normal equations do, and with pivoting it shows the
rank on R's diagonal. numpy's `linalg.qr` and `lstsq`'s first step, scipy's `qr(pivoting=True)`, gonum's `mat.QR`.

## Rules

- **Any shape**; [solve](solve.md) wants at least as many rows as columns.
- **Rank-deficient matrices factor.** Without pivoting [rank](rank.md) only counts R's diagonal above a tolerance and
  [solve](solve.md) refuses a deficient one; with pivoting |R(i, i)| does not grow down the diagonal, the rank shows
  where it falls below the tolerance, and `solve` gives the basic solution.
- **Q and R are made on request**: the factorization keeps the reflectors, and [q](q.md) and [r](r.md) build new
  matrices each call.
- **A copy is a handle** to the factorization, which nothing changes after the constructor. It takes part in the atomics
  by its word ([atomic](../../core/atomic-handle/README.md)), `atomic<math::qr>` and `atomic_ref<math::qr>`, compared by
  identity.

## How it works

The constructor copies A (8 bytes an element) and applies the reflections column by column in the copy, unblocked:
2mn² − 2n³/3 floating-point operations for m ≥ n, the reflectors kept below the diagonal and R on and above it, plus
a scalar a reflection and the permutation. With pivoting the norms of the remaining columns are kept and downdated
after each reflection, recomputed where the downdate has lost half the digits (Drmač and Bujanović's test), so a
column of large magnitude and few digits left is not taken for a large one; two more vectors of n. The reflection
of a column of tiny entries, down to subnormal ones, is formed with them scaled by a power of two, so such a matrix
factors as its scaled form does.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](qr.md) | factors a matrix, with or without pivoting |
| `(destructor)` | drops the handle; the factorization is left to the collector |
| [rows](rows.md) | m |
| [columns](columns.md) | n |
| [q](q.md) | the thin Q, m × min(m, n) |
| [r](r.md) | R, min(m, n) × n |
| [permutation](permutation.md) | the columns of A P as columns of A |
| [rank](rank.md) | the diagonal entries of R above a tolerance |
| [solve](solve.md) | the least-squares x of A x ≈ b |

## Complexity

The factorization 2mn² − 2n³/3 floating-point operations (m ≥ n); a solve about 4mn; q O(mn·min(m, n)); r linear
in its elements.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // a line through four points, y ≈ c0 + c1 x
    math::matrix a = {{1, 0}, {1, 1}, {1, 2}, {1, 3}};
    vector<double> y = {1, 2.9, 5.1, 7};
    math::qr f(a);
    auto c = f.solve(y);
    println("{:.4f} {:.4f}", (*c)[0], (*c)[1]);
    println("{}", math::norm(f.q() * f.r() - a) < 1e-14);
}
```

Output:

```text
0.9700 2.0200
true
```

## See also

- [least_squares](../least_squares.md): the one-line form, QR with pivoting or an SVD
- [svd](../svd/README.md): the minimum-norm solution and the rank to the gap
- [lu](../lu/README.md): a square system
- [matrix](../matrix/README.md)
- [family::factorization](../family/factorization.md): the family of the factorizations, and a function over any of them
- [README: math](../README.md)
