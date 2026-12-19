[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::eigen

```cpp
#include <sgcl/math/linalg.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class eigen {
    public:
        using families = sgcl::families<family::eigen_decomposition>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::eigen` is the eigendecomposition of a general square matrix of doubles: its n eigenvalues, complex in
conjugate pairs where they are not real, and an eigenvector for each. The stability of a linear system, the modes of
a Markov chain, the roots of a polynomial through its companion matrix. numpy's `linalg.eig` (and `eigvals` without
vectors), LAPACK's `dgeev`, gonum's `mat.Eigen`. A symmetric matrix goes to
[eigen_symmetric](../eigen_symmetric/README.md): real values, orthonormal vectors, a third of the work.

## Rules

- **Square**, else `invalid_argument`.
- **Complex results.** [values](values.md) are [math::complex](../aliases.md)`<double>`, the standard's
  `std::complex`, a complex pair next to each other with the positive imaginary part first; [vectors](vectors.md)
  are complex, of unit 2-norm with the largest component real, dgeev's convention.
- **Values alone cost less**: made with `vectors` false, the Schur vectors are not accumulated and no eigenvector is
  computed.
- **ok() before anything.** A NaN or an infinity in A, a value or a vector that came out not finite, or no
  convergence within 30·n steps makes [ok](ok.md) false and every value and vector NaN.
- **Defective matrices** (a Jordan block of size k) have values accurate only to about ε^(1/k), as with LAPACK, and
  vectors that are nearly parallel.
- **A copy is a handle** to the decomposition, which nothing changes after the constructor. It takes part in the atomics
  by its word ([atomic](../../core/atomic-handle/README.md)), `atomic<math::eigen>` and `atomic_ref<math::eigen>`,
  compared by identity.

## How it works

The constructor copies A and balances the copy: a diagonal similarity by powers of two (Parlett and Reinsch) that
makes each row and its column of comparable norm, kept inside the range of the doubles, at most 40 sweeps. The
balanced matrix is scaled by a power of two to a largest entry near 1 (subnormal input included), reduced to upper
Hessenberg form by Householder reflections, and brought to real Schur form by Francis's double-shift QR iteration:
the shift's column formed from differences of entries, so nearly scalar matrices converge, and exceptional shifts at
the 10th and 20th step without a deflation. A 2 × 2 block with real eigenvalues is rotated to triangular; a complex
pair stays a block. The vectors come by back substitution on the quasi-triangular form, one value at a time in
complex arithmetic (a pivot below ε‖T‖ replaced, so a repeated value gives a finite vector), are multiplied by the
Schur vectors, the balancing undone, and normalized. Memory: the Hessenberg matrix and the Schur vectors (n² doubles
each) and the complex vectors (2n² doubles).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](eigen.md) | decomposes a square matrix, with or without vectors |
| `(destructor)` | drops the handle; the decomposition is left to the collector |
| [ok](ok.md) | whether every value and vector is finite |
| [values](values.md) | the eigenvalues, complex |
| [vectors](vectors.md) | the eigenvectors as the columns of an n × n view |

## Complexity

O(n³): about 10n³ floating-point operations for the values and 25n³ with the vectors, Golub and Van Loan's estimates
for the double-shift QR iteration.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // a rotation by 90 degrees: the eigenvalues ±i
    math::eigen e(math::matrix{{0, -1}, {1, 0}});
    for (auto v : e.values()) {
        println("{:+.6f} {:+.6f}i", v.real(), v.imag());
    }
}
```

Output:

```text
+0.000000 +1.000000i
+0.000000 -1.000000i
```

## See also

- [eigen_symmetric](../eigen_symmetric/README.md): a symmetric matrix
- [svd](../svd/README.md): the singular values of any matrix
- [matrix](../matrix/README.md)
- [family::eigen_decomposition](../family/eigen_decomposition.md): the family of the eigendecompositions, and a function
  over any of them
- [README: math](../README.md)
