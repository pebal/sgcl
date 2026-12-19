[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::money

```cpp
money() noexcept;                                                       // (1)
money(const decimal& amount, const txt::currency& c);                   // (2)
money(int64_t minor_units, const txt::currency& c, std::in_place_t);    // (3)
explicit money(string_view text);                                       // (4)
money(std::nullptr_t) = delete;                                         // (5)
money(const money& other) noexcept;                                     // (6)
money(money&& other) noexcept;                                          // (7)
```

1. The zero of no currency: it adds to an amount of any currency as zero and takes that currency, so that a sum can
   start from it; its text is `"0"`.
2. `amount` of `c`, as it is: an amount with more digits than the currency's is kept (a unit price of 0.005 USD).
3. `minor_units` of `c` at its digits: `money(1250, PLN, std::in_place)` is 12.50 PLN, `money(1250, JPY,
   std::in_place)` is 1250 JPY.
4. A literal of the program: [parse](parse.md)'s value. A text that is not an amount is a mistake of the program
   (DESIGN 234); a text that came with data goes through [parse](parse.md).
5. Deleted: `money(nullptr)` and `money(0)` do not compile; a null pointer, which a literal `0` also is, would
   otherwise reach the text's view.
6. A copy: the amount's decimal is shared, as a decimal's copy shares it.
7. A move: the amount is handed on, and the money moved from is `money()`, the zero of no currency, as a
   default-constructed money, whatever it held.

## Parameters

| Parameter | Description |
|---|---|
| `amount` | the amount, a finite decimal |
| `c` | the currency; not `txt::currency()`, the currency of none |
| `minor_units` | the amount in the currency's minor units |
| `text` | `"12.50 PLN"` or `"PLN 12.50"` |
| `other` | the amount copied or moved |

## Complexity

Constant; (4) linear in the text.

## Exceptions

- (2–3) `invalid_argument` when `c` is no currency, or (2) `amount` is NaN or an infinity.
- (4) `bad_expected_access<parse_error>` with [parse](parse.md)'s error when `text` is not an amount.
- (1), (6–7) None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::currency pln("PLN");
    println("{}", math::money(math::decimal("12.5"), pln).to_string());
    println("{}", math::money(1250, txt::currency("JPY"), std::in_place).to_string());
    println("{}", math::money("PLN 0.99").to_string());
    println("{}", math::money().to_string());

    try {
        math::money broken(string("12.50"));
    } catch (const bad_expected_access<math::parse_error>& e) {
        println("{}", e.error().message());
    }
}
```

Output:

```text
12.50 PLN
1250 JPY
0.99 PLN
0
not a currency code of three letters at byte 5
```

## See also

- [parse](parse.md): an amount of a text that came with data
- [sgcl::math::money](README.md)
