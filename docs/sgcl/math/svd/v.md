[sgcl](../../README.md) › [math](../README.md) › [svd](README.md)

# sgcl::math::svd::v

```cpp
const matrix& v() const noexcept;
```

V: n × k in the thin form, n × n in the full one, orthonormal columns; column i is the right singular vector of
`singular_values()[i]`, Aᵀuᵢ = σᵢ vᵢ. In the full form the columns of V past the rank span the null space of A.

## Parameters

None.

## Return value

V, alive while the decomposition is.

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
    // x + y + z = 0 is the null space of [1 1 1]: V's last two columns span it
    math::svd s(math::matrix{{1, 1, 1}}, true);
    const math::matrix& v = s.v();
    println("{} x {}", v.rows(), v.columns());
    println("{:.12f}", v(0, 1) + v(1, 1) + v(2, 1));
}
```

Output:

```text
3 x 3
0.000000000000
```

## See also

- [u](u.md)
- [svd](README.md)
