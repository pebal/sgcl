[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::round

```cpp
money round(rounding r = rounding::half_even) const;
```

Returns the amount rounded by `r` to the currency's digits: 2 for PLN, 0 for JPY, 3 for BHD. Half-even by default,
the banker's rounding of accounting, so that halves do not drift upwards over many sums. `money()` is returned as it
is.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the [rounding](../../core/rounding.md); half-even by default |

## Return value

The amount at the currency's digits, of the same currency.

## Complexity

The decimal's rescale.

## Exceptions

None but the decimal's: `rounding::unnecessary` on an amount that is not exact at the digits is `domain_error`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{}", math::money("12.505 PLN").round().to_string());
    println("{}", math::money("12.515 PLN").round().to_string());
    println("{}", math::money("12.505 PLN").round(rounding::half_up).to_string());
    println("{}", math::money("1250.5 JPY").round().to_string());
}
```

Output:

```text
12.50 PLN
12.52 PLN
12.51 PLN
1250 JPY
```

## See also

- [round_cash](round_cash.md): as cash is paid
- [rounding](../../core/rounding.md): the ways a result is rounded
- [sgcl::math::money](README.md)
