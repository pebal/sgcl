[sgcl](../../README.md) › [math](../README.md) › [fft](README.md)

# sgcl::math::operator==, operator!= (sgcl::math::fft)

```cpp
friend bool operator==(const fft& a, const fft& b) noexcept;
```

Checks whether `a` and `b` are handles of the same plan: copies of one handle, not two plans made apart, however
equal their lengths. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share one plan; `false` otherwise.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::fft plan(1024);
    math::fft copy = plan;
    math::fft other(1024);
    println("{} {} {}", plan == copy, plan == other, plan != other);
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](fft.md)
- [sgcl::math::fft](README.md)
