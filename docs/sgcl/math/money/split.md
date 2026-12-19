[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::split

```cpp
vector<money> split(size_t parts) const;
```

Splits the amount into `parts` equal parts that sum to exactly the amount at the currency's digits: each is the amount's
minor units divided by `parts`, and the first ones a minor unit more where it does not divide — 100 PLN by 3 is 33.34,
33.33, 33.33 PLN. A negative amount is split as its magnitude and each part negated. [allocate](allocate.md) with
equal ratios gives the same parts.

## Parameters

| Parameter | Description |
|---|---|
| `parts` | the number of parts, 1 to 2²⁰ |

## Return value

The parts, each of the amount's currency at its digits.

## Complexity

Linear in `parts`: one division of the minor units.

## Exceptions

- `invalid_argument` when `parts` is 0 or more than 2²⁰;
- `domain_error` when the amount has more digits than the currency's: [round](round.md) first.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    for (const auto& part : math::money("0.02 PLN").split(3)) {
        println("{}", part.to_string());
    }
    for (const auto& part : math::money("10 JPY").split(3)) {
        println("{}", part.to_string());
    }
}
```

Output:

```text
0.01 PLN
0.01 PLN
0.00 PLN
4 JPY
3 JPY
3 JPY
```

## See also

- [allocate](allocate.md): parts by ratios
- [div](div.md): a quotient, rounded
- [sgcl::math::money](README.md)
