[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::format_value (sgcl::math::money)

```cpp
void format_value(txt::format_sink& out, const money& m, const txt::format_spec& spec) noexcept;
```

Writes an amount for [txt::format](../../txt/format.md) and the functions built on it (`println`, `print`), which find
it beside the class. `{}` writes the text of [to_string](to_string.md), `"12.50 PLN"`, and the specification gives it
a field: the width, counted in bytes since the text is ASCII, the fill, one character written as many times as the
field pads, and the alignment, right by default as a number's, `<` to the left, `^` in the middle with the odd fill
after. A width below the text's length changes nothing. A type (`{:s}`, `{:d}`) or a precision (`{:.2}`) is an error:
of the compiler in a literal pattern, `nullopt` from a runtime one ([txt::runtime](../../txt/format.md)); the sign,
`#` and `0` change nothing. Which specifications an amount takes is said by the specialization
`txt::formatter<money>`, for the pattern checked where it is compiled. For people, in a locale, there is
[format](format.md).

## How it works

The text goes into the field where the format writes it: the amount's digits, the zeros that bring it to the
currency's digits, the point and the code, each put in place, the field's fill counted from the text's length
before it is written. Nothing is allocated for an amount of up to 38 digits; a longer one writes its digits into
a plain string that grows as they are written and is freed when the call returns. [to_string](to_string.md) builds
a string.

## Parameters

| Parameter | Description |
|---|---|
| `out` | where the text is written |
| `m` | the amount written |
| `spec` | the specification of the field |

## Return value

None.

## Complexity

Linear in the digits of the amount and in the width.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    math::money price("12.5 PLN");
    println("[{}] [{:>12}] [{:<12}] [{:*^13}]", price, price, price, price);
    for (const char* text : {"1250 JPY", "-0.005 USD", "7 BHD"}) {
        println("|{:>12}|", math::money(text));
    }
    println("{}", txt::format(txt::runtime("{:.2}"), price).has_value());
}
```

Output:

```text
[12.50 PLN] [   12.50 PLN] [12.50 PLN   ] [**12.50 PLN**]
|    1250 JPY|
|  -0.005 USD|
|   7.000 BHD|
false
```

## See also

- [to_string](to_string.md): the text written
- [format](format.md): the text for people in a locale
- [txt::format](../../txt/format.md): the patterns and the fields
- [sgcl::math::money](README.md)
