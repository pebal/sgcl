[sgcl](../../README.md) › [math](../README.md) › [error](README.md)

# sgcl::math::error::message

```cpp
string message() const;
```

The sentence, its function's name first for an error of the library (`"newton: the derivative gave NaN"`), the
code's own for one a program made of a code (`"math: the derivative is zero"`). The sentence is a text of the
library's, no input in it.

## Parameters

None.

## Return value

The sentence, a new [string](../../core/string/README.md).

## Complexity

Linear in the sentence.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    auto r = math::integrate([](double x) { return std::sin(1 / x); }, 1e-3, 1, {.max_intervals = 5});
    println("{}", r.error().message());
    println("{}", math::error(math::errc::limit_reached).message());
}
```

Output:

```text
integrate: max_intervals reached before the tolerance
math: a limit of the options was reached
```

## See also

- [code](code.md)
- [sgcl::math::error](README.md)
