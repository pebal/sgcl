[sgcl](../../README.md) › [core](../README.md) › [float16](README.md)

# sgcl::float16::float16

```cpp
float16() noexcept = default;                        // (1)
template<class T>
requires std::is_arithmetic_v<T>
constexpr explicit float16(T value) noexcept;        // (2)
explicit float16(string_view text);                  // (3)
float16(std::nullptr_t) = delete;                    // (4)
constexpr float16(std::float16_t value) noexcept;    // (5), where the compiler has std::float16_t
```

1. Uninitialized, as a `float`; `float16{}` is zero.
2. The value rounded to the nearest float16, ties to even, once from its exact value; past the largest value
   infinity; a NaN stays a NaN (quiet, the top of its payload and its sign kept). An integer wider than 53 bits
   and a `long double` wider than `double` are rounded from their own value too.
3. The value a literal's text names, given as a [string_view](../aliases.md), which every text converts to, as
   [parse](../parse.md) reads it; a text it refuses throws: a text from outside the program goes
   through parse, whose error is a value.
4. Deleted: `float16(nullptr)` does not compile; a null pointer would otherwise reach the text's view.
5. The standard's value, its bits as they are (only where `__STDCPP_FLOAT16_T__` is defined).

## Parameters

| Parameter | Description |
|---|---|
| `value` | the number |
| `text` | the text of a number: `"0.1"`, `"-2.5e3"`, `"inf"`, `"nan"` |

## Complexity

Constant; (3) linear in the text.

## Exceptions

- (3) `bad_expected_access<number_error>` when the text is not a number of the type: empty, not a number, more
  after it, or out of its range.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/float16.h>
#include <sgcl/io.h>
#include <cmath>
#include <limits>

using namespace sgcl;

int main() {
    float16 a(0.1);
    float16 b(1);
    float16 c(70000.0);   // past 65504 (from 65520): infinity
    float16 d(string("65504"));
    println("{} {:x} {} {}", a, b.bits(), c, d);
}
```

Output:

```text
0.1 3c00 inf 65504
```

## See also

- [from_bits](from_bits.md): the value with these bits
- [parse](../parse.md): a value from text that may be wrong
- [sgcl::float16](README.md)
