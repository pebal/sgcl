[sgcl](../../README.md) › [math](../README.md) › [svd](README.md)

# sgcl::math::svd::singular_values

```cpp
const vector<double>& singular_values() const noexcept;
```

The k = min(m, n) singular values, descending, non-negative: σ₁ is ‖A‖₂, σ₁ / σ_k the condition in the 2-norm (an
infinite one when σ_k is 0). Each is within c · max(m, n) · ε · σ₁ of the exact value. NaN when not [ok](ok.md).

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
    math::svd s(math::matrix{{2, 0}, {0, -3}, {0, 0}});
    println("{}", s.singular_values());
}
```

Output:

```text
[3, 2]
```

## See also

- [rank](rank.md)
- [svd](README.md)
