[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::operator+, operator-, operator\* (sgcl::math::money)

```cpp
friend money operator+(const money& a, const money& b);      // (1)
friend money operator-(const money& a, const money& b);      // (2)
friend money operator*(const money& a, const decimal& b);    // (3)
money operator-() const;                                     // (4)
money& operator+=(const money& b);                           // (5)
money& operator-=(const money& b);                           // (6)
```

1. The sum of two amounts of one currency, exact: the scale of the sum is the larger of the two.
2. The difference, the same way.
3. The amount times a decimal, exact: the scale of the product is the sum of the scales (12.50 × 0.23 is 2.8750).
   A price times a quantity, a rate of tax; [round](round.md) brings it to the currency's digits.
4. The amount negated, of the same currency.
5. `*this = *this + b`.
6. `*this = *this - b`.

- (1–2), (5–6) `money()`, the zero of no currency, is zero of the other's currency: `money() + a` is `a`, `money() -
  a` is `-a`.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the amounts; `b` of (3), the factor, a finite decimal |

## Return value

(1–4) The result; (5–6) `*this`.

## Complexity

The decimal's sum, difference or product.

## Exceptions

- (1–2), (5–6) `invalid_argument` when the amounts are of two currencies, its message naming both (`PLN + EUR`).
- (3) `invalid_argument` when `b` is NaN or an infinity.
- (4) None but the decimal's.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::money total;
    for (const char* price : {"1.10 PLN", "2.20 PLN", "3.30 PLN"}) {
        total += math::money(price);
    }
    println("{}", total.to_string());
    println("{}", (total * math::decimal("0.23")).to_string());
    println("{}", (-total).to_string());

    try {
        total -= math::money("1 EUR");
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
6.60 PLN
1.5180 PLN
-6.60 PLN
sgcl::math::money: PLN - EUR: amounts of two currencies
```

## See also

- [div](div.md): the quotient, rounded
- [round](round.md): the amount at the currency's digits
- [sgcl::math::money](README.md)
