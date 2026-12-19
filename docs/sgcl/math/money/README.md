[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::money

```cpp
#include <sgcl/math/money.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class money;

    money convert(const money& m, const txt::currency& to, const decimal& rate,
                  rounding r = rounding::half_even);
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::money` is an amount of a currency: a [decimal](../decimal/README.md) and a
[txt::currency](../../txt/currency/README.md), what Fowler's Money pattern and Java's JSR 354 `MonetaryAmount` are.
Arithmetic stays within one currency: a sum of PLN and EUR is an error of the program, never a silent conversion, and
a conversion is [convert](convert.md) with the program's own rate. `+`, `-` and `*` by a decimal are exact, the scale
growing as a decimal's does; a division and every rounding say how, half-even by default (the banker's rounding of
accounting), and round to the currency's digits as CLDR gives them: 2 for PLN, 0 for JPY, 3 for BHD.
[allocate](allocate.md) splits an amount by ratios into parts that sum to exactly the amount, the cents left over given
to the parts that were cut the most. Neither the standard library nor Go has such a type; Go programs reach for
third-party packages or keep integers of cents.

Its text, [to_string](to_string.md) and [parse](parse.md), is `"12.50 PLN"`, the amount and the code: it is the type's
text in every format of the library ([to_text](to_text.md), [from_text](from_text.md)), so an amount in JSON is a
string, never a number a reader might take for a double; `{}` of [txt::format](../../txt/format.md) and `println`
write it too, in a field ([format_value](format_value.md)). [format](format.md) writes it for people, in a locale:
`"12,50 zł"`.

## Rules

- **One currency.** `+`, `-`, `+=`, `-=` of two currencies throw `invalid_argument` naming both; `==` of two
  currencies is `false` and `<=>` unordered. `money()` is the zero of no currency: it adds to an amount of any
  currency as zero and takes that currency, so a sum starts from `money total;`.
- **Exact where it can be.** `+`, `-` and `*` keep every digit (12.50 × 0.23 is 2.8750); [div](div.md),
  [round](round.md), [round_cash](round_cash.md) and [convert](convert.md) round to the currency's digits by a
  [rounding](../../core/rounding.md), half-even when none is given. An amount may hold more digits than its currency
  (a unit price of 0.005 USD); [minor_units](minor_units.md), [allocate](allocate.md) and [split](split.md) refuse
  such an amount with `domain_error`: `round()` first.
- **An error of the program throws, an error of data does not.** No currency, an amount that is not finite, ratios
  that cannot split, a rate that is not above zero: `invalid_argument`; a division by zero: `domain_error`. Text that
  is not an amount is a [parse_error](../parse_error/README.md) from [parse](parse.md), with the byte where the reading
  stopped.
- **A value of 32 bytes**, copied and assigned as a decimal is: the amount holds a tracked word. A move hands the
  amount on, and the money moved from is `money()`, the zero of no currency, as a default-constructed money, whatever
  it held.

## How it works

An amount is a decimal and a currency side by side; a sum of two amounts at one scale is the decimal's sum, no
allocation for a value of up to eighteen digits. [allocate](allocate.md) takes the amount in minor units M and the
ratios' sum S: part i's units are M·r_i / S cut towards zero, one exact multiplication and one division a part, and
the units left over, fewer than the parts, go one each to the parts of the largest remainders M·r_i mod S, found by
one sort. Its memory is the parts and two numbers a part while it runs.


## Member functions

| Function | Description |
|---|---|
| [(constructor)](money.md) | the zero of no currency, an amount of a currency, minor units, a literal text |
| [operator=](operator_assign.md) | assigns another amount: a copy, or a move that leaves `money()` behind |
| [parse](parse.md) | reads `"12.50 PLN"` or `"PLN 12.50"` (static) |

#### Parts

| Function | Description |
|---|---|
| [amount](amount.md) | the amount, a decimal |
| [currency](currency.md) | the currency |
| [minor_units](minor_units.md) | the amount in minor units: 1250 for 12.50 PLN |
| [zero](zero.md) | whether the amount is zero |
| [negative](negative.md) | whether the amount is below zero |

#### Arithmetic

| Function | Description |
|---|---|
| [operator+=, operator-=, operator-](operator_arith.md) | the compound assignments and the negation |
| [div](div.md) | the quotient at the currency's digits |
| [allocate](allocate.md) | parts by ratios that sum to exactly the amount |
| [split](split.md) | equal parts that sum to exactly the amount |

#### Rounding

| Function | Description |
|---|---|
| [round](round.md) | the amount at the currency's digits |
| [round_cash](round_cash.md) | the amount as cash is paid: CHF to 0.05 |

#### Conversions

| Function | Description |
|---|---|
| [to_string](to_string.md) | the text, `"12.50 PLN"` |
| [format](format.md) | the text for people in a locale, `"12,50 zł"` |
| [to_text](to_text.md) | the text of the formats: a JSON string, a CSV field |
| [from_text](from_text.md) | the amount of the formats' text (static) |

## Non-member functions

| Function | Description |
|---|---|
| [operator+, operator-, operator\*](operator_arith.md) | the arithmetic within one currency, exact |
| [operator==, operator\<=\>](operator_cmp.md) | compare two amounts of one currency |
| [convert](convert.md) | the amount in another currency at the program's rate |
| [format_value](format_value.md) | writes the amount for [txt::format](../../txt/format.md), `{}` with a width, a fill and an alignment |

## Specializations

```cpp
template<>
struct sgcl::txt::formatter<sgcl::math::money>;
```

The formatter tells [txt::format](../../txt/format.md) which specifications an amount takes — no type and no
precision — so that a literal pattern is checked where it is compiled; the writing is
[format_value](format_value.md)'s.

## Complexity

`+`, `-`, `==`, `<=>`: the decimal's. [allocate](allocate.md): O(n log n) in the parts, at most 2²⁰ of them.
[parse](parse.md): linear in the text, at most 1024 bytes, and at most 1024 as [to_string](to_string.md) writes its
value.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::money price("19.99 PLN");
    math::money total = price * math::decimal(3) + math::money("0.05 PLN");
    math::money tax = (total * math::decimal("0.23")).round();
    println("{} + {} = {}", total.to_string(), tax.to_string(), (total + tax).to_string());

    // three people pay a bill of 100 PLN: the parts sum to it exactly
    for (const auto& part : math::money("100 PLN").split(3)) {
        println("{}", part.to_string());
    }

    try {
        price + math::money("1 EUR");
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
60.02 PLN + 13.80 PLN = 73.82 PLN
33.34 PLN
33.33 PLN
33.33 PLN
sgcl::math::money: PLN + EUR: amounts of two currencies
```

## See also

- [decimal](../decimal/README.md): the amount
- [txt::currency](../../txt/currency/README.md): the currency and its digits
- [txt::format_currency](../../txt/format_currency.md): a number written as an amount in a locale
- [rounding](../../core/rounding.md): the ways a result is rounded
- [README: math](../README.md)
