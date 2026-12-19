[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::parse_currency

```cpp
expected<parsed_amount, number_parse_error> parse_currency(string_view text, const locale& l = {},
                                                           const number_options& o = {}) noexcept;
```

An amount as the locale writes it, read back: the number exact and the currency it was written with. The currency is
found by its symbol, its narrow symbol or its code where the locale's pattern puts it — the options' currency first,
then the locale's, any currency of ISO 4217 by its code, any by its symbol in this locale — and it is required. The
accounting style reads a negative amount in parentheses.

The reading is strict where a mistake would change the value: the locale's digits or ASCII ones, its decimal
separator and no other (a German `1.234` is a thousand two hundred and thirty-four, never one and a bit), its
separators of groups only where its groups put them (`1.23.456` is refused), its signs and the affixes of its pattern.
It is lenient where a person cannot see a difference: the space, the no-break space (U+00A0), the narrow no-break space
(U+202F), the thin space and the figure space stand for one another, as a separator of groups and around a sign, a
percent or a currency, and may be left out between a number and its symbol; spaces around the whole are dropped; the
minus may be the ASCII hyphen or U+2212.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |
| `l` | the locale whose form it is |
| `o` | the options: the currency looked for first, the accounting style |

## Return value

A [parsed_amount](parsed_amount.md), or a [number_parse_error](number_parse_error/README.md).

## Complexity

Linear in the length of the text, and in the number of currencies for a symbol of another.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::locale pl("pl"), de("de");
    for (const char* text : {"1 234,56 zł", "12,50 PLN", "-3,99 €"}) {
        txt::parsed_amount a = *txt::parse_currency(text, pl);
        println("{} {}", a.number, a.currency.code());
    }
    txt::parsed_amount d = *txt::parse_currency("1.234,56 €", de);
    println("{} {}", d.number, d.currency.code());
    println(txt::parse_currency("12,50", pl).error().message());
}
```

Output:

```text
1234.56 PLN
12.5 PLN
-3.99 EUR
1234.56 EUR
sgcl::txt: a currency's symbol or code expected (at byte 0 of the text)
```

## See also

- [parsed_amount](parsed_amount.md)
- [format_currency](format_currency.md)
- [sgcl::txt](README.md)
