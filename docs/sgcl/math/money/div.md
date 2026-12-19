[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::div

```cpp
money div(const decimal& by, rounding r = rounding::half_even) const;
```

Returns the amount divided by `by`, rounded by `r` to the currency's digits: 12.50 PLN / 3 is 4.17 PLN. There is no
`/`, as a decimal has none: a quotient has no exact answer in general, and the rounding is written where it happens.
A split of an amount into parts that must sum back to it is [split](split.md) or [allocate](allocate.md), not a
division.

## Parameters

| Parameter | Description |
|---|---|
| `by` | the divisor, a finite decimal other than zero |
| `r` | the [rounding](../../core/rounding.md); half-even by default |

## Return value

The quotient, of the same currency, at its digits. An amount of no currency, which is a zero at any scale, gives
`money()`, the zero of no currency at scale 0: its text is `"0"`.

## Complexity

The decimal's division to the currency's digits.

## Exceptions

- `domain_error` when `by` is zero, and when `r` is `rounding::unnecessary` and the quotient does not end within the
  currency's digits (the decimal's [div](../decimal/div.md));
- `invalid_argument` when `by` is NaN or an infinity.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::money m("12.50 PLN");
    println("{}", m.div(math::decimal(3)).to_string());
    println("{}", math::money("0.05 PLN").div(math::decimal(2)).to_string());
    println("{}", math::money("0.05 PLN").div(math::decimal(2), rounding::half_up).to_string());
}
```

Output:

```text
4.17 PLN
0.02 PLN
0.03 PLN
```

## See also

- [split](split.md), [allocate](allocate.md): parts that sum to the amount
- [rounding](../../core/rounding.md): the ways a result is rounded
- [sgcl::math::money](README.md)
