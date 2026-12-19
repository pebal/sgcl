[sgcl](../../README.md) › [math](../README.md) › [qr](README.md)

# sgcl::math::qr::rank

```cpp
size_t rank(double tol = -1) const noexcept;
```

The number of R's diagonal entries of magnitude above `tol`. A negative `tol`, the default, is max(m, n) · ε ·
|R(0, 0)|, ε the machine epsilon. With pivoting this is the numerical rank up to the gap: the magnitudes fall down the
diagonal and the count stops at the first one at or below the tolerance; a matrix whose singular values fall
gradually (a graded matrix) may get a rank one off the SVD's, which is the reference ([svd::rank](../svd/rank.md)).
Without pivoting the count is of every entry above the tolerance, wherever it stands, and reveals the rank only by
chance.

## Parameters

| Parameter | Description |
|---|---|
| `tol` | the threshold; negative for the default |

## Return value

The count, at most min(m, n); 0 for an empty matrix.

## Complexity

Linear in min(m, n).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // the third column is the sum of the first two
    math::matrix a = {{1, 2, 3}, {4, 5, 9}, {7, 8, 15}, {1, 0, 1}};
    math::qr f(a, true);
    println("{}", f.rank());
    println("{}", f.rank(100));
}
```

Output:

```text
2
0
```

## See also

- [svd::rank](../svd/rank.md)
- [rank](../rank.md): the one-line form, by an SVD
- [qr](README.md)
