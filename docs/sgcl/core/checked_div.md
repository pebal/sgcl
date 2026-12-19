[sgcl](../README.md) › [core](README.md)

# sgcl::checked_div

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T>
    constexpr optional<T> checked_div(T x, T y) noexcept;
}
```

The quotient of two integers of one type, truncated toward zero as C++ divides, or nothing for the two
divisions C++ leaves undefined: by 0, and the minimum of a signed type by -1. The library's own, as Rust's
`checked_div`. `T` is a signed or unsigned integer type, not `bool` and not a character type (a `static_assert`
says so).

## Parameters

| Parameter | Description |
|---|---|
| `x` | the dividend |
| `y` | the divisor, any |

## Return value

`x / y`; an empty `optional` for `y == 0` and for the minimum of a signed `T` divided by -1.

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
    println("{}", checked_div(-7, 2).value());
    println("{}", checked_div(7, 0).has_value());
    println("{}", checked_div<int64_t>(INT64_MIN, -1).has_value());
}
```

Output:

```text
-3
false
false
```

## See also

- [saturating_div](saturating_div.md): the quotient, the maximum for the one that does not fit
- [checked_add](checked_add.md), [checked_sub](checked_sub.md), [checked_mul](checked_mul.md),
  [checked_cast](checked_cast.md)
- [optional](aliases.md), [sgcl::core](README.md)
