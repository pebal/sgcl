[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::round_cash

```cpp
money round_cash(rounding r = rounding::half_even) const;
```

Returns the amount rounded by `r` as cash is paid, by the currency's cash digits and step from CLDR: Swiss francs to
0.05 (12.53 CHF is 12.55), forints to whole forints, and a currency without a cash rule at its digits, as
[round](round.md) does. A tie goes to the even step by default: 12.525 CHF is 250.5 steps of 0.05, so 12.50.
`money()` is returned as it is.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the [rounding](../../core/rounding.md); half-even by default |

## Return value

The amount at the cash step, of the same currency.

## Complexity

The decimal's rescale, or one division by the step.

## Exceptions

None but the decimal's.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{}", math::money("12.53 CHF").round_cash().to_string());
    println("{}", math::money("12.53 CHF").round_cash(rounding::down).to_string());
    println("{}", math::money("1235.50 HUF").round_cash().to_string());
    println("{}", math::money("12.345 PLN").round_cash().to_string());
}
```

Output:

```text
12.55 CHF
12.50 CHF
1236.00 HUF
12.34 PLN
```

## See also

- [round](round.md): to the currency's digits
- [txt::currency](../../txt/currency/README.md): the cash digits and step
- [sgcl::math::money](README.md)
