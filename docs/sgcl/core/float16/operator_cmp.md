[sgcl](../../README.md) › [core](../README.md) › [float16](README.md)

# sgcl::operator==, operator\<=\> (sgcl::float16)

```cpp
constexpr bool operator==(float16 a, float16 b) noexcept;                      // (1)
constexpr std::partial_ordering operator<=>(float16 a, float16 b) noexcept;    // (2)
```

The comparisons of floating-point values, as hidden friends: `-0` equals `+0`, a NaN equals nothing and is
unordered with everything (`<`, `>`, `<=` and `>=` are false). A float16 compared with a `float` or a `double`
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
    float16 nan = std::numeric_limits<float16>::quiet_NaN();
    println("{} {}", float16(-0.0) == float16(0.0), nan == nan);
    println("{} {}", float16(1) < float16(2), float16(0.1) < 0.1f);
}
```

Output:

```text
true false
true true
```

## See also

- [operator+, operator-, operator*, operator/](operator_arith.md): the arithmetic
- [sgcl::float16](README.md)
