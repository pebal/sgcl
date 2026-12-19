[sgcl](../../README.md) › [math](../README.md) › [weighted_index](README.md)

# sgcl::math::weighted_index::size

```cpp
size_t size() const noexcept;
```

The number of weights, the indexes a draw gives.

## Parameters

None.

## Return value

The number of weights.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    vector<double> weights = {1, 1, 1};
    math::weighted_index table(weights);
    println("{}", table.size());
}
```

Output:

```text
3
```

## See also

- [sgcl::math::weighted_index](README.md)
