[sgcl](../../README.md) › [math](../README.md) › [error](README.md)

# sgcl::math::error::code

```cpp
constexpr errc code() const noexcept;
```

Returns why, one of the [errc](../errc.md) codes: what a program branches on, since the message is for people. It
is also how a program's error and the library's of the same kind are found alike, their sentences differing.

## Parameters

None.

## Return value

The code of the error.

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
    auto root = math::find_root([](double x) { return x * x + 1; }, -1, 1);
    switch (root.error().code()) {
    case math::errc::no_sign_change:
        println("no root in the bracket");
        break;
    default:
        println("{}", root.error().message());
        break;
    }
}
```

Output:

```text
no root in the bracket
```

## See also

- [errc](../errc.md)
- [sgcl::math::error](README.md)
