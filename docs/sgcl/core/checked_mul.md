[sgcl](../README.md) › [core](README.md)

# sgcl::checked_mul

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T>
    constexpr optional<T> checked_mul(T x, T y) noexcept;
}
```

The product of two integers of one type when the type holds it, nothing when it does not: `checked_mul<int32_t>(46341, 46341)` is empty. The
library's own, as Rust's `checked_mul` and C23's `ckd_mul`: the check a parser makes of sizes that come from
outside, in one call. `T` is a signed or unsigned integer type, not `bool` and not a character type (a
`static_assert` says so); both operands are of it, so no promotion changes the type the check is made in.

## Parameters

| Parameter | Description |
|---|---|
| `x`, `y` | the operands |

## Return value

`x * y` when `T` holds it; an empty `optional` otherwise.

## Complexity

Constant.

## Exceptions

None.

## Notes

One instruction of the compiler's overflow builtin and its flag. [saturating_mul](saturating_mul.md)
gives the limit of the type instead of nothing.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>
#include <cstdint>

using namespace sgcl;

int main() {
    println("{}", checked_mul<int32_t>(46341, 46340).value());
    println("{}", checked_mul<int32_t>(46341, 46341).has_value());

    // the bytes of an image whose size a file names
    uint64_t width = 1u << 31, height = 1u << 31;
    auto bytes = checked_mul(width, height);
    println("{}", bytes ? "fits" : "refused");
}
```

Output:

```text
2147441940
false
fits
```

## See also

- [saturating_mul](saturating_mul.md): the product, or the limit of the type nearest to it
- [checked_add](checked_add.md), [checked_sub](checked_sub.md), [checked_mul](checked_mul.md),
  [checked_div](checked_div.md), [checked_cast](checked_cast.md)
- [optional](aliases.md), [sgcl::core](README.md)
