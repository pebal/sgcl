[sgcl](../../README.md) › [math](../README.md) › [cholesky](README.md)

# sgcl::math::cholesky::determinant

```cpp
double determinant() const noexcept;
```

det A, the square of the product of L's diagonal: always positive for a positive definite matrix. NaN when not
[ok](ok.md). As a product of n numbers it may overflow or underflow; the log-determinant of a covariance, as a
likelihood needs it, is twice the sum of the logarithms of [l](l.md)'s diagonal.

## Parameters

None.

## Return value

The determinant, or NaN.

## Complexity

Linear in n.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    math::cholesky f(math::matrix{{4, 2}, {2, 3}});
    println("{}", f.determinant());
    double log_det = 0;
    for (int i : range(2)) {
        log_det += 2 * std::log(f.l()(i, i));
    }
    println("{:.6f}", log_det);
}
```

Output:

```text
8.000000000000002
2.079442
```

## See also

- [lu::determinant](../lu/determinant.md)
- [cholesky](README.md)
