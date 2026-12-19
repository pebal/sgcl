[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::minor_units

```cpp
int64_t minor_units() const;
```

Returns the amount in the currency's minor units: 1250 for 12.50 PLN, 1250 for 1250 JPY, 1234 for 1.234 BHD — what a
payment API or a column of whole cents takes. The amount must be whole at the currency's digits: 12.505 PLN has no
whole number of groszy, and is refused rather than rounded; [round](round.md) first.

## Parameters

None.

## Return value

The minor units.

## Complexity

The decimal's rescale of the amount.

## Exceptions

`domain_error` when the amount has more digits than the currency's, or more minor units than `int64_t` holds.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{}", math::money("12.5 PLN").minor_units());
    println("{}", math::money("1.234 BHD").minor_units());
    try {
        math::money("12.505 PLN").minor_units();
    } catch (const domain_error& e) {
        println("{}", e.what());
    }
    println("{}", math::money("12.505 PLN").round().minor_units());
}
```

Output:

```text
1250
1234
sgcl::math::money::minor_units: an amount with more digits than the currency's (round() first)
1250
```

## See also

- [(constructor)](money.md): an amount of minor units, `std::in_place`
- [round](round.md): the amount at the currency's digits
- [sgcl::math::money](README.md)
