[sgcl](../README.md) › [core](README.md)

# sgcl::checked_cast\<R\>

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class R, class T>
    constexpr optional<R> checked_cast(T x) noexcept;
}
```

A number in the integer type `R` when `R` holds it, nothing when it does not. An integer converts unchanged or
not at all: `checked_cast<uint8_t>(300)` is empty. A floating-point value is truncated toward zero as C++
converts it, `checked_cast<int>(2.5)` is 2, and is nothing when its integer part is outside `R`, for an infinity
and for NaN: the conversions C++ leaves undefined, refused. The library's own.

`R` is a signed or unsigned integer type, not `bool` and not a character type; `x` is such an integer or a
floating-point value (a `static_assert` says so).

## Parameters

| Parameter | Description |
|---|---|
| `x` | the number |

## Return value

The value in `R`; an empty `optional` when `R` does not hold it.

## Complexity

Constant.

## Exceptions

None.

## Notes

The bounds of a floating-point value are compared with powers of two, which every floating-point type holds
exactly: `checked_cast<int64_t>(9223372036854775807.0)` is empty, since that double is 2^63 and one past the
maximum, while `-9223372036854775808.0` gives the minimum.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>
#include <cstdint>
#include <limits>

using namespace sgcl;

int main() {
    println("{}", checked_cast<uint8_t>(300).has_value());
    println("{}", checked_cast<int>(2.5).value());
    println("{}", checked_cast<int8_t>(-128.9).value());
    println("{}", checked_cast<int>(std::numeric_limits<double>::quiet_NaN()).has_value());
    println("{}", checked_cast<uint16_t>(-1.0).has_value());
}
```

Output:

```text
false
2
-128
false
false
```

## See also

- [saturating_cast](saturating_cast.md): an integer in `R`, or the limit nearest to it
- [checked_add](checked_add.md), [checked_sub](checked_sub.md), [checked_mul](checked_mul.md),
  [checked_div](checked_div.md)
- [optional](aliases.md), [sgcl::core](README.md)
