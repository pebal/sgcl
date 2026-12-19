[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::negative

```cpp
bool negative() const noexcept;
```

Returns whether the amount is below zero: a debt, a refund. Zero is not negative.

## Parameters

None.

## Return value

`true` when the amount is below zero.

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
    math::money balance = math::money("20.00 PLN") - math::money("25.99 PLN");
    println("{} {}", balance.to_string(), balance.negative());
    println("{}", math::money("0.00 PLN").negative());
}
```

Output:

```text
-5.99 PLN true
false
```

## See also

- [zero](zero.md): whether it is zero
- [operator-](operator_arith.md): the negation
- [sgcl::math::money](README.md)
