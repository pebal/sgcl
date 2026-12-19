[sgcl](../../README.md) › [math](../README.md) › [lu](README.md)

# sgcl::math::lu::pivots

```cpp
const vector<size_t>& pivots() const noexcept;
```

The permutation P as the rows of A: row i of PA, the row of [factors](factors.md) i, is row `pivots()[i]` of A. A
permutation of 0 … n − 1.

## Parameters

None.

## Return value

The n indices.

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
    math::lu f(math::matrix{{0, 1, 0}, {0, 0, 1}, {1, 0, 0}});
    println("{}", f.pivots());
}
```

Output:

```text
[2, 0, 1]
```

## See also

- [factors](factors.md)
- [lu](README.md)
