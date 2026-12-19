[sgcl](../../README.md) › [math](../README.md) › [svd](README.md)

# sgcl::math::svd::ok

```cpp
bool ok() const noexcept;
```

Whether the decomposition holds: the matrix was finite and the iteration converged within 30·k sweeps. False for a
NaN or an infinity in A, and then the singular values are NaN. The bound on the sweeps is a guard, so that no
input loops.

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
    math::matrix a = {{1, 2}, {3, INFINITY}};
    math::svd s(a);
    println("{} {}", s.ok(), s.singular_values()[0]);
    println("{}", math::svd(math::matrix::identity(2)).ok());
}
```

Output:

```text
false nan
true
```

## See also

- [svd](README.md)
