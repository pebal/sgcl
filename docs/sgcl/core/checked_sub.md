[sgcl](../README.md) › [core](README.md)

# sgcl::checked_sub

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T>
    constexpr optional<T> checked_sub(T x, T y) noexcept;
}
```

The difference of two integers of one type when the type holds it, nothing when it does not: `checked_sub<uint8_t>(3, 5)` is empty. The
library's own, as Rust's `checked_sub` and C23's `ckd_sub`: the check a parser makes of sizes that come from
outside, in one call. `T` is a signed or unsigned integer type, not `bool` and not a character type (a
`static_assert` says so); both operands are of it, so no promotion changes the type the check is made in.

## Parameters

| Parameter | Description |
|---|---|
| `x`, `y` | the operands |

## Return value

`x - y` when `T` holds it; an empty `optional` otherwise.

## Complexity

Constant.

## Exceptions

None.

## Notes

One instruction of the compiler's overflow builtin and its flag. [saturating_sub](saturating_sub.md)
gives the limit of the type instead of nothing.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>
#include <cstdint>

using namespace sgcl;

int main() {
    println("{}", checked_sub<uint8_t>(5, 3).value());
    println("{}", checked_sub<uint8_t>(3, 5).has_value());
    println("{}", checked_sub<int8_t>(-100, 28).value());
}
```

Output:

```text
2
false
-128
```

## See also

- [saturating_sub](saturating_sub.md): the difference, or the limit of the type nearest to it
- [checked_add](checked_add.md), [checked_sub](checked_sub.md), [checked_mul](checked_mul.md),
  [checked_div](checked_div.md), [checked_cast](checked_cast.md)
- [optional](aliases.md), [sgcl::core](README.md)
