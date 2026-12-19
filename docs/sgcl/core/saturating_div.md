[sgcl](../README.md) › [core](README.md)

# sgcl::saturating_div

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T>
    constexpr T saturating_div(T x, T y) noexcept;
}
```

The quotient of two integers of one type, truncated toward zero as C++ divides; the one quotient that does not
fit, the minimum of a signed type divided by -1, gives the maximum: `saturating_div<int8_t>(-128, -1)` is 127.
C++26's `std::saturating_div` when the standard library has it (its feature-test macro at its final name,
202603), the library's own otherwise.

`T` is a signed or unsigned integer type, not `bool` and not a character type; both operands are of it. `y`
must not be 0, as for the standard's: a precondition, which a debug build of the library's own stops on.

## Parameters

| Parameter | Description |
|---|---|
| `x` | the dividend |
| `y` | the divisor, not 0 |

## Return value

`x / y`; the maximum of `T` for the minimum of a signed `T` divided by -1.

## Complexity

Constant.

## Exceptions

None.

## Notes

[checked_div](checked_div.md) takes any divisor and gives nothing for 0 and for the quotient that does not fit.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>
#include <cstdint>

using namespace sgcl;

int main() {
    println("{}", saturating_div<int8_t>(-128, -1));
    println("{}", saturating_div(-7, 2));
    println("{}", saturating_div(INT32_MIN, 2));
}
```

Output:

```text
127
-3
-1073741824
```

## See also

- [checked_div](checked_div.md): the quotient, or nothing for 0 and for the one that does not fit
- [saturating_add](saturating_add.md), [saturating_sub](saturating_sub.md), [saturating_mul](saturating_mul.md),
  [saturating_cast](saturating_cast.md)
- [sgcl::core](README.md)
