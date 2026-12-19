[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::svd

```cpp
#include <sgcl/math/linalg.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class svd {
    public:
        using families = sgcl::families<family::factorization>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::svd` is the singular value decomposition A = U Σ Vᵀ of an m × n matrix: U and V with orthonormal
columns, Σ the singular values σ₁ ≥ σ₂ ≥ … ≥ 0 on a diagonal. It is the reference for what a matrix does: its rank
(the values above a tolerance), its 2-norm (σ₁), its condition (σ₁ / σₙ), the nearest matrix of lower rank, the
pseudo-inverse and the minimum-norm least-squares solution of any system, deficient or not. numpy's `linalg.svd`,
`pinv` and `lstsq`, gonum's `mat.SVD`.

## Rules

- **Any shape.** Thin by default, k = min(m, n): U m × k, V n × k. Full on request: U m × m, V n × n.
- **ok() before anything.** A NaN or an infinity in A, or an iteration that does not converge within 30·k sweeps,
  makes [ok](ok.md) false: the singular values are NaN, [rank](rank.md) is 0, and [pinv](pinv.md) and
  [solve](solve.md) answer with an error by that cause, `not_finite` for the NaN or the infinity and
  `no_convergence` for the iteration. The cause is worked out on the failure path only, by a pass over A; a
  decomposition that holds pays nothing for it.
- **The order.** The values descend; column i of U and of V belong to `singular_values()[i]`. Their signs are
  arbitrary, as in every implementation: a pair (uᵢ, vᵢ) may come out as (−uᵢ, −vᵢ).
- **A copy is a handle** to the decomposition, which nothing changes after the constructor. It takes part in the atomics
  by its word ([atomic](../../core/atomic-handle/README.md)), `atomic<math::svd>` and `atomic_ref<math::svd>`, compared
  by identity.

## How it works

The constructor works on A, or on Aᵀ when A has more columns than rows, and scales it to its largest entry first, so
no square overflows or underflows. A copy of it (8 bytes an element) is reduced to bidiagonal form by Householder
reflections from both sides (Golub and Kahan); Uᵀ and Vᵀ are formed directly by applying the reflections to rows of
the identity, the copy's buffer becoming U in the thin form. Then the implicit-shift QR iteration runs on the
bidiagonal: a shift from its trailing 2 × 2, an off-diagonal entry set to zero once it is below ε times its two
neighbours, a diagonal entry negligible beside its neighbours treated as zero and chased out; every rotation is
applied to two contiguous rows of Uᵀ and Vᵀ. At the end the values are made non-negative and sorted. Memory: the copy,
Uᵀ and Vᵀ, 2mn + n² doubles for m ≥ n. Accuracy: |σᵢ − σ̂ᵢ| ≤ c · max(m, n) · ε · σ₁, an absolute bound — singular
values far below σ₁ are not to their own relative precision unless the bidiagonal is already diagonal.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](svd.md) | decomposes a matrix, thin or full |
| `(destructor)` | drops the handle; the factors are left to the collector |
| [ok](ok.md) | whether it converged on finite input |
| [singular_values](singular_values.md) | σ₁ ≥ … ≥ σ_k |
| [u](u.md) | U |
| [v](v.md) | V |
| [rank](rank.md) | the singular values above a tolerance |
| [pinv](pinv.md) | the pseudo-inverse A⁺ |
| [solve](solve.md) | the minimum-norm least-squares x of A x ≈ b |

## Complexity

O(mn²) floating-point operations for m ≥ n (O(m²n) for m < n): the bidiagonalization 4mn² − 4n³/3, the forming of
U and V and the iteration's rotations of the same order; `pinv` O(mnk), `solve` O(mk + nk).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{3, 2, 2}, {2, 3, -2}};
    math::svd s(a);
    for (double sigma : s.singular_values()) {
        println("{:.6f}", sigma);
    }
    println("rank {}, condition {:.6f}", s.rank(), s.singular_values()[0] / s.singular_values()[1]);
}
```

Output:

```text
5.000000
3.000000
rank 2, condition 1.666667
```

## See also

- [rank](../rank.md), [least_squares](../least_squares.md), [norm](../norm.md) (spectral): built on it
- [qr](../qr/README.md): least squares at a quarter of the cost when A has full rank
- [eigen_symmetric](../eigen_symmetric/README.md): AᵀA's eigenvalues, the squares of A's singular values
- [matrix](../matrix/README.md)
- [family::factorization](../family/factorization.md): the family of the factorizations, and a function over any of them
- [README: math](../README.md)
