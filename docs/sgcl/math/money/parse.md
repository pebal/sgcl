[sgcl](../../README.md) › [math](../README.md) › [money](README.md)

# sgcl::math::money::parse

```cpp
static expected<money, parse_error> parse(string_view text) noexcept;
```

Reads an amount of a currency in either order, `"12.50 PLN"` or `"PLN 12.50"`: an amount — an optional `-`, digits,
and an optional point with digits after it, no exponent, no `+`, no separator of thousands — one space, and a code of
three ASCII letters in any case (`"pln"` is PLN; a code ISO 4217 does not list is still a currency, with two digits, as
[txt::currency](../../txt/currency/README.md) has it). The amount keeps its digits as written, `"12.5 PLN"` at
scale 1. [to_string](to_string.md) writes the amount at least at the currency's digits, adding a point and zeros, so a
value is read only when that text is at most 1024 bytes too: what to_string writes of an amount parse read reads back
to an equal amount. `"1…1 PLN"` of 1020 digits, 1024 bytes, would be written `"1…1.00 PLN"` of 1027 and is refused;
`"1…1 JPY"`, written as it is, is read.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, at most 1024 bytes, and at most 1024 as [to_string](to_string.md) writes its value |

## Return value

The amount, or a [parse_error](../parse_error/README.md) at the first byte that does not fit; every text outside the
grammar above is refused. The reasons: `"not a currency code of three letters"` at the code's first byte (or where it
should be), `"not a digit in base 10"` at a byte of the amount that is not a digit where one is wanted, `"no digits
after the sign"` where a digit is wanted and the amount ends instead (`" PLN"` at byte 0, `"- PLN"` at byte 1,
`"12. PLN"` at byte 3, `"PLN 12."` at byte 7), `"empty text"`, `"text longer than 1024 bytes"` at byte 1024 for a
longer text, refused before it is read, and `"text longer than 1024 bytes as to_string writes it"` at the byte after
the amount (the space before the code, or the end when the code comes first) for a value whose text as
[to_string](to_string.md) writes it would be longer.

## Complexity

Linear in the size of `text`: the length to_string would write is counted in one pass over the amount, only for a
text that passes 1024 bytes with the zeros to_string may add.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    for (const char* text :
         {"12.50 PLN", "PLN 12.50", "1250 jpy", "12,50 PLN", "12.50 P1N", "12.50"}) {
        auto m = math::money::parse(text);
        println("{}", m ? m->to_string() : m.error().message());
    }

    // 1024 bytes each: PLN's amount would gain ".00" in writing, JPY's would not
    for (const char* code : {" PLN", " JPY"}) {
        auto m = math::money::parse(string(1020, '1') + code);
        if (m) {
            println("{} bytes written", m->to_string().size());
        } else {
            println("{}", m.error().message());
        }
    }
}
```

Output:

```text
12.50 PLN
12.50 PLN
1250 JPY
not a digit in base 10 at byte 2
not a currency code of three letters at byte 6
not a currency code of three letters at byte 5
text longer than 1024 bytes as to_string writes it at byte 1020
1024 bytes written
```

## See also

- [(constructor)](money.md): a literal of the program
- [to_string](to_string.md): the reverse
- [from_text](from_text.md): the same for the formats
- [sgcl::math::money](README.md)
