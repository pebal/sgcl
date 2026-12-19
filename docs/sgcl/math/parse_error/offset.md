[sgcl](../../README.md) › [math](../README.md) › [parse_error](README.md)

# sgcl::math::parse_error::offset

```cpp
size_t offset() const noexcept;
```

The byte of the text where the reading stopped:

- 0 for an empty text;
- the end of the text when there was only a sign, or nothing after a slash or an `e`;
- the first byte that is not a digit of the base, for a letter past ASCII the byte its encoding starts at;
- for a [rational](../rational/README.md), the first digit of a denominator of zero;
- for a rational, a [decimal](../decimal/README.md) and a big_float's decimal text, the first byte after the `e` of an
  exponent past a million;
- for a [big_float](../big_float/README.md), the first byte after the `p` of a binary exponent past 3400000, and the
  end of a text that `rounding::unnecessary` finds not exact in the precision;
- for a [money](../money/README.md), the first byte of a code that is not one (or where the code should begin),
  1024 for a text longer than that, and the byte after the amount (the space before the code, or the end when the
  code comes first) for a value whose text as [to_string](../money/to_string.md) writes it would be longer;
- for a [matrix](../matrix/README.md), the byte where a bracket or a comma was wanted (the first byte of anything
  after the closing bracket included), the start of a number that does not read, with its sign, and the opening
  bracket of a row of another length than the first.

## Parameters

None.

## Return value

The offset in bytes from the start of the text.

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
    for (const char* text : {"", "-", "12x4", "ff"}) {
        println("\"{}\" stops at {}", text, math::big_integer::parse(text).error().offset());
    }
    println("{}", math::rational::parse("3/0").error().offset());
    println("{}", math::rational::parse("1e9999999").error().offset());
}
```

Output:

```text
"" stops at 0
"-" stops at 1
"12x4" stops at 2
"ff" stops at 0
2
2
```

## See also

- [message](message.md): the sentence
- [sgcl::math::parse_error](README.md)
