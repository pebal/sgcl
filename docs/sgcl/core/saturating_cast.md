[sgcl](../README.md) › [core](README.md)

# sgcl::saturating_cast\<R\>

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class R, class T>
    constexpr R saturating_cast(T x) noexcept;
}
```

An integer in another integer type: unchanged when `R` holds it, else the limit of `R` nearest to it:
`saturating_cast<uint8_t>(300)` is 255, `saturating_cast<uint8_t>(-5)` is 0. C++26's `std::saturating_cast`
when the standard library has it (its feature-test macro at its final name, 202603), the library's own
otherwise.

`R` and `T` are signed or unsigned integer types, not `bool` and not character types. A floating-point value is
taken by [checked_cast](checked_cast.md).

## Parameters

| Parameter | Description |
|---|---|
| `x` | the integer |

## Return value

`x` as `R` when `R` holds it; the maximum of `R` when `x` is above it, the minimum when below.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>
#include <cstdint>

using namespace sgcl;

int main() {
    println("{}", saturating_cast<uint8_t>(300));
    println("{}", saturating_cast<uint8_t>(-5));
    println("{}", saturating_cast<int16_t>(int64_t(-70000)));
    println("{}", saturating_cast<int>(42u));
}
```

Output:

```text
255
0
-32768
42
```

## See also

- [checked_cast](checked_cast.md): the value in `R`, or nothing when it does not fit; floating-point values too
- [saturating_add](saturating_add.md), [saturating_sub](saturating_sub.md), [saturating_mul](saturating_mul.md),
  [saturating_div](saturating_div.md)
- [sgcl::core](README.md)
