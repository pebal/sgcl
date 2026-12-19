[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::amount

```cpp
const decimal& amount() const noexcept;
```

Returns the amount as it is held, a [decimal](../decimal/README.md) with its own scale: `"12.5 PLN"` holds 12.5 at
scale 1, which [to_string](to_string.md) writes at the currency's two digits.

## Parameters

None.

## Return value

A reference to the amount, valid while the money lives.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::money m("12.5 PLN");
    println("{} {}", m.amount(), m.amount().scale());
}
```

Output:

```text
12.5 1
```

## See also

- [currency](currency.md): the other part
- [minor_units](minor_units.md): the amount in minor units
- [sgcl::math::money](README.md)
