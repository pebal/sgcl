[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::parse_error

```cpp
#include <sgcl/math/parse_error.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class parse_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

`sgcl::math::parse_error` is why a text did not read as a number: the byte of the text where the reading stopped and a
sentence saying why. It is the error of [big_integer::parse](../big_integer/parse.md), of
[rational::parse](../rational/parse.md), of [decimal::parse](../decimal/parse.md), of
[big_float::parse](../big_float/parse.md), of [money::parse](../money/parse.md) and of [matrix::parse](../matrix/parse.md), and what the
`bad_expected_access<parse_error>` thrown by the constructor of each from a wrong literal carries. A text that is not
a number is a fact about the text, not a mistake of the program, so it comes back as a value in an
[expected](../../core/expected/README.md), where Go's `SetString` answers `nil, false` and says neither where nor why.

Only the parses make one: the class has no public constructor. It has a header of its own, `parse_error.h`, which
the headers of the numbers and of the matrix include (`big_integer.h`, `matrix.h`), so that the matrix's header
does not bring the numbers' with it.

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).
- A plain value of 16 bytes, trivially copyable: it lives anywhere.
- The offset is the byte where the reading stopped: 0 for an empty text, the first byte that is not a digit of the
  base (for a letter past ASCII, the byte its encoding starts at), the end when there was only a sign; for a
  rational also the first digit of a denominator of zero; for a rational, a decimal and a big_float's decimal text
  the first byte after the `e` of an exponent past a million; for a big_float the first byte after the `p` of a
  binary exponent past 3400000 and the end of a text not exact in the precision under `rounding::unnecessary`; for a
  money the first byte of a code that is not one, 1024 for a text longer than that, and the byte after the amount for
  a value whose text as `to_string` writes it would be longer; for a matrix the byte where a bracket or a comma was
  wanted, the start of a number that does not read and the opening bracket of a row longer or shorter than the first.
- The sentences are the library's, each followed by ` at byte ` and the offset: `"empty text"`,
  `"no digits after the sign"`, `"not a digit in base "` and the base, `"a denominator of zero"`,
  `"an exponent past a million"`, `"a binary exponent past 3400000"`, `"not exact in the precision"`, `"not a currency
  code of three letters"`, `"text longer than 1024 bytes"`, `"text longer than 1024 bytes as to_string writes it"`,
  and for a matrix `"a bracket or a comma wanted"`, `"not a number of a double's range"`, `"a row of another length
  than the first"`.

## Member functions

| Function | Description |
|---|---|
| [offset](offset.md) | the byte of the text where the reading stopped |
| [message](message.md) | the sentence, with the offset |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | compares two errors |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    string input = "12,000";
    auto n = math::big_integer::parse(input);
    if (!n) {
        const math::parse_error& e = n.error();
        println("\"{}\": {} ({})", input, e.message(), e.offset());
    }
}
```

Output:

```text
"12,000": not a digit in base 10 at byte 2 (2)
```

## See also

- [big_integer::parse](../big_integer/parse.md), [rational::parse](../rational/parse.md),
  [decimal::parse](../decimal/parse.md), [big_float::parse](../big_float/parse.md),
  [money::parse](../money/parse.md), [matrix::parse](../matrix/parse.md): what returns it
- [expected](../../core/expected/README.md): the value or the error
- [The module](../README.md)
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
