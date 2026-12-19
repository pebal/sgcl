[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::convert

```cpp
money convert(const money& m, const txt::currency& to, const decimal& rate,
              rounding r = rounding::half_even);
```

Returns `m` in the currency `to` at `rate`, units of `to` per unit of `m`'s currency, rounded by `r` to `to`'s digits:
100 EUR at 4.2575 is 425.75 PLN. The rate and the time it holds are the program's own and written where the
conversion happens; the type never converts by itself, and an amount of two currencies in one sum is an error.

## Parameters

| Parameter | Description |
|---|---|
| `m` | the amount converted |
| `to` | the currency of the result |
| `rate` | units of `to` per unit of `m`'s currency, finite and above zero |
| `r` | the [rounding](../../core/rounding.md); half-even by default |

## Return value

The amount in `to`, at its digits.

## Complexity

One decimal product and a rescale.

## Exceptions

- `invalid_argument` when `rate` is not finite or not above zero, or when `to` is no currency, checked in that order
  before anything is computed: an argument that is a mistake of the program is told as such whatever `r` is;
- `domain_error` when `r` is `rounding::unnecessary` and the product does not end within `to`'s digits (the
  decimal's [rescale](../decimal/rescale.md)).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto pln = math::convert(math::money("100 EUR"), txt::currency("PLN"), math::decimal("4.2575"));
    println("{}", pln.to_string());
    auto jpy =
        math::convert(math::money("100 USD"), txt::currency("JPY"), math::decimal("149.555"));
    println("{}", jpy.to_string());
}
```

Output:

```text
425.75 PLN
14956 JPY
```

## See also

- [round](round.md): the amount at its currency's digits
- [sgcl::math::money](README.md)
