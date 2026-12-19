[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::operator==, operator\<=\> (sgcl::math::money)

```cpp
friend bool operator==(const money& a, const money& b) noexcept;                      // (1)
friend std::partial_ordering operator<=>(const money& a, const money& b) noexcept;    // (2)
```

1. Whether the amounts are of one currency and equal as values: 1.0 PLN == 1.00 PLN, and 1 PLN != 1 EUR.
2. The order of two amounts of one currency, by their values; amounts of two currencies are unordered, so `<`, `<=`,
   `>` and `>=` between them are all `false`, as for a NaN. `!=`, `<`, `<=`, `>`, `>=` are made from them by the
   compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the amounts compared |

## Return value

(1) Whether they are equal; (2) `less`, `equivalent`, `greater`, or `unordered` for two currencies.

## Complexity

The decimal's comparison.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{}", math::money("1.0 PLN") == math::money("1.00 PLN"));
    println("{}", math::money("1 PLN") < math::money("2 PLN"));
    println("{} {}", math::money("1 PLN") < math::money("2 EUR"),
            math::money("2 EUR") < math::money("1 PLN"));
}
```

Output:

```text
true
true
false false
```

## See also

- [operator+, operator-](operator_arith.md): the arithmetic within one currency
- [sgcl::math::money](README.md)
