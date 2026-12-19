[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::eigen_symmetric

```cpp
#include <sgcl/math/linalg.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class eigen_symmetric {
    public:
        using families = sgcl::families<family::eigen_decomposition>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::eigen_symmetric` is the eigendecomposition A = Q Λ Qᵀ of a symmetric matrix: real eigenvalues in
ascending order and an orthonormal eigenvector for each. The principal axes of a covariance, the modes of a
vibrating structure, the definiteness of a quadratic form. numpy's `linalg.eigh` (and `eigvalsh` without vectors),
gonum's `mat.EigenSym`. A matrix that is not symmetric goes to [eigen](../eigen/README.md).

## Rules

- **Square**, else `invalid_argument`. **The lower triangle is read** and mirrored; the upper one is never looked at.
- **Values alone cost about a third**: made with `vectors` false, nothing of Q is formed and
  [vectors](vectors.md) is 0 × 0.
- **ok() before anything.** A NaN or an infinity in the lower triangle, or no convergence within 30·n steps, makes
  [ok](ok.md) false and every value NaN.
- **A copy is a handle** to the decomposition, which nothing changes after the constructor. It takes part in the atomics
  by its word ([atomic](../../core/atomic-handle/README.md)), `atomic<math::eigen_symmetric>` and
  `atomic_ref<math::eigen_symmetric>`, compared by identity.

## How it works

The lower triangle is mirrored into a copy (8 bytes an element), which Householder reflections reduce to tridiagonal
form, 4n³/3 floating-point operations; with vectors, Q is then formed in place of the copy. The tridiagonal matrix is
scaled to [1, 2) by a power of two and diagonalized by implicit QR steps with Wilkinson's shift: each step creates a
bulge with one plane rotation and chases it down the diagonal with more, applied to two contiguous rows of Qᵀ, and an
off-diagonal entry is set to zero when it falls below ε times its neighbours. The values are sorted at the end, the
vectors with them. Memory: the copy (which becomes the vectors) and a few vectors of n. Accuracy: every value within
c · n · ε · ‖A‖₂ of the exact one; the vectors orthonormal to working precision, each as well determined as the gap
to the nearest other value allows.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](eigen_symmetric.md) | decomposes a symmetric matrix, with or without vectors |
| `(destructor)` | drops the handle; the decomposition is left to the collector |
| [ok](ok.md) | whether it converged on finite input |
| [values](values.md) | the eigenvalues, ascending |
| [vectors](vectors.md) | Q, column j the eigenvector of value j |

## Complexity

O(n³): the reduction 4n³/3 floating-point operations, forming Q and rotating it most of the rest; without vectors
about a third of the whole.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{2, -1, 0}, {-1, 2, -1}, {0, -1, 2}};
    math::eigen_symmetric e(a);
    for (double v : e.values()) {
        println("{:.6f}", v);
    }
    const math::matrix& q = e.vectors();
    println("{:.6f} {:.6f} {:.6f}", q(0, 0), q(1, 0), q(2, 0));
}
```

Output:

```text
0.585786
2.000000
3.414214
-0.500000 -0.707107 -0.500000
```

## See also

- [eigen](../eigen/README.md): a general square matrix
- [svd](../svd/README.md): the singular values of any matrix
- [cholesky](../cholesky/README.md): positive definiteness alone, cheaper
- [matrix](../matrix/README.md)
- [family::eigen_decomposition](../family/eigen_decomposition.md): the family of the eigendecompositions, and a function
  over any of them
- [README: math](../README.md)
