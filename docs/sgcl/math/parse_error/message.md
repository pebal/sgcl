[sgcl](../../README.md) › [math](../README.md) › [parse_error](README.md)

# sgcl::math::parse_error::message

```cpp
string message() const noexcept;
```

Why the text did not read, as a sentence followed by ` at byte ` and the [offset](offset.md):

- `"empty text"`: the text has no bytes (a matrix's text, none but spaces);
- `"no digits after the sign"`: a sign with nothing after it; for a [rational](../rational/README.md) also a slash, a
  point or an `e` with no digits where they belong (`"/3"`, `"3/"`, `"."`, `"1e"`), with or without a sign;
- `"not a digit in base "` and the base: a byte that is not a digit of the base (a space, a separator, a prefix
  such as `0x`, a sign in a denominator);
- `"a denominator of zero"`: a rational's `"3/0"`;
- `"an exponent past a million"`: a decimal exponent past a million either way, in the text of a rational, a
  [decimal](../decimal/README.md) or a big_float;
- `"a binary exponent past 3400000"`: a [big_float](../big_float/README.md)'s hexadecimal text whose exponent after
  the `p` is past 3400000 either way;
- `"not exact in the precision"`: a big_float's text that the precision does not hold exactly, read with
  `rounding::unnecessary`;
- `"not a currency code of three letters"`: a [money](../money/README.md)'s text with no code of three ASCII letters
  where the code belongs;
- `"text longer than 1024 bytes"`: a money's text past its 1024 bytes, refused before it is read;
- `"text longer than 1024 bytes as to_string writes it"`: a money's text of at most 1024 bytes whose value
  [to_string](../money/to_string.md) would write in more, the amount at the currency's digits;
- `"a bracket or a comma wanted"`: a [matrix](../matrix/README.md)'s text where the rows' brackets or the commas
  between the numbers or the rows are missing, or with anything after its last bracket;
- `"not a number of a double's range"`: a matrix's number that does not read, or that is past the doubles or below
  their least subnormal (`1e400`, `1e-400`);
- `"a row of another length than the first"`: a matrix's ragged row.

The message is what the `bad_expected_access<parse_error>` of a constructor from a wrong literal says.

## Parameters

None.

## Return value

The sentence.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{}", math::big_integer::parse("").error().message());
    println("{}", math::big_integer::parse("-").error().message());
    println("{}", math::big_integer::parse("0x1f", 16).error().message());
    println("{}", math::rational::parse("3/0").error().message());
    println("{}", math::rational::parse("2e1000001").error().message());
    println("{}", math::big_float::parse("0x1p-3400001").error().message());
    println("{}", math::big_float::parse("0.1", 64, rounding::unnecessary).error().message());
    println("{}", math::matrix::parse("[[1, 2] [3, 4]]").error().message());
    println("{}", math::matrix::parse("[[1, 2], [3, 1e400]]").error().message());
    println("{}", math::matrix::parse("[[1, 2], [3]]").error().message());
}
```

Output:

```text
empty text at byte 0
no digits after the sign at byte 1
not a digit in base 16 at byte 1
a denominator of zero at byte 2
an exponent past a million at byte 2
a binary exponent past 3400000 at byte 4
not exact in the precision at byte 3
a bracket or a comma wanted at byte 8
not a number of a double's range at byte 13
a row of another length than the first at byte 9
```

## See also

- [offset](offset.md): the byte alone
- [sgcl::math::parse_error](README.md)
