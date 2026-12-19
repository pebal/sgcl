[sgcl](../../README.md) › [core](../README.md) › [bfloat16](README.md)

# sgcl::operator==, operator\<=\> (sgcl::bfloat16)

```cpp
constexpr bool operator==(bfloat16 a, bfloat16 b) noexcept;                      // (1)
constexpr std::partial_ordering operator<=>(bfloat16 a, bfloat16 b) noexcept;    // (2)
```

The comparisons of floating-point values, as hidden friends: `-0` equals `+0`, a NaN equals nothing and is
unordered with everything (`<`, `>`, `<=` and `>=` are false). A bfloat16 compared with a `float` or a `double`
converts to it and compares as that type.

1. Whether the values are equal.
2. Their order: `less`, `equivalent`, `greater`, or `unordered` when one is a NaN.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the values |

## Return value

(1) Whether they are equal. (2) Their order.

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
    bfloat16 nan = std::numeric_limits<bfloat16>::quiet_NaN();
    println("{} {}", bfloat16(-0.0) == bfloat16(0.0), nan == nan);
    println("{} {}", bfloat16(1) < bfloat16(2), bfloat16(0.1) < 0.1f);
}
```

Output:

```text
true false
true false
```

## See also

- [operator+, operator-, operator*, operator/](operator_arith.md): the arithmetic
- [sgcl::bfloat16](README.md)
