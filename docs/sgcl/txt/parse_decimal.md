[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::parse_decimal

```cpp
expected<string, number_parse_error> parse_decimal(string_view text, const locale& l = {},
                                                   const number_options& o = {}) noexcept;
```

The same reading as [parse_number](parse_number.md), the number kept exact: its decimal text with a point and no
zeros that say nothing (`-1234.56`, `0.05`, `1500` of `1,5E3`), what a decimal type, a database or an amount of money
takes, where a double would round. Infinity is `inf`, not-a-number `nan`.

## How it works

The digits are read once; the decimal text is then written once into a buffer of its exact size (the leading and
trailing zeros that say nothing dropped, the zeros the exponent adds written in place) and copied into the returned
string. A call holds at most the text's digits and twice the result.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |
| `l` | the locale whose form it is |
| `o` | the style of the form |

## Return value

The decimal text, or a [number_parse_error](number_parse_error/README.md).

## Complexity

Linear in the length of the text and of the result. The result is the exact value, so the exponent of the scientific
style is spelled out: `1E100000` (8 bytes) is a one and 100 000 zeros. The exponent is at most 100 000 either way
(past it the text is refused, "an exponent past 100000"), so a result is at most the digits of the text and 100 002
bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::locale pl("pl");
    println(*txt::parse_decimal("12 345 678 901 234 567,89", pl));
    println(*txt::parse_decimal("0,050", pl));
    println(*txt::parse_decimal("1,5E3", pl, {.style = txt::number_style::scientific}));
}
```

Output:

```text
12345678901234567.89
0.05
1500
```

## See also

- [parse_number](parse_number.md)
- [sgcl::txt](README.md)
