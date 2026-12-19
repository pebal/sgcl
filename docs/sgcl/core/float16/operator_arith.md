[sgcl](../../README.md) › [core](../README.md) › [float16](README.md)

# sgcl::operator+, operator-, operator*, operator/ (sgcl::float16)

```cpp
constexpr float16 operator+(float16 a) noexcept;                  // (1)
constexpr float16 operator-(float16 a) noexcept;                  // (2)
constexpr float16 operator+(float16 a, float16 b) noexcept;       // (3)
constexpr float16 operator-(float16 a, float16 b) noexcept;
constexpr float16 operator*(float16 a, float16 b) noexcept;
constexpr float16 operator/(float16 a, float16 b) noexcept;
template<class I>
requires std::is_integral_v<I>
constexpr float16 operator+(float16 a, I b) noexcept;             // (4)
template<class T>
requires std::is_arithmetic_v<T> || std::is_same_v<T, float16>
constexpr float16& operator+=(float16& a, T b) noexcept;          // (5)
constexpr float16& operator++(float16& a) noexcept;               // (6)
constexpr float16 operator++(float16& a, int) noexcept;
```

The arithmetic of the type, as hidden friends.

1. The value as it is.
2. The value with its sign flipped (a NaN's too).
3. The operation done in `float` and rounded to the nearest float16, ties to even: the correctly rounded result of
   the 16-bit operation. `-`, `*` and `/` alike.
4. An integer operand, on either side, made a float16 first (rounded), then (3): what C++ does for
   `std::float16_t`. `-`, `*` and `/` alike. With a `float` or a `double` operand the value converts to it instead
   ([operator float](operator_conv.md)), and the result is that type.
5. `a = float16(a + b)`: the operation in `b`'s type, rounded back. `-=`, `*=` and `/=` alike.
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
    float16 a(1.5);
    float16 b = a * 2 + a;      // integers are made binary16 values first
    b += 0.25f;                 // a float operand computes in float, then rounds back
    println("{} {}", b, -b);
    float16 big(2048);
    ++big;                      // 2049 is not a binary16 value: back to 2048, to even
    println("{}", big);
    println("{}", float16(65504) + float16(16));   // past the largest: infinity
}
```

Output:

```text
4.75 -4.75
2048
inf
```

## See also

- [operator==, operator\<=\>](operator_cmp.md): the comparisons
- [sgcl::float16](README.md)
