[sgcl](../../README.md) › [math](../README.md) › [eigen](README.md)

# sgcl::math::eigen::ok

```cpp
bool ok() const noexcept;
```

Whether the decomposition holds: A was finite, the iteration converged within 30·n steps, and every value and the
Schur form came out finite. When false every value and every vector is NaN. The bound on the steps is a guard, so that
no input loops.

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
    println("{}", math::eigen(math::matrix{{1, 2}, {3, 4}}).ok());
    println("{}", math::eigen(math::matrix{{1, INFINITY}, {3, 4}}).ok());
}
```

Output:

```text
true
false
```

## See also

- [eigen](README.md)
