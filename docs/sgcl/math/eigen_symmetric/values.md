[sgcl](../../README.md) › [math](../README.md) › [eigen_symmetric](README.md)

# sgcl::math::eigen_symmetric::values

```cpp
const vector<double>& values() const noexcept;
```

The n eigenvalues, ascending, repeated as often as their multiplicity; each within c · n · ε · ‖A‖₂ of the exact
value. NaN when not [ok](ok.md). The matrix is positive definite when the first is above zero.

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
    math::eigen_symmetric e(math::matrix{{1, 2}, {2, 1}});
    println("{}", e.values());
    println("positive definite: {}", e.values()[0] > 0);
}
```

Output:

```text
[-0.9999999999999997, 2.9999999999999996]
positive definite: false
```

## See also

- [vectors](vectors.md)
- [eigen_symmetric](README.md)
