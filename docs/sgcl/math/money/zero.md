[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::zero

```cpp
bool zero() const noexcept;
```

Returns whether the amount is zero, at any scale and in any currency: `money()`, 0 PLN and 0.00 EUR are all zero.

## Parameters

None.

## Return value

`true` when the amount is zero.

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
    math::money paid("12.50 PLN");
    math::money due("12.5 PLN");
    println("{} {}", (due - paid).zero(), math::money().zero());
}
```

Output:

```text
true true
```

## See also

- [negative](negative.md): whether it is below zero
- [sgcl::math::money](README.md)
