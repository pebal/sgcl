[sgcl](../../README.md) › [core](../README.md) › [bfloat16](README.md)

# sgcl::operator+, operator-, operator*, operator/ (sgcl::bfloat16)

```cpp
constexpr bfloat16 operator+(bfloat16 a) noexcept;                 // (1)
constexpr bfloat16 operator-(bfloat16 a) noexcept;                 // (2)
constexpr bfloat16 operator+(bfloat16 a, bfloat16 b) noexcept;     // (3)
constexpr bfloat16 operator-(bfloat16 a, bfloat16 b) noexcept;
constexpr bfloat16 operator*(bfloat16 a, bfloat16 b) noexcept;
constexpr bfloat16 operator/(bfloat16 a, bfloat16 b) noexcept;
template<class I>
requires std::is_integral_v<I>
constexpr bfloat16 operator+(bfloat16 a, I b) noexcept;            // (4)
template<class T>
requires std::is_arithmetic_v<T> || std::is_same_v<T, bfloat16>
constexpr bfloat16& operator+=(bfloat16& a, T b) noexcept;         // (5)
constexpr bfloat16& operator++(bfloat16& a) noexcept;              // (6)
constexpr bfloat16 operator++(bfloat16& a, int) noexcept;
```

The arithmetic of the type, as hidden friends.

1. The value as it is.
2. The value with its sign flipped (a NaN's too).
3. The operation done in `float` and rounded to the nearest bfloat16, ties to even: the correctly rounded result of
   the 16-bit operation. `-`, `*` and `/` alike.
4. An integer operand, on either side, made a bfloat16 first (rounded), then (3): what C++ does for
   `std::bfloat16_t`. `-`, `*` and `/` alike. With a `float` or a `double` operand the value converts to it instead
   ([operator float](operator_conv.md)), and the result is that type.
5. `a = bfloat16(a + b)`: the operation in `b`'s type, rounded back. `-=`, `*=` and `/=` alike.
6. `a += 1`, returning `a` or the value before. `--` alike.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the operands |

## Return value

The result; (5) and the prefix (6) `a`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/float16.h>
#include <sgcl/io.h>
#include <cmath>
#include <limits>

using namespace sgcl;

int main() {
    bfloat16 a(1.5);
    bfloat16 b = a * 2 + a;
    b += 0.25f;
    println("{} {}", b, -b);
    bfloat16 big(256);
    ++big;                      // 257 is not a bfloat16 value: back to 256, to even
    println("{}", big);
}
```

Output:

```text
4.75 -4.75
256
```

## See also

- [operator==, operator\<=\>](operator_cmp.md): the comparisons
- [sgcl::bfloat16](README.md)
