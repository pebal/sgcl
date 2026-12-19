[sgcl](../../README.md) › [math](../README.md) › [lu](README.md)

# sgcl::math::lu::factors

```cpp
const matrix& factors() const noexcept;
```

L and U in one n × n matrix, in the rows of PA: below the diagonal the multipliers of L (its unit diagonal not
stored), on and above it U. Row i of PA is row [pivots](pivots.md)`()[i]` of A, so PA = LU with L and U read from
here.

## Parameters

None.

## Return value

The matrix of the factors, alive while the factorization is.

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
    math::lu f(math::matrix{{1, 2}, {4, 2}});
    println("{}", f.factors().to_string());
    println("{}", f.pivots());
}
```

Output:

```text
[[4, 2], [0.25, 1.5]]
[1, 0]
```

## See also

- [pivots](pivots.md)
- [lu](README.md)
