[sgcl](../../README.md) › [math](../README.md) › [svd](README.md)

# sgcl::math::svd::u

```cpp
const matrix& u() const noexcept;
```

U: m × k in the thin form, m × m in the full one, orthonormal columns; column i is the left singular vector of
`singular_values()[i]`, A vᵢ = σᵢ uᵢ. A pair (uᵢ, vᵢ) is determined up to a common sign.

## Parameters

None.

## Return value

U, alive while the decomposition is.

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
    math::svd s(math::matrix{{0, 2}, {1, 0}});
    println("{}", s.u().to_string());
    println("{}", s.v().to_string());
}
```

Output:

```text
[[-1, 0], [0, -1]]
[[-0, -1], [-1, -0]]
```

## See also

- [v](v.md)
- [svd](README.md)
