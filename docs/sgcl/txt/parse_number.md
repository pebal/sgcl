[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::parse_number

```cpp
expected<double, number_parse_error> parse_number(string_view text, const locale& l = {},
                                                  const number_options& o = {}) noexcept;
```

A number as the locale writes it, read back: the inverse of [format_number](format_number.md). The options' style says
which form is read — decimal, percent (`12,5 %` is 0.125), per mille, scientific (`1,2E3`), or a currency's, which must
have its symbol or code — and their currency which symbol is looked for first.

The reading is strict where a mistake would change the value: the locale's digits or ASCII ones, its decimal
separator and no other (a German `1.234` is a thousand two hundred and thirty-four, never one and a bit), its
separators of groups only where its groups put them (`1.23.456` is refused), its signs and the affixes of its pattern.
It is lenient where a person cannot see a difference: the space, the no-break space (U+00A0), the narrow no-break space
(U+202F), the thin space and the figure space stand for one another, as a separator of groups and around a sign, a
percent or a currency, and may be left out between a number and its symbol; spaces around the whole are dropped; the
minus may be the ASCII hyphen or U+2212.

The locale's infinity and not-a-number read as those values.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, from a form, a file, an import |
| `l` | the locale whose form it is |
| `o` | the style of the form |

## Return value

The number, or a [number_parse_error](number_parse_error/README.md) with a sentence and the byte where the reading stopped. A number beyond a double's range is an infinity of its sign
(`1E400`, `-1E400`), one below it a zero of its sign (`1E-400`).

## Complexity

Linear in the length of the text; a currency's symbol is looked for among the locale's currencies.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::locale pl("pl"), de("de");
    println(*txt::parse_number("1 234,56", pl));
    println(*txt::parse_number("1\u202F234,56", txt::locale("fr")));
    println(*txt::parse_number("1.234,56", de));
    println(*txt::parse_number("−7,5", pl));
    for (const char* bad : {"1,234.56", "1 23 456", "12 abc"}) {
        println(txt::parse_number(bad, pl).error().message());
    }
}
```

Output:

```text
1234.56
1234.56
1234.56
-7.5
sgcl::txt: a character that is no part of a number here (at byte 5 of the text)
sgcl::txt: a separator of groups where the locale's groups do not put one (at byte 0 of the text)
sgcl::txt: a character that is no part of a number here (at byte 2 of the text)
```

## See also

- [parse_decimal](parse_decimal.md): the number exact
- [parse_percent](parse_percent.md), [parse_currency](parse_currency.md)
- [format_number](format_number.md)
- [sgcl::txt](README.md)
