[sgcl](../../README.md) › [core](../README.md) › [bfloat16](README.md)

# sgcl::bfloat16::operator float

```cpp
constexpr operator float() const noexcept;
```

The value as a `float`, exactly: every bfloat16 is a float. Implicit, as widening is in C++: a `bfloat16` goes where a
`float` or a `double` is asked for, into the standard's functions of `<cmath>` and into an expression with a
`float` or a `double`, whose type the result has.

## Parameters

None.

## Return value

The value; an infinity as an infinity, a NaN as a NaN.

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
    bfloat16 h(0.1);
    float f = h;    // the bits are a float's upper half: exact
    double d = h;
    println("{} {} {}", h, f, d);
}
```

Output:

```text
0.1 0.100097656 0.10009765625
```

## See also

- [(constructor)](bfloat16.md): a value made from a `float` or a `double`, rounded
- [sgcl::bfloat16](README.md)
