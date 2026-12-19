[sgcl](../README.md) › [core](README.md)

# sgcl::checked_add

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T>
    constexpr optional<T> checked_add(T x, T y) noexcept;
}
```

The sum of two integers of one type when the type holds it, nothing when it does not: `checked_add<uint8_t>(200, 100)` is empty. The
library's own, as Rust's `checked_add` and C23's `ckd_add`: the check a parser makes of sizes that come from
outside, in one call. `T` is a signed or unsigned integer type, not `bool` and not a character type (a
`static_assert` says so); both operands are of it, so no promotion changes the type the check is made in.

## Parameters

| Parameter | Description |
|---|---|
| `x`, `y` | the operands |

## Return value

`x + y` when `T` holds it; an empty `optional` otherwise.

## Complexity

Constant.

## Exceptions

None.

## Notes

One instruction of the compiler's overflow builtin and its flag. [saturating_add](saturating_add.md)
gives the limit of the type instead of nothing.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>
#include <cstdint>

using namespace sgcl;

int main() {
    println("{}", checked_add<uint8_t>(200, 55).value());
    println("{}", checked_add<uint8_t>(200, 100).has_value());

    // a size that comes from outside, added up once and checked
    uint32_t header = 4000000000, body = 400000000;
    if (auto total = checked_add(header, body)) {
        println("total {}", *total);
    } else {
        println("too large");
    }
}
```

Output:

```text
255
false
too large
```

## See also

- [saturating_add](saturating_add.md): the sum, or the limit of the type nearest to it
- [checked_add](checked_add.md), [checked_sub](checked_sub.md), [checked_mul](checked_mul.md),
  [checked_div](checked_div.md), [checked_cast](checked_cast.md)
- [optional](aliases.md), [sgcl::core](README.md)
