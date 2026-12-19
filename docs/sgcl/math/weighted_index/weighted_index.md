[sgcl](../../README.md) › [math](../README.md) › [weighted_index](README.md)

# sgcl::math::weighted_index::weighted_index

```cpp
explicit weighted_index(span<const double> weights);
```

Makes Walker's alias table of the weights, Vose's construction: each of `n` columns holds its own index with a
probability and another index for the rest, so that a draw is a column and a coin.

## Parameters

| Parameter | Description |
|---|---|
| `weights` | the weights, finite, 0 or more, not all 0 |

## Complexity

Linear in the weights.

## Exceptions

- `domain_error` when there are no weights, one is negative, infinite or NaN, or their sum is not a positive finite
  number.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    vector<double> weights = {2, 6};
    math::weighted_index table(weights);
    println("{} {} {}", table.size(), table.probability(0), table.probability(1));
}
```

Output:

```text
2 0.25 0.75
```

## See also

- [next_weighted](../random/next_weighted.md)
- [sgcl::math::weighted_index](README.md)
