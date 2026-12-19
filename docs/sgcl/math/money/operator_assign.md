[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::operator=

```cpp
money& operator=(const money& other) noexcept;    // (1)
money& operator=(money&& other) noexcept;         // (2)
```

Replaces the amount and its currency.

1. With a copy of `other`: the amount's decimal is shared, as a decimal's copy shares it, and `other` stays as it was.
2. With `other` moved: the amount is handed on, and the money moved from is `money()`, the zero of no currency, as a
   default-constructed money, whatever it held. An assignment to itself keeps the value.

The currency of the money assigned to does not matter: the assignment is no arithmetic, and 1 EUR assigned over
12.50 PLN gives 1 EUR.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the amount copied or moved |

## Return value

`*this`.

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
    math::money price("12.50 PLN");
    math::money paid("1 EUR");
    paid = price;
    println("{} {}", paid.to_string(), price.to_string());

    math::money kept;
    kept = std::move(price);
    println("{} [{}] {}", kept.to_string(), price.to_string(), bool(price.currency()));
}
```

Output:

```text
12.50 PLN 12.50 PLN
12.50 PLN [0] false
```

## See also

- [(constructor)](money.md): a copy and a move
- [sgcl::math::money](README.md)
