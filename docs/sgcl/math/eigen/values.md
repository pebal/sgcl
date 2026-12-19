[sgcl](../../README.md) › [math](../README.md) › [eigen](README.md)

# sgcl::math::eigen::values

```cpp
const vector<complex<double>>& values() const noexcept;
```

The n eigenvalues in the order the Schur form gives them, not sorted; a complex pair next to each other, the one with
the positive imaginary part first and its conjugate after; a real value has an imaginary part of exactly 0. NaN when
not [ok](ok.md).

## Parameters

None.

## Return value

The values, alive while the decomposition is.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::eigen e(math::matrix{{1, 2, 0}, {-2, 1, 0}, {0, 0, 3}});
    for (auto v : e.values()) {
        println("{:.6f} {:+.6f}i", v.real(), v.imag());
    }
}
```

Output:

```text
1.000000 +2.000000i
1.000000 -2.000000i
3.000000 +0.000000i
```

## See also

- [vectors](vectors.md)
- [eigen](README.md)
