[sgcl](../../README.md) › [math](../README.md) › [big_float](README.md)

# sgcl::math::big_float::parse

```cpp
static expected<big_float, parse_error> parse(string_view text, uint32_t precision = 64,
                                              rounding mode = rounding::half_even);
```

Reads a number and rounds it once to `precision` bits by `mode`:

- a decimal, `"-1.5"`, `"2.5e-300"`, `".5"`, `"7."`, read exactly (as [rational](../rational/README.md)'s
  [parse](../rational/parse.md) reads it) and then rounded — correctly, where Go's `ParseFloat` scales by powers of
  ten at a working precision and may round twice;
- a hexadecimal mantissa with a binary exponent, `"0x1.8p3"`, `"0x.cp-1"`, `"-0x1p-1074"` — Go's `'p'` and `'x'`
  formats, read exactly;
- `"Inf"` or `"Infinity"`, any case, with a sign.

No space, no `_`. A decimal exponent past a million either way is an error of the data, as for rational, and so is
a binary exponent past 3400000 either way, about where a decimal exponent of a million reaches (10^1000000 is near
2^3321929): what [to_hex](to_hex.md) writes of a decimal within the million reads back, while a dozen bytes such as
`"0x1p-2000000000"`, a value whose exact decimal has 1.4 billion digits and whose shortest text needs a power of ten
of 600 million, are refused. Go's `ParseFloat` takes such an exponent.

With `rounding::unnecessary` a text that the precision does not hold exactly — `"0.1"` at any precision, `"257"` at
8 bits — is an error of the data too, `"not exact in the precision"` at the end of the text: whether it is exact is
the text's to say, so it comes back as a value, where the rounding of a value the program made throws
`domain_error`.

## How it works

A decimal is read exactly first, as [rational](../rational/parse.md) reads it, and rounded once: its exponent's power
of ten is made exactly, whatever the precision asked, so a decimal exponent of e costs a number of 0.42·e bytes
(415 KB at a million) and, while it is made, its squarings and the division or product with the digits, a few times
that, managed memory the collector takes after the call. A precision of 53 bits does not make `"1e999999"` cheap;
the limit of a million on the exponent bounds it. A hexadecimal text is read without a power of ten.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to read |
| `precision` | the bits of the result |
| `mode` | how it is rounded to them |

## Return value

The value, or a [parse_error](../parse_error/README.md) with the offset where the reading stopped and the reason:
besides the reasons of [rational::parse](../rational/parse.md), `"a binary exponent past 3400000"` at the first byte
after the `p`, and `"not exact in the precision"` at the end of the text.

## Complexity

The reading of the digits as a whole number, a power of ten of the decimal exponent and one division; the
fraction is not reduced to lowest terms, which the division does not need.

## Exceptions

`invalid_argument` when `precision` is 0 and the text is a finite number that is not zero, as for the
[constructor](big_float.md) (an error of the program, whatever the mode); an error of the text,
`rounding::unnecessary`'s included, is the returned `parse_error`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::big_float x = math::big_float::parse("3.14159265358979323846264338327950288",
                                               120).value();
    println("{} {}", x, x.precision());
    println(math::big_float::parse("0x1.8p3").value());
    println(math::big_float::parse("1.5", 1, rounding::down).value());
    println(math::big_float::parse("1.2.3").error().message());
    println(math::big_float::parse("0.1", 64, rounding::unnecessary).error().message());
    println(math::big_float::parse("0x1p-2000000000").error().message());
}
```

Output:

```text
3.14159265358979323846264338327950288 120
12
1
not a digit in base 10 at byte 3
not exact in the precision at byte 3
a binary exponent past 3400000 at byte 4
```

## See also

- [to_string](to_string.md): the text written back
- [parse_error](../parse_error/README.md): why a text did not read
- [(constructor)](big_float.md): a literal of the program
- [sgcl::math::big_float](README.md)
