[sgcl](../README.md) › [core](README.md)

# sgcl::saturating_add

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T>
    constexpr T saturating_add(T x, T y) noexcept;
}
```

The sum of two integers of one type, or the limit of the type nearest to it when the type cannot hold it: `saturating_add<uint8_t>(200, 100)` is 255, `saturating_add<int8_t>(-100, -100)` is -128. C++26's `std::saturating_add` when the standard library has it (its feature-test macro at its final name,
202603), the library's own otherwise.

`T` is a signed or unsigned integer type, not `bool` and not a character type; both operands are of it (no
promotion: `saturating_add(int8_t(1), 2)` does not compile, `saturating_add<int8_t>(1, 2)` does).

## Parameters

| Parameter | Description |
|---|---|
| `x`, `y` | the operands |

## Return value

`x + y` when `T` holds it; otherwise the maximum of `T` when the sum is above it, the minimum when below.

## Complexity

Constant.

## Exceptions

None.

## Notes

The library's own form is one instruction of the compiler's overflow builtin and a branch to the limit.
[checked_add](checked_add.md) gives the same operation as an `optional`, empty when the result does not
fit.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>
#include <cstdint>

using namespace sgcl;

int main() {
    println("{}", saturating_add<uint8_t>(200, 100));
    println("{}", saturating_add<int8_t>(-100, -100));
    println("{}", saturating_add(1000, 24));

    // a level that stops at its limits instead of wrapping around
    uint8_t volume = 250;
    for (int i : range(3)) {
        volume = saturating_add<uint8_t>(volume, 4);
    }
    println("volume {}", volume);
}
```

Output:

```text
255
-128
1024
volume 255
```

## See also

- [checked_add](checked_add.md): the sum, or nothing when it does not fit
- [saturating_add](saturating_add.md), [saturating_sub](saturating_sub.md), [saturating_mul](saturating_mul.md),
  [saturating_div](saturating_div.md), [saturating_cast](saturating_cast.md)
- [sgcl::core](README.md)
