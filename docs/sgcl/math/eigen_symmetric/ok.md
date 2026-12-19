[sgcl](../../README.md) › [math](../README.md) › [eigen_symmetric](README.md)

# sgcl::math::eigen_symmetric::ok

```cpp
bool ok() const noexcept;
```

Whether the decomposition holds: the lower triangle was finite and the iteration converged within 30·n steps. When
false every value is NaN. The bound on the steps is a guard, so that no input loops.

## Parameters

None.

## Return value

`true` when the values and the vectors are valid.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    math::eigen_symmetric bad(math::matrix{{1, 0}, {std::nan(""), 1}});
    println("{} {}", bad.ok(), bad.values()[0]);
}
```

Output:

```text
false nan
```

## See also

- [eigen_symmetric](README.md)
