[sgcl](../../README.md) › [io](../README.md) › [color](README.md)

# sgcl::io::color::rgb

```cpp
static constexpr color rgb(uint8_t r, uint8_t g, uint8_t b) noexcept;
```

Returns a colour in 24 bits, shown as it is on a terminal of true colour and as the nearest colour on any other.

## Parameters

| Parameter | Description |
|---|---|
| `r` | red |
| `g` | green |
| `b` | blue |

## Return value

The colour.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::color teal = io::color::rgb(0, 128, 128);
    println("{}", io::styled("t", teal, io::color_support::true_color).replace("\x1b", "^["));
}
```

Output:

```text
^[[38;2;0;128;128mt^[[0m
```

## See also

- [index](index.md)
- [sgcl::io::color](README.md)
