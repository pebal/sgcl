[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::allocate

```cpp
vector<money> allocate(span<const decimal> ratios) const;               // (1)
vector<money> allocate(std::initializer_list<decimal> ratios) const;    // (2)
```

Splits the amount into parts proportional to `ratios` that sum to exactly the amount at the currency's digits: 100 PLN
by {1, 1, 1} is 33.34, 33.33, 33.33 PLN. Each part is the whole minor units of its share, and the units left over —
fewer than the parts — go one each to the parts whose shares were cut the most, the earlier part first on a tie. A
negative amount is split as its magnitude and each part negated. Fowler's `allocate`: what a bill shared by weights, a
discount spread over lines or a payment split between accounts needs, where a division per part would lose or invent a
cent.

1. The ratios from any contiguous memory of decimals: a [vector](../../core/vector/README.md), an array, a
   [slice](../../core/slice/README.md). They are read during the call, never kept.
2. The same, for ratios in braces: `m.allocate({decimal(1), decimal(2)})`.

## How it works

The amount in minor units M and the ratios' sum S: part i's units are M·r_i / S cut towards zero, one exact decimal
multiplication and one division a part, its remainder M·r_i mod S kept; the remainders are sorted once and the units
left over given in that order. Memory: the parts, and two numbers a part while it runs.

## Parameters

| Parameter | Description |
|---|---|
| `ratios` | 1 to 2²⁰ ratios, each finite and at least zero, not all zero |

## Return value

The parts, one per ratio in their order, each of the amount's currency at its digits.

## Complexity

O(n log n) in the number of ratios.

## Exceptions

- `invalid_argument` when `ratios` is empty or longer than 2²⁰, a ratio is negative or not finite, or all are zero;
- `domain_error` when the amount has more digits than the currency's: [round](round.md) first.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    // 5 groszy by 3:7 — shares of 1.5 and 3.5, one grosz left, the tie to the first
    vector<math::decimal> weights = {math::decimal(3), math::decimal(7)};
    for (const auto& part : math::money("0.05 PLN").allocate(weights)) {
        println("{}", part.to_string());
    }

    // 1 BHD by 2:1 — 0.6666 and 0.3333: the larger remainder gets the fils
    for (const auto& part : math::money("1 BHD").allocate({math::decimal(2), math::decimal(1)})) {
        println("{}", part.to_string());
    }
}
```

Output:

```text
0.02 PLN
0.03 PLN
0.667 BHD
0.333 BHD
```

## See also

- [split](split.md): equal parts
- [minor_units](minor_units.md): the amount the parts are counted in
- [sgcl::math::money](README.md)
