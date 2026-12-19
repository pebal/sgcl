[sgcl](../../README.md) › [math](../README.md) › [svd](README.md)

# sgcl::math::svd::rank

```cpp
size_t rank(double tol = -1) const noexcept;
```

The number of singular values above `tol`. A negative `tol`, the default, is max(m, n) · ε · σ₁, numpy's
`matrix_rank` tolerance: values that small are what the rounding of the entries alone can make. 0 when not
[ok](ok.md), which is to be checked first: a NaN or an infinity in A has no rank, and 0 says nothing of it
([rank](../rank.md), the one-line form, answers with an error there).

## Parameters

| Parameter | Description |
|---|---|
| `tol` | the threshold; negative for the default |

## Return value

The count, at most min(m, n).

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
    math::matrix a = {{1, 2, 3}, {2, 4, 6.000001}, {1, 1, 1}};
    math::svd s(a);
    println("{}", s.singular_values());
    println("{} {}", s.rank(), s.rank(1e-3));
}
```

Output:

```text
[8.519783627181186, 0.6428833066866576, 1.8257414889672566e-07]
3 2
```

## See also

- [rank](../rank.md): the one-line form
- [qr::rank](../qr/rank.md)
- [svd](README.md)
