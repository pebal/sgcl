[sgcl](../../README.md) › [io](../README.md) › [color](README.md)

# sgcl::io::color::color

```cpp
constexpr color() noexcept;
```

The terminal's own colour, SGR 39 for the text and 49 for the background: a style with it writes nothing for the colour.

## Parameters

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::color own;
    println("{}", own.type() == io::color::kind::none);
}
```

Output:

```text
true
```

## See also

- [index](index.md), [rgb](rgb.md)
- [sgcl::io::color](README.md)
