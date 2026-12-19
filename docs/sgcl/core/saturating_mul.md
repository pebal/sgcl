[sgcl](../README.md) › [core](README.md)

# sgcl::saturating_mul

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T>
    constexpr T saturating_mul(T x, T y) noexcept;
}
```

The product of two integers of one type, or the limit of the type nearest to it when the type cannot hold it: `saturating_mul<int16_t>(300, 300)` is 32767, `saturating_mul<int16_t>(-300, 300)` is -32768. C++26's `std::saturating_mul` when the standard library has it (its feature-test macro at its final name,
202603), the library's own otherwise.

`T` is a signed or unsigned integer type, not `bool` and not a character type; both operands are of it (no
promotion: `saturating_mul(int8_t(1), 2)` does not compile, `saturating_mul<int8_t>(1, 2)` does).

## Parameters

| Parameter | Description |
|---|---|
| `x`, `y` | the operands |

## Return value

`x * y` when `T` holds it; otherwise the maximum of `T` when the product is above it, the minimum when below.

## Complexity

Constant.

## Exceptions

None.

## Notes

The library's own form is one instruction of the compiler's overflow builtin and a branch to the limit.
[checked_mul](checked_mul.md) gives the same operation as an `optional`, empty when the result does not
fit.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>
#include <cstdint>

using namespace sgcl;

int main() {
    println("{}", saturating_mul<int16_t>(300, 300));
    println("{}", saturating_mul<int16_t>(-300, 300));
    println("{}", saturating_mul<uint32_t>(70000, 70000));
}
```

Output:

```text
32767
-32768
4294967295
```

## See also

- [checked_mul](checked_mul.md): the product, or nothing when it does not fit
- [saturating_add](saturating_add.md), [saturating_sub](saturating_sub.md), [saturating_mul](saturating_mul.md),
  [saturating_div](saturating_div.md), [saturating_cast](saturating_cast.md)
- [sgcl::core](README.md)
