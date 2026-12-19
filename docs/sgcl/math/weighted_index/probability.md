[sgcl](../../README.md) › [math](../README.md) › [weighted_index](README.md)

# sgcl::math::weighted_index::probability

```cpp
double probability(size_t i) const;
```

The probability a draw gives index `i`: its weight over the sum of the weights.

## Parameters

| Parameter | Description |
|---|---|
| `i` | an index |

## Return value

The probability, 0 to 1.

## Complexity

Constant.

## Exceptions

- `out_of_range` when `i` is past the weights.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    vector<double> weights = {1, 3};
    math::weighted_index table(weights);
    println("{}", table.probability(1));
}
```

Output:

```text
0.75
```

## See also

- [sgcl::math::weighted_index](README.md)
