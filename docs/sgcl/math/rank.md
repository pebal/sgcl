[sgcl](../README.md) › [math](README.md)

# sgcl::math::rank

```cpp
expected<size_t, error> rank(const mdslice<const double, 2>& a, double tol = -1);
```

The numerical rank of A in one line, by an [svd](svd/README.md): the singular values above `tol`, numpy's
`linalg.matrix_rank`. A negative `tol`, the default, is max(m, n) · ε · σ₁. A NaN or an infinity in A has no rank:
the decomposition is not [ok](svd/ok.md), and the answer is an error rather than a number that would look like one.
An empty matrix has rank 0. The header is `sgcl/math/linalg.h`.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the matrix, any shape |
| `tol` | the threshold; negative for the default |

## Return value

The rank, or a [math::error](error/README.md), its code and its message:

- `not_finite`, `"rank: the SVD is not ok (a NaN or an infinity in the matrix)"`, for a NaN or an infinity in the
  matrix;
- `no_convergence`, `"rank: the SVD did not converge"`, for finite values the iteration did not settle.

## Complexity

O(mn·min(m, n)).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    println("{}", math::rank(math::matrix{{1, 2}, {2, 4}, {3, 6}}).value());
    println("{}", math::rank(math::matrix::identity(4)).value());
    println("{}", math::rank(math::matrix{{1, NAN}}).error().message());
}
```

Output:

```text
1
4
rank: the SVD is not ok (a NaN or an infinity in the matrix)
```

## See also

- [svd::rank](svd/rank.md)
- [qr::rank](qr/rank.md): with pivoting, cheaper and up to the gap
- [README: math](README.md)
