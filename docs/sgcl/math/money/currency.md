[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::currency

```cpp
const txt::currency& currency() const noexcept;
```

Returns the currency of the amount: its code, its digits and its cash rounding are
[txt::currency](../../txt/currency/README.md)'s. `money()` has none, `txt::currency()`, which converts to `false`.

## Parameters

None.

## Return value

A reference to the currency, valid while the money lives.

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
    math::money m("1.5 BHD");
    println("{} {}", m.currency().code(), m.currency().digits());
    println("{}", bool(math::money().currency()));
}
```

Output:

```text
BHD 3
false
```

## See also

- [amount](amount.md): the other part
- [sgcl::math::money](README.md)
