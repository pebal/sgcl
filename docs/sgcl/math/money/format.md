[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::format

```cpp
string format(const txt::locale& l = {},
              txt::currency_display d = txt::currency_display::symbol) const;
```

Returns the amount for people, in the locale's way: its separators, the currency's symbol or code where the locale
puts it, rounded half-even to the currency's digits — `"12,50 zł"` in `pl`, `"PLN 12.50"` in `en`, `"$1,234,567.89"`
for USD in `en`. It is [txt::format_currency](../../txt/format_currency.md) of the amount; the spaces are the
locale's, often a no-break space. `money()` is `"0"`. The text is for display: [to_string](to_string.md) is the one
that reads back.

## Parameters

| Parameter | Description |
|---|---|
| `l` | the [locale](../../txt/locale/README.md); the root locale by default |
| `d` | the [currency_display](../../txt/currency_display.md): the symbol by default, or the code or the name |

## Return value

The text.

## Complexity

Linear in the digits of the amount.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    math::money m("1234567.891 USD");
    println("{}", m.format(txt::locale("en")));
    println("{}", m.format(txt::locale("en"), txt::currency_display::code));
    println("{}", math::money("1250 JPY").format(txt::locale("en")));
}
```

Output:

```text
$1,234,567.89
USD 1,234,567.89
¥1,250
```

## See also

- [to_string](to_string.md): the text that reads back
- [txt::format_currency](../../txt/format_currency.md): a number written as an amount
- [sgcl::math::money](README.md)
