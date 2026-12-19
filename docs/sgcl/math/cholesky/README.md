[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::cholesky

```cpp
#include <sgcl/math/linalg.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class cholesky {
    public:
        using families = sgcl::families<family::factorization>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::cholesky` is the Cholesky factorization A = L Lᵀ of a symmetric positive definite matrix, L lower
triangular with a positive diagonal: half the work of [lu](../lu/README.md) and no pivoting, for the matrices of
covariances, of normal equations, of the stiffness of a structure. Whether it succeeds is itself the test of
positive definiteness. numpy's `linalg.cholesky`, scipy's `cho_factor` and `cho_solve`, gonum's `mat.Cholesky`.

## Rules

- **Square**, else `invalid_argument`.
- **The lower triangle is read**, the upper one never: a matrix of which only the lower half was filled, or whose
  upper half holds NaN, factors as its symmetric whole.
- **Not positive definite is an answer.** [ok](ok.md) is false at the first pivot at or below zero (or NaN); then
  [solve](solve.md) answers with an error, [determinant](determinant.md) is NaN, and [l](l.md) holds the columns
  before the failed pivot, whole.
- **A copy is a handle** to the factor, which nothing changes after the constructor. It takes part in the atomics by its
  word ([atomic](../../core/atomic-handle/README.md)), `atomic<math::cholesky>` and `atomic_ref<math::cholesky>`,
  compared by identity.

## How it works

The constructor copies A (8 bytes an element) and works in the copy, which becomes L; nothing else is allocated.
Blocked by 64: the diagonal block by dot products, the rows below it by triangular solves, the trailing lower part
by the matrix product ([operator\*](../matrix/operator_arith.md), split over the scheduler's workers from 2^21
multiply-adds): n³/3 floating-point operations, most of them in the product's kernel. A solve copies b and runs two
triangular solves, 2n² operations.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](cholesky.md) | factors a symmetric positive definite matrix |
| `(destructor)` | drops the handle; the factor is left to the collector |
| [size](size.md) | n |
| [ok](ok.md) | whether A is positive definite |
| [solve](solve.md) | x of A x = b, or X of A X = B |
| [determinant](determinant.md) | the product of L's diagonal, squared |
| [l](l.md) | L |

## Complexity

The factorization n³/3 floating-point operations, a solve 2n² a right-hand side, the determinant O(n).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{4, 2, 2}, {2, 5, 3}, {2, 3, 6}};
    math::cholesky f(a);
    println("{}", f.ok());
    println("{}", f.l().to_string());
    vector<double> b = {8, 10, 11};
    println("{}", f.solve(b).value());
}
```

Output:

```text
true
[[2, 0, 0], [1, 2, 0], [1, 1, 2]]
[1, 1, 1]
```

## See also

- [lu](../lu/README.md): any square matrix
- [eigen_symmetric](../eigen_symmetric/README.md): the eigenvalues of a symmetric matrix, its definiteness in full
- [matrix](../matrix/README.md)
- [family::factorization](../family/factorization.md): the family of the factorizations, and a function over any of them
- [README: math](../README.md)
