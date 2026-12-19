[sgcl](../../README.md) › [core](../README.md) › [float16](README.md)

# sgcl::float16::operator float

```cpp
constexpr operator float() const noexcept;
```

The value as a `float`, exactly: every float16 is a float. Implicit, as widening is in C++: a `float16` goes where a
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
    float16 h(0.1);
    float f = h;    // every binary16 is a float: exact
    double d = h;   // and so a double
    println("{} {} {}", h, f, d);
    println("{}", std::sqrt(float(h)) > 0.3f);
}
```

Output:

```text
0.1 0.099975586 0.0999755859375
true
```

## See also

- [(constructor)](float16.md): a value made from a `float` or a `double`, rounded
- [sgcl::float16](README.md)
