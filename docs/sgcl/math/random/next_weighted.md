[sgcl](../../README.md) › [math](../README.md) › [random](README.md)

# sgcl::math::random::next_weighted

```cpp
size_t next_weighted(span<const double> weights);              // (1)
size_t next_weighted(const weighted_index& table) noexcept;    // (2)
```

An index drawn in proportion to the weights, Python's `random.choices(range(n), weights)`: the server of a weighted
round, the kind of a simulated request.

1. A walk over the weights against a uniform variate times their sum: linear in the weights, nothing made, for a
   draw now and then. A weight of 0 is never drawn.
2. From a [weighted_index](../weighted_index/README.md), Walker's alias table made once: one draw, its high bits
   the column and its low bits the coin, in constant time, for many draws from the same weights.

## Parameters

| Parameter | Description |
|---|---|
| `weights` | the weights, finite, 0 or more, not all 0 |
| `table` | the weights made into an alias table |

## Return value

An index, `0` to the number of weights less 1.

## Complexity

- (1) Linear in the weights.
- (2) Constant.

## Exceptions

- (1) `domain_error` when there are no weights, one is negative, infinite or NaN, or their sum is not a positive
  finite number.
- (2) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::random r(1);
    vector<double> weights = {1, 0, 3};
    int counts[3] = {};
    for (int i : range(40000)) {
        ++counts[r.next_weighted(weights)];
    }
    println("{} {}", counts[1], counts[2] > 2 * counts[0]);

    math::weighted_index table(weights);
    println("{}", r.next_weighted(table) != 1);
}
```

Output:

```text
0 true
true
```

## See also

- [weighted_index](../weighted_index/README.md)
- [sgcl::math::random](README.md)
