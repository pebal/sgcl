[sgcl](../../README.md) › [io](../README.md) › [color](README.md)

# sgcl::io::operator==, operator!= (sgcl::io::color)

```cpp
friend constexpr bool operator==(const color& a, const color& b) noexcept;    // (1)
friend constexpr bool operator!=(const color& a, const color& b) noexcept;    // (2), from (1)
```

Compares two colours by value: the same kind and the same bytes. A named colour is its index: `color::red ==
color::index(1)`.

## Parameters

| Parameter | Description |
|---|---|
| `a, b` | the colours |

## Return value

Whether they are the same (1), or not (2).

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{} {}", io::color::red == io::color::index(1), io::color::red != io::color::rgb(255, 0, 0));
}
```

Output:

```text
true true
```

## See also

- [sgcl::io::color](README.md)
